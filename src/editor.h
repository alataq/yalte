#ifndef YALTE_EDITOR_H
#define YALTE_EDITOR_H

#include "actions.h"
#include "buffer.h"
#include "config.h"
#include "dap.h"
#include "document.h"
#include "explorer.h"
#include "plugin.h"
#include "git.h"
#include "lsp.h"
#include "quick_open.h"
#include "shellterm.h"
#include "workflow.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#define PROMPT_CAP 256
#define MESSAGE_CAP 256
#define PROMPT_HIST_MAX 32
#define SNIPPET_MAX 256
#define SNIPPET_TAB_MAX 32

typedef struct {
    char *language;
    char *name;
    char *body;
} snippet_def_t;

typedef struct {
    int line;
    int start;
    int end;
} snippet_tabstop_t;

typedef struct {
    char path[1024];
    int line;
    int col;
} jump_pos_t;

typedef enum {
    MODE_INSERT,
    MODE_NORMAL,
    MODE_COMMAND,
    MODE_SEARCH,
    MODE_OPEN,
    MODE_OPEN_FOLDER,
    MODE_SAVE_AS,
    MODE_RENAME,
    MODE_WORKSPACE_SYMBOL,
    MODE_PROJECT_FIND,
    MODE_PROJECT_REPLACE_FIND,
    MODE_PROJECT_REPLACE_WITH,
    MODE_SURROUND,
    MODE_SNIPPET,
    MODE_TASK,
    MODE_GIT_COMMIT,
    MODE_CONFLICT,
} editor_mode_t;

typedef enum {
    MENU_CLOSED = 0,
    MENU_BAR_FOCUS,
    MENU_DROPDOWN,
} menu_state_t;

typedef enum {
    FOCUS_EDITOR = 0,
    FOCUS_EXPLORER,
    FOCUS_BOTTOM,
} ui_focus_t;

typedef struct editor {
    document_t *docs;
    size_t doc_count;
    size_t doc_cap;
    int active;
    buffer_t *buf; /* alias to the active document buffer */
    int untitled_counter;
    bool running;

    config_t config;

    editor_mode_t mode;
    editor_mode_t return_mode;
    char prompt[PROMPT_CAP];
    size_t prompt_len;

    /* Prompt history and tab-completion state. */
    char cmd_hist[PROMPT_HIST_MAX][PROMPT_CAP];
    size_t cmd_hist_count;
    char search_hist[PROMPT_HIST_MAX][PROMPT_CAP];
    size_t search_hist_count;
    int hist_pos;
    char hist_draft[PROMPT_CAP];
    bool comp_active;
    char comp_base[PROMPT_CAP];
    int comp_index;

    char message[MESSAGE_CAP];
    bool message_error;

    char search_query[PROMPT_CAP];
    size_t search_len;
    bool search_highlight_visible;
    bool match_active;
    int match_line;
    int match_start;
    int match_len;

    bool quit_armed;
    bool help_visible;
    bool welcome_visible;

    /* Selection and internal clipboard. */
    bool sel_active;
    cursor_t sel_anchor;
    bool mouse_selecting;

    /* Sticky visual column for vertical navigation. */
    int nav_goal_col;
    bool nav_goal_valid;
    bool typing_group_active;
    char *clipboard;
    size_t clipboard_len;

    /* Top menu bar / dropdown state. */
    menu_state_t menu_state;
    int menu_index;
    int menu_sel;

    /* Quick open overlay. */
    bool quick_open;
    char quick_filter[PROMPT_CAP];
    size_t quick_len;
    quick_list_t quick_files;
    quick_list_t quick_view;
    quick_list_t project_index;
    bool project_index_ready;
    int project_index_fd;
    int project_index_pid;
    char project_index_line[2048];
    size_t project_index_line_len;
    int quick_sel;

    /* Panes and focus. */
    ui_focus_t focus;
    explorer_t explorer;
    int bottom_tab;
    bool resizing_explorer;
    bool resizing_bottom;
    bool resizing_split;
    int split_percent;

    /* UI configuration editor overlay. */
    bool config_editor_open;
    int config_editor_sel;
    int config_editor_scroll;
    bool pending_g;
    bool pending_z;
    bool split_open;
    int pane_docs[2];
    int split_focus;
    lsp_manager_t *lsp;
    wf_results_t wf_results;
    wf_recent_t wf_recent;
    bool wf_overlay_open;
    int wf_overlay_kind;
    int wf_overlay_sel;
    int wf_overlay_scroll;
    jump_pos_t bookmarks[64];
    size_t bookmark_count;
    jump_pos_t jumplist[64];
    size_t jump_count;
    time_t autosave_dirty_since;
    time_t config_watch_mtime;
    time_t config_watch_last_check;
    time_t last_click_time;
    int last_click_line;
    int last_click_pos;
    bool config_editor_project;
    action_id_t palette_items[ACT_COUNT];
    int palette_count;
    char palette_query[PROMPT_CAP];
    size_t palette_query_len;
    char wf_replace_old[PROMPT_CAP];
    char wf_find_pattern[PROMPT_CAP];
    cursor_t extra_cursors[32];
    size_t extra_cursor_count;
    snippet_def_t snippets[SNIPPET_MAX];
    size_t snippet_count;
    bool snippet_session_active;
    snippet_tabstop_t snippet_tabs[SNIPPET_TAB_MAX];
    int snippet_tab_count;
    int snippet_tab_index;

    int task_pid;
    int task_fd;
    char task_name[64];
    char *task_output;
    size_t task_output_len;
    size_t task_output_cap;
    bool task_running;
    bool task_finished;
    int task_exit_code;
    wf_results_t task_errors;
    git_state_t git;
    shellterm_manager_t terms;
    dap_client_t dap;
    plugin_manager_t plugins;
    int conflict_index;
    int conflict_total;

    /* UI geometry and hit regions, filled by the renderer each frame. */
    int ui_rows;
    int ui_cols;
    int ui_content_top; /* 1-based terminal row where content starts */
    int ui_tab_row;     /* 1-based terminal row, 0 when tab bar hidden */
    int ui_editor_left;
    int ui_editor_width;
    int ui_editor_top;
    int ui_editor_rows;
    int ui_explorer_x0;
    int ui_explorer_x1;
    int ui_explorer_top;
    int ui_explorer_rows;
    int ui_explorer_border_x;
    int ui_explorer_tab_x0[3];
    int ui_explorer_tab_x1[3];
    int ui_bottom_top;
    int ui_bottom_border_row;
    int ui_bottom_rows;
    int ui_config_list_top;
    int ui_config_list_rows;
    int ui_lsp_popup_top;
    int ui_lsp_popup_rows;
    int ui_bottom_tab_x0[3];
    int ui_bottom_tab_x1[3];
    int ui_menu_x0[16];
    int ui_menu_x1[16];
} editor_t;

