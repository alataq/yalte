#ifndef YALTE_LSP_H
#define YALTE_LSP_H

#include "config.h"
#include "document.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct editor editor_t;
typedef struct lsp_manager lsp_manager_t;

typedef struct {
    int line;
    int character;
} lsp_pos_t;

typedef struct {
    lsp_pos_t start;
    lsp_pos_t end;
    char *new_text;
} lsp_text_edit_t;

typedef struct {
    int line;
    int start_col;
    int end_col;
    int severity;
    char *message;
    char *source;
} lsp_diagnostic_t;

typedef struct {
    char *path;
    int line;
    int column;
    int severity;
    char *message;
    char *source;
} lsp_problem_t;

typedef struct {
    char *name;
    char *detail;
    int depth;
    int line;
    int character;
    int kind;
} lsp_outline_symbol_t;

typedef enum {
    LSP_POPUP_NONE = 0,
    LSP_POPUP_COMPLETION,
    LSP_POPUP_HOVER,
    LSP_POPUP_LOCATIONS,
    LSP_POPUP_CODE_ACTIONS,
    LSP_POPUP_SYMBOLS,
    LSP_POPUP_SIGNATURE,
} lsp_popup_kind_t;

typedef struct {
    char *label;
    char *detail;
    char *insert_text;
    char *path;
    int line;
    int character;
    int source_index;
    bool has_replace_range;
    int replace_start_line;
    int replace_start_character;
    int replace_end_line;
    int replace_end_character;
} lsp_popup_item_t;

typedef struct {
    bool active;
    lsp_popup_kind_t kind;
    char *title;
    char *message;
    lsp_popup_item_t *items;
    size_t count;
    int selected;
    int scroll;
} lsp_popup_t;

void lsp_manager_init(lsp_manager_t **out, editor_t *ed, const config_t *cfg);
void lsp_manager_free(lsp_manager_t *mgr);
void lsp_notify_open(lsp_manager_t *mgr, document_t *doc);
void lsp_notify_change(lsp_manager_t *mgr, document_t *doc);
void lsp_schedule_auto_completion(lsp_manager_t *mgr, document_t *doc);
void lsp_cancel_completion(lsp_manager_t *mgr, document_t *doc);
void lsp_notify_save(lsp_manager_t *mgr, document_t *doc);
void lsp_notify_close(lsp_manager_t *mgr, document_t *doc);
void lsp_rebind_documents(lsp_manager_t *mgr, document_t *a, document_t *b);
void lsp_tick(lsp_manager_t *mgr);
int lsp_collect_fds(lsp_manager_t *mgr, int *fds, int max_fds);
void lsp_process_fd(lsp_manager_t *mgr, int fd);
int lsp_next_timeout(const lsp_manager_t *mgr);

void lsp_request_completion(lsp_manager_t *mgr, document_t *doc);
void lsp_request_hover(lsp_manager_t *mgr, document_t *doc);
void lsp_request_definition(lsp_manager_t *mgr, document_t *doc, int kind);
void lsp_request_references(lsp_manager_t *mgr, document_t *doc);
void lsp_request_rename(lsp_manager_t *mgr, document_t *doc, const char *name);
void lsp_request_format(lsp_manager_t *mgr, document_t *doc);
void lsp_request_code_actions(lsp_manager_t *mgr, document_t *doc);
void lsp_request_document_symbols(lsp_manager_t *mgr, document_t *doc);
void lsp_request_workspace_symbols(lsp_manager_t *mgr, const char *query);
void lsp_request_signature(lsp_manager_t *mgr, document_t *doc);
void lsp_request_incoming_calls(lsp_manager_t *mgr, document_t *doc);
void lsp_request_outgoing_calls(lsp_manager_t *mgr, document_t *doc);
void lsp_request_semantic_tokens(lsp_manager_t *mgr, document_t *doc);
void lsp_request_outline(lsp_manager_t *mgr, document_t *doc);
bool lsp_outline_loaded(lsp_manager_t *mgr, const document_t *doc);
size_t lsp_outline_count(lsp_manager_t *mgr, const document_t *doc);
const lsp_outline_symbol_t *lsp_outline_at(lsp_manager_t *mgr,
                                           const document_t *doc,
                                           size_t index);
void lsp_start(lsp_manager_t *mgr);
void lsp_restart(lsp_manager_t *mgr);
void lsp_stop(lsp_manager_t *mgr);
void lsp_server_status(lsp_manager_t *mgr);
void lsp_hover_command(lsp_manager_t *mgr, document_t *doc);
bool lsp_has_server_for_document(lsp_manager_t *mgr, document_t *doc);

const lsp_popup_t *lsp_popup_get(const lsp_manager_t *mgr);
bool lsp_popup_active(const lsp_manager_t *mgr);
void lsp_popup_move(lsp_manager_t *mgr, int delta);
void lsp_popup_close(lsp_manager_t *mgr);
bool lsp_popup_accept(editor_t *ed, lsp_manager_t *mgr);

size_t lsp_problem_count(const lsp_manager_t *mgr);
const lsp_problem_t *lsp_problem_at(const lsp_manager_t *mgr, size_t index);
int lsp_line_severity(const lsp_manager_t *mgr, const document_t *doc,
                      int line);
const lsp_diagnostic_t *lsp_document_diagnostics(const lsp_manager_t *mgr,
                                                const document_t *doc,
                                                size_t *count);

#endif
