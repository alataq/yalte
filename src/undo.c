#include "undo.h"

#include <stdlib.h>
#include <string.h>

static size_t undo_max_entries = 500;
static size_t undo_max_bytes = 64u * 1024u * 1024u;

void undo_set_limits(size_t max_entries, size_t max_bytes) {
    undo_max_entries = max_entries;
    undo_max_bytes = max_bytes;
}

static size_t undo_op_size(const undo_op_t *op) {
    return sizeof(*op) + op->text_len + op->text2_len;
}

static void undo_op_clear(undo_op_t *op) {
    free(op->text);
    free(op->text2);
    op->text = NULL;
    op->text2 = NULL;
}

static char *undo_dup_text(const char *src, size_t len) {
    char *copy = malloc(len + 1);
    if (copy == NULL) {
        return NULL;
    }
    if (len > 0 && src != NULL) {
        memcpy(copy, src, len);
    }
    copy[len] = '\0';
    return copy;
}

void undo_init(undo_t *u) {
    u->ops = NULL;
    u->count = 0;
    u->capacity = 0;
    u->index = 0;
    u->saved_index = 0;
    u->bytes = 0;
    u->saved_valid = true;
    u->active_group = 0;
    u->group_depth = 0;
    u->next_group = 1;
}

void undo_free(undo_t *u) {
    for (size_t i = 0; i < u->count; i++) {
        undo_op_clear(&u->ops[i]);
    }
    free(u->ops);
    undo_init(u);
}

bool undo_push(undo_t *u, const undo_op_t *op) {
    if (u->index < u->count) {
        if (u->saved_valid && u->saved_index > u->index) {
            u->saved_valid = false;
        }
        for (size_t i = u->index; i < u->count; i++) {
            u->bytes -= undo_op_size(&u->ops[i]);
            undo_op_clear(&u->ops[i]);
        }
        u->count = u->index;
    }

    undo_op_t copy = *op;
    copy.text = NULL;
    copy.text2 = NULL;
    copy.group = u->active_group;
    if (op->text != NULL) {
        copy.text = undo_dup_text(op->text, op->text_len);
        if (copy.text == NULL) {
            return false;
        }
    }
    if (op->text2 != NULL) {
        copy.text2 = undo_dup_text(op->text2, op->text2_len);
        if (copy.text2 == NULL) {
            free(copy.text);
            return false;
        }
    }

    if (u->count == u->capacity) {
        size_t new_cap = u->capacity == 0 ? 64 : u->capacity * 2;
        undo_op_t *new_ops = realloc(u->ops, new_cap * sizeof(*new_ops));
        if (new_ops == NULL) {
            undo_op_clear(&copy);
            return false;
        }
        u->ops = new_ops;
        u->capacity = new_cap;
    }

    u->ops[u->count++] = copy;
    u->bytes += undo_op_size(&copy);
    u->index = u->count;
    while (u->count > 1 &&
           ((undo_max_entries > 0 && u->count > undo_max_entries) ||
            (undo_max_bytes > 0 && u->bytes > undo_max_bytes))) {
        u->bytes -= undo_op_size(&u->ops[0]);
        undo_op_clear(&u->ops[0]);
        memmove(&u->ops[0], &u->ops[1],
                (u->count - 1) * sizeof(undo_op_t));
        u->count--;
        u->index--;
        if (u->saved_valid) {
            if (u->saved_index == 0) u->saved_valid = false;
            else u->saved_index--;
        }
    }
    return true;
}

void undo_begin_group(undo_t *u) {
    if (u == NULL) {
        return;
    }
    if (u->active_group == 0) {
        u->active_group = u->next_group++;
        if (u->next_group <= 0) {
            u->next_group = 1;
        }
    }
    u->group_depth++;
}

void undo_end_group(undo_t *u) {
    if (u == NULL) {
        return;
    }
    if (u->group_depth > 0) {
        u->group_depth--;
    }
    if (u->group_depth == 0) {
        u->active_group = 0;
    }
}

