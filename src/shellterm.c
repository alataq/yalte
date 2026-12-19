#define _XOPEN_SOURCE 600
#define _DEFAULT_SOURCE

#include "shellterm.h"
#include "input.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define SHELLTERM_BUF_LIMIT (256u * 1024u)
#define TERM_HISTORY_MAX 256
#define TERM_PAGE 10

typedef shellterm_cell_t cell_t;

typedef struct shellterm_emu {
    int rows;
    int cols;
    cell_t **main_rows;
    cell_t **alt_rows;
    cell_t **hist;
    int hist_count;
    int hist_cap;
    int cx;
    int cy;
    bool wrap_pending;
    bool cursor_visible;
    bool alt;
    bool bracketed_paste;
    int saved_cx;
    int saved_cy;
    uint32_t cur_fg;
    uint32_t cur_bg;
    uint16_t cur_flags;
    int scroll_offset;
    int esc_state;
    char csi_buf[64];
    size_t csi_len;
    char osc_buf[256];
    size_t osc_len;
    bool osc_prev_esc;
    char dcs_buf[256];
    size_t dcs_len;
    unsigned char utf8_buf[4];
    int utf8_len;
    int utf8_need;
    char *reply;
    size_t reply_len;
    size_t reply_cap;
} shellterm_emu_t;

static void term_emu_free(shellterm_emu_t *emu);

static void cells_fill(cell_t *row, cell_t value, int n) {
    for (int i = 0; i < n; i++) row[i] = value;
}

static cell_t term_blank_cell(void) {
    cell_t c;
    c.cp = ' ';
    c.fg = SHELLTERM_COLOR_DEFAULT;
    c.bg = SHELLTERM_COLOR_DEFAULT;
    c.flags = 0;
    c.reserved = 0;
    return c;
}

static cell_t *term_blank_row(int cols) {
    cell_t *row = malloc((size_t)cols * sizeof(cell_t));
    if (row == NULL) return NULL;
    cells_fill(row, term_blank_cell(), cols);
    return row;
}

static cell_t **term_alloc_grid(int rows, int cols) {
    cell_t **grid = calloc((size_t)rows, sizeof(cell_t *));
    if (grid == NULL) return NULL;
    for (int i = 0; i < rows; i++) {
        grid[i] = term_blank_row(cols);
        if (grid[i] == NULL) {
            for (int j = 0; j < i; j++) free(grid[j]);
            free(grid);
            return NULL;
        }
    }
    return grid;
}

static void term_free_grid(cell_t **grid, int rows) {
    if (grid == NULL) return;
    for (int i = 0; i < rows; i++) free(grid[i]);
    free(grid);
}

static void term_emu_free(shellterm_emu_t *emu) {
    if (emu == NULL) return;
    term_free_grid(emu->main_rows, emu->rows);
    term_free_grid(emu->alt_rows, emu->rows);
    for (int i = 0; i < emu->hist_count; i++) free(emu->hist[i]);
    free(emu->hist);
    free(emu->reply);
    free(emu);
}

static shellterm_emu_t *term_new_emu(int rows, int cols) {
    shellterm_emu_t *emu = calloc(1, sizeof(*emu));
    if (emu == NULL) return NULL;
    emu->rows = rows;
    emu->cols = cols;
    emu->cursor_visible = true;
    emu->cur_fg = SHELLTERM_COLOR_DEFAULT;
    emu->cur_bg = SHELLTERM_COLOR_DEFAULT;
    emu->cur_flags = 0;
    emu->main_rows = term_alloc_grid(rows, cols);
    if (emu->main_rows == NULL) {
        free(emu);
        return NULL;
    }
    return emu;
}

static void term_clear_grid(cell_t **grid, int rows, int cols) {
    if (grid == NULL) return;
    for (int i = 0; i < rows; i++) cells_fill(grid[i], term_blank_cell(), cols);
}

static cell_t **term_current_grid(shellterm_emu_t *emu) {
    if (emu->alt && emu->alt_rows != NULL) return emu->alt_rows;
    return emu->main_rows;
}

static void term_reply(shellterm_emu_t *emu, const char *data, size_t len) {
    if (len == 0) return;
    if (emu->reply_len + len > emu->reply_cap) {
        size_t next = emu->reply_cap == 0 ? 256 : emu->reply_cap * 2;
        while (next < emu->reply_len + len) next *= 2;
        char *grown = realloc(emu->reply, next);
        if (grown == NULL) return;
        emu->reply = grown;
        emu->reply_cap = next;
    }
    memcpy(emu->reply + emu->reply_len, data, len);
    emu->reply_len += len;
}

static void term_reply_str(shellterm_emu_t *emu, const char *s) {
    term_reply(emu, s, strlen(s));
}

static void term_hist_push(shellterm_emu_t *emu, const cell_t *row) {
    if (emu->hist_count >= TERM_HISTORY_MAX) {
        free(emu->hist[0]);
        memmove(emu->hist, emu->hist + 1,
                (size_t)(emu->hist_count - 1) * sizeof(cell_t *));
        emu->hist_count--;
    }
    if (emu->hist_count >= emu->hist_cap) {
        int next = emu->hist_cap == 0 ? 64 : emu->hist_cap * 2;
        if (next > TERM_HISTORY_MAX) next = TERM_HISTORY_MAX;
        cell_t **grown = realloc(emu->hist, (size_t)next * sizeof(cell_t *));
        if (grown == NULL) return;
        emu->hist = grown;
        emu->hist_cap = next;
    }
    cell_t *copy = malloc((size_t)emu->cols * sizeof(cell_t));
    if (copy == NULL) return;
    memcpy(copy, row, (size_t)emu->cols * sizeof(cell_t));
    emu->hist[emu->hist_count++] = copy;
}

static void term_scroll_up(shellterm_emu_t *emu, int count) {
    if (count < 1) count = 1;
    if (count > emu->rows) count = emu->rows;
    cell_t **grid = term_current_grid(emu);
    if (grid == NULL) return;
    for (int n = 0; n < count; n++) {
        if (!emu->alt) term_hist_push(emu, grid[0]);
        cell_t *top = grid[0];
        for (int i = 0; i < emu->rows - 1; i++) grid[i] = grid[i + 1];
        grid[emu->rows - 1] = top;
        cells_fill(top, term_blank_cell(), emu->cols);
    }
}

