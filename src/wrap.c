#include "wrap.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static int wrap_cp_width(uint32_t cp) {
    if (cp >= 0x0300 && cp <= 0x036f) return 0;
    if ((cp >= 0x1100 && cp <= 0x115f) ||
        (cp >= 0x2e80 && cp <= 0xa4cf) ||
        (cp >= 0xac00 && cp <= 0xd7a3) ||
        (cp >= 0xf900 && cp <= 0xfaff) ||
        (cp >= 0xfe10 && cp <= 0xfe6f) ||
        (cp >= 0xff00 && cp <= 0xff60) ||
        (cp >= 0xffe0 && cp <= 0xffe6) ||
        (cp >= 0x1f300 && cp <= 0x1faff) ||
        (cp >= 0x20000 && cp <= 0x3fffd)) return 2;
    return 1;
}

static uint32_t wrap_decode(const char *s, size_t len, size_t pos, size_t *nb) {
    unsigned char c = (unsigned char)s[pos];
    if (c < 0x80) { *nb = 1; return c; }
    if ((c & 0xe0) == 0xc0 && pos + 1 < len) {
        *nb = 2;
        return ((uint32_t)(c & 0x1f) << 6) | ((unsigned char)s[pos + 1] & 0x3f);
    }
    if ((c & 0xf0) == 0xe0 && pos + 2 < len) {
        *nb = 3;
        return ((uint32_t)(c & 0x0f) << 12) |
               (((unsigned char)s[pos + 1] & 0x3f) << 6) |
               ((unsigned char)s[pos + 2] & 0x3f);
    }
    if ((c & 0xf8) == 0xf0 && pos + 3 < len) {
        *nb = 4;
        return ((uint32_t)(c & 0x07) << 18) |
               (((unsigned char)s[pos + 1] & 0x3f) << 12) |
               (((unsigned char)s[pos + 2] & 0x3f) << 6) |
               ((unsigned char)s[pos + 3] & 0x3f);
    }
    *nb = 1;
    return 0xfffd;
}

int wrap_visual_col_for_pos(const line_t *line, int byte_pos, int tab_width) {
    if (line == NULL) return 0;
    if (byte_pos < 0) byte_pos = 0;
    if ((size_t)byte_pos > line->len) byte_pos = (int)line->len;
    int col = 0;
    for (size_t i = 0; i < (size_t)byte_pos; ) {
        if (line->text[i] == '\t') {
            col = (col / tab_width + 1) * tab_width;
            i++;
            continue;
        }
        size_t nb = 1;
        uint32_t cp = wrap_decode(line->text, line->len, i, &nb);
        int w = wrap_cp_width(cp);
        if (w < 1) w = 1;
        col += w;
        i += nb;
    }
    return col;
}

int wrap_pos_for_visual_col(const line_t *line, int target_col, int tab_width) {
    if (line == NULL) return 0;
    if (target_col < 0) target_col = 0;
    int col = 0;
    for (size_t i = 0; i < line->len; ) {
        int w;
        size_t nb = 1;
        if (line->text[i] == '\t') {
            w = tab_width - (col % tab_width);
        } else {
            uint32_t cp = wrap_decode(line->text, line->len, i, &nb);
            w = wrap_cp_width(cp);
            if (w < 1) w = 1;
        }
        if (target_col < col + w) return (int)i;
        col += w;
        i += nb;
    }
    return (int)line->len;
}

void wrap_cache_free(document_t *doc) {
    if (doc == NULL) return;
    free(doc->wrap_rows);
    free(doc->wrap_line_first);
    doc->wrap_rows = NULL;
    doc->wrap_line_first = NULL;
    doc->wrap_count = 0;
    doc->wrap_line_first_cap = 0;
    doc->wrap_valid = false;
}

void wrap_invalidate(document_t *doc) {
    if (doc != NULL) doc->wrap_valid = false;
}

bool wrap_ensure(document_t *doc, int text_width, int tab_width) {
    if (doc == NULL || doc->buf.line_count == 0) return false;
    if (text_width < 1) text_width = 1;
    if (tab_width < 1) tab_width = 8;
    if (doc->wrap_valid && doc->wrap_width == text_width &&
        doc->wrap_tab_width == tab_width &&
        doc->wrap_line_count == doc->buf.line_count) {
        return true;
    }
    size_t lines = doc->buf.line_count;
    if (doc->wrap_line_first_cap < lines + 1) {
        size_t cap = lines + 1;
        size_t *first = realloc(doc->wrap_line_first, cap * sizeof(size_t));
        if (first == NULL) return false;
        doc->wrap_line_first = first;
        doc->wrap_line_first_cap = cap;
    }
    size_t count = 0, cap = doc->wrap_cap;
    wrap_row_t *rows = doc->wrap_rows;
    for (size_t li = 0; li < lines; li++) {
        line_t *ln = buffer_line_at(&doc->buf, (int)li);
        doc->wrap_line_first[li] = count;
        int total = wrap_visual_col_for_pos(ln, (int)ln->len, tab_width);
        if (total <= 0) {
            if (count >= cap) {
                cap = cap ? cap * 2 : 256;
                wrap_row_t *nr = realloc(rows, cap * sizeof(*nr));
                if (!nr) { doc->wrap_rows = rows; doc->wrap_cap = cap; return false; }
                rows = nr;
            }
            rows[count++] = (wrap_row_t){ (int)li, 0, 0 };
        } else {
            for (int start = 0; start < total; start += text_width) {
                int end = start + text_width;
                if (end > total) end = total;
                if (count >= cap) {
                    cap = cap ? cap * 2 : 256;
                    wrap_row_t *nr = realloc(rows, cap * sizeof(*nr));
                    if (!nr) { doc->wrap_rows = rows; doc->wrap_cap = cap; return false; }
                    rows = nr;
                }
                rows[count++] = (wrap_row_t){ (int)li, start, end };
            }
        }
    }
    doc->wrap_line_first[lines] = count;
    doc->wrap_rows = rows;
    doc->wrap_cap = cap;
    doc->wrap_count = count;
    doc->wrap_line_count = lines;
    doc->wrap_width = text_width;
    doc->wrap_tab_width = tab_width;
    doc->wrap_valid = true;
    return true;
}

size_t wrap_total_rows(const document_t *doc) {
    return (doc != NULL && doc->wrap_valid) ? doc->wrap_count : 0;
}

int wrap_row_line(const document_t *doc, int row, int *seg_start, int *seg_end) {
    if (doc == NULL || !doc->wrap_valid || row < 0 ||
        (size_t)row >= doc->wrap_count) return -1;
    const wrap_row_t *r = &doc->wrap_rows[row];
    if (seg_start) *seg_start = r->start;
    if (seg_end) *seg_end = r->end;
    return r->line;
}

int wrap_row_for_pos(const document_t *doc, int line, int byte_pos,
                     int tab_width) {
    if (doc == NULL || !doc->wrap_valid || line < 0 ||
        (size_t)line >= doc->wrap_line_count) return 0;
    line_t *ln = buffer_line_at((buffer_t *)&doc->buf, line);
    int vcol = wrap_visual_col_for_pos(ln, byte_pos, tab_width);
    int width = doc->wrap_width > 0 ? doc->wrap_width : 1;
    size_t first = doc->wrap_line_first[line];
    size_t next = doc->wrap_line_first[line + 1];
    int segs = next > first ? (int)(next - first) : 1;
    int seg = vcol / width;
    if (seg >= segs) seg = segs - 1;
    if (seg < 0) seg = 0;
    return (int)(first + (size_t)seg);
}
