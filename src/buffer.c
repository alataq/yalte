#define _POSIX_C_SOURCE 200809L

#include "buffer.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static line_t *line_new(const char *src, size_t len) {
    if (len > UINT32_MAX ||
        len > SIZE_MAX - sizeof(line_t) - 1) {
        return NULL;
    }
    line_t *node = malloc(sizeof(line_t) + len + 1);
    if (node == NULL) {
        return NULL;
    }
    node->prev = NULL;
    node->next = NULL;
    node->len = (uint32_t)len;
    if (len > 0 && src != NULL) {
        memcpy(node->text, src, len);
    }
    node->text[len] = '\0';
    return node;
}

static bool buffer_append_line(buffer_t *buf, const char *src, size_t len) {
    line_t *node = line_new(src, len);
    if (node == NULL) {
        return false;
    }
    if (buf->tail == NULL) {
        buf->head = node;
        buf->tail = node;
    } else {
        node->prev = buf->tail;
        buf->tail->next = node;
        buf->tail = node;
    }
    buf->line_count++;
    buf->index_valid = false;
    return true;
}

static void buffer_insert_after(buffer_t *buf, line_t *after, line_t *node) {
    node->prev = after;
    node->next = after->next;
    if (after->next != NULL) {
        after->next->prev = node;
    } else {
        buf->tail = node;
    }
    after->next = node;
    buf->line_count++;
    buf->index_valid = false;
}

static void buffer_remove_line(buffer_t *buf, line_t *node) {
    if (node->prev != NULL) {
        node->prev->next = node->next;
    } else {
        buf->head = node->next;
    }
    if (node->next != NULL) {
        node->next->prev = node->prev;
    } else {
        buf->tail = node->prev;
    }
    free(node);
    buf->line_count--;
    buf->index_valid = false;
}

void buffer_init(buffer_t *buf) {
    buf->head = NULL;
    buf->tail = NULL;
    buf->line_count = 0;
    buf->cursor.line = 0;
    buf->cursor.pos = 0;
    buf->dirty = false;
    buf->line_index = NULL;
    buf->index_cap = 0;
    buf->index_valid = false;
}

bool buffer_new_blank(buffer_t *buf) {
    buffer_init(buf);
    return buffer_append_line(buf, "", 0);
}

void buffer_free(buffer_t *buf) {
    line_t *cur = buf->head;
    while (cur != NULL) {
        line_t *next = cur->next;
        free(cur);
        cur = next;
    }
    free(buf->line_index);
    buffer_init(buf);
}

static bool buffer_index_build(buffer_t *buf) {
    if (buf->line_count > buf->index_cap) {
        size_t new_cap = buf->line_count + buf->line_count / 8 + 16;
        if (new_cap < 64) {
            new_cap = 64;
        }
        if (new_cap < buf->index_cap) {
            new_cap = buf->index_cap;
        }
        line_t **new_index = realloc(buf->line_index, new_cap * sizeof(*new_index));
        if (new_index == NULL) {
            return false;
        }
        buf->line_index = new_index;
        buf->index_cap = new_cap;
    }
    size_t idx = 0;
    for (line_t *cur = buf->head; cur != NULL; cur = cur->next) {
        buf->line_index[idx++] = cur;
    }
    buf->index_valid = true;
    return true;
}

line_t *buffer_line_at(buffer_t *buf, int target_line) {
    if (target_line < 0) {
        return buf->head;
    }
    if ((size_t)target_line >= buf->line_count) {
        return buf->tail;
    }
    if (!buf->index_valid && !buffer_index_build(buf)) {
        return buf->tail;
    }
    return buf->line_index[target_line];
}

void buffer_clamp_cursor(buffer_t *buf) {
    if (buf->line_count == 0 || buf->head == NULL) {
        buf->cursor.line = 0;
        buf->cursor.pos = 0;
        return;
    }
    if (buf->cursor.line < 0) {
        buf->cursor.line = 0;
    }
    if ((size_t)buf->cursor.line >= buf->line_count) {
        buf->cursor.line = (int)buf->line_count - 1;
    }
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (buf->cursor.pos < 0) {
        buf->cursor.pos = 0;
    }
    if ((size_t)buf->cursor.pos > cur->len) {
        buf->cursor.pos = (int)cur->len;
    }
}