static void term_scroll_down(shellterm_emu_t *emu, int count) {
    if (count < 1) count = 1;
    if (count > emu->rows) count = emu->rows;
    cell_t **grid = term_current_grid(emu);
    if (grid == NULL) return;
    for (int n = 0; n < count; n++) {
        cell_t *bottom = grid[emu->rows - 1];
        for (int i = emu->rows - 1; i > 0; i--) grid[i] = grid[i - 1];
        grid[0] = bottom;
        cells_fill(bottom, term_blank_cell(), emu->cols);
    }
}

static void term_linefeed(shellterm_emu_t *emu) {
    emu->wrap_pending = false;
    if (emu->cy < emu->rows - 1) {
        emu->cy++;
    } else {
        term_scroll_up(emu, 1);
    }
}

static void term_set_alt(shellterm_emu_t *emu, bool enable) {
    if (enable == emu->alt) return;
    if (enable) {
        emu->saved_cx = emu->cx;
        emu->saved_cy = emu->cy;
        if (emu->alt_rows == NULL) {
            emu->alt_rows = term_alloc_grid(emu->rows, emu->cols);
        }
        if (emu->alt_rows != NULL) {
            term_clear_grid(emu->alt_rows, emu->rows, emu->cols);
            emu->alt = true;
            emu->cx = 0;
            emu->cy = 0;
            emu->wrap_pending = false;
            emu->scroll_offset = 0;
        }
    } else {
        emu->alt = false;
        emu->cx = emu->saved_cx < emu->cols ? emu->saved_cx : emu->cols - 1;
        emu->cy = emu->saved_cy < emu->rows ? emu->saved_cy : emu->rows - 1;
        emu->wrap_pending = false;
    }
}

static void term_erase_display(shellterm_emu_t *emu, int mode) {
    cell_t **grid = term_current_grid(emu);
    if (grid == NULL) return;
    if (mode == 2 || mode == 3) {
        term_clear_grid(grid, emu->rows, emu->cols);
        return;
    }
    if (mode == 0) {
        cells_fill(grid[emu->cy] + emu->cx, term_blank_cell(), emu->cols - emu->cx);
        for (int r = emu->cy + 1; r < emu->rows; r++) {
            cells_fill(grid[r], term_blank_cell(), emu->cols);
        }
    } else if (mode == 1) {
        for (int r = 0; r < emu->cy; r++) cells_fill(grid[r], term_blank_cell(), emu->cols);
        cells_fill(grid[emu->cy], term_blank_cell(), emu->cx + 1);
    }
}

static void term_erase_line(shellterm_emu_t *emu, int mode) {
    cell_t **grid = term_current_grid(emu);
    if (grid == NULL) return;
    if (mode == 2) {
        cells_fill(grid[emu->cy], term_blank_cell(), emu->cols);
    } else if (mode == 0) {
        cells_fill(grid[emu->cy] + emu->cx, term_blank_cell(), emu->cols - emu->cx);
    } else if (mode == 1) {
        cells_fill(grid[emu->cy], term_blank_cell(), emu->cx + 1);
    }
}

static int csi_param(const int *params, int count, int idx, int def) {
    if (idx >= count || params[idx] <= 0) return def;
    return params[idx];
}

static void term_sgr(shellterm_emu_t *emu, const char *buf) {
    int values[64];
    int count = 0;
    const char *p = buf;
    while (*p != '\0' && count < 64) {
        if (*p == ';' || *p == ':') { p++; continue; }
        if (*p < '0' || *p > '9') { p++; continue; }
        int value = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (*p - '0');
            p++;
        }
        values[count++] = value;
    }
    if (count == 0) values[count++] = 0;
    for (int i = 0; i < count; i++) {
        int v = values[i];
        switch (v) {
            case 0:
                emu->cur_fg = SHELLTERM_COLOR_DEFAULT;
                emu->cur_bg = SHELLTERM_COLOR_DEFAULT;
                emu->cur_flags = 0;
                break;
            case 1: emu->cur_flags |= SHELLTERM_BOLD; break;
            case 2: emu->cur_flags |= SHELLTERM_DIM; break;
            case 3: emu->cur_flags |= SHELLTERM_ITALIC; break;
            case 4: emu->cur_flags |= SHELLTERM_UNDERLINE; break;
            case 7: emu->cur_flags |= SHELLTERM_REVERSE; break;
            case 9: emu->cur_flags |= SHELLTERM_STRIKE; break;
            case 22: emu->cur_flags &= (uint16_t)~(SHELLTERM_BOLD | SHELLTERM_DIM); break;
            case 23: emu->cur_flags &= (uint16_t)~SHELLTERM_ITALIC; break;
            case 24: emu->cur_flags &= (uint16_t)~SHELLTERM_UNDERLINE; break;
            case 27: emu->cur_flags &= (uint16_t)~SHELLTERM_REVERSE; break;
            case 29: emu->cur_flags &= (uint16_t)~SHELLTERM_STRIKE; break;
            case 39: emu->cur_fg = SHELLTERM_COLOR_DEFAULT; break;
            case 49: emu->cur_bg = SHELLTERM_COLOR_DEFAULT; break;
            case 38:
            case 48: {
                bool is_fg = v == 38;
                if (i + 1 < count && values[i + 1] == 5 && i + 2 < count) {
                    uint32_t color = SHELLTERM_COLOR_INDEXED(values[i + 2] & 0xff);
                    if (is_fg) emu->cur_fg = color; else emu->cur_bg = color;
                    i += 2;
                } else if (i + 1 < count && values[i + 1] == 2 && i + 4 < count) {
                    uint32_t color = SHELLTERM_COLOR_RGB(values[i + 2],
                                                         values[i + 3],
                                                         values[i + 4]);
                    if (is_fg) emu->cur_fg = color; else emu->cur_bg = color;
                    i += 4;
                }
                break;
            }
            default:
                if (v >= 30 && v <= 37) {
                    emu->cur_fg = SHELLTERM_COLOR_INDEXED(v - 30);
                } else if (v >= 40 && v <= 47) {
                    emu->cur_bg = SHELLTERM_COLOR_INDEXED(v - 40);
                } else if (v >= 90 && v <= 97) {
                    emu->cur_fg = SHELLTERM_COLOR_INDEXED(8 + v - 90);
                } else if (v >= 100 && v <= 107) {
                    emu->cur_bg = SHELLTERM_COLOR_INDEXED(8 + v - 100);
                }
                break;
        }
    }
}

