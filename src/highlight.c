#include "highlight.h"

#include <limits.h>
#include <stdlib.h>

void highlight_layer_init(highlight_layer_t *layer) {
    if (layer == NULL) {
        return;
    }
    layer->items = NULL;
    layer->count = 0;
    layer->cap = 0;
    layer->sorted = true;
}

void highlight_layer_free(highlight_layer_t *layer) {
    if (layer == NULL) {
        return;
    }
    free(layer->items);
    layer->items = NULL;
    layer->count = 0;
    layer->cap = 0;
    layer->sorted = true;
}

void highlight_layer_clear(highlight_layer_t *layer) {
    if (layer == NULL) {
        return;
    }
    layer->count = 0;
    layer->sorted = true;
}

int highlight_default_priority(highlight_kind_t kind) {
    switch (kind) {
        case HL_KIND_SELECTION:
            return HL_PRIORITY_SELECTION;
        case HL_KIND_BRACKET:
            return HL_PRIORITY_BRACKET;
        case HL_KIND_SEARCH_CURRENT:
            return HL_PRIORITY_SEARCH_CURRENT;
        case HL_KIND_SEARCH_OTHER:
            return HL_PRIORITY_SEARCH_OTHER;
        case HL_KIND_SYNTAX_KEYWORD:
        case HL_KIND_SYNTAX_STRING:
        case HL_KIND_SYNTAX_COMMENT:
        case HL_KIND_SYNTAX_NUMBER:
        case HL_KIND_SYNTAX_TYPE:
        case HL_KIND_SYNTAX_FUNCTION:
        case HL_KIND_SYNTAX_VARIABLE:
        case HL_KIND_SYNTAX_BRACKET_1:
        case HL_KIND_SYNTAX_BRACKET_2:
        case HL_KIND_SYNTAX_BRACKET_3:
            return HL_PRIORITY_SYNTAX;
        case HL_KIND_NONE:
        case HL_KIND_COUNT:
        default:
            return 0;
    }
}

bool highlight_layer_add(highlight_layer_t *layer, int line, size_t start,
                         size_t end, highlight_kind_t kind, int priority) {
    if (layer == NULL || line < 0 || end <= start ||
        start > UINT32_MAX || end > UINT32_MAX ||
        kind <= HL_KIND_NONE || kind >= HL_KIND_COUNT ||
        priority < INT8_MIN || priority > INT8_MAX) {
        return false;
    }
    if (layer->count == layer->cap) {
        size_t next_cap = layer->cap == 0 ? 16 : layer->cap * 2;
        highlight_span_t *items =
            realloc(layer->items, next_cap * sizeof(*items));
        if (items == NULL) {
            return false;
        }
        layer->items = items;
        layer->cap = next_cap;
    }
    layer->items[layer->count++] = (highlight_span_t){
        .line = line,
        .start = (uint32_t)start,
        .end = (uint32_t)end,
        .kind = (uint8_t)kind,
        .priority = (int8_t)priority,
    };
    layer->sorted = false;
    return true;
}

bool highlight_layer_add_kind(highlight_layer_t *layer, int line, size_t start,
                              size_t end, highlight_kind_t kind) {
    return highlight_layer_add(layer, line, start, end, kind,
                               highlight_default_priority(kind));
}

static int compare_spans(const void *a, const void *b) {
    const highlight_span_t *sa = a;
    const highlight_span_t *sb = b;
    if (sa->line != sb->line) {
        return sa->line < sb->line ? -1 : 1;
    }
    if (sa->start != sb->start) {
        return sa->start < sb->start ? -1 : 1;
    }
    if (sa->end != sb->end) {
        return sa->end < sb->end ? -1 : 1;
    }
    if (sa->priority != sb->priority) {
        return sa->priority < sb->priority ? -1 : 1;
    }
    if (sa->kind != sb->kind) {
        return sa->kind < sb->kind ? -1 : 1;
    }
    return 0;
}

void highlight_layer_sort(highlight_layer_t *layer) {
    if (layer == NULL || layer->sorted || layer->count < 2) {
        if (layer != NULL) {
            layer->sorted = true;
        }
        return;
    }
    qsort(layer->items, layer->count, sizeof(*layer->items), compare_spans);
    layer->sorted = true;
}

void highlight_layer_sort_range(highlight_layer_t *layer, size_t begin,
                                size_t end) {
    if (layer == NULL || layer->items == NULL || end <= begin ||
        end > layer->count) {
        return;
    }
    qsort(layer->items + begin, end - begin, sizeof(*layer->items),
          compare_spans);
}

void highlight_layer_line_range(const highlight_layer_t *layer, int line,
                                highlight_line_range_t *range) {
    range->begin = 0;
    range->end = 0;
    if (layer == NULL || layer->count == 0) {
        return;
    }
    if (!layer->sorted) {
        range->end = layer->count;
        return;
    }
    size_t lo = 0;
    size_t hi = layer->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (layer->items[mid].line < line) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    range->begin = lo;
    hi = layer->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (layer->items[mid].line <= line) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    range->end = lo;
}

highlight_kind_t highlight_layer_pick_range(const highlight_layer_t *layer,
                                            int line,
                                            const highlight_line_range_t *range,
                                            size_t pos, int *priority_out) {
    if (priority_out != NULL) {
        *priority_out = INT_MIN;
    }
    if (layer == NULL || range == NULL || range->end <= range->begin) {
        return HL_KIND_NONE;
    }
    highlight_kind_t best = HL_KIND_NONE;
    int best_priority = INT_MIN;
    for (size_t i = range->begin; i < range->end; i++) {
        const highlight_span_t *span = &layer->items[i];
        if (span->line != line) {
            if (layer->sorted) {
                break;
            }
            continue;
        }
        if ((size_t)span->start > pos) {
            if (layer->sorted) {
                break;
            }
            continue;
        }
        if (pos < (size_t)span->end && span->priority > best_priority) {
            best = (highlight_kind_t)span->kind;
            best_priority = span->priority;
        }
    }
    if (priority_out != NULL) {
        *priority_out = best_priority;
    }
    return best;
}

highlight_kind_t highlight_layer_pick(const highlight_layer_t *layer, int line,
                                      size_t pos, int *priority_out) {
    if (priority_out != NULL) {
        *priority_out = INT_MIN;
    }
    if (layer == NULL || layer->count == 0) {
        return HL_KIND_NONE;
    }
    highlight_line_range_t range;
    highlight_layer_line_range(layer, line, &range);
    return highlight_layer_pick_range(layer, line, &range, pos, priority_out);
}