static inline int editor_split_left_width(int total, int percent) {
    if (total < 3) return total > 0 ? total : 1;
    if (percent < 15) percent = 15;
    if (percent > 85) percent = 85;
    int left = ((total - 1) * percent) / 100;
    if (left < 1) left = 1;
    if (left > total - 2) left = total - 2;
    return left;
}

bool editor_init(editor_t *ed, const char *path, const config_t *config);
bool editor_init_files(editor_t *ed, int file_count, char *const *paths,
                       int start_line, const config_t *config);
void editor_free(editor_t *ed);
void editor_set_message(editor_t *ed, bool error, const char *fmt, ...);
void editor_do_action(editor_t *ed, action_id_t action);
void editor_run(editor_t *ed);
bool editor_lsp_goto_location(editor_t *ed, const char *path, int line,
                              int character);
bool editor_frontend_open_path(editor_t *ed, const char *path);
void editor_frontend_new_tab(editor_t *ed);
void editor_frontend_switch_tab(editor_t *ed, int index);
bool editor_frontend_close_tab(editor_t *ed, bool force);
bool editor_frontend_save(editor_t *ed, const char *path);
bool editor_frontend_execute(editor_t *ed, const char *command);
void editor_frontend_sync_text(editor_t *ed, const char *text, size_t len,
                               int line, int byte_col, bool modified);
void editor_frontend_sync_cursor(editor_t *ed, int line, int byte_col);
void editor_frontend_set_config(editor_t *ed, const config_t *cfg);
void editor_frontend_load_plugins(editor_t *ed);
void editor_frontend_tick(editor_t *ed);
void editor_frontend_git_refresh(editor_t *ed);
void editor_lsp_insert_text(editor_t *ed, const char *text);
bool editor_lsp_apply_completion(editor_t *ed, const lsp_text_edit_t *edit);
bool editor_lsp_apply_text_edits(editor_t *ed, const char *path,
                                 const lsp_text_edit_t *edits, size_t count);

#endif