static void term_process_csi(shellterm_emu_t *emu, char final) {
    char *buf = emu->csi_buf;
    char prefix = '\0';
    if (*buf == '?' || *buf == '>' || *buf == '!' || *buf == '=') {
        prefix = *buf;
        buf++;
    }
    int params[16];
    int count = 0;
    char *p = buf;
    while (*p != '\0' && count < 16) {
        int value = 0;
        bool saw = false;
        while (*p >= '0' && *p <= '9') {
            saw = true;
            value = value * 10 + (*p - '0');
            p++;
        }
        params[count++] = saw ? value : 0;
        if (*p == ';' || *p == '$') { p++; continue; }
        if (*p != '\0') p++;
    }
    cell_t **grid = term_current_grid(emu);
    int p0 = csi_param(params, count, 0, 1);

    switch (final) {
        case 'A': emu->cy -= p0; if (emu->cy < 0) emu->cy = 0; emu->wrap_pending = false; break;
        case 'B': emu->cy += p0; if (emu->cy >= emu->rows) emu->cy = emu->rows - 1; emu->wrap_pending = false; break;
        case 'C': emu->cx += p0; if (emu->cx >= emu->cols) emu->cx = emu->cols - 1; emu->wrap_pending = false; break;
        case 'D': emu->cx -= p0; if (emu->cx < 0) emu->cx = 0; emu->wrap_pending = false; break;
        case 'E': emu->cy += p0; if (emu->cy >= emu->rows) emu->cy = emu->rows - 1; emu->cx = 0; emu->wrap_pending = false; break;
        case 'F': emu->cy -= p0; if (emu->cy < 0) emu->cy = 0; emu->cx = 0; emu->wrap_pending = false; break;
        case 'G': case '`':
            emu->cx = p0 - 1;
            if (emu->cx < 0) emu->cx = 0;
            if (emu->cx >= emu->cols) emu->cx = emu->cols - 1;
            emu->wrap_pending = false;
            break;
        case 'd':
            emu->cy = p0 - 1;
            if (emu->cy < 0) emu->cy = 0;
            if (emu->cy >= emu->rows) emu->cy = emu->rows - 1;
            emu->wrap_pending = false;
            break;
        case 'H': case 'f': {
            int r = p0;
            int c = csi_param(params, count, 1, 1);
            emu->cy = r - 1;
            emu->cx = c - 1;
            if (emu->cy < 0) emu->cy = 0;
            if (emu->cy >= emu->rows) emu->cy = emu->rows - 1;
            if (emu->cx < 0) emu->cx = 0;
            if (emu->cx >= emu->cols) emu->cx = emu->cols - 1;
            emu->wrap_pending = false;
            break;
        }
        case 'J': term_erase_display(emu, count > 0 ? params[0] : 0); break;
        case 'K': term_erase_line(emu, count > 0 ? params[0] : 0); break;
        case 'X': {
            int n = p0;
            if (grid != NULL) {
                if (n > emu->cols - emu->cx) n = emu->cols - emu->cx;
                cells_fill(grid[emu->cy] + emu->cx, term_blank_cell(), n);
            }
            break;
        }
        case 'P': {
            int n = p0;
            if (grid != NULL) {
                if (n > emu->cols - emu->cx) n = emu->cols - emu->cx;
                cell_t *row = grid[emu->cy];
                memmove(row + emu->cx, row + emu->cx + n,
                        (size_t)(emu->cols - emu->cx - n) * sizeof(cell_t));
                cells_fill(row + emu->cols - n, term_blank_cell(), n);
            }
            break;
        }
        case '@': {
            int n = p0;
            if (grid != NULL) {
                if (n > emu->cols - emu->cx) n = emu->cols - emu->cx;
                cell_t *row = grid[emu->cy];
                memmove(row + emu->cx + n, row + emu->cx,
                        (size_t)(emu->cols - emu->cx - n) * sizeof(cell_t));
                cells_fill(row + emu->cx, term_blank_cell(), n);
            }
            break;
        }
        case 'L': {
            int n = p0;
            if (grid != NULL && n > 0) {
                if (n > emu->rows - emu->cy) n = emu->rows - emu->cy;
                for (int k = 0; k < n; k++) {
                    cell_t *row = grid[emu->rows - 1];
                    for (int i = emu->rows - 1; i > emu->cy; i--) grid[i] = grid[i - 1];
                    grid[emu->cy] = row;
                    cells_fill(row, term_blank_cell(), emu->cols);
                }
            }
            break;
        }
        case 'M': {
            int n = p0;
            if (grid != NULL && n > 0) {
                if (n > emu->rows - emu->cy) n = emu->rows - emu->cy;
                for (int k = 0; k < n; k++) {
                    cell_t *row = grid[emu->cy];
                    for (int i = emu->cy; i < emu->rows - 1; i++) grid[i] = grid[i + 1];
                    grid[emu->rows - 1] = row;
                    cells_fill(row, term_blank_cell(), emu->cols);
                }
            }
            break;
        }
        case 'S': term_scroll_up(emu, p0); break;
        case 'T': term_scroll_down(emu, p0); break;
        case 's': emu->saved_cx = emu->cx; emu->saved_cy = emu->cy; break;
        case 'u':
            if (prefix == '?') {
                term_reply_str(emu, "\x1b[?0u");
            } else if (prefix == '\0') {
                emu->cx = emu->saved_cx;
                emu->cy = emu->saved_cy;
            }
            break;
        case 'h': case 'l': {
            if (prefix == '?') {
                bool enable = final == 'h';
                for (int i = 0; i < count; i++) {
                    int mode = params[i];
                    if (mode == 1049 || mode == 47 || mode == 1047) {
                        term_set_alt(emu, enable);
                    } else if (mode == 25) {
                        emu->cursor_visible = enable;
                    } else if (mode == 2004) {
                        emu->bracketed_paste = enable;
                    }
                }
            }
            break;
        }
        case 'c': {
            if (prefix == '>') {
                term_reply_str(emu, "\x1b[>1;10;0c");
            } else if (prefix == '\0') {
                term_reply_str(emu, "\x1b[?62;1;2;6;9;15;18;22c");
            }
            break;
        }
        case 'q': {
            if (prefix == '>') {
                term_reply_str(emu, "\x1bP>|yalte(1)\x1b\\");
            }
            break;
        }
        case 'n': {
            int kind = count > 0 ? params[0] : 0;
            if (kind == 5) {
                term_reply_str(emu, "\x1b[0n");
            } else if (kind == 6) {
                char report[32];
                snprintf(report, sizeof(report), "\x1b[%d;%dR",
                         emu->cy + 1, emu->cx + 1);
                term_reply_str(emu, report);
            }
            break;
        }
        case 'p': {
            if (prefix == '?' && strchr(emu->csi_buf, '$') != NULL) {
                int mode = csi_param(params, count, 0, 0);
                char status[32];
                snprintf(status, sizeof(status), "\x1b[?%d;2$y", mode);
                term_reply_str(emu, status);
            }
            break;
        }
        case 'm':
            if (prefix == '\0') term_sgr(emu, emu->csi_buf);
            break;
        default:
            break;
    }
}

