#ifndef YALTE_UNDO_H
#define YALTE_UNDO_H

#include "buffer.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    UNDO_INSERT,
    UNDO_DELETE,
    UNDO_SPLIT,
    UNDO_JOIN,
    UNDO_LINE_INSERT,
    UNDO_LINE_DELETE,
    UNDO_LINE_SET,
    UNDO_SWAP_LINES,
    UNDO_DOCUMENT,
} undo_kind_t;

typedef struct {
    undo_kind_t kind;
    int line;
    int pos;
    char ch;
    char *text;
    size_t text_len;
    char *text2;
    size_t text2_len;
    cursor_t before;
    cursor_t after;
    int group;
} undo_op_t;

typedef struct {
    undo_op_t *ops;
    size_t count;
    size_t capacity;
    size_t index;
    size_t saved_index;
    size_t bytes;
    bool saved_valid;
    int active_group;
    int group_depth;
    int next_group;
} undo_t;

void undo_set_limits(size_t max_entries, size_t max_bytes);
void undo_init(undo_t *u);
void undo_free(undo_t *u);
bool undo_push(undo_t *u, const undo_op_t *op);
void undo_begin_group(undo_t *u);
void undo_end_group(undo_t *u);

bool undo_undo(undo_t *u, buffer_t *buf);
bool undo_redo(undo_t *u, buffer_t *buf);

void undo_mark_saved(undo_t *u);
bool undo_is_dirty(const undo_t *u);

#endif
