#ifndef YALTE_SYNTAX_H
#define YALTE_SYNTAX_H

#include "document.h"

void syntax_highlight_document(document_t *doc);
void syntax_set_lazy_threshold(size_t lines);
size_t syntax_lazy_threshold(void);
void syntax_highlight_viewport(document_t *doc, int start_line, int rows);
void syntax_free_cache(document_t *doc);

#endif