static void term_handle_osc(shellterm_emu_t *emu) {
    emu->osc_buf[emu->osc_len] = '\0';
    if (strcmp(emu->osc_buf, "11;?") == 0) {
        term_reply_str(emu, "\x1b]11;rgb:0000/0000/0000\x1b\\");
    } else if (strcmp(emu->osc_buf, "10;?") == 0) {
        term_reply_str(emu, "\x1b]10;rgb:ffff/ffff/ffff\x1b\\");
    }
}

static void term_handle_dcs(shellterm_emu_t *emu) {
    emu->dcs_buf[emu->dcs_len] = '\0';
    if (strncmp(emu->dcs_buf, "+q", 2) == 0) {
        char reply[300];
        int n = snprintf(reply, sizeof(reply), "\x1bP0+r%s\x1b\\",
                         emu->dcs_buf + 2);
        if (n > 0) term_reply(emu, reply, (size_t)n);
    }
}

static int term_codepoint_width(uint32_t cp) {
    if (cp == 0) return 0;
    if (cp < 32 || (cp >= 0x7f && cp < 0xa0)) return 0;
    if (cp >= 0x0300 && cp <= 0x036f) return 0;
    if ((cp >= 0x1100 && cp <= 0x115f) ||
        (cp >= 0x2e80 && cp <= 0xa4cf) ||
        (cp >= 0xac00 && cp <= 0xd7a3) ||
        (cp >= 0xf900 && cp <= 0xfaff) ||
        (cp >= 0xfe10 && cp <= 0xfe6f) ||
        (cp >= 0xff00 && cp <= 0xff60) ||
        (cp >= 0xffe0 && cp <= 0xffe6) ||
        (cp >= 0x1f300 && cp <= 0x1faff) ||
        (cp >= 0x20000 && cp <= 0x3fffd)) {
        return 2;
    }
    return 1;
}

static void term_put_codepoint(shellterm_emu_t *emu, uint32_t cp) {
    int width = term_codepoint_width(cp);
    if (width <= 0) return;
    cell_t **grid = term_current_grid(emu);
    if (grid == NULL) return;
    if (emu->wrap_pending) {
        emu->cx = 0;
        term_linefeed(emu);
    }
    if (width == 2 && emu->cx >= emu->cols - 1) {
        if (emu->cx < emu->cols) grid[emu->cy][emu->cx] = term_blank_cell();
        emu->cx = 0;
        term_linefeed(emu);
    }
    grid[emu->cy][emu->cx].cp = cp;
    grid[emu->cy][emu->cx].fg = emu->cur_fg;
    grid[emu->cy][emu->cx].bg = emu->cur_bg;
    grid[emu->cy][emu->cx].flags = emu->cur_flags;
    grid[emu->cy][emu->cx].reserved = 0;
    for (int i = 1; i < width; i++) {
        if (emu->cx + i < emu->cols) {
            grid[emu->cy][emu->cx + i].cp = 0;
            grid[emu->cy][emu->cx + i].fg = emu->cur_fg;
            grid[emu->cy][emu->cx + i].bg = emu->cur_bg;
            grid[emu->cy][emu->cx + i].flags = emu->cur_flags;
        }
    }
    emu->cx += width;
    if (emu->cx >= emu->cols) {
        emu->cx = emu->cols - 1;
        emu->wrap_pending = true;
    }
}

