#define _POSIX_C_SOURCE 200809L

#include "input.h"
#include "terminal.h"

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ESC_TIMEOUT_MS 25

static bool read_byte_timeout(unsigned char *out, int timeout_ms) {
    struct pollfd pfd = {
        .fd = STDIN_FILENO,
        .events = POLLIN,
    };

    int ready;
    do {
        ready = poll(&pfd, 1, timeout_ms);
    } while (ready == -1 && errno == EINTR);

    if (ready <= 0) {
        return false;
    }
    ssize_t n;
    do {
        n = read(STDIN_FILENO, out, 1);
    } while (n == -1 && errno == EINTR);
    return n == 1;
}

static bool decode_mouse(const char *params, unsigned char final,
                         input_event_t *ev) {
    int button = 0;
    int col = 1;
    int row = 1;
    if ((final != 'M' && final != 'm') ||
        sscanf(params + 1, "%d;%d;%d", &button, &col, &row) != 3) {
        return false;
    }
    ev->key = KEY_MOUSE;
    ev->mouse_button = button;
    ev->mouse_col = col;
    ev->mouse_row = row;
    ev->mouse_release = (final == 'm');
    return true;
}

static int csi_modifier(const char *params) {
    const char *semi = strchr(params, ';');
    if (semi == NULL || semi[1] == '\0') {
        return 1;
    }
    char *end = NULL;
    long mod = strtol(semi + 1, &end, 10);
    if (end == semi + 1 || (*end != '\0' && *end != ';')) {
        return 1;
    }
    return mod >= 1 && mod <= 16 ? (int)mod : 1;
}

static int decode_final_tilde(int number, bool ctrl, bool shift) {
    switch (number) {
        case 1:
        case 7:
            if (ctrl && shift) {
                return KEY_CTRL_SHIFT_HOME;
            }
            if (ctrl) {
                return KEY_CTRL_HOME;
            }
            return shift ? KEY_SHIFT_HOME : KEY_HOME;
        case 4:
        case 8:
            if (ctrl && shift) {
                return KEY_CTRL_SHIFT_END;
            }
            if (ctrl) {
                return KEY_CTRL_END;
            }
            return shift ? KEY_SHIFT_END : KEY_END;
        case 3:
            if (ctrl) {
                return KEY_CTRL_DELETE;
            }
            return KEY_DELETE;
        case 5:
            if (ctrl) {
                return KEY_CTRL_PGUP;
            }
            return shift ? KEY_SHIFT_PGUP : KEY_PGUP;
        case 6:
            if (ctrl) {
                return KEY_CTRL_PGDN;
            }
            return shift ? KEY_SHIFT_PGDN : KEY_PGDN;
        case 127:
            if (ctrl) {
                return KEY_CTRL_BACKSPACE;
            }
            return 127;
        case 11:
            return KEY_F1;
        case 12:
            return KEY_F2;
        case 13:
            return KEY_F3;
        case 14:
            return KEY_F4;
        case 15:
            return KEY_F5;
        case 17:
            return KEY_F6;
        case 18:
            return KEY_F7;
        case 19:
            return KEY_F8;
        case 20:
            return KEY_F9;
        case 21:
            return KEY_F10;
        case 23:
            return KEY_F11;
        case 24:
            return KEY_F12;
        default:
            return KEY_NONE;
    }
}

static int decode_csi(const char *params, unsigned char final,
                      input_event_t *ev) {
    if (params[0] == '<') {
        return decode_mouse(params, final, ev) ? KEY_MOUSE : KEY_NONE;
    }

    int mod = csi_modifier(params);
    bool shift = ((mod - 1) & 1) != 0;
    bool alt = ((mod - 1) & 2) != 0;
    bool ctrl = ((mod - 1) & 4) != 0;

    switch (final) {
        case 'Z':
            return KEY_BACKTAB;
        case 'A':
            if (alt) {
                return KEY_ALT_UP;
            }
            if (ctrl) {
                return KEY_CTRL_UP;
            }
            return shift ? KEY_SHIFT_UP : KEY_UP;
        case 'B':
            if (alt) {
                return KEY_ALT_DOWN;
            }
            if (ctrl) {
                return KEY_CTRL_DOWN;
            }
            return shift ? KEY_SHIFT_DOWN : KEY_DOWN;
        case 'C':
            if (alt) {
                return KEY_ALT_RIGHT;
            }
            if (ctrl && shift) {
                return KEY_CTRL_SHIFT_RIGHT;
            }
            if (ctrl) {
                return KEY_CTRL_RIGHT;
            }
            return shift ? KEY_SHIFT_RIGHT : KEY_RIGHT;
        case 'D':
            if (alt) {
                return KEY_ALT_LEFT;
            }
            if (ctrl && shift) {
                return KEY_CTRL_SHIFT_LEFT;
            }
            if (ctrl) {
                return KEY_CTRL_LEFT;
            }
            return shift ? KEY_SHIFT_LEFT : KEY_LEFT;
        case 'H':
            if (ctrl && shift) {
                return KEY_CTRL_SHIFT_HOME;
            }
            if (ctrl) {
                return KEY_CTRL_HOME;
            }
            return shift ? KEY_SHIFT_HOME : KEY_HOME;
        case 'F':
            if (ctrl && shift) {
                return KEY_CTRL_SHIFT_END;
            }
            if (ctrl) {
                return KEY_CTRL_END;
            }
            return shift ? KEY_SHIFT_END : KEY_END;
        case '~': {
            int number = atoi(params);
            return decode_final_tilde(number, ctrl, shift);
        }
        case 'u': {
            int code = atoi(params);
            int umod = csi_modifier(params);
            if (ctrl && code == 127) return KEY_CTRL_BACKSPACE;
            if (ctrl && code == 3) return KEY_CTRL_DELETE;
            if ((code == 122 || code == 90) && umod == 6)
                return KEY_CTRL_SHIFT_Z;
            if ((code == 111 || code == 79) && umod == 6)
                return KEY_CTRL_SHIFT_O;
            return KEY_NONE;
        }
        default:
            return KEY_NONE;
    }
}

