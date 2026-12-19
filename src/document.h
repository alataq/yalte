#ifndef YALTE_DOCUMENT_H
#define YALTE_DOCUMENT_H

#include "buffer.h"
#include "highlight.h"
#include "language.h"
#include "undo.h"

#include <stdbool.h>
#include <stdio.h>

typedef struct {
    int line;
    int start;
    int end;
} wrap_row_t;

typedef struct {
    buffer_t buf;
    undo_t undo;
    FILE *file;
    char *path;
    char untitled[32];
    bool created;
    bool read_only;

    /* External/LSP highlight spans layered under editor overlays. */
    highlight_layer_t highlights;
    /* Built-in syntax highlight spans (recomputed lazily after edits). */
    highlight_layer_t syntax;
    bool syntax_enabled;
    bool highlights_dirty;
    bool large_file;
    int syntax_view_start;
    int syntax_view_rows;
    bool syntax_view_valid;
    language_id_t language;
    void *syntax_cache;
    int *fold_ranges;
    size_t fold_count;
    size_t fold_cap;
    size_t fold_line_count;
    /* Lowest line that may differ from the cached syntax pass. */
    size_t syntax_dirty_line;
    wrap_row_t *wrap_rows;
    size_t wrap_count;
    size_t wrap_cap;
    size_t *wrap_line_first;
    size_t wrap_line_first_cap;
    size_t wrap_line_count;
    int wrap_width;
    int wrap_tab_width;
    bool wrap_valid;

    /* Cached bracket match for the current cursor position. */
    bool bracket_valid;
    bool bracket_active;
    int bracket_cursor_line;
    int bracket_cursor_pos;
    int bracket_line_a;
    int bracket_pos_a;
    int bracket_line_b;
    int bracket_pos_b;

    /* Per-tab view state, updated by the renderer. */
    int scroll_top;
    int left_col;
    int gutter;

    /* Tab strip click region (1-based terminal columns). */
    int hit_x0;
    int hit_x1;
} document_t;

void document_init(document_t *doc);
bool document_open(document_t *doc, const char *path, bool *created_out);
void document_init_untitled(document_t *doc, const char *name);
bool document_write(document_t *doc);
bool document_force_write(document_t *doc);
void document_free(document_t *doc);

const char *document_title(const document_t *doc);
const char *document_path_text(const document_t *doc);
bool document_is_dirty(const document_t *doc);
void document_mark_saved(document_t *doc);
void document_refresh_language(document_t *doc);
void document_mark_syntax_dirty(document_t *doc, int line);

#endif