static void term_feed_byte(shellterm_emu_t *emu, unsigned char ch) {
    if (emu->esc_state == 0) {
        if (ch >= 0x80) {
            if (ch >= 0xc0) {
                emu->utf8_len = 0;
                emu->utf8_need = (ch >= 0xf0) ? 4 : (ch >= 0xe0) ? 3 : 2;
                emu->utf8_buf[emu->utf8_len++] = ch;
            } else if (emu->utf8_len > 0 && emu->utf8_len < emu->utf8_need) {
                emu->utf8_buf[emu->utf8_len++] = ch;
                if (emu->utf8_len == emu->utf8_need) {
                    uint32_t cp = 0;
                    if (emu->utf8_need == 2) {
                        cp = ((uint32_t)(emu->utf8_buf[0] & 0x1f) << 6) |
                             (emu->utf8_buf[1] & 0x3f);
                    } else if (emu->utf8_need == 3) {
                        cp = ((uint32_t)(emu->utf8_buf[0] & 0x0f) << 12) |
                             ((uint32_t)(emu->utf8_buf[1] & 0x3f) << 6) |
                             (emu->utf8_buf[2] & 0x3f);
                    } else {
                        cp = ((uint32_t)(emu->utf8_buf[0] & 0x07) << 18) |
                             ((uint32_t)(emu->utf8_buf[1] & 0x3f) << 12) |
                             ((uint32_t)(emu->utf8_buf[2] & 0x3f) << 6) |
                             (emu->utf8_buf[3] & 0x3f);
                    }
                    term_put_codepoint(emu, cp);
                    emu->utf8_len = 0;
                    emu->utf8_need = 0;
                }
            } else {
                emu->utf8_len = 0;
                emu->utf8_need = 0;
            }
            return;
        }
        if (emu->utf8_len > 0) { emu->utf8_len = 0; emu->utf8_need = 0; }
        if (ch < 0x20 || ch == 0x7f) {
            emu->utf8_len = 0;
            emu->utf8_need = 0;
        }
    }
    if (emu->esc_state == 2) {
        if (ch >= 0x40 && ch <= 0x7e) {
            emu->csi_buf[emu->csi_len] = '\0';
            term_process_csi(emu, (char)ch);
            emu->esc_state = 0;
            emu->csi_len = 0;
        } else if (emu->csi_len + 1 < sizeof(emu->csi_buf)) {
            emu->csi_buf[emu->csi_len++] = (char)ch;
        }
        return;
    }
    if (emu->esc_state == 3) {
        if (ch == 0x07 || (emu->osc_prev_esc && ch == '\\')) {
            term_handle_osc(emu);
            emu->esc_state = 0;
            emu->osc_prev_esc = false;
            emu->osc_len = 0;
        } else if (ch == 0x1b) {
            emu->osc_prev_esc = true;
        } else {
            emu->osc_prev_esc = false;
            if (emu->osc_len + 1 < sizeof(emu->osc_buf)) {
                emu->osc_buf[emu->osc_len++] = (char)ch;
            }
        }
        return;
    }
    if (emu->esc_state == 5) {
        if (emu->osc_prev_esc && ch == '\\') {
            term_handle_dcs(emu);
            emu->esc_state = 0;
            emu->osc_prev_esc = false;
            emu->dcs_len = 0;
        } else if (ch == 0x1b) {
            emu->osc_prev_esc = true;
        } else {
            emu->osc_prev_esc = false;
            if (emu->dcs_len + 1 < sizeof(emu->dcs_buf)) {
                emu->dcs_buf[emu->dcs_len++] = (char)ch;
            }
        }
        return;
    }
    if (emu->esc_state == 4) {
        emu->esc_state = 0;
        return;
    }
    if (emu->esc_state == 1) {
        if (ch == '[') {
            emu->esc_state = 2;
            emu->csi_len = 0;
        } else if (ch == ']') {
            emu->esc_state = 3;
            emu->osc_len = 0;
            emu->osc_prev_esc = false;
        } else if (ch == 'P' || ch == '_' || ch == '^') {
            emu->esc_state = 5;
            emu->dcs_len = 0;
            emu->osc_prev_esc = false;
        } else if (ch == '(' || ch == ')' || ch == '*' || ch == '+' ||
                   ch == '#' || ch == '%') {
            emu->esc_state = 4;
        } else if (ch == '7') {
            emu->saved_cx = emu->cx;
            emu->saved_cy = emu->cy;
            emu->esc_state = 0;
        } else if (ch == '8') {
            emu->cx = emu->saved_cx;
            emu->cy = emu->saved_cy;
            emu->esc_state = 0;
        } else if (ch == 'M') {
            if (emu->cy > 0) emu->cy--;
            else term_scroll_down(emu, 1);
            emu->esc_state = 0;
        } else if (ch == 'D') {
            term_linefeed(emu);
            emu->esc_state = 0;
        } else if (ch == 'E') {
            term_linefeed(emu);
            emu->cx = 0;
            emu->esc_state = 0;
        } else if (ch == 'c') {
            emu->alt = false;
            emu->cx = emu->cy = 0;
            emu->saved_cx = emu->saved_cy = 0;
            term_clear_grid(emu->main_rows, emu->rows, emu->cols);
            emu->esc_state = 0;
        } else if (ch == '\\') {
            emu->esc_state = 0;
        } else {
            emu->esc_state = 0;
        }
        return;
    }
    if (ch == 0x1b) {
        emu->esc_state = 1;
        return;
    }
    if (ch == '\r') {
        emu->cx = 0;
        emu->wrap_pending = false;
        return;
    }
    if (ch == '\n') {
        term_linefeed(emu);
        return;
    }
    if (ch == '\b' || ch == 0x7f) {
        if (emu->cx > 0) emu->cx--;
        emu->wrap_pending = false;
        return;
    }
    if (ch == '\t') {
        int next = (emu->cx / 8 + 1) * 8;
        if (next >= emu->cols) next = emu->cols - 1;
        emu->cx = next;
        emu->wrap_pending = false;
        return;
    }
    if (ch < 0x20) return;
    term_put_codepoint(emu, ch);
}

static void term_feed(shellterm_emu_t *emu, const char *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        term_feed_byte(emu, (unsigned char)data[i]);
    }
}

static void term_resize_grid(cell_t ***grid_ptr, int old_rows, int old_cols,
                             int new_rows, int new_cols, int *cursor_y) {
    cell_t **old = *grid_ptr;
    if (old == NULL) return;
    cell_t **fresh = term_alloc_grid(new_rows, new_cols);
    if (fresh == NULL) return;
    int copy_rows = old_rows < new_rows ? old_rows : new_rows;
    int copy_cols = old_cols < new_cols ? old_cols : new_cols;
    int src_start = old_rows - copy_rows;
    int dst_start = new_rows - copy_rows;
    for (int i = 0; i < copy_rows; i++) {
        memcpy(fresh[dst_start + i], old[src_start + i],
               (size_t)copy_cols * sizeof(cell_t));
    }
    term_free_grid(old, old_rows);
    *grid_ptr = fresh;
    if (cursor_y != NULL) {
        if (new_rows > old_rows) *cursor_y += new_rows - old_rows;
        else if (new_rows < old_rows) {
            *cursor_y -= old_rows - new_rows;
            if (*cursor_y < 0) *cursor_y = 0;
        }
        if (*cursor_y >= new_rows) *cursor_y = new_rows - 1;
    }
}

