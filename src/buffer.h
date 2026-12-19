#ifndef YALTE_BUFFER_H
#define YALTE_BUFFER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    int line;
    int pos;
} cursor_t;

#if defined(__GNUC__) || defined(__clang__)
#define YALTE_LINE_PACKED __attribute__((packed))
#else
#define YALTE_LINE_PACKED
#endif

typedef struct YALTE_LINE_PACKED line {
    struct line *prev;
    struct line *next;
    uint32_t len;
    char text[];
} line_t;

typedef struct {
    line_t *head;
    line_t *tail;
    size_t line_count;
    cursor_t cursor;
    bool dirty;

    /* Lazy O(1) line lookup cache; invalidated on structural edits. */
    line_t **line_index;
    size_t index_cap;
    bool index_valid;
} buffer_t;

void buffer_init(buffer_t *buf);
bool buffer_new_blank(buffer_t *buf);
void buffer_free(buffer_t *buf);

line_t *buffer_line_at(buffer_t *buf, int target_line);
void buffer_clamp_cursor(buffer_t *buf);

bool buffer_load_from_file(buffer_t *buf, FILE *file);
bool buffer_write_to_file(buffer_t *buf, FILE *file);
char *buffer_to_string(const buffer_t *buf, size_t *out_len);
bool buffer_set_text(buffer_t *buf, const char *text, size_t len);

/* Primitive edits (no history / cursor bookkeeping). */
bool buffer_insert_char(buffer_t *buf, int line_index, size_t pos, char ch);
bool buffer_delete_char(buffer_t *buf, int line_index, size_t pos,
                        char *out_ch);
bool buffer_split_line(buffer_t *buf, line_t *cur, size_t pos);
bool buffer_join_lines(buffer_t *buf, line_t *prev, line_t *cur);
bool buffer_insert_line_at(buffer_t *buf, int index, const char *text, size_t len);
bool buffer_remove_line_at(buffer_t *buf, int index);
bool buffer_set_line(buffer_t *buf, int line, const char *text, size_t len);
bool buffer_swap_lines(buffer_t *buf, int a, int b);

#endif
