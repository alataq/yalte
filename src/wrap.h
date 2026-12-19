#ifndef YALTE_WRAP_H
#define YALTE_WRAP_H

#include "document.h"

bool wrap_ensure(document_t *doc, int text_width, int tab_width);
void wrap_cache_free(document_t *doc);
size_t wrap_total_rows(const document_t *doc);
int wrap_row_line(const document_t *doc, int row, int *seg_start, int *seg_end);
int wrap_row_for_pos(const document_t *doc, int line, int byte_pos, int tab_width);
int wrap_visual_col_for_pos(const line_t *line, int byte_pos, int tab_width);
int wrap_pos_for_visual_col(const line_t *line, int target_col, int tab_width);
void wrap_invalidate(document_t *doc);

#endif