static void term_emu_resize(shellterm_emu_t *emu, int rows, int cols) {
    if (rows == emu->rows && cols == emu->cols) return;
    int old_rows = emu->rows, old_cols = emu->cols;
    term_resize_grid(&emu->main_rows, old_rows, old_cols, rows, cols, &emu->cy);
    if (emu->alt_rows != NULL) {
        int alt_y = emu->cy;
        term_resize_grid(&emu->alt_rows, old_rows, old_cols, rows, cols, &alt_y);
    }
    for (int i = 0; i < emu->hist_count; i++) {
        cell_t *fresh = term_blank_row(cols);
        if (fresh == NULL) continue;
        int n = old_cols < cols ? old_cols : cols;
        memcpy(fresh, emu->hist[i], (size_t)n * sizeof(cell_t));
        free(emu->hist[i]);
        emu->hist[i] = fresh;
    }
    emu->rows = rows;
    emu->cols = cols;
    if (emu->cx >= cols) emu->cx = cols - 1;
    if (emu->cy >= rows) emu->cy = rows - 1;
    emu->wrap_pending = false;
    if (emu->scroll_offset > emu->hist_count) emu->scroll_offset = emu->hist_count;
}

void shellterm_init(shellterm_manager_t *mgr) {
    memset(mgr, 0, sizeof(*mgr));
    mgr->active = -1;
    for (int i = 0; i < SHELLTERM_MAX; i++) mgr->terms[i].fd = -1;
}

static void shellterm_free_slot(shellterm_t *t) {
    if (t->fd >= 0) close(t->fd);
    term_emu_free(t->emu);
    memset(t, 0, sizeof(*t));
    t->fd = -1;
}

void shellterm_shutdown(shellterm_manager_t *mgr) {
    for (int i = 0; i < SHELLTERM_MAX; i++) {
        shellterm_t *t = &mgr->terms[i];
        if (!t->used) continue;
        if (t->alive && t->pid > 0) {
            kill(-t->pid, SIGHUP);
            kill(t->pid, SIGHUP);
            waitpid(t->pid, NULL, WNOHANG);
        }
        shellterm_free_slot(t);
    }
    mgr->active = -1;
}

shellterm_t *shellterm_active(shellterm_manager_t *mgr) {
    if (mgr->active < 0 || mgr->active >= SHELLTERM_MAX) return NULL;
    shellterm_t *t = &mgr->terms[mgr->active];
    return t->used ? t : NULL;
}

const shellterm_t *shellterm_active_const(const shellterm_manager_t *mgr) {
    if (mgr->active < 0 || mgr->active >= SHELLTERM_MAX) return NULL;
    const shellterm_t *t = &mgr->terms[mgr->active];
    return t->used ? t : NULL;
}

static void shellterm_append(shellterm_t *t, const char *data, size_t n) {
    (void)data;
    t->output_seq += n;
}


static int shellterm_spawn_common(shellterm_manager_t *mgr, int rows, int cols,
                                  char *const argv[]) {
    int slot = -1;
    for (int i = 0; i < SHELLTERM_MAX; i++) {
        if (!mgr->terms[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        for (int i = 0; i < SHELLTERM_MAX; i++) {
            if (!mgr->terms[i].alive) { shellterm_free_slot(&mgr->terms[i]); slot = i; break; }
        }
    }
    if (slot < 0) return -1;
    shellterm_t *t = &mgr->terms[slot];
    memset(t, 0, sizeof(*t));
    t->fd = -1;
    if (rows < 2) rows = 6;
    if (cols < 10) cols = 80;
    shellterm_emu_t *emu = term_new_emu(rows, cols);
    if (emu == NULL) return -1;

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0) { term_emu_free(emu); return -1; }
    if (grantpt(master) != 0 || unlockpt(master) != 0) {
        close(master);
        term_emu_free(emu);
        return -1;
    }
    char *slave_name = ptsname(master);
    if (slave_name == NULL) {
        close(master);
        term_emu_free(emu);
        return -1;
    }
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_row = (unsigned short)rows;
    ws.ws_col = (unsigned short)cols;
    ioctl(master, TIOCSWINSZ, &ws);

    pid_t pid = fork();
    if (pid < 0) {
        close(master);
        term_emu_free(emu);
        return -1;
    }
    if (pid == 0) {
        setsid();
        int slave = open(slave_name, O_RDWR);
        if (slave < 0) _exit(127);
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, STDIN_FILENO);
        dup2(slave, STDOUT_FILENO);
        dup2(slave, STDERR_FILENO);
        if (slave > 2) close(slave);
        close(master);
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        if (argv != NULL) {
            setenv("TERM", "xterm-truecolor", 1);
            setenv("COLORTERM", "truecolor", 1);
            unsetenv("YALTE_LAUNCHED_TUI");
            execvp(argv[0], argv);
            _exit(127);
        }
        const char *shell = getenv("SHELL");
        if (shell == NULL || *shell == '\0') shell = "/bin/sh";
        setenv("TERM", "xterm-256color", 1);
        execl(shell, shell, "-i", (char *)NULL);
        execl("/bin/sh", "sh", "-i", (char *)NULL);
        _exit(127);
    }
    int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0) fcntl(master, F_SETFL, flags | O_NONBLOCK);
    t->used = true;
    t->alive = true;
    t->fd = master;
    t->pid = pid;
    t->rows = rows;
    t->cols = cols;
    t->emu = emu;
    mgr->active = slot;
    return slot;
}

int shellterm_spawn(shellterm_manager_t *mgr, int rows, int cols) {
    return shellterm_spawn_common(mgr, rows, cols, NULL);
}

int shellterm_spawn_argv(shellterm_manager_t *mgr, int rows, int cols,
                         char *const argv[]) {
    return shellterm_spawn_common(mgr, rows, cols, argv);
}

void shellterm_close_active(shellterm_manager_t *mgr) {
    shellterm_t *t = shellterm_active(mgr);
    if (t == NULL) return;
    int old = mgr->active;
    if (t->pid > 0) {
        kill(-t->pid, SIGHUP);
        kill(t->pid, SIGHUP);
        waitpid(t->pid, NULL, WNOHANG);
    }
    shellterm_free_slot(t);
    mgr->active = -1;
    for (int off = 1; off <= SHELLTERM_MAX; off++) {
        int idx = (old + off) % SHELLTERM_MAX;
        if (mgr->terms[idx].used) { mgr->active = idx; break; }
    }
}

void shellterm_cycle(shellterm_manager_t *mgr, int direction) {
    if (mgr->active < 0) return;
    int step = direction < 0 ? -1 : 1;
    for (int off = 1; off <= SHELLTERM_MAX; off++) {
        int idx = (mgr->active + step * off) % SHELLTERM_MAX;
        if (idx < 0) idx += SHELLTERM_MAX;
        if (mgr->terms[idx].used) { mgr->active = idx; return; }
    }
}