static int decode_ss3(unsigned char final) {
    switch (final) {
        case 'A':
            return KEY_UP;
        case 'B':
            return KEY_DOWN;
        case 'C':
            return KEY_RIGHT;
        case 'D':
            return KEY_LEFT;
        case 'H':
            return KEY_HOME;
        case 'F':
            return KEY_END;
        case 'P':
            return KEY_F1;
        case 'Q':
            return KEY_F2;
        case 'R':
            return KEY_F3;
        case 'S':
            return KEY_F4;
        default:
            return KEY_NONE;
    }
}

static bool paste_append(char **buf, size_t *len, size_t *cap,
                         unsigned char byte) {
    if (*len + 1 >= *cap) {
        size_t next = *cap == 0 ? 256 : *cap * 2;
        char *grown = realloc(*buf, next);
        if (grown == NULL) {
            return false;
        }
        *buf = grown;
        *cap = next;
    }
    (*buf)[(*len)++] = (char)byte;
    return true;
}

static bool read_bracketed_paste(char **out, size_t *out_len) {
    static const char end[] = "\x1b[201~";
    const size_t end_len = sizeof(end) - 1;
    char *buf = NULL;
    size_t len = 0;
    size_t cap = 0;
    size_t matched = 0;
    for (;;) {
        unsigned char b = 0;
        if (!read_byte_timeout(&b, 500)) {
            free(buf);
            return false;
        }
        if (b == (unsigned char)end[matched]) {
            matched++;
            if (matched == end_len) {
                if (buf == NULL) {
                    buf = malloc(1);
                    if (buf == NULL) {
                        return false;
                    }
                    buf[0] = '\0';
                }
                *out = buf;
                *out_len = len;
                return true;
            }
            continue;
        }
        for (size_t i = 0; i < matched; i++) {
            if (!paste_append(&buf, &len, &cap, (unsigned char)end[i])) {
                free(buf);
                return false;
            }
        }
        matched = 0;
        if (b == (unsigned char)end[0]) {
            matched = 1;
        } else if (!paste_append(&buf, &len, &cap, b)) {
            free(buf);
            return false;
        }
    }
}

input_event_t input_read_event(void) {
    input_event_t ev = {0};

    if (terminal_consume_resize()) {
        ev.key = KEY_RESIZE;
        return ev;
    }

    unsigned char c = 0;
    ssize_t n;
    for (;;) {
        n = read(STDIN_FILENO, &c, 1);
        if (n == -1 && errno == EINTR) {
            if (terminal_consume_resize()) {
                ev.key = KEY_RESIZE;
                return ev;
            }
            continue;
        }
        break;
    }
    if (n <= 0) {
        ev.key = KEY_EOF;
        return ev;
    }
    if (c == 0) {
        ev.key = KEY_CTRL_SPACE;
        return ev;
    }
    if (c != '\x1b') {
        ev.key = (int)c;
        return ev;
    }

    unsigned char next = 0;
    if (!read_byte_timeout(&next, ESC_TIMEOUT_MS)) {
        ev.key = '\x1b';
        return ev;
    }

    if (next == '[') {
        char params[64];
        size_t len = 0;
        unsigned char final = 0;

        while (len < sizeof(params) - 1) {
            unsigned char b = 0;
            if (!read_byte_timeout(&b, ESC_TIMEOUT_MS)) {
                break;
            }
            if (b >= 0x40 && b <= 0x7e) {
                final = b;
                break;
            }
            params[len++] = (char)b;
        }
        params[len] = '\0';

        if (final == 0) {
            ev.key = KEY_NONE;
            return ev;
        }
        if (final == '~' && strcmp(params, "200") == 0) {
            ev.key = KEY_PASTE;
            if (!read_bracketed_paste(&ev.paste_text, &ev.paste_len)) {
                ev.key = KEY_NONE;
            }
            return ev;
        }
        ev.key = decode_csi(params, final, &ev);
        return ev;
    }

    if (next == 'O') {
        unsigned char final = 0;
        if (!read_byte_timeout(&final, ESC_TIMEOUT_MS)) {
            ev.key = KEY_NONE;
            return ev;
        }
        ev.key = decode_ss3(final);
        return ev;
    }

    if (next >= 32 && next <= 126) {
        ev.key = KEY_ALT((int)next);
        return ev;
    }

    ev.key = '\x1b';
    return ev;
}