static bool apply_forward(buffer_t *buf, const undo_op_t *op) {
    switch (op->kind) {
        case UNDO_INSERT:
            return buffer_insert_char(buf, op->line, (size_t)op->pos, op->ch);
        case UNDO_DELETE:
            return buffer_delete_char(buf, op->line, (size_t)op->pos, NULL);
        case UNDO_SPLIT: {
            line_t *line = buffer_line_at(buf, op->line);
            return buffer_split_line(buf, line, (size_t)op->pos);
        }
        case UNDO_JOIN: {
            line_t *child = buffer_line_at(buf, op->line);
            if (child == NULL || child->prev == NULL) {
                return false;
            }
            return buffer_join_lines(buf, child->prev, child);
        }
        case UNDO_LINE_INSERT:
            return buffer_insert_line_at(buf, op->line, op->text, op->text_len);
        case UNDO_LINE_DELETE:
            return buffer_remove_line_at(buf, op->line);
        case UNDO_LINE_SET:
            return buffer_set_line(buf, op->line, op->text2, op->text2_len);
        case UNDO_SWAP_LINES:
            return buffer_swap_lines(buf, op->line, op->line + 1);
        case UNDO_DOCUMENT:
            return buffer_set_text(buf, op->text2, op->text2_len);
    }
    return false;
}

static bool apply_inverse(buffer_t *buf, const undo_op_t *op) {
    switch (op->kind) {
        case UNDO_INSERT:
            return buffer_delete_char(buf, op->line, (size_t)op->pos, NULL);
        case UNDO_DELETE:
            return buffer_insert_char(buf, op->line, (size_t)op->pos, op->ch);
        case UNDO_SPLIT: {
            line_t *line = buffer_line_at(buf, op->line);
            if (line == NULL || line->next == NULL) {
                return false;
            }
            return buffer_join_lines(buf, line, line->next);
        }
        case UNDO_JOIN: {
            line_t *line = buffer_line_at(buf, op->line - 1);
            return buffer_split_line(buf, line, (size_t)op->pos);
        }
        case UNDO_LINE_INSERT:
            return buffer_remove_line_at(buf, op->line);
        case UNDO_LINE_DELETE:
            return buffer_insert_line_at(buf, op->line, op->text, op->text_len);
        case UNDO_LINE_SET:
            return buffer_set_line(buf, op->line, op->text, op->text_len);
        case UNDO_SWAP_LINES:
            return buffer_swap_lines(buf, op->line, op->line + 1);
        case UNDO_DOCUMENT:
            return buffer_set_text(buf, op->text, op->text_len);
    }
    return false;
}

bool undo_undo(undo_t *u, buffer_t *buf) {
    if (u->index == 0) {
        return false;
    }
    size_t end = u->index;
    int group = u->ops[end - 1].group;
    size_t start = end - 1;
    if (group != 0) {
        while (start > 0 && u->ops[start - 1].group == group) {
            start--;
        }
    }
    for (size_t i = end; i > start; i--) {
        if (!apply_inverse(buf, &u->ops[i - 1])) {
            return false;
        }
    }
    u->index = start;
    buf->cursor = u->ops[start].before;
    buffer_clamp_cursor(buf);
    return true;
}

bool undo_redo(undo_t *u, buffer_t *buf) {
    if (u->index >= u->count) {
        return false;
    }
    size_t start = u->index;
    int group = u->ops[start].group;
    size_t end = start + 1;
    if (group != 0) {
        while (end < u->count && u->ops[end].group == group) {
            end++;
        }
    }
    for (size_t i = start; i < end; i++) {
        if (!apply_forward(buf, &u->ops[i])) {
            return false;
        }
    }
    u->index = end;
    buf->cursor = u->ops[end - 1].after;
    buffer_clamp_cursor(buf);
    return true;
}

void undo_mark_saved(undo_t *u) {
    u->saved_index = u->index;
    u->saved_valid = true;
}

bool undo_is_dirty(const undo_t *u) {
    if (!u->saved_valid) {
        return true;
    }
    return u->index != u->saved_index;
}