bool shellterm_has_alive(const shellterm_manager_t *mgr) {
    for (int i = 0; i < SHELLTERM_MAX; i++) {
        if (mgr->terms[i].used && mgr->terms[i].alive) return true;
    }
    return false;
}

static void term_flush_replies(shellterm_t *t) {
    if (t->emu == NULL || t->emu->reply_len == 0 || t->fd < 0) return;
    size_t sent = 0;
    while (sent < t->emu->reply_len) {
        ssize_t n = write(t->fd, t->emu->reply + sent,
                          t->emu->reply_len - sent);
        if (n > 0) { sent += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        break;
    }
    if (sent > 0) {
        memmove(t->emu->reply, t->emu->reply + sent,
                t->emu->reply_len - sent);
        t->emu->reply_len -= sent;
    }
}

void shellterm_pump(shellterm_manager_t *mgr) {
    char tmp[4096];
    for (int i = 0; i < SHELLTERM_MAX; i++) {
        shellterm_t *t = &mgr->terms[i];
        if (!t->used) continue;
        if (t->fd >= 0) {
            for (;;) {
                ssize_t n = read(t->fd, tmp, sizeof(tmp));
                if (n > 0) {
                    shellterm_append(t, tmp, (size_t)n);
                    if (t->emu != NULL) term_feed(t->emu, tmp, (size_t)n);
                    continue;
                }
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                if (n < 0 && errno == EINTR) continue;
                close(t->fd);
                t->fd = -1;
                break;
            }
        }
        term_flush_replies(t);
        if (t->alive && t->pid > 0) {
            int status = 0;
            pid_t r = waitpid(t->pid, &status, WNOHANG);
            if (r == t->pid) {
                t->alive = false;
                if (t->fd >= 0) {
                    ssize_t n;
                    while ((n = read(t->fd, tmp, sizeof(tmp))) > 0) {
                        shellterm_append(t, tmp, (size_t)n);
                        if (t->emu != NULL) term_feed(t->emu, tmp, (size_t)n);
                    }
                    term_flush_replies(t);
                    close(t->fd);
                    t->fd = -1;
                }
            }
        }
    }
}

void shellterm_resize_active(shellterm_manager_t *mgr, int rows, int cols) {
    shellterm_t *t = shellterm_active(mgr);
    if (t == NULL) return;
    if (rows < 2) rows = 2;
    if (cols < 10) cols = 10;
    if (t->rows == rows && t->cols == cols) return;
    t->rows = rows;
    t->cols = cols;
    if (t->emu != NULL) term_emu_resize(t->emu, rows, cols);
    if (t->fd >= 0) {
        struct winsize ws;
        memset(&ws, 0, sizeof(ws));
        ws.ws_row = (unsigned short)rows;
        ws.ws_col = (unsigned short)cols;
        ioctl(t->fd, TIOCSWINSZ, &ws);
    }
}

bool shellterm_send(shellterm_t *term, const char *data, size_t len) {
    if (term == NULL || term->fd < 0 || !term->alive) return false;
    if (term->emu != NULL) term->emu->scroll_offset = 0;
    size_t sent = 0;
    int tries = 0;
    while (sent < len && tries < 200) {
        ssize_t n = write(term->fd, data + sent, len - sent);
        if (n > 0) { sent += (size_t)n; continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            usleep(1000);
            tries++;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
    return sent == len;
}

void shellterm_scroll(shellterm_t *term, int lines) {
    if (term == NULL || term->emu == NULL) return;
    shellterm_emu_t *emu = term->emu;
    if (emu->alt) return;
    int next = emu->scroll_offset + lines;
    if (next < 0) next = 0;
    if (next > emu->hist_count) next = emu->hist_count;
    emu->scroll_offset = next;
}

void shellterm_paste(shellterm_t *term, const char *text, size_t len) {
    if (term == NULL || text == NULL || len == 0) return;
    if (term->emu != NULL) term->emu->scroll_offset = 0;
    if (term->emu != NULL && term->emu->bracketed_paste) {
        shellterm_send(term, "\x1b[200~", 6);
        shellterm_send(term, text, len);
        shellterm_send(term, "\x1b[201~", 6);
        return;
    }
    char *copy = malloc(len);
    if (copy == NULL) return;
    for (size_t i = 0; i < len; i++) copy[i] = text[i] == '\n' ? '\r' : text[i];
    shellterm_send(term, copy, len);
    free(copy);
}

static bool term_send_mod(shellterm_t *term, char final, int mod) {
    char seq[32];
    int n = mod == 1
        ? snprintf(seq, sizeof(seq), "\x1b[%c", final)
        : snprintf(seq, sizeof(seq), "\x1b[1;%d%c", mod, final);
    if (n <= 0) return false;
    return shellterm_send(term, seq, (size_t)n);
}

static bool term_send_tilde(shellterm_t *term, int code, int mod) {
    char seq[32];
    int n = mod == 1
        ? snprintf(seq, sizeof(seq), "\x1b[%d~", code)
        : snprintf(seq, sizeof(seq), "\x1b[%d;%d~", code, mod);
    if (n <= 0) return false;
    return shellterm_send(term, seq, (size_t)n);
}

bool shellterm_send_key(shellterm_t *term, int key) {
    if (term == NULL) return false;
    if (KEY_IS_ALT(key)) {
        char seq[2] = { '\x1b', (char)KEY_ALT_CHAR(key) };
        return shellterm_send(term, seq, 2);
    }
    if (term->emu != NULL && !term->emu->alt &&
        (key == KEY_PGUP || key == KEY_SHIFT_PGUP)) {
        shellterm_scroll(term, TERM_PAGE);
        return true;
    }
    if (term->emu != NULL && !term->emu->alt &&
        (key == KEY_PGDN || key == KEY_SHIFT_PGDN)) {
        shellterm_scroll(term, -TERM_PAGE);
        return true;
    }
    if (term->emu != NULL) term->emu->scroll_offset = 0;
    if (key >= 1 && key < 127) {
        char c = (char)key;
        if (c == '\n') c = '\r';
        return shellterm_send(term, &c, 1);
    }
    if (key == 127) {
        char c = 127;
        return shellterm_send(term, &c, 1);
    }
    switch (key) {
        case KEY_CTRL_SPACE: { char z = 0; return shellterm_send(term, &z, 1); }
        case KEY_UP: return term_send_mod(term, 'A', 1);
        case KEY_DOWN: return term_send_mod(term, 'B', 1);
        case KEY_RIGHT: return term_send_mod(term, 'C', 1);
        case KEY_LEFT: return term_send_mod(term, 'D', 1);
        case KEY_SHIFT_UP: return term_send_mod(term, 'A', 2);
        case KEY_SHIFT_DOWN: return term_send_mod(term, 'B', 2);
        case KEY_SHIFT_RIGHT: return term_send_mod(term, 'C', 2);
        case KEY_SHIFT_LEFT: return term_send_mod(term, 'D', 2);
        case KEY_CTRL_UP: return term_send_mod(term, 'A', 5);
        case KEY_CTRL_DOWN: return term_send_mod(term, 'B', 5);
        case KEY_CTRL_RIGHT: return term_send_mod(term, 'C', 5);
        case KEY_CTRL_LEFT: return term_send_mod(term, 'D', 5);
        case KEY_CTRL_SHIFT_RIGHT: return term_send_mod(term, 'C', 6);
        case KEY_CTRL_SHIFT_LEFT: return term_send_mod(term, 'D', 6);
        case KEY_ALT_UP: return term_send_mod(term, 'A', 3);
        case KEY_ALT_DOWN: return term_send_mod(term, 'B', 3);
        case KEY_ALT_RIGHT: return term_send_mod(term, 'C', 3);
        case KEY_ALT_LEFT: return term_send_mod(term, 'D', 3);
        case KEY_HOME: return term_send_mod(term, 'H', 1);
        case KEY_END: return term_send_mod(term, 'F', 1);
        case KEY_SHIFT_HOME: return term_send_mod(term, 'H', 2);
        case KEY_SHIFT_END: return term_send_mod(term, 'F', 2);
        case KEY_CTRL_HOME: return term_send_mod(term, 'H', 5);
        case KEY_CTRL_END: return term_send_mod(term, 'F', 5);
        case KEY_CTRL_SHIFT_HOME: return term_send_mod(term, 'H', 6);
        case KEY_CTRL_SHIFT_END: return term_send_mod(term, 'F', 6);
        case KEY_DELETE: return term_send_tilde(term, 3, 1);
        case KEY_CTRL_DELETE: return term_send_tilde(term, 3, 5);
        case KEY_PGUP: return term_send_tilde(term, 5, 1);
        case KEY_PGDN: return term_send_tilde(term, 6, 1);
        case KEY_CTRL_PGUP: return term_send_tilde(term, 5, 5);
        case KEY_CTRL_PGDN: return term_send_tilde(term, 6, 5);
        case KEY_BACKTAB: { static const char s[] = "\x1b[Z"; return shellterm_send(term, s, 3); }
        case KEY_CTRL_BACKSPACE: { char c = 0x17; return shellterm_send(term, &c, 1); }
        case KEY_F1: { static const char s[] = "\x1bOP"; return shellterm_send(term, s, 3); }
        case KEY_F2: { static const char s[] = "\x1bOQ"; return shellterm_send(term, s, 3); }
        case KEY_F3: { static const char s[] = "\x1bOR"; return shellterm_send(term, s, 3); }
        case KEY_F4: { static const char s[] = "\x1bOS"; return shellterm_send(term, s, 3); }
        case KEY_F5: return term_send_tilde(term, 15, 1);
        case KEY_F6: return term_send_tilde(term, 17, 1);
        case KEY_F7: return term_send_tilde(term, 18, 1);
        case KEY_F8: return term_send_tilde(term, 19, 1);
        case KEY_F9: return term_send_tilde(term, 20, 1);
        case KEY_F10: return term_send_tilde(term, 21, 1);
        case KEY_F11: return term_send_tilde(term, 23, 1);
        case KEY_F12: return term_send_tilde(term, 24, 1);
        default: return false;
    }
}

int shellterm_row_cells(const shellterm_t *term, int row, int rows,
                        const shellterm_cell_t **cells, int *cols_out,
                        int *cursor_col, bool *has_cursor,
                        int *display_width) {
    if (cols_out != NULL) *cols_out = 0;
    if (cursor_col != NULL) *cursor_col = -1;
    if (has_cursor != NULL) *has_cursor = false;
    if (display_width != NULL) *display_width = 0;
    if (cells != NULL) *cells = NULL;
    if (term == NULL || term->emu == NULL) return 0;
    const shellterm_emu_t *emu = term->emu;
    if (rows < 1) rows = 1;
    int total = emu->hist_count + emu->rows;
    int offset = emu->scroll_offset;
    if (offset > emu->hist_count) offset = emu->hist_count;
    int start = total - rows - offset;
    if (start < 0) start = 0;
    int target = start + row;
    const cell_t *line = NULL;
    if (target >= 0 && target < emu->hist_count) {
        line = emu->hist[target];
    } else if (target >= emu->hist_count &&
               target - emu->hist_count < emu->rows) {
        cell_t **grid = emu->alt && emu->alt_rows != NULL
            ? emu->alt_rows : emu->main_rows;
        if (grid != NULL) line = grid[target - emu->hist_count];
    }
    if (line == NULL) return 0;
    if (cells != NULL) *cells = line;
    if (cols_out != NULL) *cols_out = emu->cols;
    if (display_width != NULL) *display_width = emu->cols;
    if (emu->scroll_offset == 0 && row == emu->cy) {
        if (cursor_col != NULL) *cursor_col = emu->cx;
        if (has_cursor != NULL) *has_cursor = emu->cursor_visible;
    }
    return 1;
}

void shellterm_cursor(const shellterm_t *term, int *row, int *col,
                      bool *visible) {
    if (row != NULL) *row = -1;
    if (col != NULL) *col = -1;
    if (visible != NULL) *visible = false;
    if (term == NULL || term->emu == NULL) return;
    const shellterm_emu_t *emu = term->emu;
    if (emu->scroll_offset != 0) return;
    if (row != NULL) *row = emu->cy;
    if (col != NULL) *col = emu->cx;
    if (visible != NULL) *visible = emu->cursor_visible;
}
