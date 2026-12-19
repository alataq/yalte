#ifndef YALTE_HIGHLIGHT_H
#define YALTE_HIGHLIGHT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    HL_KIND_NONE = 0,
    HL_KIND_SYNTAX_KEYWORD,
    HL_KIND_SYNTAX_STRING,
    HL_KIND_SYNTAX_COMMENT,
    HL_KIND_SYNTAX_NUMBER,
    HL_KIND_SYNTAX_TYPE,
    HL_KIND_SYNTAX_FUNCTION,
    HL_KIND_SYNTAX_VARIABLE,
    HL_KIND_SYNTAX_BRACKET_1,
    HL_KIND_SYNTAX_BRACKET_2,
    HL_KIND_SYNTAX_BRACKET_3,
    HL_KIND_SEARCH_OTHER,
    HL_KIND_SEARCH_CURRENT,
    HL_KIND_BRACKET,
    HL_KIND_SELECTION,
    HL_KIND_COUNT,
} highlight_kind_t;

enum {
    HL_PRIORITY_SYNTAX = 10,
    HL_PRIORITY_LSP = 20,
    HL_PRIORITY_SEARCH_OTHER = 70,
    HL_PRIORITY_SEARCH_CURRENT = 80,
    HL_PRIORITY_BRACKET = 90,
    HL_PRIORITY_SELECTION = 100,
};

typedef struct {
    int line;
    uint32_t start;
    uint32_t end;
    uint8_t kind;
    int8_t priority;
} highlight_span_t;

typedef struct {
    size_t begin;
    size_t end;
} highlight_line_range_t;

/*
 * Sorted span list. Syntax/LSP producers can add spans with any priority;
 * the renderer resolves overlapping spans by highest priority.
 */
typedef struct {
    highlight_span_t *items;
    size_t count;
    size_t cap;
    bool sorted;
} highlight_layer_t;

void highlight_layer_init(highlight_layer_t *layer);
void highlight_layer_free(highlight_layer_t *layer);
void highlight_layer_clear(highlight_layer_t *layer);
bool highlight_layer_add(highlight_layer_t *layer, int line, size_t start,
                         size_t end, highlight_kind_t kind, int priority);
bool highlight_layer_add_kind(highlight_layer_t *layer, int line, size_t start,
                              size_t end, highlight_kind_t kind);
void highlight_layer_sort(highlight_layer_t *layer);
void highlight_layer_sort_range(highlight_layer_t *layer, size_t begin,
                                size_t end);
highlight_kind_t highlight_layer_pick(const highlight_layer_t *layer, int line,
                                      size_t pos, int *priority_out);
void highlight_layer_line_range(const highlight_layer_t *layer, int line,
                                highlight_line_range_t *range);
highlight_kind_t highlight_layer_pick_range(const highlight_layer_t *layer,
                                            int line,
                                            const highlight_line_range_t *range,
                                            size_t pos, int *priority_out);
int highlight_default_priority(highlight_kind_t kind);

#endif