bool buffer_load_from_file(buffer_t *buf, FILE *file) {
    if (file == NULL) {
        return false;
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t got;
    bool any = false;
    while ((got = getline(&line, &cap, file)) != -1) {
        any = true;
        size_t len = (size_t)got;
        if (len > 0 && line[len - 1] == '\n') {
            len--;
        }
        if (len > 0 && line[len - 1] == '\r') {
            len--;
        }
        if (!buffer_append_line(buf, line, len)) {
            free(line);
            return false;
        }
    }
    free(line);
    if (ferror(file)) {
        return false;
    }
    if (!any) {
        return buffer_append_line(buf, "", 0);
    }
    return true;
}
char *buffer_to_string(const buffer_t *buf, size_t *out_len) {
    if (buf == NULL) {
        if (out_len != NULL) *out_len = 0;
        return NULL;
    }
    size_t len = 0;
    for (const line_t *cur = buf->head; cur != NULL; cur = cur->next) {
        len += cur->len + 1;
    }
    char *out = malloc(len + 1);
    if (out == NULL) {
        if (out_len != NULL) *out_len = 0;
        return NULL;
    }
    size_t pos = 0;
    for (const line_t *cur = buf->head; cur != NULL; cur = cur->next) {
        if (cur->len > 0) {
            memcpy(out + pos, cur->text, cur->len);
            pos += cur->len;
        }
        out[pos++] = '\n';
    }
    out[pos] = '\0';
    if (out_len != NULL) {
        *out_len = pos;
    }
    return out;
}

bool buffer_set_text(buffer_t *buf, const char *text, size_t len) {
    if (buf == NULL || (text == NULL && len > 0)) {
        return false;
    }
    buffer_t next;
    buffer_init(&next);
    size_t pos = 0;
    size_t start = 0;
    while (pos <= len) {
        if (pos == len || text[pos] == '\n') {
            size_t line_len = pos - start;
            if (line_len > 0 && text[start + line_len - 1] == '\r') {
                line_len--;
            }
            if (!buffer_append_line(&next, text != NULL ? text + start : "", line_len)) {
                buffer_free(&next);
                return false;
            }
            start = pos + 1;
            if (pos == len) {
                break;
            }
        }
        pos++;
    }
    if (len > 0 && text[len - 1] == '\n') {
        buffer_remove_line_at(&next, (int)next.line_count - 1);
    }
    if (next.line_count == 0) {
        if (!buffer_append_line(&next, "", 0)) {
            buffer_free(&next);
            return false;
        }
    }
    buffer_free(buf);
    *buf = next;
    return true;
}

bool buffer_write_to_file(buffer_t *buf, FILE *file) {
    if (file == NULL) {
        return false;
    }

    rewind(file);
    long total_bytes = 0;
    for (line_t *cur = buf->head; cur != NULL; cur = cur->next) {
        if (cur->len > 0) {
            if (fwrite(cur->text, 1, cur->len, file) != cur->len) {
                return false;
            }
            total_bytes += (long)cur->len;
        }
        if (fputc('\n', file) == EOF) {
            return false;
        }
        total_bytes += 1;
    }
    if (fflush(file) != 0) {
        return false;
    }

    int fd = fileno(file);
    if (fd != -1) {
        if (ftruncate(fd, (off_t)total_bytes) != 0) {
            return false;
        }
    }
    return true;
}

bool buffer_insert_char(buffer_t *buf, int line_index, size_t pos, char ch) {
    if (buf == NULL) {
        return false;
    }
    line_t *cur = buffer_line_at(buf, line_index);
    if (cur == NULL || pos > cur->len || cur->len == UINT32_MAX) {
        return false;
    }
    size_t len = cur->len;
    line_t *prev = cur->prev;
    line_t *next = cur->next;
    line_t *moved = realloc(cur, sizeof(line_t) + len + 2);
    if (moved == NULL) {
        return false;
    }
    if (moved != cur) {
        moved->prev = prev;
        moved->next = next;
        if (prev != NULL) {
            prev->next = moved;
        } else {
            buf->head = moved;
        }
        if (next != NULL) {
            next->prev = moved;
        } else {
            buf->tail = moved;
        }
        if (buf->index_valid && buf->line_index != NULL &&
            line_index >= 0 && (size_t)line_index < buf->line_count) {
            buf->line_index[line_index] = moved;
        }
    }
    memmove(moved->text + pos + 1, moved->text + pos, len - pos + 1);
    moved->text[pos] = ch;
    moved->len = (uint32_t)(len + 1);
    return true;
}

bool buffer_delete_char(buffer_t *buf, int line_index, size_t pos,
                        char *out_ch) {
    if (buf == NULL) {
        return false;
    }
    line_t *cur = buffer_line_at(buf, line_index);
    if (cur == NULL || pos >= cur->len) {
        return false;
    }
    if (out_ch != NULL) {
        *out_ch = cur->text[pos];
    }
    size_t len = cur->len;
    memmove(cur->text + pos, cur->text + pos + 1, len - pos);
    cur->len = (uint32_t)(len - 1);
    return true;
}

bool buffer_split_line(buffer_t *buf, line_t *cur, size_t pos) {
    if (cur == NULL || pos > cur->len) {
        return false;
    }
    size_t right_len = cur->len - pos;
    line_t *new_line = line_new(cur->text + pos, right_len);
    if (new_line == NULL) {
        return false;
    }
    cur->text[pos] = '\0';
    cur->len = (uint32_t)pos;
    buffer_insert_after(buf, cur, new_line);
    return true;
}

bool buffer_join_lines(buffer_t *buf, line_t *prev, line_t *cur) {
    if (buf == NULL || prev == NULL || cur == NULL || prev->next != cur) {
        return false;
    }
    size_t prev_len = prev->len;
    size_t cur_len = cur->len;
    size_t new_len = prev_len + cur_len;
    if (new_len > UINT32_MAX) {
        return false;
    }
    line_t *before = prev->prev;
    line_t *after = cur->next;
    line_t *merged =
        realloc(prev, sizeof(line_t) + new_len + 1);
    if (merged == NULL) {
        return false;
    }
    merged->prev = before;
    merged->next = after;
    if (before != NULL) {
        before->next = merged;
    } else {
        buf->head = merged;
    }
    if (after != NULL) {
        after->prev = merged;
    } else {
        buf->tail = merged;
    }
    memcpy(merged->text + prev_len, cur->text, cur_len);
    merged->len = (uint32_t)new_len;
    merged->text[new_len] = '\0';
    free(cur);
    buf->line_count--;
    buf->index_valid = false;
    return true;
}

bool buffer_insert_line_at(buffer_t *buf, int index, const char *text, size_t len) {
    if (buf == NULL || index < 0) {
        return false;
    }
    line_t *node = line_new(text, len);
    if (node == NULL) {
        return false;
    }
    if (buf->head == NULL) {
        buf->head = node;
        buf->tail = node;
    } else if (index <= 0) {
        node->next = buf->head;
        buf->head->prev = node;
        buf->head = node;
    } else if ((size_t)index >= buf->line_count) {
        node->prev = buf->tail;
        buf->tail->next = node;
        buf->tail = node;
    } else {
        line_t *target = buffer_line_at(buf, index);
        if (target == NULL || target->prev == NULL) {
            free(node);
            return false;
        }
        buffer_insert_after(buf, target->prev, node);
        return true;
    }
    buf->line_count++;
    buf->index_valid = false;
    return true;
}

bool buffer_remove_line_at(buffer_t *buf, int index) {
    if (buf == NULL || index < 0 || buf->line_count <= 1 ||
        (size_t)index >= buf->line_count) {
        return false;
    }
    line_t *node = buffer_line_at(buf, index);
    if (node == NULL) {
        return false;
    }
    buffer_remove_line(buf, node);
    return true;
}

static void buffer_replace_node(buffer_t *buf, int index, line_t *old_line,
                                line_t *new_line) {
    new_line->prev = old_line->prev;
    new_line->next = old_line->next;
    if (new_line->prev != NULL) {
        new_line->prev->next = new_line;
    } else {
        buf->head = new_line;
    }
    if (new_line->next != NULL) {
        new_line->next->prev = new_line;
    } else {
        buf->tail = new_line;
    }
    if (buf->index_valid && buf->line_index != NULL &&
        index >= 0 && (size_t)index < buf->line_count) {
        buf->line_index[index] = new_line;
    }
    free(old_line);
}

bool buffer_set_line(buffer_t *buf, int line_index, const char *text, size_t len) {
    if (buf == NULL || line_index < 0 ||
        (size_t)line_index >= buf->line_count) {
        return false;
    }
    line_t *line = buffer_line_at(buf, line_index);
    if (line == NULL) {
        return false;
    }
    const char *src = text != NULL ? text : "";
    line_t *replacement = line_new(src, len);
    if (replacement == NULL) {
        return false;
    }
    buffer_replace_node(buf, line_index, line, replacement);
    return true;
}

bool buffer_swap_lines(buffer_t *buf, int a, int b) {
    if (buf == NULL || a < 0 || b < 0 ||
        (size_t)a >= buf->line_count || (size_t)b >= buf->line_count) {
        return false;
    }
    if (a == b) {
        return true;
    }
    line_t *la = buffer_line_at(buf, a);
    line_t *lb = buffer_line_at(buf, b);
    if (la == NULL || lb == NULL) {
        return false;
    }
    line_t *na = line_new(lb->text, lb->len);
    line_t *nb = line_new(la->text, la->len);
    if (na == NULL || nb == NULL) {
        free(na);
        free(nb);
        return false;
    }
    buffer_replace_node(buf, a, la, na);
    buffer_replace_node(buf, b, lb, nb);
    return true;
}
