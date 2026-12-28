#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "editor.h"
#include "input.h"
#include "json.h"
#include "locale.h"
#include "menu.h"
#include "paths.h"
#include "render.h"
#include "settings.h"
#include "syntax.h"
#include "wrap.h"
#include "terminal.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <poll.h>
#include <regex.h>
#include <unistd.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

#define CTRL_KEY(k) ((k) & 0x1f)

/* ----- forward declarations ----- */

static void start_command_prompt(editor_t *ed);
static void start_search_prompt(editor_t *ed, bool prefill);
static void start_open_prompt(editor_t *ed);
static void start_save_as_prompt(editor_t *ed, const char *prefill);
static void start_quick_open(editor_t *ed);
static void close_quick_open(editor_t *ed);
static void start_rename_prompt(editor_t *ed);
static void start_ws_symbol_prompt(editor_t *ed);
static void start_project_find_prompt(editor_t *ed);
static void close_menu(editor_t *ed);
static void open_menu(editor_t *ed, int index, bool dropdown);
static bool editor_open_path(editor_t *ed, const char *path);
static bool editor_open_folder(editor_t *ed, const char *raw_path);
static void expand_tilde(const char *path, char *out, size_t cap);
static void switch_to_tab(editor_t *ed, int index);
static void close_current(editor_t *ed, bool force);
static void cancel_prompt(editor_t *ed);
static const char *color_mode_name(color_mode_t mode);
static const char *theme_name(theme_t theme);
static const char *line_numbers_name(line_numbers_t mode);
static void clear_selection(editor_t *ed);
static void insert_char_raw(editor_t *ed, char ch);
static void insert_newline_raw(editor_t *ed);
static void do_backspace_raw(editor_t *ed);
static void do_delete_raw(editor_t *ed);
static void delete_selection_ops(editor_t *ed);
static bool normalized_selection(editor_t *ed, cursor_t *start, cursor_t *end);
static void select_all(editor_t *ed);
static void copy_selection(editor_t *ed);
static void cut_selection(editor_t *ed);
static void paste_clipboard(editor_t *ed);
static void paste_text_into_buffer(editor_t *ed, const char *text, size_t len);
static void delete_word_back(editor_t *ed);
static void delete_word_forward(editor_t *ed);
static void reload_current(editor_t *ed);
static bool try_save_force(editor_t *ed);
static void cursor_at_mouse(editor_t *ed, int row, int col, cursor_t *out,
                            bool *ok);
static int pos_for_visual_col(const line_t *line, int target, int tab_width);
static void nav_reset_goal(editor_t *ed);
static void move_word_left(editor_t *ed);
static void move_word_right(editor_t *ed);
static void delete_line(editor_t *ed);
static void indent_lines(editor_t *ed, bool indent);
static char *dup_line_text(const line_t *line);
static void push_text_edit(editor_t *ed, undo_kind_t kind, int line,
                           const char *text, size_t text_len,
                           const char *text2, size_t text2_len,
                           cursor_t before, cursor_t after);
static void load_histories(editor_t *ed);
static void save_histories(editor_t *ed);
static void multi_cursor_insert(editor_t *ed, char ch);
static void snippets_load(editor_t *ed);
static void snippets_free_all(editor_t *ed);
static void editor_task_poll(editor_t *ed);
static void task_stop(editor_t *ed);
static void start_task_prompt(editor_t *ed);
static void editor_git_refresh(editor_t *ed);
static void start_git_commit_prompt(editor_t *ed);
static void start_conflict_mode(editor_t *ed);
static const char *snippet_lookup(editor_t *ed, language_id_t lang,
                                  const char *trigger);
static void insert_snippet(editor_t *ed, const char *snippet);
static void multi_cursor_clear(editor_t *ed);
static void autosave_dirty(editor_t *ed);
static void jump_record(editor_t *ed);
static void open_bookmarks_overlay(editor_t *ed);
static void open_jumps_overlay(editor_t *ed);
static void open_shortcuts_overlay(editor_t *ed);
static void run_lsp_command(editor_t *ed, const char *arg);
static void editor_format_document(editor_t *ed);
static void editor_lint_file(editor_t *ed);
static void editor_dap_command(editor_t *ed, const char *arg);
static void editor_dap_stop(editor_t *ed);
static void project_index_start(editor_t *ed);
static void project_index_poll(editor_t *ed);
static void apply_resource_limits(editor_t *ed);
static void editor_apply_large_file_mode(editor_t *ed, document_t *doc);
static void bookmarks_load(editor_t *ed);
static time_t config_latest_mtime(void);

/* ----- document / editor helpers ----- */

static document_t *cur_doc(editor_t *ed) {
    if (ed->docs == NULL || ed->doc_count == 0 || ed->active < 0 ||
        (size_t)ed->active >= ed->doc_count) {
        return NULL;
    }
    return &ed->docs[ed->active];
}

static undo_t *cur_undo(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    return doc != NULL ? &doc->undo : NULL;
}

static void sync_active(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    ed->buf = doc != NULL ? &doc->buf : NULL;
}

static bool ensure_doc_cap(editor_t *ed) {
    if (ed->doc_count < ed->doc_cap) {
        return true;
    }
    size_t new_cap = ed->doc_cap == 0 ? 4 : ed->doc_cap * 2;
    document_t *new_docs = realloc(ed->docs, new_cap * sizeof(*new_docs));
    if (new_docs == NULL) {
        return false;
    }
    ed->docs = new_docs;
    ed->doc_cap = new_cap;
    sync_active(ed);
    return true;
}

static int cursor_cmp(cursor_t a, cursor_t b) {
    if (a.line != b.line) {
        return a.line < b.line ? -1 : 1;
    }
    if (a.pos != b.pos) {
        return a.pos < b.pos ? -1 : 1;
    }
    return 0;
}

static void clear_selection(editor_t *ed) {
    ed->sel_active = false;
    ed->sel_anchor.line = 0;
    ed->sel_anchor.pos = 0;
}

static bool doc_line_hidden(const document_t *doc, int line) {
    if (doc == NULL || doc->fold_count == 0) return false;
    for (size_t i = 0; i < doc->fold_count; i++) {
        int start = doc->fold_ranges[i * 2];
        int end = doc->fold_ranges[i * 2 + 1];
        if (line > start && line <= end) return true;
    }
    return false;
}

static void doc_clear_folds(document_t *doc) {
    if (doc == NULL) return;
    doc->fold_count = 0;
    doc->fold_line_count = doc->buf.line_count;
}

static bool doc_toggle_fold(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return false;
    buffer_t *buf = &doc->buf;
    buffer_clamp_cursor(buf);
    int line = buf->cursor.line;
    for (size_t i = 0; i < doc->fold_count; i++) {
        int start = doc->fold_ranges[i * 2];
        int end = doc->fold_ranges[i * 2 + 1];
        if (line >= start && line <= end) {
            memmove(&doc->fold_ranges[i * 2],
                    &doc->fold_ranges[(i + 1) * 2],
                    (doc->fold_count - i - 1) * 2 * sizeof(int));
            doc->fold_count--;
            editor_set_message(ed, false, "Unfolded");
            return true;
        }
    }
    line_t *ln = buffer_line_at(buf, line);
    if (ln == NULL) return false;
    int end_line = -1;
    int depth = 0;
    bool saw_open = false;
    for (int li = line; li < (int)buf->line_count; li++) {
        line_t *cur = buffer_line_at(buf, li);
        if (cur == NULL) break;
        for (size_t i = 0; i < cur->len; i++) {
            char c = cur->text[i];
            if (c == '/' && i + 1 < cur->len && cur->text[i + 1] == '/') break;
            if (c == '"' || c == '\'') {
                char q = c;
                i++;
                while (i < cur->len && cur->text[i] != q) {
                    if (cur->text[i] == '\\' && i + 1 < cur->len) i++;
                    i++;
                }
                continue;
            }
            if (c == '{') { depth++; saw_open = true; }
            else if (c == '}' && saw_open) {
                depth--;
                if (depth == 0) { end_line = li; break; }
            }
        }
        if (depth == 0 && saw_open && li >= line) break;
        if (end_line >= 0) break;
    }
    if (end_line < 0 && ln->len > 0) {
        int trim = (int)ln->len - 1;
        while (trim >= 0 && (ln->text[trim] == ' ' || ln->text[trim] == '\t' ||
                             ln->text[trim] == '\r')) trim--;
        if (trim >= 0 && ln->text[trim] == ':') {
            int base_indent = 0;
            while (base_indent < (int)ln->len &&
                   (ln->text[base_indent] == ' ' || ln->text[base_indent] == '\t')) {
                base_indent++;
            }
            for (int li = line + 1; li < (int)buf->line_count; li++) {
                line_t *cur = buffer_line_at(buf, li);
                if (cur == NULL) break;
                int p = 0;
                while (p < (int)cur->len &&
                       (cur->text[p] == ' ' || cur->text[p] == '\t')) p++;
                if (p < (int)cur->len && p <= base_indent) break;
                if (p < (int)cur->len) end_line = li;
            }
        }
    }
    if (end_line <= line) {
        editor_set_message(ed, false, "No foldable block on line");
        return false;
    }
    if (doc->fold_count == doc->fold_cap) {
        size_t next = doc->fold_cap == 0 ? 8 : doc->fold_cap * 2;
        int *grown = realloc(doc->fold_ranges, next * 2 * sizeof(int));
        if (grown == NULL) return false;
        doc->fold_ranges = grown;
        doc->fold_cap = next;
    }
    doc->fold_ranges[doc->fold_count * 2] = line;
    doc->fold_ranges[doc->fold_count * 2 + 1] = end_line;
    doc->fold_count++;
    doc->fold_line_count = buf->line_count;
    editor_set_message(ed, false, "Folded %d lines", end_line - line);
    return true;
}

static void split_close(editor_t *ed) {
    ed->split_open = false;
    ed->split_focus = 0;
    ed->pane_docs[0] = ed->active;
    ed->pane_docs[1] = -1;
}

static void split_open_vertical(editor_t *ed) {
    if (ed->doc_count == 0) return;
    ed->split_open = true;
    ed->pane_docs[0] = ed->active;
    if (ed->doc_count > 1) {
        ed->pane_docs[1] = (ed->active + 1) % (int)ed->doc_count;
    } else {
        ed->pane_docs[1] = ed->active;
    }
    ed->split_focus = 1;
    ed->active = ed->pane_docs[1];
    sync_active(ed);
    editor_set_message(ed, false, "Vertical split opened");
}

static void split_focus_other(editor_t *ed) {
    if (!ed->split_open) return;
    if (ed->split_focus == 0) {
        ed->pane_docs[0] = ed->active;
    } else {
        ed->pane_docs[1] = ed->active;
    }
    ed->split_focus = 1 - ed->split_focus;
    int target = ed->pane_docs[ed->split_focus];
    if (target >= 0 && (size_t)target < ed->doc_count) {
        ed->active = target;
        sync_active(ed);
    }
}

static bool is_prompt_mode(editor_mode_t mode) {
    return mode == MODE_COMMAND || mode == MODE_SEARCH ||
           mode == MODE_OPEN || mode == MODE_OPEN_FOLDER || mode == MODE_SAVE_AS ||
           mode == MODE_RENAME || mode == MODE_WORKSPACE_SYMBOL ||
           mode == MODE_PROJECT_FIND || mode == MODE_PROJECT_REPLACE_FIND ||
           mode == MODE_PROJECT_REPLACE_WITH || mode == MODE_SURROUND ||
           mode == MODE_SNIPPET || mode == MODE_TASK ||
           mode == MODE_GIT_COMMIT;
}

static editor_mode_t base_return_mode(const editor_t *ed) {
    if (ed->mode == MODE_INSERT || ed->mode == MODE_NORMAL) {
        return ed->mode;
    }
    return MODE_NORMAL;
}

static void clear_search_highlight(editor_t *ed) {
    ed->search_highlight_visible = false;
    ed->match_active = false;
    ed->match_line = -1;
}

static void cancel_prompt(editor_t *ed) {
    if (is_prompt_mode(ed->mode)) {
        if (ed->mode == MODE_SEARCH) {
            clear_search_highlight(ed);
        }
        ed->mode = ed->return_mode;
        ed->prompt_len = 0;
        ed->prompt[0] = '\0';
        ed->comp_active = false;
        ed->hist_pos = -1;
    }
}

static void apply_start_line(editor_t *ed, int start_line) {
    if (start_line <= 0 || ed->buf == NULL || ed->buf->line_count == 0) {
        return;
    }
    if ((size_t)start_line > ed->buf->line_count) {
        start_line = (int)ed->buf->line_count;
    }
    ed->buf->cursor.line = start_line - 1;
    ed->buf->cursor.pos = 0;
    nav_reset_goal(ed);
}

bool editor_init_files(editor_t *ed, int file_count, char *const *paths,
                       int start_line, const config_t *config) {
    memset(ed, 0, sizeof(*ed));
    ed->running = true;
    ed->config = *config;
    apply_resource_limits(ed);
    ed->active = -1;
    ed->task_pid = -1;
    ed->task_fd = -1;
    ed->task_exit_code = -1;
    ed->project_index_fd = -1;
    ed->project_index_pid = -1;
    ed->split_percent = 50;
    ed->menu_state = MENU_CLOSED;
    ed->menu_index = -1;
    ed->hist_pos = -1;
    quick_list_init(&ed->quick_files);
    quick_list_init(&ed->quick_view);
    quick_list_init(&ed->project_index);
    explorer_init(&ed->explorer, NULL);
    ed->explorer.view = config->explorer_view;
    keymap_init(&ed->config);
    load_histories(ed);
    lsp_manager_init(&ed->lsp, ed, &ed->config);
    snippets_load(ed);
    git_init(&ed->git);
    shellterm_init(&ed->terms);
    dap_init(&ed->dap);
    plugin_manager_init(&ed->plugins, ed);
    locale_set(ed->config.locale);
    bookmarks_load(ed);
    ed->config_watch_mtime = config_latest_mtime();
    wf_recent_load(&ed->wf_recent);

    ed->mode = (config->start_mode == START_NORMAL) ? MODE_NORMAL : MODE_INSERT;
    ed->return_mode = ed->mode;

    if (!ensure_doc_cap(ed)) {
        editor_free(ed);
        return false;
    }

    wf_session_data_t session;
    bool have_session = false;
    if (ed->config.restore_session && (file_count <= 0 || paths == NULL)) {
        have_session = wf_session_load(ed, &session);
        if (have_session && session.count > 0) {
            int opened = 0;
            for (size_t i = 0; i < session.count; i++) {
                if (!editor_open_path(ed, session.paths[i])) {
                    continue;
                }
                document_t *doc = cur_doc(ed);
                if (doc != NULL) {
                    doc->buf.cursor.line = session.lines[i];
                    doc->buf.cursor.pos = session.cols[i];
                    buffer_clamp_cursor(&doc->buf);
                }
                opened++;
            }
            if (opened > 0) {
                if (session.layout_have) {
                    ed->config.show_explorer = session.layout_explorer;
                    ed->config.explorer_position = session.layout_explorer_position
                        ? SIDEBAR_RIGHT : SIDEBAR_LEFT;
                    ed->config.explorer_view = (explorer_view_t)session.layout_explorer_view;
                    if (session.layout_explorer_width >= 12 &&
                        session.layout_explorer_width <= 60)
                        ed->config.explorer_width = session.layout_explorer_width;
                    ed->config.show_bottom_panel = session.layout_bottom_panel;
                    if (session.layout_bottom_height >= 4 &&
                        session.layout_bottom_height <= 30)
                        ed->config.bottom_panel_height = session.layout_bottom_height;
                    ed->explorer.view = ed->config.explorer_view;
                }
                if (ed->active >= 0) { /* active set below */ }
                int active = session.active;
                if (active < 0 || (size_t)active >= ed->doc_count) active = 0;
                switch_to_tab(ed, active);
                if (session.split_open && ed->doc_count > 1 &&
                    session.split_left >= 0 &&
                    (size_t)session.split_left < ed->doc_count &&
                    session.split_right >= 0 &&
                    (size_t)session.split_right < ed->doc_count) {
                    ed->split_open = true;
                    ed->pane_docs[0] = session.split_left;
                    ed->pane_docs[1] = session.split_right;
                    ed->split_focus = session.split_focus ? 1 : 0;
                    ed->split_percent = session.split_percent;
                    ed->active = ed->pane_docs[ed->split_focus];
                    sync_active(ed);
                }
                wf_session_data_free(&session);
                ed->mode = (config->start_mode == START_NORMAL)
                    ? MODE_NORMAL : MODE_INSERT;
                ed->return_mode = ed->mode;
                return true;
            }
        }
        wf_session_data_free(&session);
    }

    if (file_count <= 0 || paths == NULL) {
        char name[32];
        ed->untitled_counter++;
        snprintf(name, sizeof(name), "untitled-%d", ed->untitled_counter);
        document_init_untitled(&ed->docs[0], name);
        ed->doc_count = 1;
        ed->active = 0;
        ed->welcome_visible = true;
        sync_active(ed);
        apply_start_line(ed, start_line);
        return true;
    }

    int failed = 0;
    const char *first_fail = NULL;
    bool opened_folder = false;
    for (int i = 0; i < file_count; i++) {
        char probe[1024];
        expand_tilde(paths[i], probe, sizeof(probe));
        struct stat st;
        bool is_dir = stat(probe, &st) == 0 && S_ISDIR(st.st_mode);
        if (!editor_open_path(ed, paths[i])) {
            failed++;
            if (first_fail == NULL) {
                first_fail = paths[i];
            }
        } else if (is_dir) {
            opened_folder = true;
        }
    }

    if (ed->doc_count == 0 && opened_folder) {
        char name[32];
        ed->untitled_counter++;
        snprintf(name, sizeof(name), "untitled-%d", ed->untitled_counter);
        document_init_untitled(&ed->docs[0], name);
        ed->doc_count = 1;
        ed->active = 0;
        ed->welcome_visible = false;
        sync_active(ed);
        apply_start_line(ed, start_line);
        ed->mode = (config->start_mode == START_NORMAL) ? MODE_NORMAL : MODE_INSERT;
        ed->return_mode = ed->mode;
        return true;
    }

    if (ed->doc_count == 0) {
        editor_free(ed);
        return false;
    }

    if (ed->doc_count > 1) {
        switch_to_tab(ed, 0);
    }
    apply_start_line(ed, start_line);
    if (failed > 0 && first_fail != NULL) {
        editor_set_message(ed, true, "Error: could not open %s%s",
                           first_fail, failed > 1 ? " (and others)" : "");
    } else if (ed->doc_count == 1 && cur_doc(ed) != NULL &&
               cur_doc(ed)->read_only) {
        editor_set_message(ed, false, "Opened %s [read-only]",
                           document_path_text(cur_doc(ed)));
    }
    ed->mode = (config->start_mode == START_NORMAL) ? MODE_NORMAL : MODE_INSERT;
    ed->return_mode = ed->mode;
    return true;
}

bool editor_init(editor_t *ed, const char *path, const config_t *config) {
    if (path == NULL) {
        return editor_init_files(ed, 0, NULL, 0, config);
    }
    char *const single[1] = { (char *)path };
    return editor_init_files(ed, 1, single, 0, config);
}

void editor_free(editor_t *ed) {
    if (ed->project_index_fd >= 0) close(ed->project_index_fd);
    if (ed->project_index_pid > 0) {
        kill(ed->project_index_pid, SIGTERM);
        waitpid(ed->project_index_pid, NULL, 0);
    }
    quick_list_free(&ed->project_index);
    close_quick_open(ed);
    save_histories(ed);
    wf_session_save(ed);
    wf_recent_save(&ed->wf_recent);
    wf_recent_free(&ed->wf_recent);
    {
        yalte_paths_t paths;
        paths_init(&paths);
        char bpath[1024];
        if (ed->bookmark_count > 0 &&
            paths_user_state_file(&paths, "", "bookmarks.ini", true,
                                  bpath, sizeof(bpath))) {
            FILE *bf = fopen(bpath, "w");
            if (bf != NULL) {
                for (size_t i = 0; i < ed->bookmark_count; i++) {
                    fprintf(bf, "%s\t%d\t%d\n", ed->bookmarks[i].path,
                            ed->bookmarks[i].line, ed->bookmarks[i].col);
                }
                fclose(bf);
            }
        }
    }
    task_stop(ed);
    free(ed->task_output);
    ed->task_output = NULL;
    wf_results_free(&ed->task_errors);
    git_free(&ed->git);
    shellterm_shutdown(&ed->terms);
    dap_free(&ed->dap);
    plugin_manager_free(&ed->plugins);
    wf_results_free(&ed->wf_results);
    snippets_free_all(ed);
    lsp_manager_free(ed->lsp);
    ed->lsp = NULL;
    explorer_free(&ed->explorer);
    for (size_t i = 0; i < ed->doc_count; i++) {
        document_free(&ed->docs[i]);
    }
    free(ed->clipboard);
    ed->clipboard = NULL;
    ed->clipboard_len = 0;
    free(ed->docs);
    ed->docs = NULL;
    ed->doc_count = 0;
    ed->doc_cap = 0;
    ed->buf = NULL;
}

void editor_set_message(editor_t *ed, bool error, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(ed->message, sizeof(ed->message), fmt, ap);
    va_end(ap);
    ed->message_error = error;
}

static bool any_dirty(const editor_t *ed) {
    for (size_t i = 0; i < ed->doc_count; i++) {
        if (document_is_dirty(&ed->docs[i])) {
            return true;
        }
    }
    return false;
}

/* ----- undo / editing ----- */

static void sync_dirty(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc != NULL) {
        doc->buf.dirty = undo_is_dirty(&doc->undo);
    }
}

static void after_change(editor_t *ed) {
    sync_dirty(ed);
    if (ed->config.auto_save == AUTO_SAVE_AFTER_DELAY &&
        ed->autosave_dirty_since == 0) {
        ed->autosave_dirty_since = time(NULL);
    }
    document_t *doc = cur_doc(ed);
    if (doc != NULL) {
        wrap_invalidate(doc);
        doc->highlights_dirty = true;
        doc->bracket_valid = false;
        if (doc->fold_line_count != doc->buf.line_count) {
            doc_clear_folds(doc);
        } else {
            doc->fold_line_count = doc->buf.line_count;
        }
        if (ed->lsp != NULL) {
            lsp_notify_change(ed->lsp, doc);
        }
    }
    ed->quit_armed = false;
    nav_reset_goal(ed);
    clear_selection(ed);
}

static void begin_typing_group(editor_t *ed) {
    if (ed->typing_group_active) {
        return;
    }
    undo_t *undo = cur_undo(ed);
    if (undo != NULL) {
        undo_begin_group(undo);
    }
    ed->typing_group_active = true;
}

static void end_typing_group(editor_t *ed) {
    if (!ed->typing_group_active) {
        return;
    }
    undo_t *undo = cur_undo(ed);
    if (undo != NULL) {
        undo_end_group(undo);
    }
    ed->typing_group_active = false;
}

static void push_edit(editor_t *ed, undo_kind_t kind, int line, int pos, char ch,
                      cursor_t before, cursor_t after) {
    undo_t *undo = cur_undo(ed);
    if (undo == NULL) {
        return;
    }
    undo_op_t op = {
        .kind = kind,
        .line = line,
        .pos = pos,
        .ch = ch,
        .before = before,
        .after = after,
    };
    undo_push(undo, &op);
    ed->buf->cursor = after;
    buffer_clamp_cursor(ed->buf);
    document_mark_syntax_dirty(cur_doc(ed), line);
    document_mark_syntax_dirty(cur_doc(ed), ed->buf->cursor.line);
    after_change(ed);
}

/* ----- save / open / tabs ----- */

static void expand_tilde(const char *path, char *out, size_t cap) {
    if (path[0] == '~' && (path[1] == '/' || path[1] == '\0')) {
        const char *home = getenv("HOME");
        if (home != NULL && *home != '\0') {
            snprintf(out, cap, "%s%s", home, path + 1);
            return;
        }
    }
    snprintf(out, cap, "%s", path);
}

static bool paths_refer_same(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    if (strcmp(a, b) == 0) {
        return true;
    }
    char *ra = realpath(a, NULL);
    char *rb = realpath(b, NULL);
    bool same = false;
    if (ra != NULL && rb != NULL) {
        same = (strcmp(ra, rb) == 0);
    }
    free(ra);
    free(rb);
    if (same) {
        return true;
    }
    struct stat sa, sb;
    if (stat(a, &sa) == 0 && stat(b, &sb) == 0) {
        return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
    }
    return false;
}

static bool save_as_file(editor_t *ed, const char *raw_path) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL || raw_path == NULL || *raw_path == '\0') {
        return false;
    }
    char path[1024];
    expand_tilde(raw_path, path, sizeof(path));

    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        editor_set_message(ed, true, "Error: %s is a directory", path);
        return false;
    }

    bool newly_created = false;
    FILE *file = fopen(path, "r+");
    if (file == NULL && errno == ENOENT) {
        file = fopen(path, "w+");
        newly_created = (file != NULL);
    }
    if (file == NULL) {
        editor_set_message(ed, true, "Error: could not write %s", path);
        return false;
    }
    char *copy = strdup(path);
    if (copy == NULL) {
        fclose(file);
        if (newly_created) {
            unlink(path);
        }
        editor_set_message(ed, true, "Out of memory");
        return false;
    }
    if (!buffer_write_to_file(&doc->buf, file)) {
        fclose(file);
        if (newly_created) {
            unlink(path);
        }
        free(copy);
        editor_set_message(ed, true, "Error: could not write %s", path);
        return false;
    }
    if (doc->file != NULL) {
        fclose(doc->file);
    }
    free(doc->path);
    doc->path = copy;
    doc->file = file;
    doc->created = false;
    doc->read_only = false;
    doc->untitled[0] = '\0';
    document_mark_saved(doc);
    document_refresh_language(doc);
    if (ed->lsp != NULL) {
        lsp_notify_save(ed->lsp, doc);
    }
    if (ed->git.in_repo) {
        git_refresh(&ed->git, doc->path);
        git_load_diff_marks(&ed->git, doc->path, (int)doc->buf.line_count);
    }
    wf_recent_add(&ed->wf_recent, path);
    ed->quit_armed = false;
    editor_set_message(ed, false, "Saved %s", path);
    return true;
}

static bool try_save(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) {
        return false;
    }
    if (doc->path == NULL) {
        start_save_as_prompt(ed, doc->untitled);
        return false;
    }
    if (doc->read_only) {
        editor_set_message(ed, true,
                           "Read-only file (use :w path to save elsewhere)");
        return false;
    }
    if (!document_write(doc)) {
        editor_set_message(ed, true, "Error: could not write %s",
                           document_path_text(doc));
        return false;
    }
    if (ed->lsp != NULL) {
        lsp_notify_save(ed->lsp, doc);
    }
    if (ed->git.in_repo) {
        git_refresh(&ed->git, doc->path);
        git_load_diff_marks(&ed->git, doc->path, (int)doc->buf.line_count);
    }
    ed->quit_armed = false;
    editor_set_message(ed, false, "%s %s", locale_tr("msg.saved", "Saved"),
                       document_path_text(doc));
    return true;
}

static bool try_save_force(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) {
        return false;
    }
    if (doc->path == NULL) {
        start_save_as_prompt(ed, doc->untitled);
        return false;
    }
    if (!document_force_write(doc)) {
        editor_set_message(ed, true, "Error: could not force-write %s",
                           document_path_text(doc));
        return false;
    }
    doc->buf.dirty = false;
    if (ed->lsp != NULL) {
        lsp_notify_save(ed->lsp, doc);
    }
    if (ed->git.in_repo) {
        git_refresh(&ed->git, doc->path);
        git_load_diff_marks(&ed->git, doc->path, (int)doc->buf.line_count);
    }
    ed->quit_armed = false;
    editor_set_message(ed, false, "Force-saved %s", document_path_text(doc));
    return true;
}

static void reload_current(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) {
        return;
    }
    if (doc->path == NULL) {
        editor_set_message(ed, true, "No file path to reload");
        return;
    }
    struct stat st;
    if (stat(doc->path, &st) != 0 || S_ISDIR(st.st_mode)) {
        editor_set_message(ed, true, "Error: could not reload %s", doc->path);
        return;
    }
    bool was_dirty = document_is_dirty(doc);
    document_t fresh;
    bool created = false;
    if (!document_open(&fresh, doc->path, &created)) {
        editor_set_message(ed, true, "Error: could not reload %s", doc->path);
        return;
    }
    char path_copy[1024];
    snprintf(path_copy, sizeof(path_copy), "%s", doc->path);
    if (ed->lsp != NULL) {
        lsp_notify_close(ed->lsp, doc);
    }
    document_free(doc);
    *doc = fresh;
    sync_active(ed);
    if (ed->lsp != NULL) {
        lsp_notify_open(ed->lsp, doc);
    }
    ed->match_active = false;
    ed->match_line = -1;
    ed->quit_armed = false;
    nav_reset_goal(ed);
    clear_selection(ed);
    if (was_dirty) {
        editor_set_message(ed, false,
                           "Reloaded %s (discarded unsaved changes)", path_copy);
    } else {
        editor_set_message(ed, false, "Reloaded %s", path_copy);
    }
}

static void request_quit_shortcut(editor_t *ed) {
    if (any_dirty(ed)) {
        if (!ed->quit_armed) {
            ed->quit_armed = true;
            editor_set_message(
                ed, true,
                "Unsaved changes - press Ctrl+Q again, or use :q!");
            return;
        }
    }
    ed->running = false;
}

static void new_untitled(editor_t *ed) {
    if (!ensure_doc_cap(ed)) {
        editor_set_message(ed, true, "Could not allocate a new tab");
        return;
    }
    char name[32];
    ed->untitled_counter++;
    snprintf(name, sizeof(name), "untitled-%d", ed->untitled_counter);
    document_t *doc = &ed->docs[ed->doc_count];
    document_init_untitled(doc, name);
    ed->doc_count++;
    ed->active = (int)ed->doc_count - 1;
    if (ed->split_open) {
        ed->pane_docs[ed->split_focus] = ed->active;
    }
    sync_active(ed);
    ed->match_active = false;
    ed->quit_armed = false;
    end_typing_group(ed);
    nav_reset_goal(ed);
    clear_selection(ed);
    cancel_prompt(ed);
    editor_set_message(ed, false, locale_tr("msg.new_untitled", "New %s"), name);
}

static void switch_to_tab(editor_t *ed, int index) {
    if (ed->doc_count == 0) {
        return;
    }
    int count = (int)ed->doc_count;
    if (!ed->config.tab_wrap && (index < 0 || index >= count)) {
        return;
    }
    index %= count;
    if (index < 0) {
        index += count;
    }
    if (index != ed->active && ed->config.auto_save == AUTO_SAVE_ON_SWITCH) {
        autosave_dirty(ed);
    }
    cancel_prompt(ed);
    ed->active = index;
    sync_active(ed);
    ed->match_active = false;
    ed->match_line = -1;
    ed->quit_armed = false;
    if (ed->split_open) {
        ed->pane_docs[ed->split_focus] = ed->active;
    }
    if (ed->git.in_repo) {
        document_t *active_doc = cur_doc(ed);
        if (active_doc != NULL && active_doc->path != NULL) {
            git_load_diff_marks(&ed->git, active_doc->path,
                                (int)active_doc->buf.line_count);
        }
    }
    end_typing_group(ed);
    nav_reset_goal(ed);
    clear_selection(ed);
}

static bool editor_open_path(editor_t *ed, const char *raw_path) {
    if (raw_path == NULL || *raw_path == '\0') {
        return false;
    }
    ed->welcome_visible = false;
    char path[1024];
    expand_tilde(raw_path, path, sizeof(path));
    struct stat dst;
    if (stat(path, &dst) == 0 && S_ISDIR(dst.st_mode)) {
        return editor_open_folder(ed, path);
    }

    for (size_t i = 0; i < ed->doc_count; i++) {
        if (ed->docs[i].path != NULL &&
            paths_refer_same(ed->docs[i].path, path)) {
            switch_to_tab(ed, (int)i);
            return true;
        }
    }
    if (!ensure_doc_cap(ed)) {
        editor_set_message(ed, true, "Could not allocate a new tab");
        return false;
    }
    document_t *doc = &ed->docs[ed->doc_count];
    bool created = false;
    if (!document_open(doc, path, &created)) {
        editor_set_message(ed, true, locale_tr("msg.open_error", "Error: could not open %s"), path);
        return false;
    }
    editor_apply_large_file_mode(ed, doc);
    ed->doc_count++;
    ed->active = (int)ed->doc_count - 1;
    sync_active(ed);
    ed->match_active = false;
    ed->match_line = -1;
    ed->quit_armed = false;
    end_typing_group(ed);
    nav_reset_goal(ed);
    clear_selection(ed);
    cancel_prompt(ed);
    if (ed->lsp != NULL && !doc->large_file) {
        lsp_notify_open(ed->lsp, doc);
    }
    wf_recent_add(&ed->wf_recent, doc->path);
    if (ed->git.checked) {
        git_refresh(&ed->git, doc->path);
        git_load_diff_marks(&ed->git, doc->path, (int)doc->buf.line_count);
    }
    if (doc->read_only && doc->large_file) {
        editor_set_message(ed, false, locale_tr("msg.readonly_large", "Opened %s [large file read-only]"), path);
    } else if (doc->large_file) {
        editor_set_message(ed, false, locale_tr("msg.large_fast", "Opened %s [large file fast mode]"), path);
    } else if (doc->read_only) {
        editor_set_message(ed, false, locale_tr("msg.readonly", "Opened %s [read-only]"), path);
    } else if (created) {
        editor_set_message(ed, false, locale_tr("msg.new_file", "New file: %s"), path);
    }
    return true;
}

static void close_current(editor_t *ed, bool force) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) {
        return;
    }
    if (!force && document_is_dirty(doc)) {
        editor_set_message(ed, true, locale_tr("msg.unsaved", "Unsaved changes - use :q! or :wq"));
        return;
    }
    if (ed->doc_count <= 1) {
        ed->running = false;
        return;
    }
    if (ed->split_open) {
        split_close(ed);
    }
    size_t idx = (size_t)ed->active;
    if (ed->lsp != NULL) {
        lsp_notify_close(ed->lsp, &ed->docs[idx]);
    }
    document_free(&ed->docs[idx]);
    if (idx + 1 < ed->doc_count) {
        memmove(&ed->docs[idx], &ed->docs[idx + 1],
                (ed->doc_count - idx - 1) * sizeof(document_t));
    }
    ed->doc_count--;
    memset(&ed->docs[ed->doc_count], 0, sizeof(document_t));
    if ((size_t)ed->active >= ed->doc_count) {
        ed->active = (int)ed->doc_count - 1;
    }
    sync_active(ed);
    render_trim_caches();
    ed->match_active = false;
    ed->match_line = -1;
    ed->quit_armed = false;
    end_typing_group(ed);
    nav_reset_goal(ed);
    clear_selection(ed);
    cancel_prompt(ed);
#if defined(__GLIBC__)
    malloc_trim(0);
#endif
}

static size_t editor_utf16_col_to_byte(const char *text, size_t len, int col) {
    if (col <= 0) return 0;
    size_t i = 0;
    int units = 0;
    while (i < len && units < col) {
        unsigned char c = (unsigned char)text[i];
        int width = 1;
        if (c >= 0xF0) width = 4;
        else if (c >= 0xE0) width = 3;
        else if (c >= 0xC0) width = 2;
        if (i + (size_t)width > len) width = 1;
        unsigned int cp = c;
        if (width == 2) {
            cp = ((c & 0x1F) << 6) | ((unsigned char)text[i + 1] & 0x3F);
        } else if (width == 3) {
            cp = ((c & 0x0F) << 12) |
                 (((unsigned char)text[i + 1] & 0x3F) << 6) |
                 ((unsigned char)text[i + 2] & 0x3F);
        } else if (width == 4) {
            cp = ((c & 0x07) << 18) |
                 (((unsigned char)text[i + 1] & 0x3F) << 12) |
                 (((unsigned char)text[i + 2] & 0x3F) << 6) |
                 ((unsigned char)text[i + 3] & 0x3F);
        }
        int w = cp >= 0x10000 ? 2 : 1;
        if (units + w > col) break;
        units += w;
        i += (size_t)width;
    }
    return i;
}

bool editor_lsp_goto_location(editor_t *ed, const char *path, int line,
                              int character) {
    jump_record(ed);
    if (ed == NULL) return false;
    if (path != NULL && *path != '\0') {
        if (!editor_open_path(ed, path)) {
            return false;
        }
    }
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return false;
    if (line < 0) line = 0;
    if ((size_t)line >= doc->buf.line_count && doc->buf.line_count > 0) {
        line = (int)doc->buf.line_count - 1;
    }
    line_t *ln = buffer_line_at(&doc->buf, line);
    int pos = ln != NULL
        ? (int)editor_utf16_col_to_byte(ln->text, ln->len, character) : 0;
    doc->buf.cursor.line = line;
    doc->buf.cursor.pos = pos;
    buffer_clamp_cursor(&doc->buf);
    nav_reset_goal(ed);
    clear_selection(ed);
    ed->focus = FOCUS_EDITOR;
    ed->pending_g = false;
    return true;
}

void editor_lsp_insert_text(editor_t *ed, const char *text) {
    if (ed == NULL || text == NULL || ed->buf == NULL) return;
    paste_text_into_buffer(ed, text, strlen(text));
}

bool editor_lsp_apply_completion(editor_t *ed, const lsp_text_edit_t *edit) {
    if (ed == NULL || edit == NULL || ed->buf == NULL) return false;
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return false;
    const char *text = edit->new_text != NULL ? edit->new_text : "";
    if (strchr(text, '\n') != NULL) {
        if (!editor_lsp_apply_text_edits(ed, doc->path, edit, 1)) {
            return false;
        }
        if (doc->path != NULL) {
            doc->buf.cursor.line = edit->end.line;
            doc->buf.cursor.pos = 0;
            line_t *ln = buffer_line_at(&doc->buf, doc->buf.cursor.line);
            if (ln != NULL) {
                doc->buf.cursor.pos = (int)editor_utf16_col_to_byte(
                    ln->text, ln->len, edit->start.character) + (int)strlen(text);
            }
            buffer_clamp_cursor(&doc->buf);
        }
        return true;
    }
    if (edit->start.line != edit->end.line) return false;
    int line_index = edit->start.line;
    if (line_index < 0 || (size_t)line_index >= doc->buf.line_count) return false;
    line_t *ln = buffer_line_at(&doc->buf, line_index);
    if (ln == NULL) return false;
    size_t start_byte = editor_utf16_col_to_byte(ln->text, ln->len,
                                                 edit->start.character);
    size_t end_byte = editor_utf16_col_to_byte(ln->text, ln->len,
                                               edit->end.character);
    if (end_byte < start_byte) end_byte = start_byte;
    size_t old_len = ln->len;
    char *old_text = dup_line_text(ln);
    if (old_text == NULL) return false;
    size_t tlen = strlen(text);
    size_t new_len = old_len - (end_byte - start_byte) + tlen;
    char *merged = malloc(new_len + 1);
    if (merged == NULL) {
        free(old_text);
        return false;
    }
    if (start_byte > 0) memcpy(merged, old_text, start_byte);
    if (tlen > 0) memcpy(merged + start_byte, text, tlen);
    memcpy(merged + start_byte + tlen, old_text + end_byte,
           old_len - end_byte + 1);
    cursor_t before = { line_index, (int)start_byte };
    cursor_t after = { line_index, (int)(start_byte + tlen) };
    undo_t *undo = &doc->undo;
    undo_begin_group(undo);
    if (buffer_set_line(&doc->buf, line_index, merged, new_len)) {
        push_text_edit(ed, UNDO_LINE_SET, line_index, old_text, old_len,
                       merged, new_len, before, after);
    }
    undo_end_group(undo);
    free(merged);
    free(old_text);
    return true;
}

typedef struct {
    size_t start;
    size_t end;
    const char *text;
    size_t text_len;
} lsp_edit_range_t;

static int compare_lsp_ranges(const void *a, const void *b) {
    const lsp_edit_range_t *ra = a;
    const lsp_edit_range_t *rb = b;
    if (ra->start < rb->start) return -1;
    if (ra->start > rb->start) return 1;
    return 0;
}

static size_t lsp_offset_for_position(const char *text, size_t len,
                                      int line, int character) {
    size_t pos = 0;
    int current_line = 0;
    while (current_line < line && pos < len) {
        if (text[pos] == '\n') {
            current_line++;
        }
        pos++;
    }
    size_t line_end = pos;
    while (line_end < len && text[line_end] != '\n') {
        line_end++;
    }
    size_t col = editor_utf16_col_to_byte(text + pos, line_end - pos, character);
    return pos + col;
}

bool editor_lsp_apply_text_edits(editor_t *ed, const char *path,
                                 const lsp_text_edit_t *edits, size_t count) {
    if (ed == NULL || path == NULL || edits == NULL || count == 0) {
        return false;
    }
    int target = -1;
    for (size_t i = 0; i < ed->doc_count; i++) {
        if (ed->docs[i].path != NULL &&
            paths_refer_same(ed->docs[i].path, path)) {
            target = (int)i;
            break;
        }
    }
    if (target < 0) {
        if (!editor_open_path(ed, path)) {
            return false;
        }
        target = ed->active;
    } else if (target != ed->active) {
        switch_to_tab(ed, target);
    }
    document_t *doc = cur_doc(ed);
    if (doc == NULL) {
        return false;
    }
    size_t old_len = 0;
    char *old_text = buffer_to_string(&doc->buf, &old_len);
    if (old_text == NULL) {
        return false;
    }
    lsp_edit_range_t *ranges = calloc(count, sizeof(*ranges));
    if (ranges == NULL) {
        free(old_text);
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        ranges[i].start = lsp_offset_for_position(
            old_text, old_len, edits[i].start.line, edits[i].start.character);
        ranges[i].end = lsp_offset_for_position(
            old_text, old_len, edits[i].end.line, edits[i].end.character);
        if (ranges[i].end < ranges[i].start) {
            ranges[i].end = ranges[i].start;
        }
        ranges[i].text = edits[i].new_text != NULL ? edits[i].new_text : "";
        ranges[i].text_len = strlen(ranges[i].text);
    }
    qsort(ranges, count, sizeof(*ranges), compare_lsp_ranges);
    size_t out_cap = old_len + 64;
    for (size_t i = 0; i < count; i++) {
        out_cap += ranges[i].text_len + 16;
    }
    char *new_text = malloc(out_cap + 1);
    if (new_text == NULL) {
        free(ranges);
        free(old_text);
        return false;
    }
    size_t out_len = 0;
    size_t cursor = 0;
    for (size_t i = 0; i < count; i++) {
        size_t start = ranges[i].start;
        size_t end = ranges[i].end;
        if (start < cursor) start = cursor;
        if (start > old_len) start = old_len;
        if (end < start) end = start;
        if (end > old_len) end = old_len;
        if (start > cursor) {
            size_t n = start - cursor;
            memcpy(new_text + out_len, old_text + cursor, n);
            out_len += n;
        }
        if (ranges[i].text_len > 0) {
            memcpy(new_text + out_len, ranges[i].text, ranges[i].text_len);
            out_len += ranges[i].text_len;
        }
        cursor = end;
    }
    if (cursor < old_len) {
        size_t n = old_len - cursor;
        memcpy(new_text + out_len, old_text + cursor, n);
        out_len += n;
    }
    new_text[out_len] = '\0';
    free(ranges);
    if (out_len == old_len && memcmp(old_text, new_text, old_len) == 0) {
        free(new_text);
        free(old_text);
        return true;
    }
    undo_t *undo = &doc->undo;
    cursor_t saved = doc->buf.cursor;
    undo_begin_group(undo);
    undo_op_t op = {
        .kind = UNDO_DOCUMENT,
        .line = 0,
        .pos = 0,
        .text = old_text,
        .text_len = old_len,
        .text2 = new_text,
        .text2_len = out_len,
        .before = saved,
        .after = saved,
    };
    undo_push(undo, &op);
    buffer_set_text(&doc->buf, new_text, out_len);
    doc->buf.cursor = saved;
    buffer_clamp_cursor(&doc->buf);
    document_mark_syntax_dirty(doc, 0);
    after_change(ed);
    undo_end_group(undo);
    free(new_text);
    free(old_text);
    ed->focus = FOCUS_EDITOR;
    return true;
}

/* ----- editing ----- */

static void insert_char_raw(editor_t *ed, char ch) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    cursor_t before = buf->cursor;
    if (!buffer_insert_char(buf, before.line, (size_t)before.pos, ch)) {
        return;
    }
    cursor_t after = { before.line, before.pos + 1 };
    push_edit(ed, UNDO_INSERT, before.line, before.pos, ch, before, after);
    if (ed->lsp != NULL && ed->mode == MODE_INSERT &&
        ed->config.lsp_autocomplete &&
        (isalnum((unsigned char)ch) || ch == '_' || ch == '.' ||
         ch == ':' || ch == '/' || ch == '>' || ch == '<')) {
        document_t *doc = cur_doc(ed);
        if (doc != NULL) {
            lsp_schedule_auto_completion(ed->lsp, doc);
        }
    }
}

static void push_text_edit(editor_t *ed, undo_kind_t kind, int line,
                           const char *text, size_t text_len,
                           const char *text2, size_t text2_len,
                           cursor_t before, cursor_t after) {
    undo_t *undo = cur_undo(ed);
    if (undo == NULL) {
        return;
    }
    undo_op_t op = {
        .kind = kind,
        .line = line,
        .text = (char *)text,
        .text_len = text_len,
        .text2 = (char *)text2,
        .text2_len = text2_len,
        .before = before,
        .after = after,
    };
    undo_push(undo, &op);
    ed->buf->cursor = after;
    buffer_clamp_cursor(ed->buf);
    document_mark_syntax_dirty(cur_doc(ed), line);
    document_mark_syntax_dirty(cur_doc(ed), ed->buf->cursor.line);
    after_change(ed);
}

static char *dup_line_text(const line_t *line) {
    char *copy = malloc(line->len + 1);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, line->text, line->len + 1);
    return copy;
}

static char pair_closer(char open) {
    switch (open) {
        case '(': return ')';
        case '[': return ']';
        case '{': return '}';
        case '"': return '"';
        case '\'': return '\'';
        case '`': return '`';
        default: return 0;
    }
}

static bool is_closing_pair(char ch) {
    return ch == ')' || ch == ']' || ch == '}' || ch == '"' ||
           ch == '\'' || ch == '`';
}

static void insert_newline_raw(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    cursor_t before = buf->cursor;
    int indent_len = 0;
    char indent[PROMPT_CAP];
    if (ed->config.auto_indent) {
        while (indent_len < before.pos &&
               (size_t)indent_len < cur->len &&
               indent_len < (int)sizeof(indent) - 1 &&
               (cur->text[indent_len] == ' ' || cur->text[indent_len] == '\t')) {
            indent[indent_len] = cur->text[indent_len];
            indent_len++;
        }
        if (ed->config.auto_indent && indent_len < (int)sizeof(indent) - 3) {
            int end = (int)cur->len;
            while (end > 0 && (cur->text[end - 1] == ' ' ||
                               cur->text[end - 1] == '\t' ||
                               cur->text[end - 1] == '\r')) {
                end--;
            }
            char last = end > 0 ? cur->text[end - 1] : '\0';
            bool add_indent = false;
            language_id_t lang = cur_doc(ed) != NULL
                ? cur_doc(ed)->language : YALTE_LANG_PLAIN;
            if (last == '{' || last == '(' || last == '[') {
                add_indent = true;
            } else if (last == ':' && (lang == YALTE_LANG_PYTHON ||
                                       lang == YALTE_LANG_YAML ||
                                       lang == YALTE_LANG_SHELL ||
                                       lang == YALTE_LANG_POWERSHELL ||
                                       lang == YALTE_LANG_RUBY ||
                                       lang == YALTE_LANG_INI)) {
                add_indent = true;
            } else if (last == '>' && (lang == YALTE_LANG_HTML ||
                                       lang == YALTE_LANG_XML ||
                                       lang == YALTE_LANG_MARKDOWN)) {
                add_indent = true;
            }
            bool line_only_brace = true;
            for (int i = 0; i < end; i++) {
                if (cur->text[i] != ' ' && cur->text[i] != '\t' &&
                    cur->text[i] != '}' && cur->text[i] != ')' &&
                    cur->text[i] != ']') {
                    line_only_brace = false;
                    break;
                }
            }
            if (add_indent && !line_only_brace) {
                bool use_tab = false;
                for (int i = 0; i < indent_len; i++) {
                    if (indent[i] == '\t') { use_tab = true; break; }
                }
                if (use_tab) {
                    indent[indent_len++] = '\t';
                } else {
                    int width = ed->config.tab_width > 0
                        ? ed->config.tab_width : 4;
                    if (width > 16) width = 16;
                    for (int i = 0; i < width &&
                                    indent_len < (int)sizeof(indent) - 1; i++) {
                        indent[indent_len++] = ' ';
                    }
                }
            }
        }
        indent[indent_len] = '\0';
    }
    if (!buffer_split_line(buf, cur, (size_t)before.pos)) {
        return;
    }
    cursor_t after = { before.line + 1, indent_len };
    if (indent_len > 0) {
        undo_t *undo = cur_undo(ed);
        cursor_t split_after = { before.line + 1, 0 };
        if (undo != NULL) {
            undo_begin_group(undo);
        }
        push_edit(ed, UNDO_SPLIT, before.line, before.pos, 0, before, split_after);
        line_t *next_line = buffer_line_at(buf, before.line + 1);
        char *right = next_line != NULL ? dup_line_text(next_line) : NULL;
        size_t right_len = next_line != NULL ? next_line->len : 0;
        char *combined = malloc((size_t)indent_len + right_len + 1);
        if (right != NULL && combined != NULL) {
            memcpy(combined, indent, (size_t)indent_len);
            memcpy(combined + indent_len, right, right_len);
            combined[indent_len + right_len] = '\0';
            buffer_set_line(buf, before.line + 1, combined,
                            (size_t)indent_len + right_len);
            push_text_edit(ed, UNDO_LINE_SET, before.line + 1,
                           right, right_len,
                           combined, (size_t)indent_len + right_len,
                           split_after, after);
        }
        free(right);
        free(combined);
        if (undo != NULL) {
            undo_end_group(undo);
        }
    } else {
        push_edit(ed, UNDO_SPLIT, before.line, before.pos, 0, before, after);
    }
}

static void do_backspace_raw(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    cursor_t before = buf->cursor;

    if (before.pos > 0) {
        size_t pos = (size_t)before.pos - 1;
        if (ed->config.auto_pairs && (size_t)before.pos < cur->len &&
            pair_closer(cur->text[pos]) != 0 &&
            pair_closer(cur->text[pos]) == cur->text[before.pos]) {
            char closing = cur->text[before.pos];
            char opening = cur->text[pos];
            undo_t *undo = cur_undo(ed);
            if (undo != NULL) undo_begin_group(undo);
            buffer_delete_char(buf, before.line, before.pos, &closing);
            buffer_delete_char(buf, before.line, pos, &opening);
            cursor_t after = { before.line, before.pos - 1 };
            push_edit(ed, UNDO_DELETE, before.line, (int)pos, closing,
                      (cursor_t){before.line, before.pos}, after);
            push_edit(ed, UNDO_DELETE, before.line, (int)pos, opening,
                      after, after);
            ed->buf->cursor = after;
            buffer_clamp_cursor(ed->buf);
            if (undo != NULL) undo_end_group(undo);
            return;
        }
        char deleted = 0;
        if (!buffer_delete_char(buf, before.line, pos, &deleted)) {
            return;
        }
        cursor_t after = { before.line, before.pos - 1 };
        push_edit(ed, UNDO_DELETE, before.line, (int)pos, deleted, before, after);
    } else if (cur->prev != NULL) {
        line_t *prev = cur->prev;
        int join_pos = (int)prev->len;
        if (!buffer_join_lines(buf, prev, cur)) {
            return;
        }
        cursor_t after = { before.line - 1, join_pos };
        push_edit(ed, UNDO_JOIN, before.line, join_pos, 0, before, after);
    }
}

static void do_delete_raw(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    cursor_t before = buf->cursor;

    if ((size_t)before.pos < cur->len) {
        char deleted = 0;
        if (!buffer_delete_char(buf, before.line, (size_t)before.pos,
                                &deleted)) {
            return;
        }
        cursor_t after = before;
        push_edit(ed, UNDO_DELETE, before.line, before.pos, deleted, before, after);
    } else if (cur->next != NULL) {
        if (!buffer_join_lines(buf, cur, cur->next)) {
            return;
        }
        cursor_t after = before;
        push_edit(ed, UNDO_JOIN, before.line + 1, before.pos, 0, before, after);
    }
}

static bool normalized_selection(editor_t *ed, cursor_t *start, cursor_t *end) {
    if (ed == NULL || !ed->sel_active || ed->buf == NULL) {
        return false;
    }
    cursor_t a = ed->sel_anchor;
    cursor_t b = ed->buf->cursor;
    if (cursor_cmp(a, b) > 0) {
        cursor_t tmp = a;
        a = b;
        b = tmp;
    }
    if (cursor_cmp(a, b) == 0) {
        return false;
    }
    *start = a;
    *end = b;
    return true;
}

static void delete_selection_ops(editor_t *ed) {
    cursor_t start, end;
    if (!normalized_selection(ed, &start, &end)) {
        clear_selection(ed);
        return;
    }
    clear_selection(ed);
    buffer_t *buf = ed->buf;
    buf->cursor = end;
    buffer_clamp_cursor(buf);
    for (;;) {
        if (cursor_cmp(buf->cursor, start) <= 0) {
            break;
        }
        cursor_t before = buf->cursor;
        do_backspace_raw(ed);
        if (cursor_cmp(buf->cursor, before) == 0) {
            break;
        }
    }
    buf->cursor = start;
    buffer_clamp_cursor(buf);
}

static void insert_char(editor_t *ed, char ch) {
    if (ed->buf == NULL) {
        return;
    }
    if (ed->sel_active) {
        delete_selection_ops(ed);
    }
    if (ed->extra_cursor_count > 0) {
        multi_cursor_insert(ed, ch);
        return;
    }
    if (ed->config.auto_pairs && ed->buf != NULL) {
        buffer_t *buf = ed->buf;
        buffer_clamp_cursor(buf);
        int line_idx = buf->cursor.line;
        int pos = buf->cursor.pos;
        line_t *cur = buffer_line_at(buf, line_idx);
        if (cur != NULL) {
            char next = (size_t)pos < cur->len ? cur->text[pos] : '\0';
            if (is_closing_pair(ch) && next == ch) {
                cursor_t c = { line_idx, pos + 1 };
                buf->cursor = c;
                nav_reset_goal(ed);
                clear_selection(ed);
                return;
            }
            char close = pair_closer(ch);
            if (close != 0 && !((ch == '"' || ch == '\'' || ch == '`') &&
                                isalnum((unsigned char)next))) {
                if (buffer_insert_char(buf, line_idx, (size_t)pos, ch) &&
                    buffer_insert_char(buf, line_idx, (size_t)pos + 1, close)) {
                    cursor_t before = { line_idx, pos };
                    cursor_t after_open = { line_idx, pos + 1 };
                    cursor_t after_close = { line_idx, pos + 2 };
                    push_edit(ed, UNDO_INSERT, line_idx, pos, ch,
                              before, after_open);
                    push_edit(ed, UNDO_INSERT, line_idx, pos + 1, close,
                              after_open, after_close);
                    buf->cursor = after_open;
                    buffer_clamp_cursor(buf);
                    return;
                }
            }
        }
    }
    insert_char_raw(ed, ch);
}

static void insert_newline(editor_t *ed) {
    if (ed->buf == NULL) {
        return;
    }
    if (!ed->sel_active) {
        insert_newline_raw(ed);
        return;
    }
    undo_t *undo = cur_undo(ed);
    if (undo != NULL) {
        undo_begin_group(undo);
    }
    delete_selection_ops(ed);
    insert_newline_raw(ed);
    if (undo != NULL) {
        undo_end_group(undo);
    }
}

static void do_backspace(editor_t *ed) {
    if (ed->buf == NULL) {
        return;
    }
    if (!ed->sel_active) {
        do_backspace_raw(ed);
        return;
    }
    undo_t *undo = cur_undo(ed);
    if (undo != NULL) {
        undo_begin_group(undo);
    }
    delete_selection_ops(ed);
    if (undo != NULL) {
        undo_end_group(undo);
    }
}

static void do_delete(editor_t *ed) {
    if (ed->buf == NULL) {
        return;
    }
    if (!ed->sel_active) {
        do_delete_raw(ed);
        return;
    }
    undo_t *undo = cur_undo(ed);
    if (undo != NULL) {
        undo_begin_group(undo);
    }
    delete_selection_ops(ed);
    if (undo != NULL) {
        undo_end_group(undo);
    }
}

static void osc52_copy(const char *data, size_t len) {
    static const char b64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t out_cap = 16 + ((len + 2) / 3) * 4 + 2;
    char *out = malloc(out_cap);
    if (out == NULL) return;
    size_t pos = 8;
    memcpy(out, "\x1b]52;c;", 8);
    for (size_t i = 0; i < len; i += 3) {
        unsigned v = ((unsigned char)data[i]) << 16;
        if (i + 1 < len) v |= ((unsigned char)data[i + 1]) << 8;
        if (i + 2 < len) v |= (unsigned char)data[i + 2];
        out[pos++] = b64[(v >> 18) & 63];
        out[pos++] = b64[(v >> 12) & 63];
        out[pos++] = i + 1 < len ? b64[(v >> 6) & 63] : '=';
        out[pos++] = i + 2 < len ? b64[v & 63] : '=';
    }
    out[pos++] = '\x07';
    ssize_t ignored = write(STDOUT_FILENO, out, pos);
    (void)ignored;
    free(out);
}

static bool clipboard_store(editor_t *ed, const char *data, size_t len) {
    char *copy = malloc(len + 1);
    if (copy == NULL) {
        return false;
    }
    if (len > 0) {
        memcpy(copy, data, len);
    }
    copy[len] = '\0';
    free(ed->clipboard);
    ed->clipboard = copy;
    ed->clipboard_len = len;
    if (ed->config.osc52_clipboard) osc52_copy(data, len);
    return true;
}

static bool copy_selection_internal(editor_t *ed, bool *had_selection) {
    *had_selection = false;
    if (ed->buf == NULL) {
        return false;
    }
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    cursor_t start, end;
    if (normalized_selection(ed, &start, &end)) {
        *had_selection = true;
        size_t total = 0;
        for (int li = start.line; li <= end.line; li++) {
            line_t *line = buffer_line_at(buf, li);
            if (line == NULL) {
                return false;
            }
            size_t from = (li == start.line) ? (size_t)start.pos : 0;
            size_t to = (li == end.line) ? (size_t)end.pos : line->len;
            if (to < from) {
                to = from;
            }
            total += to - from;
            if (li < end.line) {
                total++;
            }
        }
        char *result = malloc(total + 1);
        if (result == NULL) {
            return false;
        }
        size_t pos = 0;
        for (int li = start.line; li <= end.line; li++) {
            line_t *line = buffer_line_at(buf, li);
            size_t from = (li == start.line) ? (size_t)start.pos : 0;
            size_t to = (li == end.line) ? (size_t)end.pos : line->len;
            if (to < from) {
                to = from;
            }
            memcpy(result + pos, line->text + from, to - from);
            pos += to - from;
            if (li < end.line) {
                result[pos++] = '\n';
            }
        }
        result[pos] = '\0';
        bool ok = clipboard_store(ed, result, pos);
        free(result);
        return ok;
    }
    line_t *line = buffer_line_at(buf, buf->cursor.line);
    if (line == NULL) {
        return false;
    }
    return clipboard_store(ed, line->text, line->len);
}

static void copy_selection(editor_t *ed) {
    bool had_selection = false;
    if (!copy_selection_internal(ed, &had_selection)) {
        editor_set_message(ed, true, "Out of memory");
        return;
    }
    if (had_selection) {
        editor_set_message(ed, false, "Copied selection (%zu bytes)",
                           ed->clipboard_len);
    } else {
        editor_set_message(ed, false, "Copied line (%zu bytes)",
                           ed->clipboard_len);
    }
}

static void cut_selection(editor_t *ed) {
    if (ed->buf == NULL) {
        return;
    }
    bool had_selection = false;
    if (!copy_selection_internal(ed, &had_selection)) {
        editor_set_message(ed, true, "Out of memory");
        return;
    }
    if (had_selection) {
        undo_t *undo = cur_undo(ed);
        if (undo != NULL) {
            undo_begin_group(undo);
        }
        delete_selection_ops(ed);
        if (undo != NULL) {
            undo_end_group(undo);
        }
        editor_set_message(ed, false, "Cut selection (%zu bytes)",
                           ed->clipboard_len);
    } else {
        delete_line(ed);
        editor_set_message(ed, false, "Cut line (%zu bytes)",
                           ed->clipboard_len);
    }
}

static void paste_text_into_buffer(editor_t *ed, const char *text,
                                   size_t len) {
    if (ed == NULL || ed->buf == NULL || text == NULL || len == 0) {
        return;
    }
    buffer_t *buf = ed->buf;
    undo_t *undo = cur_undo(ed);
    if (undo != NULL) {
        undo_begin_group(undo);
    }
    if (ed->sel_active) {
        delete_selection_ops(ed);
    }
    for (size_t i = 0; i < len; i++) {
        char ch = text[i];
        if (ch == '\0') {
            continue;
        }
        if (ch == '\r') {
            if (i + 1 < len && text[i + 1] == '\n') {
                continue;
            }
            ch = '\n';
        }
        if (ch == '\n') {
            buffer_clamp_cursor(buf);
            line_t *cur = buffer_line_at(buf, buf->cursor.line);
            if (cur == NULL) {
                break;
            }
            cursor_t before = buf->cursor;
            if (!buffer_split_line(buf, cur, (size_t)before.pos)) {
                break;
            }
            cursor_t after = { before.line + 1, 0 };
            push_edit(ed, UNDO_SPLIT, before.line, before.pos, 0,
                      before, after);
        } else {
            insert_char_raw(ed, ch);
        }
    }
    if (undo != NULL) {
        undo_end_group(undo);
    }
    clear_selection(ed);
}

static void paste_clipboard(editor_t *ed) {
    if (ed->buf == NULL) {
        return;
    }
    if (ed->clipboard == NULL || ed->clipboard_len == 0) {
        editor_set_message(ed, true, locale_tr("msg.clipboard_empty", "Clipboard is empty"));
        return;
    }
    paste_text_into_buffer(ed, ed->clipboard, ed->clipboard_len);
    editor_set_message(ed, false, locale_tr("msg.pasted", "Pasted %zu bytes"), ed->clipboard_len);
}

static void select_all(editor_t *ed) {
    if (ed->buf == NULL || ed->buf->line_count == 0) {
        return;
    }
    buffer_t *buf = ed->buf;
    ed->sel_anchor.line = 0;
    ed->sel_anchor.pos = 0;
    buf->cursor.line = (int)buf->line_count - 1;
    line_t *last = buffer_line_at(buf, buf->cursor.line);
    buf->cursor.pos = last != NULL ? (int)last->len : 0;
    buffer_clamp_cursor(buf);
    nav_reset_goal(ed);
    ed->sel_active = (cursor_cmp(ed->sel_anchor, buf->cursor) != 0);
}

static void delete_word_back(editor_t *ed) {
    if (ed->buf == NULL) {
        return;
    }
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    cursor_t end = buf->cursor;
    ed->sel_active = true;
    ed->sel_anchor = end;
    move_word_left(ed);
    cursor_t start = buf->cursor;
    if (cursor_cmp(start, end) == 0) {
        clear_selection(ed);
        return;
    }
    ed->sel_active = true;
    ed->sel_anchor = end;
    buf->cursor = start;
    undo_t *undo = cur_undo(ed);
    if (undo != NULL) {
        undo_begin_group(undo);
    }
    delete_selection_ops(ed);
    if (undo != NULL) {
        undo_end_group(undo);
    }
}

static void delete_word_forward(editor_t *ed) {
    if (ed->buf == NULL) {
        return;
    }
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    cursor_t start = buf->cursor;
    ed->sel_active = true;
    ed->sel_anchor = start;
    move_word_right(ed);
    cursor_t end = buf->cursor;
    if (cursor_cmp(start, end) == 0) {
        clear_selection(ed);
        return;
    }
    ed->sel_active = true;
    ed->sel_anchor = start;
    buf->cursor = end;
    undo_t *undo = cur_undo(ed);
    if (undo != NULL) {
        undo_begin_group(undo);
    }
    delete_selection_ops(ed);
    if (undo != NULL) {
        undo_end_group(undo);
    }
}

static void duplicate_line(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    cursor_t before = buf->cursor;
    int insert_at = before.line + 1;
    if (!buffer_insert_line_at(buf, insert_at, cur->text, cur->len)) {
        return;
    }
    cursor_t after = { insert_at, before.pos };
    push_text_edit(ed, UNDO_LINE_INSERT, insert_at,
                   cur->text, cur->len, NULL, 0, before, after);
}

static void delete_line(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    cursor_t before = buf->cursor;
    int line_index = before.line;
    char *old_text = dup_line_text(cur);
    if (old_text == NULL) {
        return;
    }
    size_t old_len = cur->len;
    cursor_t after = { line_index, 0 };
    if (buf->line_count <= 1) {
        if (buffer_set_line(buf, line_index, "", 0)) {
            push_text_edit(ed, UNDO_LINE_SET, line_index,
                           old_text, old_len, "", 0, before, after);
        }
    } else if (buffer_remove_line_at(buf, line_index)) {
        push_text_edit(ed, UNDO_LINE_DELETE, line_index,
                       old_text, old_len, NULL, 0, before, after);
    }
    free(old_text);
}

static void move_line(editor_t *ed, int delta) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    int line_index = buf->cursor.line;
    int target = line_index + delta;
    if (target < 0 || (size_t)target >= buf->line_count) {
        return;
    }
    cursor_t before = buf->cursor;
    int first = line_index < target ? line_index : target;
    if (!buffer_swap_lines(buf, first, first + 1)) {
        return;
    }
    cursor_t after = { target, before.pos };
    push_text_edit(ed, UNDO_SWAP_LINES, first,
                   NULL, 0, NULL, 0, before, after);
}

static void indent_lines(editor_t *ed, bool indent) {
    if (ed == NULL || ed->buf == NULL) {
        return;
    }
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    bool had_sel = ed->sel_active;
    cursor_t orig_anchor = ed->sel_anchor;
    cursor_t orig_cursor = buf->cursor;
    int start_line = orig_cursor.line;
    int end_line = orig_cursor.line;
    if (had_sel) {
        cursor_t a = orig_anchor;
        cursor_t b = orig_cursor;
        if (cursor_cmp(a, b) > 0) {
            cursor_t tmp = a;
            a = b;
            b = tmp;
        }
        if (cursor_cmp(a, b) != 0) {
            start_line = a.line;
            end_line = b.line;
            if (end_line > start_line && b.pos == 0) {
                end_line--;
            }
        }
    }
    if (buf->line_count == 0) {
        return;
    }
    if (start_line < 0) {
        start_line = 0;
    }
    if (end_line < start_line) {
        end_line = start_line;
    }
    if ((size_t)start_line >= buf->line_count) {
        start_line = (int)buf->line_count - 1;
    }
    if ((size_t)end_line >= buf->line_count) {
        end_line = (int)buf->line_count - 1;
    }

    int width = ed->config.tab_width;
    if (width < 1) {
        width = 8;
    }
    if (width > 16) {
        width = 16;
    }
    char prefix[17];
    memset(prefix, ' ', (size_t)width);
    prefix[width] = '\0';

    undo_t *undo = cur_undo(ed);
    bool grouped = false;
    bool changed = false;
    int cursor_delta = 0;
    int anchor_delta = 0;

    for (int li = start_line; li <= end_line; li++) {
        line_t *line = buffer_line_at(buf, li);
        if (line == NULL) {
            break;
        }
        char *old_text = dup_line_text(line);
        if (old_text == NULL) {
            break;
        }
        size_t old_len = line->len;
        char *next_text = NULL;
        size_t next_len = 0;
        int delta = 0;

        if (indent) {
            delta = width;
            next_len = old_len + (size_t)width;
            next_text = malloc(next_len + 1);
            if (next_text == NULL) {
                free(old_text);
                break;
            }
            memcpy(next_text, prefix, (size_t)width);
            memcpy(next_text + width, old_text, old_len + 1);
        } else {
            size_t remove = 0;
            if (old_len > 0 && old_text[0] == '\t') {
                remove = 1;
            } else {
                while (remove < (size_t)width && remove < old_len &&
                       old_text[remove] == ' ') {
                    remove++;
                }
            }
            if (remove == 0) {
                free(old_text);
                continue;
            }
            delta = -(int)remove;
            next_len = old_len - remove;
            next_text = malloc(next_len + 1);
            if (next_text == NULL) {
                free(old_text);
                break;
            }
            memcpy(next_text, old_text + remove, next_len);
            next_text[next_len] = '\0';
        }

        if (li == orig_cursor.line) {
            cursor_delta = delta;
        }
        if (li == orig_anchor.line) {
            anchor_delta = delta;
        }
        if (!grouped && undo != NULL) {
            undo_begin_group(undo);
            grouped = true;
        }
        cursor_t before = { li, 0 };
        cursor_t after = { li, (int)next_len };
        bool ok = buffer_set_line(buf, li, next_text, next_len);
        if (ok) {
            push_text_edit(ed, UNDO_LINE_SET, li, old_text, old_len,
                           next_text, next_len, before, after);
            changed = true;
        }
        free(next_text);
        free(old_text);
        if (!ok) {
            break;
        }
    }
    if (grouped && undo != NULL) {
        undo_end_group(undo);
    }
    if (!changed) {
        return;
    }

    if (had_sel) {
        if (orig_anchor.pos > 0) {
            orig_anchor.pos += anchor_delta;
            if (orig_anchor.pos < 0) {
                orig_anchor.pos = 0;
            }
        }
        if (orig_cursor.pos > 0) {
            orig_cursor.pos += cursor_delta;
            if (orig_cursor.pos < 0) {
                orig_cursor.pos = 0;
            }
        }
        ed->sel_anchor = orig_anchor;
        buf->cursor = orig_cursor;
        buffer_clamp_cursor(buf);
        ed->sel_active = cursor_cmp(ed->sel_anchor, buf->cursor) != 0;
    } else {
        if (orig_cursor.pos > 0) {
            orig_cursor.pos += cursor_delta;
            if (orig_cursor.pos < 0) {
                orig_cursor.pos = 0;
            }
            buf->cursor = orig_cursor;
        }
        buffer_clamp_cursor(buf);
    }
}

static void editor_undo(editor_t *ed) {
    undo_t *undo = cur_undo(ed);
    if (undo != NULL && undo_undo(undo, ed->buf)) {
        document_mark_syntax_dirty(cur_doc(ed), 0);
        after_change(ed);
    } else {
        editor_set_message(ed, false, locale_tr("msg.nothing_undo", "Nothing to undo"));
    }
}

static void editor_redo(editor_t *ed) {
    undo_t *undo = cur_undo(ed);
    if (undo != NULL && undo_redo(undo, ed->buf)) {
        document_mark_syntax_dirty(cur_doc(ed), 0);
        after_change(ed);
    } else {
        editor_set_message(ed, false, locale_tr("msg.nothing_redo", "Nothing to redo"));
    }
}

/* ----- movement ----- */

static void nav_reset_goal(editor_t *ed) {
    ed->nav_goal_col = 0;
    ed->nav_goal_valid = false;
}

static int editor_tab_width(const editor_t *ed) {
    return ed->config.tab_width > 0 ? ed->config.tab_width : 8;
}

static int visual_col_for_pos(const line_t *line, int pos, int tab_width) {
    if (line == NULL) {
        return 0;
    }
    if (pos < 0) {
        pos = 0;
    }
    if ((size_t)pos > line->len) {
        pos = (int)line->len;
    }
    int vis = 0;
    for (int i = 0; i < pos; i++) {
        if (line->text[i] == '\t') {
            vis += tab_width - (vis % tab_width);
        } else {
            vis++;
        }
    }
    return vis;
}

static void nav_capture_goal(editor_t *ed) {
    if (ed->nav_goal_valid || ed->buf == NULL) {
        return;
    }
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    ed->nav_goal_col =
        visual_col_for_pos(cur, buf->cursor.pos, editor_tab_width(ed));
    ed->nav_goal_valid = true;
}

static void move_vertical(editor_t *ed, int delta) {
    buffer_t *buf = ed->buf;
    if (buf == NULL || buf->line_count == 0) {
        return;
    }
    buffer_clamp_cursor(buf);
    nav_capture_goal(ed);
    int target = buf->cursor.line + delta;
    document_t *doc = cur_doc(ed);
    int step = delta >= 0 ? 1 : -1;
    while (target >= 0 && (size_t)target < buf->line_count &&
           doc != NULL && doc_line_hidden(doc, target)) {
        target += step;
    }
    if (target < 0) {
        target = 0;
    }
    if ((size_t)target >= buf->line_count) {
        target = (int)buf->line_count - 1;
    }
    if (target == buf->cursor.line) {
        return;
    }
    line_t *dest = buffer_line_at(buf, target);
    if (dest == NULL) {
        return;
    }
    buf->cursor.line = target;
    buf->cursor.pos =
        pos_for_visual_col(dest, ed->nav_goal_col, editor_tab_width(ed));
}

static void move_left(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    if (buf->cursor.pos > 0) {
        buf->cursor.pos--;
        while (buf->cursor.pos > 0 &&
               ((unsigned char)cur->text[buf->cursor.pos] & 0xc0) == 0x80) {
            buf->cursor.pos--;
        }
    } else if (cur->prev != NULL) {
        buf->cursor.line--;
        buf->cursor.pos = (int)cur->prev->len;
    }
    nav_reset_goal(ed);
}

static void move_right(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    if ((size_t)buf->cursor.pos < cur->len) {
        buf->cursor.pos++;
        while ((size_t)buf->cursor.pos < cur->len &&
               ((unsigned char)cur->text[buf->cursor.pos] & 0xc0) == 0x80) {
            buf->cursor.pos++;
        }
    } else if (cur->next != NULL) {
        buf->cursor.line++;
        buf->cursor.pos = 0;
    }
    nav_reset_goal(ed);
}

static int first_nonblank_pos(const line_t *line) {
    int first = 0;
    if (line == NULL) {
        return 0;
    }
    while ((size_t)first < line->len &&
           (line->text[first] == ' ' || line->text[first] == '\t')) {
        first++;
    }
    return first;
}

static void move_home(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    int first = first_nonblank_pos(cur);
    if (buf->cursor.pos == first) {
        buf->cursor.pos = 0;
    } else {
        buf->cursor.pos = first;
    }
    nav_reset_goal(ed);
}

static void move_first_nonblank(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur != NULL) {
        buf->cursor.pos = first_nonblank_pos(cur);
    }
    nav_reset_goal(ed);
}

static void move_end(editor_t *ed) {
    buffer_t *buf = ed->buf;
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur != NULL) {
        buf->cursor.pos = (int)cur->len;
    }
    nav_reset_goal(ed);
}

static void move_file_start(editor_t *ed) {
    ed->buf->cursor.line = 0;
    ed->buf->cursor.pos = 0;
    nav_reset_goal(ed);
}

static void move_file_end(editor_t *ed) {
    buffer_t *buf = ed->buf;
    if (buf->line_count == 0) {
        return;
    }
    buf->cursor.line = (int)buf->line_count - 1;
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur != NULL) {
        buf->cursor.pos = (int)cur->len;
    }
    nav_reset_goal(ed);
}

static bool line_is_blank(const line_t *line) {
    if (line == NULL) {
        return true;
    }
    for (size_t i = 0; i < line->len; i++) {
        if (!isspace((unsigned char)line->text[i])) {
            return false;
        }
    }
    return true;
}

static void move_paragraph(editor_t *ed, int direction) {
    buffer_t *buf = ed->buf;
    if (buf == NULL || buf->line_count == 0) {
        return;
    }
    buffer_clamp_cursor(buf);
    nav_capture_goal(ed);
    int count = (int)buf->line_count;
    int cur = buf->cursor.line;
    int target = cur;
    if (direction > 0) {
        int t = cur + 1;
        while (t < count && !line_is_blank(buffer_line_at(buf, t))) {
            t++;
        }
        while (t < count && line_is_blank(buffer_line_at(buf, t))) {
            t++;
        }
        if (t >= count) {
            t = count - 1;
        }
        target = t;
    } else {
        int t = cur;
        if (t > 0) {
            t--;
            while (t > 0 && line_is_blank(buffer_line_at(buf, t))) {
                t--;
            }
            while (t > 0 && !line_is_blank(buffer_line_at(buf, t - 1))) {
                t--;
            }
        }
        target = t;
    }
    buf->cursor.line = target;
    line_t *dest = buffer_line_at(buf, target);
    if (dest != NULL) {
        buf->cursor.pos =
            pos_for_visual_col(dest, ed->nav_goal_col, editor_tab_width(ed));
    }
}

static void move_page(editor_t *ed, int direction) {
    int rows = 24;
    int cols = 80;
    terminal_get_size(&rows, &cols);
    int chrome = (ed->config.show_tabs && rows >= 4) ? 3 : 2;
    int content_rows = rows - chrome;
    if (content_rows < 2) {
        content_rows = 2;
    }
    int page = content_rows - 1;
    move_vertical(ed, direction * page);
}

static bool is_word_char(char c) {
    unsigned char uc = (unsigned char)c;
    return isalnum(uc) || c == '_';
}

static void move_word_left(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    nav_reset_goal(ed);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    int pos = buf->cursor.pos;
    if (pos == 0) {
        if (cur->prev != NULL) {
            buf->cursor.line--;
            buf->cursor.pos = (int)cur->prev->len;
        }
        return;
    }
    while (pos > 0 && !is_word_char(cur->text[pos - 1])) {
        pos--;
    }
    while (pos > 0 && is_word_char(cur->text[pos - 1])) {
        pos--;
    }
    buf->cursor.pos = pos;
}

static void move_word_right(editor_t *ed) {
    buffer_t *buf = ed->buf;
    buffer_clamp_cursor(buf);
    nav_reset_goal(ed);
    line_t *cur = buffer_line_at(buf, buf->cursor.line);
    if (cur == NULL) {
        return;
    }
    int pos = buf->cursor.pos;
    if ((size_t)pos >= cur->len) {
        if (cur->next != NULL) {
            buf->cursor.line++;
            buf->cursor.pos = 0;
        }
        return;
    }
    while ((size_t)pos < cur->len && is_word_char(cur->text[pos])) {
        pos++;
    }
    while ((size_t)pos < cur->len && !is_word_char(cur->text[pos])) {
        pos++;
    }
    buf->cursor.pos = pos;
}

/* ----- search ----- */

static bool chars_equal(char a, char b, bool ignore_case) {
    if (!ignore_case) {
        return a == b;
    }
    return tolower((unsigned char)a) == tolower((unsigned char)b);
}

static bool literal_match(const char *haystack, const char *needle, size_t len,
                          bool ignore_case) {
    if (!ignore_case) {
        return memcmp(haystack, needle, len) == 0;
    }
    for (size_t i = 0; i < len; i++) {
        if (!chars_equal(haystack[i], needle[i], true)) {
            return false;
        }
    }
    return true;
}

static bool find_in_line(const line_t *line, const char *needle, size_t needle_len,
                         size_t from, size_t limit, bool ignore_case,
                         int *out_pos) {
    if (line == NULL || needle_len == 0 || line->len < needle_len) {
        return false;
    }
    size_t max_start = line->len - needle_len;
    if (from > max_start) {
        return false;
    }
    size_t upper = limit;
    if (upper > max_start + 1) {
        upper = max_start + 1;
    }
    for (size_t i = from; i < upper; i++) {
        if (literal_match(line->text + i, needle, needle_len, ignore_case)) {
            *out_pos = (int)i;
            return true;
        }
    }
    return false;
}

static void set_match(editor_t *ed, int line, int start, size_t len) {
    ed->match_active = true;
    ed->match_line = line;
    ed->match_start = start;
    ed->match_len = (int)len;
}

static void editor_search(editor_t *ed, const char *needle, size_t needle_len,
                          bool next_match) {
    buffer_t *buf = ed->buf;
    if (buf == NULL) {
        return;
    }
    buffer_clamp_cursor(buf);
    size_t n = buf->line_count;
    if (needle_len == 0 || n == 0) {
        return;
    }
    ed->search_highlight_visible = true;

    int start_line = buf->cursor.line;
    size_t from = next_match ? (size_t)buf->cursor.pos + 1 : (size_t)buf->cursor.pos;

    for (size_t offset = 0; offset < n; offset++) {
        int li = start_line + (int)offset;
        if (li >= (int)n) {
            if (!ed->config.wrap_scan) {
                break;
            }
            li %= (int)n;
        }
        line_t *line = buffer_line_at(buf, li);
        size_t f = (offset == 0) ? from : 0;
        size_t limit = (line != NULL) ? line->len : 0;
        int pos = 0;
        if (find_in_line(line, needle, needle_len, f, limit,
                         ed->config.ignore_case, &pos)) {
            buf->cursor.line = li;
            buf->cursor.pos = pos;
            nav_reset_goal(ed);
            set_match(ed, li, pos, needle_len);
            editor_set_message(ed, false, "Match at line %d, col %d", li + 1, pos + 1);
            return;
        }
    }

    if (ed->config.wrap_scan && from > 0) {
        line_t *line = buffer_line_at(buf, start_line);
        int pos = 0;
        if (find_in_line(line, needle, needle_len, 0, from,
                         ed->config.ignore_case, &pos)) {
            buf->cursor.line = start_line;
            buf->cursor.pos = pos;
            nav_reset_goal(ed);
            set_match(ed, start_line, pos, needle_len);
            editor_set_message(ed, false, "Match at line %d, col %d",
                               start_line + 1, pos + 1);
            return;
        }
    }

    editor_set_message(ed, true, locale_tr("msg.pattern_not_found", "Pattern not found: %s"), needle);
}

/* ----- quick open ----- */

static const char **collect_open_paths(editor_t *ed, size_t *count) {
    size_t n = 0;
    for (size_t i = 0; i < ed->doc_count; i++) {
        if (ed->docs[i].path != NULL) {
            n++;
        }
    }
    *count = n;
    if (n == 0) {
        return NULL;
    }
    const char **paths = malloc(n * sizeof(*paths));
    if (paths == NULL) {
        *count = 0;
        return NULL;
    }
    size_t j = 0;
    for (size_t i = 0; i < ed->doc_count; i++) {
        if (ed->docs[i].path != NULL) {
            paths[j++] = ed->docs[i].path;
        }
    }
    return paths;
}

static void rebuild_quick_view(editor_t *ed) {
    size_t count = 0;
    const char **paths = collect_open_paths(ed, &count);
    const quick_list_t *qsource = (ed->project_index_ready &&
        ed->project_index.count > 0) ? &ed->project_index : &ed->quick_files;
    quick_build_view(&ed->quick_view, qsource, paths, count,
                     ed->quick_filter);
    free(paths);
    if (ed->quick_view.count == 0) {
        ed->quick_sel = 0;
    } else if (ed->quick_sel >= (int)ed->quick_view.count) {
        ed->quick_sel = (int)ed->quick_view.count - 1;
    }
    if (ed->quick_sel < 0) {
        ed->quick_sel = 0;
    }
}

static void start_quick_open(editor_t *ed) {
    cancel_prompt(ed);
    if (ed->menu_state != MENU_CLOSED) {
        close_menu(ed);
    }
    if (!ed->project_index_ready || ed->project_index.count == 0) {
        quick_scan_dir(&ed->quick_files, ".");
    }
    ed->quick_filter[0] = '\0';
    ed->quick_len = 0;
    ed->quick_sel = 0;
    rebuild_quick_view(ed);
    ed->quick_open = true;
}

static void close_quick_open(editor_t *ed) {
    ed->quick_open = false;
    quick_list_free(&ed->quick_view);
    quick_list_free(&ed->quick_files);
    ed->quick_len = 0;
    ed->quick_filter[0] = '\0';
    ed->quick_sel = 0;
}

static void activate_quick_selection(editor_t *ed) {
    jump_record(ed);
    if (ed->quick_view.count > 0 && ed->quick_sel >= 0 &&
        (size_t)ed->quick_sel < ed->quick_view.count) {
        char *path = strdup(ed->quick_view.paths[ed->quick_sel]);
        close_quick_open(ed);
        if (path != NULL) {
            if (!editor_open_path(ed, path)) {
                editor_set_message(ed, true, locale_tr("msg.open_error", "Error: could not open %s"), path);
            }
            free(path);
        }
    } else if (ed->quick_len > 0) {
        char path[PROMPT_CAP];
        snprintf(path, sizeof(path), "%s", ed->quick_filter);
        close_quick_open(ed);
        if (!editor_open_path(ed, path)) {
            editor_set_message(ed, true, locale_tr("msg.open_error", "Error: could not open %s"), path);
        }
    }
}

static void handle_quick_open_key(editor_t *ed, int key) {
    if (key == '\x1b' || key == CTRL_KEY('c')) {
        close_quick_open(ed);
        return;
    }
    if (key == KEY_F10) {
        close_quick_open(ed);
        open_menu(ed, 0, false);
        return;
    }
    if (key == KEY_UP) {
        if (ed->quick_view.count > 0) {
            int n = (int)ed->quick_view.count;
            ed->quick_sel = (ed->quick_sel - 1 + n) % n;
        }
        return;
    }
    if (key == KEY_DOWN) {
        if (ed->quick_view.count > 0) {
            int n = (int)ed->quick_view.count;
            ed->quick_sel = (ed->quick_sel + 1) % n;
        }
        return;
    }
    if (key == KEY_PGUP || key == KEY_PGDN) {
        if (ed->quick_view.count > 0) {
            int n = (int)ed->quick_view.count;
            int step = key == KEY_PGUP ? -8 : 8;
            ed->quick_sel = ((ed->quick_sel + step) % n + n) % n;
        }
        return;
    }
    if (key == '\r' || key == '\n') {
        activate_quick_selection(ed);
        return;
    }
    if (key == 127 || key == 8) {
        if (ed->quick_len > 0) {
            ed->quick_len--;
            ed->quick_filter[ed->quick_len] = '\0';
            ed->quick_sel = 0;
            rebuild_quick_view(ed);
        }
        return;
    }
    if (key == CTRL_KEY('u')) {
        ed->quick_len = 0;
        ed->quick_filter[0] = '\0';
        ed->quick_sel = 0;
        rebuild_quick_view(ed);
        return;
    }
    if (key >= 32 && key <= 126) {
        if (ed->quick_len < PROMPT_CAP - 1) {
            ed->quick_filter[ed->quick_len++] = (char)key;
            ed->quick_filter[ed->quick_len] = '\0';
            ed->quick_sel = 0;
            rebuild_quick_view(ed);
        }
    }
}

/* ----- prompts & commands ----- */

static void start_command_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_COMMAND;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
    ed->hist_pos = -1;
    ed->comp_active = false;
}

static void start_search_prompt(editor_t *ed, bool prefill) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_SEARCH;
    ed->hist_pos = -1;
    ed->comp_active = false;
    if (prefill) {
        memcpy(ed->prompt, ed->search_query, ed->search_len);
        ed->prompt_len = ed->search_len;
        ed->prompt[ed->prompt_len] = '\0';
    } else {
        ed->prompt_len = 0;
        ed->prompt[0] = '\0';
    }
}

static void start_open_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_OPEN;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
    ed->hist_pos = -1;
    ed->comp_active = false;
}

static void start_open_folder_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_OPEN_FOLDER;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
    ed->hist_pos = -1;
    ed->comp_active = false;
}

static bool editor_open_folder(editor_t *ed, const char *raw_path) {
    char path[1024];
    expand_tilde(raw_path, path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        editor_set_message(ed, true, "Not a folder: %s", raw_path);
        return false;
    }
    if (chdir(path) != 0) {
        editor_set_message(ed, true, "Could not open folder: %s", path);
        return false;
    }
    char cwd[1024];
    if (getcwd(cwd, sizeof(cwd)) == NULL) snprintf(cwd, sizeof(cwd), "%s", path);
    explorer_free(&ed->explorer);
    explorer_init(&ed->explorer, cwd);
    ed->explorer.view = EXPLORER_VIEW_FILES;
    ed->config.explorer_view = EXPLORER_VIEW_FILES;
    ed->config.show_explorer = true;
    ed->welcome_visible = false;
    ed->focus = FOCUS_EXPLORER;
    if (ed->git.in_repo || git_refresh(&ed->git, NULL)) {
        git_refresh(&ed->git, NULL);
    }
    editor_set_message(ed, false, "Opened folder %s", cwd);
    return true;
}

static void start_save_as_prompt(editor_t *ed, const char *prefill) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_SAVE_AS;
    ed->hist_pos = -1;
    ed->comp_active = false;
    size_t len = prefill != NULL ? strlen(prefill) : 0;
    if (len >= PROMPT_CAP) {
        len = PROMPT_CAP - 1;
    }
    if (len > 0) {
        memcpy(ed->prompt, prefill, len);
    }
    ed->prompt[len] = '\0';
    ed->prompt_len = len;
}

static void start_rename_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_RENAME;
    ed->hist_pos = -1;
    ed->comp_active = false;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
    document_t *doc = cur_doc(ed);
    if (doc != NULL) {
        line_t *ln = buffer_line_at(&doc->buf, doc->buf.cursor.line);
        if (ln != NULL) {
            size_t p = (size_t)doc->buf.cursor.pos;
            size_t start = p;
            while (start > 0 && (isalnum((unsigned char)ln->text[start - 1]) ||
                                 ln->text[start - 1] == '_')) {
                start--;
            }
            size_t end = p;
            while (end < ln->len && (isalnum((unsigned char)ln->text[end]) ||
                                     ln->text[end] == '_')) {
                end++;
            }
            size_t len = end - start;
            if (len > PROMPT_CAP - 1) len = PROMPT_CAP - 1;
            memcpy(ed->prompt, ln->text + start, len);
            ed->prompt[len] = '\0';
            ed->prompt_len = len;
        }
    }
}

static void start_ws_symbol_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_WORKSPACE_SYMBOL;
    ed->hist_pos = -1;
    ed->comp_active = false;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
}

static void start_project_find_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_PROJECT_FIND;
    ed->hist_pos = -1;
    ed->comp_active = false;
    if (ed->wf_find_pattern[0] != '\0') {
        snprintf(ed->prompt, sizeof(ed->prompt), "%s", ed->wf_find_pattern);
        ed->prompt_len = strlen(ed->prompt);
    } else {
        ed->prompt_len = 0;
        ed->prompt[0] = '\0';
    }
}

static void start_project_replace_find_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_PROJECT_REPLACE_FIND;
    ed->hist_pos = -1;
    ed->comp_active = false;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
}

static void start_project_replace_with_prompt(editor_t *ed) {
    ed->mode = MODE_PROJECT_REPLACE_WITH;
    ed->hist_pos = -1;
    ed->comp_active = false;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
}

static void start_surround_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_SURROUND;
    ed->hist_pos = -1;
    ed->comp_active = false;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
}

static char *trim_in_place(char *s) {
    while (*s != '\0' && isspace((unsigned char)*s)) {
        s++;
    }
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) {
        end--;
    }
    *end = '\0';
    return s;
}

static void history_push(char hist[][PROMPT_CAP], size_t *count, const char *text) {
    if (text == NULL || *text == '\0') {
        return;
    }
    if (*count > 0 && strcmp(hist[*count - 1], text) == 0) {
        return;
    }
    if (*count == PROMPT_HIST_MAX) {
        memmove(hist[0], hist[1], (PROMPT_HIST_MAX - 1) * PROMPT_CAP);
        (*count)--;
    }
    snprintf(hist[*count], PROMPT_CAP, "%s", text);
    (*count)++;
}

static void load_history_file(const char *path,
                              char hist[][PROMPT_CAP], size_t *count) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return;
    }
    char line[PROMPT_CAP];
    while (fgets(line, sizeof(line), file) != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len > 0 && len + 1 < sizeof(line)) {
            history_push(hist, count, line);
        }
    }
    fclose(file);
}

static void load_histories(editor_t *ed) {
    yalte_paths_t paths;
    paths_init(&paths);
    char path[1024];
    if (paths_user_state_file(&paths, "history", "command.history", false,
                              path, sizeof(path))) {
        load_history_file(path, ed->cmd_hist, &ed->cmd_hist_count);
    }
    if (paths_user_state_file(&paths, "history", "search.history", false,
                              path, sizeof(path))) {
        load_history_file(path, ed->search_hist, &ed->search_hist_count);
    }
}

static void save_history_file(const char *path,
                              char hist[][PROMPT_CAP], size_t count) {
    if (count == 0) {
        return;
    }
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        fprintf(file, "%s\n", hist[i]);
    }
    fclose(file);
}

static void save_histories(editor_t *ed) {
    yalte_paths_t paths;
    paths_init(&paths);
    if (!paths.user_from_env && !paths_is_dir(paths.user_dir)) {
        return;
    }
    char path[1024];
    if (paths_user_state_file(&paths, "history", "command.history", true,
                              path, sizeof(path))) {
        save_history_file(path, ed->cmd_hist, ed->cmd_hist_count);
    }
    if (paths_user_state_file(&paths, "history", "search.history", true,
                              path, sizeof(path))) {
        save_history_file(path, ed->search_hist, ed->search_hist_count);
    }
}

static void history_step(editor_t *ed, char hist[][PROMPT_CAP], size_t count, int dir) {
    if (count == 0) {
        return;
    }
    if (ed->hist_pos < 0) {
        if (dir >= 0) {
            return;
        }
        snprintf(ed->hist_draft, sizeof(ed->hist_draft), "%s", ed->prompt);
        ed->hist_pos = (int)count - 1;
    } else {
        int next = ed->hist_pos + dir;
        if (next < 0) {
            return;
        }
        if ((size_t)next >= count) {
            ed->hist_pos = -1;
            snprintf(ed->prompt, sizeof(ed->prompt), "%s", ed->hist_draft);
            ed->prompt_len = strlen(ed->prompt);
            return;
        }
        ed->hist_pos = next;
    }
    snprintf(ed->prompt, sizeof(ed->prompt), "%s", hist[ed->hist_pos]);
    ed->prompt_len = strlen(ed->prompt);
}

static const char *const COMMAND_NAMES[] = {
    "bd", "bdelete", "bn", "bnext", "bp", "bprev", "close", "config", "git", "lsp",
    "e", "e!", "edit", "edit!", "h", "help", "new",
    "q", "q!", "qa", "qa!", "qall", "qall!",
    "s", "set", "w", "w!", "wq", "wq!", "wqa", "xa", "palette",
    "commands", "bookmark", "bookmarks", "jumps", "keys", "locale",
    "bind", "conflicts", "terminal", "index",
};

static int cmp_str_ptr(const void *a, const void *b) {
    const char *const *pa = a;
    const char *const *pb = b;
    return strcmp(*pa, *pb);
}

static size_t common_prefix_len(char *const *items, size_t count) {
    if (count == 0) {
        return 0;
    }
    size_t len = strlen(items[0]);
    for (size_t i = 1; i < count; i++) {
        size_t j = 0;
        while (j < len && items[i][j] == items[0][j]) {
            j++;
        }
        len = j;
    }
    return len;
}

static void complete_from_list(editor_t *ed, const char *cmd_prefix,
                               const char *base_input,
                               char **matches, size_t match_count) {
    if (match_count == 0) {
        return;
    }
    if (match_count > 1) {
        qsort(matches, match_count, sizeof(matches[0]), cmp_str_ptr);
    }

    const char *chosen = NULL;
    if (match_count == 1) {
        chosen = matches[0];
        ed->comp_active = false;
    } else if (!ed->comp_active) {
        size_t lcp = common_prefix_len(matches, match_count);
        size_t base_len = strlen(base_input);
        if (lcp > base_len) {
            char partial[PROMPT_CAP];
            size_t take = lcp < sizeof(partial) - 1 ? lcp : sizeof(partial) - 1;
            memcpy(partial, matches[0], take);
            partial[take] = '\0';
            snprintf(ed->prompt, sizeof(ed->prompt), "%s%s", cmd_prefix, partial);
            ed->prompt_len = strlen(ed->prompt);
            return;
        }
        ed->comp_active = true;
        ed->comp_index = 0;
        chosen = matches[0];
    } else {
        ed->comp_index = (ed->comp_index + 1) % (int)match_count;
        chosen = matches[ed->comp_index];
    }

    snprintf(ed->prompt, sizeof(ed->prompt), "%s%s", cmd_prefix, chosen);
    ed->prompt_len = strlen(ed->prompt);
}

static void complete_path(editor_t *ed, const char *cmd_prefix, const char *path_part) {
    const char *slash = strrchr(path_part, '/');
    char dir_prefix[PROMPT_CAP];
    const char *base = path_part;
    if (slash != NULL) {
        size_t dlen = (size_t)(slash - path_part + 1);
        if (dlen >= sizeof(dir_prefix)) {
            return;
        }
        memcpy(dir_prefix, path_part, dlen);
        dir_prefix[dlen] = '\0';
        base = slash + 1;
    } else {
        dir_prefix[0] = '\0';
    }

    char lookup_dir[1024];
    if (dir_prefix[0] == '\0') {
        snprintf(lookup_dir, sizeof(lookup_dir), ".");
    } else {
        expand_tilde(dir_prefix, lookup_dir, sizeof(lookup_dir));
    }

    DIR *dir = opendir(lookup_dir);
    if (dir == NULL) {
        return;
    }

    size_t base_len = strlen(base);
    bool show_hidden = (base[0] == '.');
    char *matches[256];
    size_t count = 0;

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && count < 256) {
        const char *name = entry->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        if (!show_hidden && name[0] == '.') {
            continue;
        }
        if (strncmp(name, base, base_len) != 0) {
            continue;
        }
        char full[1280];
        snprintf(full, sizeof(full), "%s/%s", lookup_dir, name);
        struct stat st;
        bool is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        char cand[PROMPT_CAP];
        int cn = snprintf(cand, sizeof(cand), "%s%s%s",
                          dir_prefix, name, is_dir ? "/" : "");
        if (cn < 0 || (size_t)cn >= sizeof(cand)) {
            continue;
        }
        char *copy = strdup(cand);
        if (copy != NULL) {
            matches[count++] = copy;
        }
    }
    closedir(dir);

    complete_from_list(ed, cmd_prefix, path_part, matches, count);
    for (size_t i = 0; i < count; i++) {
        free(matches[i]);
    }
}

static void complete_prompt(editor_t *ed) {
    if (ed->mode == MODE_OPEN || ed->mode == MODE_OPEN_FOLDER ||
        ed->mode == MODE_SAVE_AS) {
        const char *src = ed->comp_active ? ed->comp_base : ed->prompt;
        if (!ed->comp_active) {
            snprintf(ed->comp_base, sizeof(ed->comp_base), "%s", ed->prompt);
        }
        complete_path(ed, "", src);
        return;
    }
    if (ed->mode != MODE_COMMAND) {
        return;
    }

    const char *src = ed->comp_active ? ed->comp_base : ed->prompt;
    if (!ed->comp_active) {
        snprintf(ed->comp_base, sizeof(ed->comp_base), "%s", ed->prompt);
    }

    const char *lead = src;
    while (*lead == ' ' || *lead == '\t') {
        lead++;
    }
    const char *space = strpbrk(lead, " \t");
    if (space == NULL) {
        size_t len = strlen(lead);
        char *matches[64];
        size_t count = 0;
        size_t ncmds = sizeof(COMMAND_NAMES) / sizeof(COMMAND_NAMES[0]);
        for (size_t i = 0; i < ncmds && count < 64; i++) {
            if (strncmp(COMMAND_NAMES[i], lead, len) == 0) {
                matches[count++] = (char *)COMMAND_NAMES[i];
            }
        }
        complete_from_list(ed, "", lead, matches, count);
        return;
    }

    size_t cmd_len = (size_t)(space - lead);
    bool path_cmd = (cmd_len == 1 && (lead[0] == 'e' || lead[0] == 'w')) ||
                    (cmd_len == 2 && (strncmp(lead, "wq", 2) == 0 ||
                                      strncmp(lead, "e!", 2) == 0 ||
                                      strncmp(lead, "w!", 2) == 0)) ||
                    (cmd_len == 3 && strncmp(lead, "wq!", 3) == 0) ||
                    (cmd_len == 4 && strncmp(lead, "edit", 4) == 0) ||
                    (cmd_len == 5 && strncmp(lead, "edit!", 5) == 0);
    if (!path_cmd) {
        return;
    }

    const char *arg = space;
    while (*arg == ' ' || *arg == '\t') {
        arg++;
    }
    char prefix[PROMPT_CAP];
    size_t plen = (size_t)(arg - src);
    if (plen >= sizeof(prefix)) {
        return;
    }
    memcpy(prefix, src, plen);
    prefix[plen] = '\0';
    complete_path(ed, prefix, arg);
}

static bool run_set_command(editor_t *ed, const char *arg) {
    if (*arg == '\0') {
        editor_set_message(ed, true, "Usage: :set <option>[=<value>]");
        return true;
    }
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", arg);
    char *p = trim_in_place(buf);
    if (*p == '\0') {
        editor_set_message(ed, true, "Usage: :set <option>[=<value>]");
        return true;
    }

    char key[128];
    char value[256];
    key[0] = '\0';
    value[0] = '\0';
    char *eq = strchr(p, '=');
    if (eq != NULL) {
        *eq = '\0';
        char *k = trim_in_place(p);
        char *v = trim_in_place(eq + 1);
        snprintf(key, sizeof(key), "%s", k);
        snprintf(value, sizeof(value), "%s", v);
    } else {
        char *space = p;
        while (*space != '\0' && !isspace((unsigned char)*space)) {
            space++;
        }
        if (*space != '\0') {
            *space = '\0';
            char *v = trim_in_place(space + 1);
            snprintf(key, sizeof(key), "%s", p);
            snprintf(value, sizeof(value), "%s", v);
        } else if (strncmp(p, "no", 2) == 0 && p[2] != '\0') {
            const char *rest = p + 2;
            if (strcmp(rest, "h") == 0) {
                rest = "hlsearch";
            }
            snprintf(key, sizeof(key), "%s", rest);
            snprintf(value, sizeof(value), "off");
        } else {
            snprintf(key, sizeof(key), "%s", p);
            snprintf(value, sizeof(value), "on");
        }
    }

    char lkey[128];
    size_t li = 0;
    for (; key[li] != '\0' && li < sizeof(lkey) - 1; li++) {
        lkey[li] = (char)tolower((unsigned char)key[li]);
    }
    lkey[li] = '\0';

    bool was_locale = (lkey[0] == 'l' && strncmp(lkey, "locale", 6) == 0) ||
                      strcmp(lkey, "lang") == 0;
    if (!config_set_option(&ed->config, key, value)) {
        if (strcmp(lkey, "theme") == 0) {
            editor_set_message(ed, true, "Unknown theme: %s", value);
        } else if (strcmp(lkey, "colors") == 0) {
            editor_set_message(ed, true,
                               "Usage: :set colors=auto|256|16|off");
        } else if (strcmp(lkey, "mouse") == 0) {
            editor_set_message(ed, true, "Usage: :set mouse=on|off");
        } else if (strcmp(lkey, "tabwidth") == 0 ||
                   strcmp(lkey, "tab_width") == 0 ||
                   strcmp(lkey, "tw") == 0) {
            editor_set_message(ed, true, "Invalid tab width (1-16)");
        } else if (strcmp(lkey, "explorer_width") == 0 ||
                   strcmp(lkey, "sidebar_width") == 0) {
            editor_set_message(ed, true, "Explorer width must be 12-60");
        } else if (strcmp(lkey, "explorer_view") == 0 ||
                   strcmp(lkey, "sidebar_view") == 0) {
            editor_set_message(ed, true,
                               "Usage: :set explorer_view=files|git|outline");
        } else if (strcmp(lkey, "bottom_height") == 0 ||
                   strcmp(lkey, "bottom_panel_height") == 0) {
            editor_set_message(ed, true, "Bottom height must be 4-30");
        } else {
            editor_set_message(ed, true, "Unknown option: %s", arg);
        }
        return true;
    }

    if (strcmp(lkey, "mouse") == 0) {
        terminal_set_mouse(ed->config.mouse);
        editor_set_message(ed, false, "Mouse: %s",
                           ed->config.mouse ? "on" : "off");
    } else if (strcmp(lkey, "number") == 0 || strcmp(lkey, "nu") == 0 ||
               strcmp(lkey, "line_numbers") == 0) {
        editor_set_message(ed, false, "Line numbers: %s",
                           line_numbers_name(ed->config.line_numbers));
    } else if (strcmp(lkey, "relativenumber") == 0 ||
               strcmp(lkey, "rnu") == 0) {
        editor_set_message(ed, false, "Line numbers: %s",
                           line_numbers_name(ed->config.line_numbers));
    } else if (strcmp(lkey, "tab_width") == 0 ||
               strcmp(lkey, "tabwidth") == 0 || strcmp(lkey, "tw") == 0) {
        editor_set_message(ed, false, "Tab width: %d", ed->config.tab_width);
    } else if (strcmp(lkey, "theme") == 0) {
        editor_set_message(ed, false, "Theme: %s", theme_name(ed->config.theme));
    } else if (strcmp(lkey, "tab_bar") == 0 || strcmp(lkey, "tabs") == 0) {
        editor_set_message(ed, false, "Tab bar: %s",
                           ed->config.show_tabs ? "on" : "off");
    } else if (strcmp(lkey, "auto_indent") == 0 ||
               strcmp(lkey, "autoindent") == 0 || strcmp(lkey, "ai") == 0) {
        editor_set_message(ed, false, "Auto-indent: %s",
                           ed->config.auto_indent ? "on" : "off");
    } else if (strcmp(lkey, "ignorecase") == 0 ||
               strcmp(lkey, "ignore_case") == 0 ||
               strcmp(lkey, "ic") == 0) {
        editor_set_message(ed, false, "Ignore case: %s",
                           ed->config.ignore_case ? "on" : "off");
    } else if (strcmp(lkey, "hlsearch") == 0 ||
               strcmp(lkey, "hl_search") == 0 ||
               strcmp(lkey, "hls") == 0 || strcmp(lkey, "h") == 0) {
        editor_set_message(ed, false, "Search highlighting: %s",
                           ed->config.hl_search ? "on" : "off");
    } else if (strcmp(lkey, "wrapscan") == 0 ||
               strcmp(lkey, "wrap_scan") == 0 || strcmp(lkey, "ws") == 0) {
        editor_set_message(ed, false, "Search wrap: %s",
                           ed->config.wrap_scan ? "on" : "off");
    } else if (strcmp(lkey, "colors") == 0) {
        editor_set_message(ed, false, "Colors: %s",
                           color_mode_name(ed->config.colors));
    } else if (strcmp(lkey, "explorer_position") == 0 ||
               strcmp(lkey, "sidebar_position") == 0) {
        editor_set_message(ed, false, "Explorer side: %s",
                           ed->config.explorer_position == SIDEBAR_LEFT
                               ? "left" : "right");
    } else if (strcmp(lkey, "explorer") == 0 ||
               strcmp(lkey, "sidebar") == 0) {
        if (value[0] == 'l' || value[0] == 'L') {
            editor_set_message(ed, false, "Explorer side: left");
        } else if (value[0] == 'r' || value[0] == 'R') {
            editor_set_message(ed, false, "Explorer side: right");
        } else {
            if (ed->config.show_explorer) {
                ed->focus = FOCUS_EXPLORER;
            } else if (ed->focus == FOCUS_EXPLORER) {
                ed->focus = FOCUS_EDITOR;
            }
            editor_set_message(ed, false, "Explorer: %s",
                               ed->config.show_explorer ? "on" : "off");
        }
    } else if (strcmp(lkey, "explorer_width") == 0 ||
               strcmp(lkey, "sidebar_width") == 0) {
        editor_set_message(ed, false, "Explorer width: %d",
                           ed->config.explorer_width);
    } else if (strcmp(lkey, "explorer_view") == 0 ||
               strcmp(lkey, "sidebar_view") == 0) {
        ed->explorer.view = ed->config.explorer_view;
        editor_set_message(ed, false, "Explorer view: %s",
                           explorer_view_name(ed->explorer.view));
    } else if (strcmp(lkey, "bottom_panel") == 0 ||
               strcmp(lkey, "bottom") == 0) {
        if (ed->config.show_bottom_panel) {
            ed->focus = FOCUS_BOTTOM;
        } else if (ed->focus == FOCUS_BOTTOM) {
            ed->focus = FOCUS_EDITOR;
        }
        editor_set_message(ed, false, "Bottom panel: %s",
                           ed->config.show_bottom_panel ? "on" : "off");
    } else if (strcmp(lkey, "bottom_height") == 0 ||
               strcmp(lkey, "bottom_panel_height") == 0) {
        editor_set_message(ed, false, "Bottom panel height: %d",
                           ed->config.bottom_panel_height);
    } else if (strcmp(lkey, "start_mode") == 0) {
        editor_set_message(ed, false, "Start mode: %s",
                           ed->config.start_mode == START_NORMAL
                               ? "normal" : "insert");
    } else if (was_locale) {
        locale_set(ed->config.locale);
        editor_set_message(ed, false, "Locale: %s", locale_current());
    } else if (strncmp(lkey, "key.", 4) == 0) {
        keymap_init(&ed->config);
        editor_set_message(ed, false, locale_tr("msg.key_updated", "Key binding updated"));
    } else {
        editor_set_message(ed, false, "%s: %s", key, value);
    }
    return true;
}

static bool replace_append(char **buf, size_t *len, size_t *cap,
                           const char *data, size_t n) {
    if (n == 0) {
        return true;
    }
    if (*len + n + 1 > *cap) {
        size_t next = *cap == 0 ? 64 : *cap;
        while (next < *len + n + 1) {
            next *= 2;
        }
        char *grown = realloc(*buf, next);
        if (grown == NULL) {
            return false;
        }
        *buf = grown;
        *cap = next;
    }
    memcpy(*buf + *len, data, n);
    *len += n;
    (*buf)[*len] = '\0';
    return true;
}

static bool replace_line_text(const line_t *line, const char *old_text,
                              size_t old_len, const char *new_text,
                              size_t new_len, bool global, bool ignore_case,
                              char **out, size_t *out_len, size_t *count) {
    char *result = malloc(64);
    if (result == NULL) {
        return false;
    }
    result[0] = '\0';
    size_t result_len = 0;
    size_t cap = 64;
    size_t pos = 0;
    *count = 0;

    while (pos + old_len <= line->len) {
        size_t found = (size_t)-1;
        for (size_t i = pos; i + old_len <= line->len; i++) {
            if (literal_match(line->text + i, old_text, old_len, ignore_case)) {
                found = i;
                break;
            }
        }
        if (found == (size_t)-1) {
            break;
        }
        if (!replace_append(&result, &result_len, &cap,
                            line->text + pos, found - pos) ||
            !replace_append(&result, &result_len, &cap, new_text, new_len)) {
            free(result);
            return false;
        }
        (*count)++;
        pos = found + old_len;
        if (!global) {
            break;
        }
    }
    if (!replace_append(&result, &result_len, &cap,
                        line->text + pos, line->len - pos)) {
        free(result);
        return false;
    }
    *out = result;
    *out_len = result_len;
    return true;
}

static bool replace_parse_part(const char **cursor, char delim, char *out,
                               size_t cap, bool *closed) {
    size_t len = 0;
    const char *p = *cursor;
    *closed = false;
    while (*p != '\0') {
        if (*p == '\\' && p[1] != '\0') {
            char next = p[1];
            if (next == delim || next == '\\') {
                if (len + 1 >= cap) {
                    return false;
                }
                out[len++] = next;
                p += 2;
                continue;
            }
            if (len + 2 >= cap) {
                return false;
            }
            out[len++] = *p++;
            out[len++] = *p++;
            continue;
        }
        if (*p == delim) {
            p++;
            *cursor = p;
            *closed = true;
            out[len] = '\0';
            return true;
        }
        if (len + 2 >= cap) {
            return false;
        }
        out[len++] = *p++;
    }
    out[len] = '\0';
    *cursor = p;
    return true;
}

static bool run_replace_command(editor_t *ed, const char *line) {
    bool all_lines = false;
    const char *p = line;
    if (*p == '%') {
        all_lines = true;
        p++;
    }
    if (*p != 's') {
        return false;
    }
    p++;
    if (*p == '\0') {
        editor_set_message(ed, true, "Usage: :[%]s/old/new/[g]");
        return true;
    }
    char delim = *p++;
    char old_text[PROMPT_CAP];
    char new_text[PROMPT_CAP];
    bool closed = false;
    if (!replace_parse_part(&p, delim, old_text, sizeof(old_text), &closed)) {
        editor_set_message(ed, true, "Search pattern is too long");
        return true;
    }
    if (!closed) {
        editor_set_message(ed, true, "Usage: :[%]s/old/new/[g]");
        return true;
    }
    if (!replace_parse_part(&p, delim, new_text, sizeof(new_text), &closed)) {
        editor_set_message(ed, true, "Replacement is too long");
        return true;
    }
    if (!closed) {
        editor_set_message(ed, true, "Usage: :[%]s/old/new/[g]");
        return true;
    }
    bool global = false;
    while (*p != '\0') {
        if (*p == 'g') {
            global = true;
        } else if (*p != ' ' && *p != '\t') {
            editor_set_message(ed, true, "Unknown substitute flag: %c", *p);
            return true;
        }
        p++;
    }
    size_t old_len = strlen(old_text);
    size_t new_len = strlen(new_text);
    if (old_len == 0) {
        editor_set_message(ed, true, "Empty search pattern");
        return true;
    }

    buffer_t *buf = ed->buf;
    if (buf == NULL || buf->line_count == 0) {
        return true;
    }
    buffer_clamp_cursor(buf);
    undo_t *undo = cur_undo(ed);
    if (undo == NULL) {
        return true;
    }
    cursor_t original = buf->cursor;
    int first = all_lines ? 0 : original.line;
    int last = all_lines ? (int)buf->line_count - 1 : original.line;
    size_t total = 0;
    bool oom = false;

    undo_begin_group(undo);
    for (int li = first; li <= last; li++) {
        line_t *cur = buffer_line_at(buf, li);
        if (cur == NULL) {
            break;
        }
        char *replaced = NULL;
        size_t replaced_len = 0;
        size_t count = 0;
        if (!replace_line_text(cur, old_text, old_len, new_text, new_len,
                               global, ed->config.ignore_case,
                               &replaced, &replaced_len, &count)) {
            oom = true;
            break;
        }
        if (count == 0) {
            free(replaced);
            continue;
        }
        char *previous = dup_line_text(cur);
        if (previous == NULL) {
            free(replaced);
            oom = true;
            break;
        }
        size_t previous_len = cur->len;
        if (!buffer_set_line(buf, li, replaced, replaced_len)) {
            free(previous);
            free(replaced);
            oom = true;
            break;
        }
        undo_op_t op = {
            .kind = UNDO_LINE_SET,
            .line = li,
            .text = previous,
            .text_len = previous_len,
            .text2 = replaced,
            .text2_len = replaced_len,
            .before = original,
            .after = original,
        };
        if (!undo_push(undo, &op)) {
            buffer_set_line(buf, li, previous, previous_len);
            free(previous);
            free(replaced);
            oom = true;
            break;
        }
        document_mark_syntax_dirty(cur_doc(ed), li);
        free(previous);
        free(replaced);
        total += count;
    }
    undo_end_group(undo);

    if (oom) {
        editor_set_message(ed, true, "Out of memory");
        return true;
    }
    if (total == 0) {
        editor_set_message(ed, true, "Pattern not found: %s", old_text);
        return true;
    }
    buf->cursor = original;
    buffer_clamp_cursor(buf);
    after_change(ed);
    editor_set_message(ed, false, "Replaced %zu occurrence%s", total,
                       total == 1 ? "" : "s");
    return true;
}

static void reload_editor_config(editor_t *ed) {
    config_load(&ed->config);
    apply_resource_limits(ed);
    locale_set(ed->config.locale);
    keymap_init(&ed->config);
    ed->explorer.view = ed->config.explorer_view;
    terminal_set_mouse(ed->config.mouse);
    ed->config_watch_mtime = config_latest_mtime();
    editor_set_message(ed, false, "%s", locale_tr("msg.config_reloaded", "Config reloaded"));
}

static void show_config_paths(editor_t *ed) {
    yalte_paths_t paths;
    paths_init(&paths);
    editor_set_message(ed, false, "Project: %s%s | User: %s",
                       paths.project_dir,
                       paths.has_project_dir ? "" : " (not found)",
                       paths.user_dir);
}

static void open_project_config(editor_t *ed) {
    yalte_paths_t paths;
    paths_init(&paths);
    if (!paths.has_project_dir) {
        mkdir(paths.project_dir, 0755);
    }
    char path[1024];
    if (!paths_join(path, sizeof(path), paths.project_dir, "config.ini")) {
        editor_set_message(ed, true, "Config path is too long");
        return;
    }
    if (!editor_open_path(ed, path)) {
        editor_set_message(ed, true, locale_tr("msg.open_error", "Error: could not open %s"), path);
        return;
    }
    ed->focus = FOCUS_EDITOR;
}

static void open_user_config(editor_t *ed) {
    yalte_paths_t paths;
    paths_init(&paths);
    char path[1024];
    if (!paths_user_state_file(&paths, "", "config.ini", true,
                               path, sizeof(path))) {
        editor_set_message(ed, true, "Could not create user config path");
        return;
    }
    if (!editor_open_path(ed, path)) {
        editor_set_message(ed, true, locale_tr("msg.open_error", "Error: could not open %s"), path);
        return;
    }
    ed->focus = FOCUS_EDITOR;
}

static void open_config_editor(editor_t *ed) {
    ed->config_editor_open = true;
    ed->config_editor_sel = 0;
    ed->config_editor_scroll = 0;
    yalte_paths_t cpaths;
    paths_init(&cpaths);
    char pc[1024];
    ed->config_editor_project = cpaths.has_project_dir &&
        paths_join(pc, sizeof(pc), cpaths.project_dir, "config.ini") &&
        access(pc, F_OK) == 0;
    ed->help_visible = false;
    ed->focus = FOCUS_EDITOR;
    if (ed->quick_open) {
        close_quick_open(ed);
    }
    cancel_prompt(ed);
}

static void save_ui_config(editor_t *ed, bool project) {
    yalte_paths_t paths;
    paths_init(&paths);
    char path[1024];
    if (project) {
        if (!paths.has_project_dir) {
            mkdir(paths.project_dir, 0755);
        }
        if (!paths_join(path, sizeof(path), paths.project_dir, "config.ini")) {
            editor_set_message(ed, true, "Config path is too long");
            return;
        }
    } else if (!paths_user_state_file(&paths, "", "config.ini", true,
                                      path, sizeof(path))) {
        editor_set_message(ed, true, "Could not create user config path");
        return;
    }
    if (config_save(&ed->config, path)) {
        ed->config_watch_mtime = config_latest_mtime();
        editor_set_message(ed, false, "%s: %s", locale_tr("msg.config_saved", "Config saved"), path);
    } else {
        editor_set_message(ed, true, "Error: could not save %s", path);
    }
}

static void project_root_path(char *out, size_t cap) {
    yalte_paths_t paths;
    paths_init(&paths);
    if (paths.has_project_dir) {
        snprintf(out, cap, "%s", paths.project_dir);
        size_t len = strlen(out);
        if (len > 6 && strcmp(out + len - 6, "/.yalte") == 0) {
            out[len - 6] = '\0';
        }
        if (out[0] == '\0') snprintf(out, cap, "/");
        return;
    }
    if (getcwd(out, cap) == NULL) snprintf(out, cap, ".");
}

static void close_workflow_overlay(editor_t *ed) {
    ed->wf_overlay_open = false;
    ed->wf_overlay_sel = 0;
    ed->wf_overlay_scroll = 0;
}

static void bookmark_save(editor_t *ed) {
    yalte_paths_t paths;
    paths_init(&paths);
    char bpath[1024];
    if (!paths_user_state_file(&paths, "", "bookmarks.ini", true,
                               bpath, sizeof(bpath))) return;
    FILE *bf = fopen(bpath, "w");
    if (bf == NULL) return;
    for (size_t i = 0; i < ed->bookmark_count; i++) {
        fprintf(bf, "%s\t%d\t%d\n", ed->bookmarks[i].path,
                ed->bookmarks[i].line, ed->bookmarks[i].col);
    }
    fclose(bf);
}

static void bookmarks_load(editor_t *ed) {
    yalte_paths_t paths;
    paths_init(&paths);
    char bpath[1024];
    if (!paths_user_state_file(&paths, "", "bookmarks.ini", false,
                               bpath, sizeof(bpath))) return;
    FILE *bf = fopen(bpath, "r");
    if (bf == NULL) return;
    char line[1200];
    while (fgets(line, sizeof(line), bf) != NULL && ed->bookmark_count < 64) {
        char *t1 = strchr(line, '\t');
        if (t1 == NULL) continue;
        *t1 = '\0';
        char *t2 = strchr(t1 + 1, '\t');
        if (t2 == NULL) continue;
        *t2 = '\0';
        int ln = atoi(t1 + 1);
        int col = atoi(t2 + 1);
        if (line[0] == '\0' || ln < 0 || col < 0) continue;
        jump_pos_t *b = &ed->bookmarks[ed->bookmark_count++];
        size_t plen = strlen(line);
        if (plen >= sizeof(b->path)) plen = sizeof(b->path) - 1;
        memcpy(b->path, line, plen);
        b->path[plen] = '\0';
        b->line = ln;
        b->col = col;
    }
    fclose(bf);
}

static void bookmark_toggle(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL || doc->path == NULL) {
        editor_set_message(ed, true, "Bookmarks require a file on disk");
        return;
    }
    int line = doc->buf.cursor.line;
    int col = doc->buf.cursor.pos;
    for (size_t i = 0; i < ed->bookmark_count; i++) {
        if (strcmp(ed->bookmarks[i].path, doc->path) == 0 &&
            ed->bookmarks[i].line == line) {
            memmove(&ed->bookmarks[i], &ed->bookmarks[i + 1],
                    (ed->bookmark_count - i - 1) * sizeof(jump_pos_t));
            ed->bookmark_count--;
            bookmark_save(ed);
            editor_set_message(ed, false, locale_tr("msg.bookmark_removed", "Bookmark removed"));
            return;
        }
    }
    if (ed->bookmark_count >= 64) {
        editor_set_message(ed, true, "Bookmark limit reached (64)");
        return;
    }
    jump_pos_t *b = &ed->bookmarks[ed->bookmark_count++];
    snprintf(b->path, sizeof(b->path), "%s", doc->path);
    b->line = line;
    b->col = col;
    bookmark_save(ed);
    editor_set_message(ed, false, locale_tr("msg.bookmark_added", "Bookmark added at line %d"), line + 1);
}

static void open_bookmarks_overlay(editor_t *ed) {
    if (ed->bookmark_count == 0) {
        editor_set_message(ed, false, locale_tr("msg.no_bookmarks", "No bookmarks"));
        return;
    }
    if (ed->lsp != NULL) lsp_popup_close(ed->lsp);
    ed->wf_overlay_open = true;
    ed->wf_overlay_kind = 5;
    ed->wf_overlay_sel = 0;
    ed->wf_overlay_scroll = 0;
}

static void jump_record(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL || doc->path == NULL) return;
    if (ed->jump_count >= 64) {
        memmove(&ed->jumplist[0], &ed->jumplist[1],
                63 * sizeof(jump_pos_t));
        ed->jump_count = 63;
    }
    jump_pos_t *j = &ed->jumplist[ed->jump_count++];
    snprintf(j->path, sizeof(j->path), "%s", doc->path);
    j->line = doc->buf.cursor.line;
    j->col = doc->buf.cursor.pos;
}

static void open_jumps_overlay(editor_t *ed) {
    if (ed->jump_count == 0) {
        editor_set_message(ed, false, locale_tr("msg.jump_empty", "Jump list is empty"));
        return;
    }
    if (ed->lsp != NULL) lsp_popup_close(ed->lsp);
    ed->wf_overlay_open = true;
    ed->wf_overlay_kind = 6;
    ed->wf_overlay_sel = (int)ed->jump_count - 1;
    ed->wf_overlay_scroll = 0;
}

static void open_shortcuts_overlay(editor_t *ed) {
    if (ed->lsp != NULL) lsp_popup_close(ed->lsp);
    ed->wf_overlay_open = true;
    ed->wf_overlay_kind = 7;
    ed->wf_overlay_sel = 0;
    ed->wf_overlay_scroll = 0;
}

static void autosave_dirty(editor_t *ed) {
    int saved = 0;
    for (size_t i = 0; i < ed->doc_count; i++) {
        document_t *doc = &ed->docs[i];
        if (doc->path != NULL && !doc->read_only &&
            document_is_dirty(doc) && document_write(doc)) {
            if (ed->lsp != NULL) lsp_notify_save(ed->lsp, doc);
            saved++;
        }
    }
    ed->autosave_dirty_since = 0;
    if (saved > 0) {
        editor_set_message(ed, false, locale_tr("msg.autosaved", "Auto-saved %d file%s"), saved,
                           saved == 1 ? "" : "s");
    }
}

static time_t config_latest_mtime(void) {
    yalte_paths_t paths;
    paths_init(&paths);
    char candidates[6][1024];
    int count = 0;
    const char *envp = getenv("YALTE_CONFIG");
    if (envp != NULL && *envp != '\0') {
        snprintf(candidates[count++], 1024, "%s", envp);
    }
    char p[1024];
    if (paths_join(p, sizeof(p), paths.project_dir, "config.ini"))
        snprintf(candidates[count++], 1024, "%s", p);
    if (paths_join(p, sizeof(p), paths.user_dir, "config.ini"))
        snprintf(candidates[count++], 1024, "%s", p);
    const char *home = getenv("HOME");
    if (home != NULL && *home != '\0' &&
        paths_join(p, sizeof(p), home, ".yalte/config.ini"))
        snprintf(candidates[count++], 1024, "%s", p);
    snprintf(candidates[count++], 1024, "yalte.ini");
    time_t latest = 0;
    for (int i = 0; i < count; i++) {
        struct stat st;
        if (stat(candidates[i], &st) == 0 && st.st_mtime > latest) {
            latest = st.st_mtime;
        }
    }
    return latest;
}

static void config_watch_poll(editor_t *ed) {
    time_t now = time(NULL);
    if (now == ed->config_watch_last_check) return;
    ed->config_watch_last_check = now;
    if (ed->config_watch_mtime == 0) {
        ed->config_watch_mtime = config_latest_mtime();
        return;
    }
    time_t m = config_latest_mtime();
    if (m != 0 && m != ed->config_watch_mtime) {
        ed->config_watch_mtime = m;
        config_load(&ed->config);
        locale_set(ed->config.locale);
        keymap_init(&ed->config);
        ed->explorer.view = ed->config.explorer_view;
        terminal_set_mouse(ed->config.mouse);
        editor_set_message(ed, false, locale_tr("msg.config_auto_reloaded", "Config auto-reloaded"));
    }
}

static void apply_resource_limits(editor_t *ed) {
    size_t bytes = ed->config.memory_limit_mb > 0
        ? (size_t)ed->config.memory_limit_mb * 1024u * 1024u
        : 64u * 1024u * 1024u;
    undo_set_limits(ed->config.undo_limit > 0
                        ? (size_t)ed->config.undo_limit : 0,
                    bytes);
    syntax_set_lazy_threshold(ed->config.syntax_lazy_lines > 0
                                  ? (size_t)ed->config.syntax_lazy_lines : 5000);
}

static void editor_apply_large_file_mode(editor_t *ed, document_t *doc) {
    if (doc == NULL || ed->config.large_file_mode == LARGE_FILE_OFF) return;
    bool large = doc->buf.line_count > (size_t)ed->config.large_file_lines;
    if (!large && doc->path != NULL) {
        struct stat st;
        if (stat(doc->path, &st) == 0 &&
            (size_t)st.st_size > (size_t)ed->config.large_file_mb * 1024u * 1024u) {
            large = true;
        }
    }
    if (!large) return;
    doc->large_file = true;
    if (ed->config.large_file_mode == LARGE_FILE_READONLY) {
        doc->read_only = true;
    } else {
        doc->syntax_enabled = false;
        highlight_layer_clear(&doc->syntax);
        syntax_free_cache(doc);
        doc->highlights_dirty = false;
    }
}

static void project_index_start(editor_t *ed) {
    if (ed->project_index_fd >= 0 || ed->project_index_ready) return;
    int fds[2];
    if (pipe(fds) != 0) return;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return;
    }
    if (pid == 0) {
        close(fds[0]);
        quick_list_t list;
        quick_list_init(&list);
        quick_scan_dir(&list, ".");
        FILE *out = fdopen(fds[1], "w");
        if (out != NULL) {
            for (size_t i = 0; i < list.count; i++) {
                fprintf(out, "%s\n", list.paths[i]);
            }
            fclose(out);
        } else {
            close(fds[1]);
        }
        quick_list_free(&list);
        _exit(0);
    }
    close(fds[1]);
    int flags = fcntl(fds[0], F_GETFL, 0);
    if (flags >= 0) fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
    ed->project_index_fd = fds[0];
    ed->project_index_pid = (int)pid;
    ed->project_index_line_len = 0;
}

static void project_index_poll(editor_t *ed) {
    if (ed->project_index_fd < 0) return;
    char buf[4096];
    for (;;) {
        ssize_t n = read(ed->project_index_fd, buf, sizeof(buf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                char c = buf[i];
                if (c == '\n') {
                    ed->project_index_line[ed->project_index_line_len] = '\0';
                    if (ed->project_index_line_len > 0) {
                        quick_list_add_path(&ed->project_index,
                                            ed->project_index_line);
                    }
                    ed->project_index_line_len = 0;
                } else if (c != '\r' &&
                           ed->project_index_line_len + 1 <
                               sizeof(ed->project_index_line)) {
                    ed->project_index_line[ed->project_index_line_len++] = c;
                }
            }
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n < 0 && errno == EINTR) continue;
        close(ed->project_index_fd);
        ed->project_index_fd = -1;
        if (ed->project_index_pid > 0) {
            waitpid(ed->project_index_pid, NULL, WNOHANG);
            ed->project_index_pid = -1;
        }
        ed->project_index_ready = true;
        break;
    }
}

static void run_project_search(editor_t *ed, const char *pattern) {
    char root[1024];
    project_root_path(root, sizeof(root));
    snprintf(ed->wf_find_pattern, sizeof(ed->wf_find_pattern), "%s", pattern);
    size_t count = wf_search_project(root, pattern, ed->config.ignore_case,
                                     &ed->wf_results, 500);
    if (count == 0) {
        close_workflow_overlay(ed);
        editor_set_message(ed, false, locale_tr("msg.no_matches", "No matches for: %s"), pattern);
        return;
    }
    if (ed->lsp != NULL) lsp_popup_close(ed->lsp);
    ed->wf_overlay_open = true;
    ed->wf_overlay_kind = 0;
    ed->wf_overlay_sel = 0;
    ed->wf_overlay_scroll = 0;
    editor_set_message(ed, false, "%zu match%s for %s", count,
                       count == 1 ? "" : "es", pattern);
}

static void run_project_replace(editor_t *ed, const char *old_text,
                                const char *new_text) {
    char root[1024];
    project_root_path(root, sizeof(root));
    int files = 0, skipped = 0, errors = 0;
    size_t total = wf_replace_project(ed, root, old_text, new_text,
                                      ed->config.ignore_case, &files,
                                      &skipped, &errors);
    editor_set_message(ed, errors > 0 && total == 0, 
                       "Replaced %zu occurrence%s in %d file%s%s%s",
                       total, total == 1 ? "" : "s",
                       files, files == 1 ? "" : "s",
                       skipped > 0 ? " (dirty tabs skipped)" : "",
                       errors > 0 ? " (some errors)" : "");
}

static bool text_contains_ci(const char *haystack, const char *needle) {
    if (needle == NULL || *needle == '\0') return true;
    if (haystack == NULL) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p != '\0'; p++) {
        size_t i = 0;
        while (i < nlen && p[i] != '\0' &&
               tolower((unsigned char)p[i]) ==
                   tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static void palette_refresh(editor_t *ed) {
    ed->palette_query[ed->palette_query_len] = '\0';
    ed->palette_count = 0;
    for (size_t i = 0; i < action_count(); i++) {
        const action_def_t *def = action_at(i + 1);
        if (def == NULL || def->id == ACT_NONE) continue;
        if (text_contains_ci(def->label, ed->palette_query) ||
            text_contains_ci(def->name, ed->palette_query) ||
            text_contains_ci(def->description, ed->palette_query)) {
            if (ed->palette_count < (int)ACT_COUNT) {
                ed->palette_items[ed->palette_count++] = def->id;
            }
        }
    }
    if (ed->wf_overlay_sel >= ed->palette_count) {
        ed->wf_overlay_sel = ed->palette_count > 0 ? ed->palette_count - 1 : 0;
    }
    if (ed->wf_overlay_sel < 0) ed->wf_overlay_sel = 0;
}

static void open_command_palette(editor_t *ed) {
    if (ed->lsp != NULL) lsp_popup_close(ed->lsp);
    ed->palette_query[0] = '\0';
    ed->palette_query_len = 0;
    ed->palette_count = 0;
    ed->wf_overlay_open = true;
    ed->wf_overlay_kind = 4;
    ed->wf_overlay_sel = 0;
    ed->wf_overlay_scroll = 0;
    palette_refresh(ed);
}

static void open_recent_overlay(editor_t *ed) {
    if (ed->wf_recent.count == 0) {
        editor_set_message(ed, false, locale_tr("msg.no_recent", "No recent files"));
        return;
    }
    if (ed->lsp != NULL) lsp_popup_close(ed->lsp);
    ed->wf_overlay_open = true;
    ed->wf_overlay_kind = 1;
    ed->wf_overlay_sel = 0;
    ed->wf_overlay_scroll = 0;
}

static void run_config_command(editor_t *ed, const char *arg) {
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", arg);
    char *sub = trim_in_place(buf);
    if (strcmp(sub, "paths") == 0) {
        show_config_paths(ed);
        return;
    }
    if (strcmp(sub, "reload") == 0 || *sub == '\0') {
        reload_editor_config(ed);
        return;
    }
    if (strcmp(sub, "edit") == 0 || strcmp(sub, "open") == 0 ||
        strcmp(sub, "edit project") == 0 || strcmp(sub, "project") == 0) {
        open_project_config(ed);
        return;
    }
    if (strcmp(sub, "edit user") == 0 || strcmp(sub, "user") == 0) {
        open_user_config(ed);
        return;
    }
    if (strcmp(sub, "ui") == 0 || strcmp(sub, "editor") == 0 ||
        strcmp(sub, "settings") == 0) {
        open_config_editor(ed);
        return;
    }
    editor_set_message(ed, true,
                       "Usage: :config paths|reload|edit [project|user]|ui");
}

static void run_lsp_command(editor_t *ed, const char *arg) {
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", arg);
    char *sub = trim_in_place(buf);
    document_t *doc = cur_doc(ed);
    if (*sub == '\0' || strcmp(sub, "toggle") == 0) {
        editor_do_action(ed, ACT_LSP_TOGGLE);
        return;
    }
    if (strcmp(sub, "on") == 0 || strcmp(sub, "enable") == 0) {
        ed->config.lsp_enabled = true;
        lsp_start(ed->lsp);
        return;
    }
    if (strcmp(sub, "off") == 0 || strcmp(sub, "disable") == 0) {
        ed->config.lsp_enabled = false;
        lsp_stop(ed->lsp);
        if (ed->lsp != NULL) lsp_popup_close(ed->lsp);
        editor_set_message(ed, false, locale_tr("msg.lsp_disabled", "LSP disabled"));
        return;
    }
    if (strcmp(sub, "start") == 0) {
        lsp_start(ed->lsp);
        return;
    }
    if (strcmp(sub, "stop") == 0) {
        lsp_stop(ed->lsp);
        editor_set_message(ed, false, locale_tr("msg.lsp_stopped", "LSP servers stopped"));
        return;
    }
    if (strcmp(sub, "restart") == 0) {
        lsp_restart(ed->lsp);
        return;
    }
    if (strcmp(sub, "status") == 0) {
        lsp_server_status(ed->lsp);
        return;
    }
    if (strcmp(sub, "completion") == 0) {
        lsp_request_completion(ed->lsp, doc);
        return;
    }
    if (strcmp(sub, "hover") == 0) {
        lsp_request_hover(ed->lsp, doc);
        return;
    }
    if (strcmp(sub, "definition") == 0) {
        lsp_request_definition(ed->lsp, doc, 1);
        return;
    }
    if (strcmp(sub, "declaration") == 0) {
        lsp_request_definition(ed->lsp, doc, 2);
        return;
    }
    if (strcmp(sub, "type-definition") == 0 || strcmp(sub, "typedefinition") == 0) {
        lsp_request_definition(ed->lsp, doc, 3);
        return;
    }
    if (strcmp(sub, "implementation") == 0) {
        lsp_request_definition(ed->lsp, doc, 4);
        return;
    }
    if (strcmp(sub, "references") == 0) {
        lsp_request_references(ed->lsp, doc);
        return;
    }
    if (strncmp(sub, "rename ", 7) == 0) {
        lsp_request_rename(ed->lsp, doc, trim_in_place(sub + 7));
        return;
    }
    if (strcmp(sub, "format") == 0) {
        lsp_request_format(ed->lsp, doc);
        return;
    }
    if (strcmp(sub, "code-actions") == 0 || strcmp(sub, "codeaction") == 0) {
        lsp_request_code_actions(ed->lsp, doc);
        return;
    }
    if (strcmp(sub, "document-symbols") == 0 || strcmp(sub, "symbols") == 0) {
        lsp_request_document_symbols(ed->lsp, doc);
        return;
    }
    if (strncmp(sub, "workspace-symbols", 17) == 0 ||
        strncmp(sub, "workspacesymbols", 16) == 0) {
        const char *query = strchr(sub, ' ');
        lsp_request_workspace_symbols(ed->lsp, query != NULL ? query + 1 : "");
        return;
    }
    if (strcmp(sub, "signature") == 0 || strcmp(sub, "signature-help") == 0) {
        lsp_request_signature(ed->lsp, doc);
        return;
    }
    if (strcmp(sub, "incoming-calls") == 0 || strcmp(sub, "incoming") == 0) {
        lsp_request_incoming_calls(ed->lsp, doc);
        return;
    }
    if (strcmp(sub, "outgoing-calls") == 0 || strcmp(sub, "outgoing") == 0) {
        lsp_request_outgoing_calls(ed->lsp, doc);
        return;
    }
    if (strcmp(sub, "semantic") == 0 || strcmp(sub, "semantic-tokens") == 0) {
        lsp_request_semantic_tokens(ed->lsp, doc);
        return;
    }
    editor_set_message(ed, true,
        "Usage: :lsp start|stop|restart|status|completion|hover|definition|"
        "declaration|type-definition|implementation|references|rename <name>|"
        "format|code-actions|document-symbols|workspace-symbols [q]|signature");
}

static int editor_byte_to_utf16_col(const char *text, size_t len,
                                     size_t byte_col) {
    if (byte_col > len) byte_col = len;
    size_t i = 0;
    int units = 0;
    while (i < byte_col) {
        unsigned char c = (unsigned char)text[i];
        int width = 1;
        if (c >= 0xF0) width = 4;
        else if (c >= 0xE0) width = 3;
        else if (c >= 0xC0) width = 2;
        if (i + (size_t)width > len) width = 1;
        unsigned int cp = c;
        if (width == 2) cp = ((c & 0x1F) << 6) | ((unsigned char)text[i + 1] & 0x3F);
        else if (width == 3) cp = ((c & 0x0F) << 12) | (((unsigned char)text[i + 1] & 0x3F) << 6) | ((unsigned char)text[i + 2] & 0x3F);
        else if (width == 4) cp = ((c & 0x07) << 18) | (((unsigned char)text[i + 1] & 0x3F) << 12) | (((unsigned char)text[i + 2] & 0x3F) << 6) | ((unsigned char)text[i + 3] & 0x3F);
        units += cp >= 0x10000 ? 2 : 1;
        i += (size_t)width;
    }
    return units;
}

static bool comment_syntax(language_id_t lang, const char **prefix,
                           const char **suffix) {
    switch (lang) {
        case YALTE_LANG_C: case YALTE_LANG_CPP: case YALTE_LANG_CSHARP:
        case YALTE_LANG_JAVA: case YALTE_LANG_JAVASCRIPT:
        case YALTE_LANG_TYPESCRIPT: case YALTE_LANG_GO:
        case YALTE_LANG_RUST: case YALTE_LANG_ZIG: case YALTE_LANG_DART:
        case YALTE_LANG_SWIFT: case YALTE_LANG_KOTLIN:
        case YALTE_LANG_SCALA: case YALTE_LANG_PHP:
            *prefix = "//"; *suffix = ""; return true;
        case YALTE_LANG_PYTHON: case YALTE_LANG_RUBY: case YALTE_LANG_PERL:
        case YALTE_LANG_SHELL: case YALTE_LANG_POWERSHELL:
        case YALTE_LANG_YAML: case YALTE_LANG_TOML: case YALTE_LANG_INI:
            *prefix = "#"; *suffix = ""; return true;
        case YALTE_LANG_LUA: case YALTE_LANG_SQL:
            *prefix = "--"; *suffix = ""; return true;
        case YALTE_LANG_CSS:
            *prefix = "/*"; *suffix = "*/"; return true;
        case YALTE_LANG_HTML: case YALTE_LANG_XML: case YALTE_LANG_MARKDOWN:
            *prefix = "<!--"; *suffix = "-->"; return true;
        default:
            return false;
    }
}

static void toggle_comment(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    const char *prefix = NULL, *suffix = NULL;
    if (!comment_syntax(doc->language, &prefix, &suffix)) {
        editor_set_message(ed, true, "No comment syntax for this language");
        return;
    }
    buffer_t *buf = &doc->buf;
    buffer_clamp_cursor(buf);
    int first = buf->cursor.line;
    int last = buf->cursor.line;
    if (ed->sel_active) {
        cursor_t a = ed->sel_anchor, b = buf->cursor;
        if (cursor_cmp(a, b) > 0) { cursor_t t = a; a = b; b = t; }
        first = a.line;
        last = b.line;
        if (b.line > a.line && b.pos == 0) last = b.line - 1;
    }
    if (first < 0) first = 0;
    if (last >= (int)buf->line_count) last = (int)buf->line_count - 1;
    size_t plen = strlen(prefix), slen = strlen(suffix);
    bool all_commented = true;
    bool any_nonblank = false;
    for (int li = first; li <= last; li++) {
        line_t *ln = buffer_line_at(buf, li);
        if (ln == NULL) continue;
        size_t p = 0;
        while (p < ln->len && (ln->text[p] == ' ' || ln->text[p] == '\t')) p++;
        if (p == ln->len) continue;
        any_nonblank = true;
        if (strncmp(ln->text + p, prefix, plen) != 0 ||
            (slen > 0 && (ln->len < slen + p ||
             strncmp(ln->text + ln->len - slen, suffix, slen) != 0))) {
            all_commented = false;
        }
    }
    if (!any_nonblank) return;
    undo_t *undo = &doc->undo;
    undo_begin_group(undo);
    for (int li = first; li <= last; li++) {
        line_t *ln = buffer_line_at(buf, li);
        if (ln == NULL) continue;
        size_t p = 0;
        while (p < ln->len && (ln->text[p] == ' ' || ln->text[p] == '\t')) p++;
        if (p == ln->len) continue;
        char *old = dup_line_text(ln);
        if (old == NULL) break;
        size_t old_len = ln->len;
        char *next = NULL;
        size_t next_len = 0;
        if (all_commented) {
            size_t begin = p + plen;
            if (begin < old_len && old[begin] == ' ') begin++;
            size_t end = old_len;
            if (slen > 0 && end >= p + slen &&
                strncmp(old + end - slen, suffix, slen) == 0) {
                end -= slen;
                if (end > begin && old[end - 1] == ' ') end--;
            }
            next_len = old_len - (begin - p) - (slen > 0 ? slen : 0);
            next = malloc(old_len + 1);
            if (next != NULL) {
                memcpy(next, old, p);
                memcpy(next + p, old + begin, end > begin ? end - begin : 0);
                next[p + (end > begin ? end - begin : 0)] = '\0';
                next_len = p + (end > begin ? end - begin : 0);
            }
        } else {
            next_len = old_len + plen + 1 + slen + (slen > 0 ? 1 : 0);
            next = malloc(next_len + 1);
            if (next != NULL) {
                memcpy(next, old, p);
                size_t at = p;
                memcpy(next + at, prefix, plen); at += plen;
                next[at++] = ' ';
                memcpy(next + at, old + p, old_len - p); at += old_len - p;
                if (slen > 0) {
                    next[at++] = ' ';
                    memcpy(next + at, suffix, slen); at += slen;
                }
                next[at] = '\0';
                next_len = at;
            }
        }
        if (next != NULL) {
            cursor_t before = { li, 0 };
            cursor_t after = { li, (int)next_len };
            buffer_set_line(buf, li, next, next_len);
            push_text_edit(ed, UNDO_LINE_SET, li, old, old_len,
                           next, next_len, before, after);
        }
        free(next);
        free(old);
    }
    undo_end_group(undo);
    clear_selection(ed);
    if (buf->cursor.line >= first && buf->cursor.line <= last) {
        line_t *ln = buffer_line_at(buf, buf->cursor.line);
        if (ln != NULL && (size_t)buf->cursor.pos > ln->len) {
            buf->cursor.pos = (int)ln->len;
        }
    }
    buffer_clamp_cursor(buf);
}

static void surround_selection(editor_t *ed, char open) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    char close = open == '[' ? ']' : open == '{' ? '}' : open == '(' ? ')' :
                 open == '<' ? '>' : open;
    if (open == ')' || open == ']' || open == '}') {
        close = open;
        open = open == ')' ? '(' : open == ']' ? '[' : '{';
    }
    buffer_t *buf = &doc->buf;
    buffer_clamp_cursor(buf);
    cursor_t a = buf->cursor, b = buf->cursor;
    if (ed->sel_active) {
        a = ed->sel_anchor;
        b = buf->cursor;
        if (cursor_cmp(a, b) > 0) { cursor_t t = a; a = b; b = t; }
    } else {
        line_t *ln = buffer_line_at(buf, buf->cursor.line);
        if (ln != NULL) {
            size_t p = (size_t)buf->cursor.pos;
            size_t start = p, end = p;
            while (start > 0 && (isalnum((unsigned char)ln->text[start - 1]) ||
                                 ln->text[start - 1] == '_')) start--;
            while (end < ln->len && (isalnum((unsigned char)ln->text[end]) ||
                                     ln->text[end] == '_')) end++;
            a = (cursor_t){buf->cursor.line, (int)start};
            b = (cursor_t){buf->cursor.line, (int)end};
        }
    }
    undo_t *undo = &doc->undo;
    undo_begin_group(undo);
    line_t *eline = buffer_line_at(buf, b.line);
    if (eline == NULL || (size_t)b.pos > eline->len) {
        undo_end_group(undo);
        return;
    }
    if (buffer_insert_char(buf, b.line, (size_t)b.pos, close)) {
        cursor_t before = b;
        cursor_t after = { b.line, b.pos + 1 };
        push_edit(ed, UNDO_INSERT, b.line, b.pos, close, before, after);
    }
    if (buffer_insert_char(buf, a.line, (size_t)a.pos, open)) {
        cursor_t before = a;
        cursor_t after = { a.line, a.pos + 1 };
        push_edit(ed, UNDO_INSERT, a.line, a.pos, open, before, after);
    }
    if (a.line == b.line) {
        buf->cursor = (cursor_t){ b.line, b.pos + 2 };
    } else {
        buf->cursor = (cursor_t){ b.line, b.pos + 1 };
    }
    buffer_clamp_cursor(buf);
    clear_selection(ed);
    undo_end_group(undo);
}

static void complete_word(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    buffer_t *buf = &doc->buf;
    buffer_clamp_cursor(buf);
    int line_idx = buf->cursor.line;
    int pos = buf->cursor.pos;
    line_t *cur = buffer_line_at(buf, line_idx);
    if (cur == NULL) return;
    size_t start = (size_t)pos;
    while (start > 0 && (isalnum((unsigned char)cur->text[start - 1]) ||
                         cur->text[start - 1] == '_')) start--;
    size_t plen = (size_t)pos - start;
    if (plen == 0) {
        editor_set_message(ed, false, "No word prefix before cursor");
        return;
    }
    char prefix[128];
    if (plen >= sizeof(prefix)) return;
    memcpy(prefix, cur->text + start, plen);
    prefix[plen] = '\0';
    const char *snippet = snippet_lookup(ed, doc->language, prefix);
    if (snippet != NULL) {
        ed->sel_anchor = (cursor_t){ line_idx, (int)start };
        buf->cursor = (cursor_t){ line_idx, pos };
        ed->sel_active = true;
        delete_selection_ops(ed);
        insert_snippet(ed, snippet);
        return;
    }
    char chosen[256] = "";
    for (line_t *ln = buf->head; ln != NULL; ln = ln->next) {
        size_t i = 0;
        while (i < ln->len) {
            if (isalnum((unsigned char)ln->text[i]) || ln->text[i] == '_') {
                size_t wstart = i;
                while (i < ln->len && (isalnum((unsigned char)ln->text[i]) ||
                                       ln->text[i] == '_')) i++;
                size_t wlen = i - wstart;
                if (wlen > plen && wlen < sizeof(chosen) &&
                    strncasecmp(ln->text + wstart, prefix, plen) == 0) {
                    memcpy(chosen, ln->text + wstart, wlen);
                    chosen[wlen] = '\0';
                    break;
                }
            } else {
                i++;
            }
        }
        if (chosen[0] != '\0') break;
    }
    if (chosen[0] == '\0') {
        editor_set_message(ed, false, "No word completion for %s", prefix);
        return;
    }
    lsp_text_edit_t edit = {
        .start = { .line = line_idx,
                   .character = editor_byte_to_utf16_col(cur->text, cur->len, start) },
        .end = { .line = line_idx,
                 .character = editor_byte_to_utf16_col(cur->text, cur->len, (size_t)pos) },
        .new_text = chosen,
    };
    editor_lsp_apply_completion(ed, &edit);
}

static void jump_matching_bracket(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    buffer_t *buf = &doc->buf;
    buffer_clamp_cursor(buf);
    int li = buf->cursor.line;
    int pos = buf->cursor.pos;
    line_t *ln = buffer_line_at(buf, li);
    if (ln == NULL) return;
    char target = 0;
    char bracket = 0;
    int scan_pos = -1;
    if ((size_t)pos < ln->len && strchr("()[]{}", ln->text[pos]) != NULL) {
        bracket = ln->text[pos];
        scan_pos = pos;
    } else if (pos > 0 && (size_t)(pos - 1) < ln->len &&
               strchr("()[]{}", ln->text[pos - 1]) != NULL) {
        bracket = ln->text[pos - 1];
        scan_pos = pos - 1;
    }
    if (bracket == 0) {
        for (size_t i = (size_t)pos; i < ln->len; i++) {
            if (strchr("()[]{}", ln->text[i]) != NULL) {
                bracket = ln->text[i];
                scan_pos = (int)i;
                break;
            }
        }
    }
    if (bracket == 0) {
        editor_set_message(ed, false, "No bracket on line");
        return;
    }
    switch (bracket) {
        case '(': target = ')'; break;
        case ')': target = '('; break;
        case '[': target = ']'; break;
        case ']': target = '['; break;
        case '{': target = '}'; break;
        case '}': target = '{'; break;
    }
    bool forward = bracket == '(' || bracket == '[' || bracket == '{';
    int depth = 0;
    int l = li;
    int p = scan_pos + (forward ? 1 : -1);
    for (;;) {
        line_t *line = buffer_line_at(buf, l);
        if (line == NULL) break;
        if (forward) {
            if (p >= (int)line->len) {
                l++;
                if ((size_t)l >= buf->line_count) break;
                p = 0;
                continue;
            }
        } else {
            if (p < 0) {
                l--;
                if (l < 0) break;
                line = buffer_line_at(buf, l);
                if (line == NULL) break;
                p = (int)line->len - 1;
                continue;
            }
        }
        char c = line->text[p];
        if (c == bracket) depth++;
        else if (c == target) {
            if (depth == 0) {
                buf->cursor.line = l;
                buf->cursor.pos = p;
                nav_reset_goal(ed);
                clear_selection(ed);
                return;
            }
            depth--;
        }
        p += forward ? 1 : -1;
    }
    editor_set_message(ed, false, "No matching bracket");
}

static bool regex_expand(const char *repl, const char *line, regmatch_t *m,
                         char **out, size_t *out_len, size_t *out_cap) {
    for (const char *p = repl; *p; p++) {
        char ch = *p;
        bool group = false;
        int idx = -1;
        if ((ch == '\\' || ch == '$') && p[1] >= '0' && p[1] <= '9') {
            group = true;
            idx = p[1] - '0';
            p++;
        } else if (ch == '&') {
            group = true;
            idx = 0;
        }
        if (group) {
            if (idx >= 0 && m[idx].rm_so >= 0) {
                size_t len = (size_t)(m[idx].rm_eo - m[idx].rm_so);
                while (*out_len + len + 1 > *out_cap) {
                    size_t next = *out_cap * 2 + 64;
                    char *grown = realloc(*out, next);
                    if (grown == NULL) return false;
                    *out = grown; *out_cap = next;
                }
                memcpy(*out + *out_len, line + m[idx].rm_so, len);
                *out_len += len;
            }
            continue;
        }
        if (*out_len + 2 > *out_cap) {
            size_t next = *out_cap * 2 + 64;
            char *grown = realloc(*out, next);
            if (grown == NULL) return false;
            *out = grown; *out_cap = next;
        }
        (*out)[(*out_len)++] = ch;
    }
    return true;
}

static void run_regex_replace_command(editor_t *ed, const char *cmd) {
    const char *p = cmd;
    bool all_lines = false;
    if (*p == '%') { all_lines = true; p++; }
    if (p[0] != 'r' || p[1] != 's' || p[2] != '/') return;
    p += 3;
    char pattern[PROMPT_CAP], replacement[PROMPT_CAP];
    bool closed = false;
    if (!replace_parse_part(&p, '/', pattern, sizeof(pattern), &closed)) {
        editor_set_message(ed, true, "Invalid regex pattern");
        return;
    }
    if (!replace_parse_part(&p, '/', replacement, sizeof(replacement), &closed)) {
        editor_set_message(ed, true, "Invalid replacement");
        return;
    }
    bool global = false;
    while (*p) {
        if (*p == 'g') global = true;
        p++;
    }
    regex_t re;
    int flags = REG_EXTENDED;
    if (ed->config.ignore_case) flags |= REG_ICASE;
    if (regcomp(&re, pattern, flags) != 0) {
        editor_set_message(ed, true, "Invalid regex: %s", pattern);
        return;
    }
    document_t *doc = cur_doc(ed);
    buffer_t *buf = ed->buf;
    if (doc == NULL || buf == NULL) {
        regfree(&re);
        return;
    }
    buffer_clamp_cursor(buf);
    int first = all_lines ? 0 : buf->cursor.line;
    int last = all_lines ? (int)buf->line_count - 1 : buf->cursor.line;
    cursor_t original = buf->cursor;
    undo_t *undo = &doc->undo;
    size_t total = 0;
    undo_begin_group(undo);
    for (int li = first; li <= last; li++) {
        line_t *ln = buffer_line_at(buf, li);
        if (ln == NULL) break;
        char *out = malloc(128);
        if (out == NULL) break;
        size_t out_len = 0, out_cap = 128;
        const char *text = ln->text;
        size_t len = ln->len;
        size_t offset = 0;
        size_t line_matches = 0;
        while (offset <= len) {
            regmatch_t m[10];
            int rc = regexec(&re, text + offset, 10, m, 0);
            if (rc != 0) break;
            size_t match_start = offset + (size_t)m[0].rm_so;
            size_t match_end = offset + (size_t)m[0].rm_eo;
            size_t prefix_len = match_start - offset;
            while (out_len + prefix_len + 1 > out_cap) {
                out_cap *= 2;
                char *grown = realloc(out, out_cap);
                if (grown == NULL) { free(out); out = NULL; break; }
                out = grown;
            }
            if (out == NULL) break;
            memcpy(out + out_len, text + offset, prefix_len);
            out_len += prefix_len;
            for (int i = 0; i < 10; i++) {
                if (m[i].rm_so >= 0) {
                    m[i].rm_so += (regoff_t)offset;
                    m[i].rm_eo += (regoff_t)offset;
                }
            }
            if (!regex_expand(replacement, text, m, &out, &out_len, &out_cap)) {
                free(out); out = NULL; break;
            }
            line_matches++;
            offset = match_end;
            if (!global || m[0].rm_eo == m[0].rm_so) break;
        }
        if (out != NULL && line_matches > 0) {
            size_t tail = len - offset;
            while (out_len + tail + 1 > out_cap) {
                out_cap *= 2;
                char *grown = realloc(out, out_cap);
                if (grown == NULL) { free(out); out = NULL; break; }
                out = grown;
            }
            if (out != NULL) {
                memcpy(out + out_len, text + offset, tail);
                out_len += tail;
                out[out_len] = '\0';
                char *old = dup_line_text(ln);
                size_t old_len = ln->len;
                cursor_t before = { li, 0 };
                cursor_t after = { li, (int)out_len };
                if (old != NULL && buffer_set_line(buf, li, out, out_len)) {
                    push_text_edit(ed, UNDO_LINE_SET, li, old, old_len,
                                   out, out_len, before, after);
                }
                free(old);
                total += line_matches;
            }
        }
        free(out);
    }
    undo_end_group(undo);
    regfree(&re);
    if (total == 0) {
        editor_set_message(ed, true, "Pattern not found: %s", pattern);
    } else {
        buf->cursor = original;
        buffer_clamp_cursor(buf);
        after_change(ed);
        editor_set_message(ed, false, "Replaced %zu occurrence%s",
                           total, total == 1 ? "" : "s");
    }
}

static void snippet_def_free(snippet_def_t *def) {
    free(def->language);
    free(def->name);
    free(def->body);
    memset(def, 0, sizeof(*def));
}

static void snippets_free_all(editor_t *ed) {
    for (size_t i = 0; i < ed->snippet_count; i++) {
        snippet_def_free(&ed->snippets[i]);
    }
    ed->snippet_count = 0;
}

static void snippet_store(editor_t *ed, const char *language,
                          const char *name, const char *body) {
    if (ed->snippet_count == SNIPPET_MAX) return;
    for (size_t i = 0; i < ed->snippet_count; i++) {
        if (strcasecmp(ed->snippets[i].language, language) == 0 &&
            strcasecmp(ed->snippets[i].name, name) == 0) {
            size_t blen = strlen(body);
            while (blen > 0 && (body[blen - 1] == '\n' || body[blen - 1] == '\r')) {
                blen--;
            }
            char *clean = malloc(blen + 1);
            if (clean == NULL) return;
            memcpy(clean, body, blen);
            clean[blen] = '\0';
            free(ed->snippets[i].body);
            ed->snippets[i].body = clean;
            return;
        }
    }
    size_t blen = strlen(body);
    while (blen > 0 && (body[blen - 1] == '\n' || body[blen - 1] == '\r')) {
        blen--;
    }
    char *clean = malloc(blen + 1);
    if (clean == NULL) return;
    memcpy(clean, body, blen);
    clean[blen] = '\0';
    snippet_def_t *def = &ed->snippets[ed->snippet_count++];
    def->language = strdup(language);
    def->name = strdup(name);
    def->body = clean;
}

static void snippet_load_dir(editor_t *ed, const char *dir,
                             const char *default_lang, int depth) {
    if (depth > 2) return;
    DIR *d = opendir(dir);
    if (d == NULL) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char path[2048];
        if (snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name) >=
            (int)sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            snippet_load_dir(ed, path, ent->d_name, depth + 1);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        FILE *f = fopen(path, "r");
        if (f == NULL) continue;
        if (fseek(f, 0, SEEK_END) != 0) { fclose(f); continue; }
        long size = ftell(f);
        if (size <= 0 || size > 65536) { fclose(f); continue; }
        rewind(f);
        char *data = malloc((size_t)size + 1);
        if (data == NULL) { fclose(f); continue; }
        size_t got = fread(data, 1, (size_t)size, f);
        fclose(f);
        data[got] = '\0';
        if (default_lang != NULL && *default_lang != '\0') {
            char name[256];
            snprintf(name, sizeof(name), "%s", ent->d_name);
            char *dot = strrchr(name, '.');
            if (dot != NULL && strcmp(dot, ".snippet") == 0) *dot = '\0';
            snippet_store(ed, default_lang, name, data);
            free(data);
            continue;
        }
        char *nl = strchr(data, '\n');
        if (nl == NULL) { free(data); continue; }
        *nl = '\0';
        char *header = data;
        while (*header == ' ' || *header == '\t') header++;
        char *lang = header;
        char *space = header;
        while (*space && *space != ' ' && *space != '\t') space++;
        if (*space == '\0') { free(data); continue; }
        *space++ = '\0';
        while (*space == ' ' || *space == '\t') space++;
        char *name = space;
        char *end = name + strlen(name);
        while (end > name && (end[-1] == ' ' || end[-1] == '\t' ||
                              end[-1] == '\r')) *--end = '\0';
        if (*lang == '\0' || *name == '\0') { free(data); continue; }
        snippet_store(ed, lang, name, nl + 1);
        free(data);
    }
    closedir(d);
}

static void snippets_load(editor_t *ed) {
    snippets_free_all(ed);
    yalte_paths_t paths;
    paths_init(&paths);
    char dir[1024];
    char exe_path[1024];
    ssize_t exe_len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
    if (exe_len > 0) {
        exe_path[exe_len] = '\0';
        char *slash = strrchr(exe_path, '/');
        if (slash != NULL) {
            *slash = '\0';
            if (snprintf(dir, sizeof(dir), "%s/snippets", exe_path) <
                (int)sizeof(dir)) {
                snippet_load_dir(ed, dir, NULL, 0);
            }
        }
    }
    if (paths_join(dir, sizeof(dir), paths.user_dir, "snippets")) {
        snippet_load_dir(ed, dir, NULL, 0);
    }
    if (paths.has_project_dir &&
        paths_join(dir, sizeof(dir), paths.project_dir, "snippets")) {
        snippet_load_dir(ed, dir, NULL, 0);
    }
}

static const char *snippet_loaded_lookup(editor_t *ed, language_id_t lang,
                                         const char *trigger) {
    const char *lsp = language_lsp_id(lang);
    const char *name = language_name(lang);
    for (size_t i = ed->snippet_count; i > 0; i--) {
        snippet_def_t *def = &ed->snippets[i - 1];
        if (strcasecmp(def->name, trigger) != 0) continue;
        if (strcasecmp(def->language, "all") == 0 ||
            strcasecmp(def->language, lsp) == 0 ||
            strcasecmp(def->language, name) == 0) {
            return def->body;
        }
    }
    return NULL;
}

static const char *snippet_builtin_lookup(language_id_t lang, const char *trigger) {
    if (strcmp(trigger, "for") == 0) {
        if (lang == YALTE_LANG_PYTHON)
            return "for item in items:\n    $0pass";
        if (lang == YALTE_LANG_RUST)
            return "for item in items {\n    $0\n}";
        return "for (int i = 0; i < n; i++) {\n    $0\n}";
    }
    if (strcmp(trigger, "if") == 0) {
        if (lang == YALTE_LANG_PYTHON) return "if condition:\n    $0";
        return "if (condition) {\n    $0\n}";
    }
    if (strcmp(trigger, "func") == 0 || strcmp(trigger, "fn") == 0 ||
        strcmp(trigger, "def") == 0) {
        if (lang == YALTE_LANG_PYTHON) return "def name(args):\n    $0";
        if (lang == YALTE_LANG_RUST) return "fn name() {\n    $0\n}";
        if (lang == YALTE_LANG_GO) return "func name() {\n    $0\n}";
        return "void name(void) {\n    $0\n}";
    }
    if (strcmp(trigger, "class") == 0) {
        if (lang == YALTE_LANG_PYTHON)
            return "class Name:\n    def __init__(self):\n        $0";
        if (lang == YALTE_LANG_RUST)
            return "struct Name {\n    $0\n}";
        return "class Name {\npublic:\n    $0\n};";
    }
    if (strcmp(trigger, "main") == 0) {
        if (lang == YALTE_LANG_PYTHON) return "if __name__ == \"__main__\":\n    $0";
        if (lang == YALTE_LANG_GO) return "func main() {\n    $0\n}";
        return "int main(void) {\n    $0\n    return 0;\n}";
    }
    if (strcmp(trigger, "todo") == 0) return "TODO: $0";
    if (strcmp(trigger, "date") == 0) return "2026-12-17 $0";
    return NULL;
}

static const char *snippet_lookup(editor_t *ed, language_id_t lang,
                                   const char *trigger) {
    if (ed == NULL || trigger == NULL) return NULL;
    const char *owned = snippet_loaded_lookup(ed, lang, trigger);
    if (owned != NULL) return owned;
    return snippet_builtin_lookup(lang, trigger);
}

static void snippet_parse_append(char **buf, size_t *len, size_t *cap,
                                  const char *data, size_t n) {
    if (*len + n + 1 > *cap) {
        size_t next = *cap == 0 ? 128 : *cap * 2;
        while (next < *len + n + 1) next *= 2;
        char *grown = realloc(*buf, next);
        if (grown == NULL) return;
        *buf = grown;
        *cap = next;
    }
    memcpy(*buf + *len, data, n);
    *len += n;
    (*buf)[*len] = '\0';
}

static void insert_snippet(editor_t *ed, const char *snippet) {
    if (ed == NULL || snippet == NULL || ed->buf == NULL) return;
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    buffer_clamp_cursor(&doc->buf);
    cursor_t start = doc->buf.cursor;
    char *text = NULL;
    size_t text_len = 0, text_cap = 0;
    snippet_tabstop_t tabs[SNIPPET_TAB_MAX];
    int tab_count = 0;
    int cur_line = start.line;
    int cur_pos = start.pos;
    const char *p = snippet;
    while (*p) {
        if (*p == '\\' && p[1] != '\0') {
            char c = p[1];
            if (c == 'n') {
                snippet_parse_append(&text, &text_len, &text_cap, "\n", 1);
                cur_line++; cur_pos = 0; p += 2; continue;
            }
            if (c == 't') {
                snippet_parse_append(&text, &text_len, &text_cap, "\t", 1);
                cur_pos++; p += 2; continue;
            }
            if (c == '\\' || c == '$') {
                snippet_parse_append(&text, &text_len, &text_cap, &c, 1);
                cur_pos++; p += 2; continue;
            }
            snippet_parse_append(&text, &text_len, &text_cap, p, 1);
            p++;
            continue;
        }
        if (*p == '$' && (p[1] == '{' || isdigit((unsigned char)p[1]))) {
            const char *q = p + 1;
            int group = 0;
            bool brace = false;
            if (*q == '{') { brace = true; q++; }
            while (isdigit((unsigned char)*q)) {
                group = group * 10 + (*q - '0');
                q++;
            }
            if (group == 0 && !brace && p[1] != '0') {
                snippet_parse_append(&text, &text_len, &text_cap, p, 1);
                cur_pos++; p++;
                continue;
            }
            const char *default_start = q;
            const char *default_end = q;
            const char *after = q;
            if (brace && *q == ':') {
                default_start = q + 1;
                const char *r = default_start;
                while (*r && *r != '}') r++;
                default_end = r;
                after = *r == '}' ? r + 1 : r;
            } else if (brace && *q == '}') {
                after = q + 1;
            } else if (!brace) {
                after = q;
            } else {
                snippet_parse_append(&text, &text_len, &text_cap, p, 1);
                cur_pos++; p++;
                continue;
            }
            int tb_line = cur_line;
            int tb_start = cur_pos;
            if (default_end > default_start) {
                size_t dlen = (size_t)(default_end - default_start);
                snippet_parse_append(&text, &text_len, &text_cap,
                                     default_start, dlen);
                for (size_t di = 0; di < dlen; di++) {
                    if (default_start[di] == '\n') { cur_line++; cur_pos = 0; }
                    else cur_pos++;
                }
            }
            int tb_end = cur_pos;
            if (group > 0 && tab_count < SNIPPET_TAB_MAX) {
                bool exists = false;
                for (int ti = 0; ti < tab_count; ti++) {
                    if (tabs[ti].line == tb_line &&
                        tabs[ti].start == tb_start &&
                        tabs[ti].end == tb_end) exists = true;
                }
                if (!exists) {
                    tabs[tab_count++] = (snippet_tabstop_t){
                        tb_line, tb_start, tb_end };
                }
            } else if (group == 0) {
                if (tab_count < SNIPPET_TAB_MAX) {
                    tabs[tab_count++] = (snippet_tabstop_t){
                        tb_line, tb_start, tb_end };
                }
            }
            p = after;
            continue;
        }
        snippet_parse_append(&text, &text_len, &text_cap, p, 1);
        if (*p == '\n') { cur_line++; cur_pos = 0; }
        else cur_pos++;
        p++;
    }
    if (text == NULL) return;
    undo_t *undo = &doc->undo;
    undo_begin_group(undo);
    paste_text_into_buffer(ed, text, text_len);
    free(text);
    ed->snippet_session_active = tab_count > 0;
    ed->snippet_tab_count = tab_count;
    ed->snippet_tab_index = 0;
    for (int i = 0; i < tab_count; i++) {
        ed->snippet_tabs[i] = tabs[i];
    }
    if (tab_count > 0) {
        snippet_tabstop_t *t = &ed->snippet_tabs[0];
        line_t *ln = buffer_line_at(&doc->buf, t->line);
        if (ln != NULL) {
            if ((size_t)t->end > ln->len) t->end = (int)ln->len;
            if ((size_t)t->start > (size_t)t->end) t->start = t->end;
            ed->sel_anchor = (cursor_t){ t->line, t->start };
            doc->buf.cursor = (cursor_t){ t->line, t->end };
            ed->sel_active = t->end > t->start;
        }
    }
    buffer_clamp_cursor(&doc->buf);
    nav_reset_goal(ed);
    undo_end_group(undo);
}

static void start_snippet_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_SNIPPET;
    ed->hist_pos = -1;
    ed->comp_active = false;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
}

static void multi_cursor_add(editor_t *ed, int delta) {
    buffer_t *buf = ed->buf;
    if (buf == NULL) return;
    buffer_clamp_cursor(buf);
    if (ed->extra_cursor_count >= 32) {
        editor_set_message(ed, true, "Maximum cursors reached");
        return;
    }
    int line = buf->cursor.line + delta;
    if (line < 0 || (size_t)line >= buf->line_count) return;
    line_t *ln = buffer_line_at(buf, line);
    if (ln == NULL) return;
    int pos = buf->cursor.pos;
    if ((size_t)pos > ln->len) pos = (int)ln->len;
    for (size_t i = 0; i < ed->extra_cursor_count; i++) {
        if (ed->extra_cursors[i].line == line && ed->extra_cursors[i].pos == pos) {
            return;
        }
    }
    ed->extra_cursors[ed->extra_cursor_count++] = (cursor_t){ line, pos };
    editor_set_message(ed, false, "%zu cursors", ed->extra_cursor_count + 1);
}

static void multi_cursor_clear(editor_t *ed) {
    if (ed->extra_cursor_count > 0) {
        ed->extra_cursor_count = 0;
    }
}

static void multi_cursor_insert(editor_t *ed, char ch) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL || ed->extra_cursor_count == 0) return;
    buffer_t *buf = &doc->buf;
    cursor_t all[33];
    size_t count = 0;
    for (size_t i = 0; i < ed->extra_cursor_count; i++) {
        if (ed->extra_cursors[i].line >= 0 &&
            (size_t)ed->extra_cursors[i].line < buf->line_count) {
            all[count++] = ed->extra_cursors[i];
        }
    }
    all[count++] = buf->cursor;
    for (size_t i = 0; i < count; i++) {
        for (size_t j = i + 1; j < count; j++) {
            int cmp = cursor_cmp(all[i], all[j]);
            if (cmp < 0) { cursor_t t = all[i]; all[i] = all[j]; all[j] = t; }
        }
    }
    cursor_t active = buf->cursor;
    undo_t *undo = &doc->undo;
    undo_begin_group(undo);
    for (size_t i = 0; i < count; i++) {
        cursor_t c = all[i];
        line_t *ln = buffer_line_at(buf, c.line);
        if (ln == NULL) continue;
        if ((size_t)c.pos > ln->len) c.pos = (int)ln->len;
        if (!buffer_insert_char(buf, c.line, (size_t)c.pos, ch)) continue;
        cursor_t before = c;
        cursor_t after = { c.line, c.pos + 1 };
        push_edit(ed, UNDO_INSERT, c.line, c.pos, ch, before, after);
        if (c.line == active.line && c.pos >= active.pos) active.pos++;
        for (size_t k = 0; k < ed->extra_cursor_count; k++) {
            if (ed->extra_cursors[k].line == c.line &&
                ed->extra_cursors[k].pos >= c.pos) {
                ed->extra_cursors[k].pos++;
            }
        }
    }
    buf->cursor = active;
    buffer_clamp_cursor(buf);
    undo_end_group(undo);
}

static const config_task_t *task_find_config(const editor_t *ed,
                                             const char *name) {
    for (size_t i = 0; i < ed->config.task_count; i++) {
        if (strcasecmp(ed->config.tasks[i].name, name) == 0) {
            return &ed->config.tasks[i];
        }
    }
    return NULL;
}

static void shell_quote(const char *in, char *out, size_t cap) {
    size_t pos = 0;
    if (pos + 1 < cap) out[pos++] = '\'';
    for (const char *p = in != NULL ? in : ""; *p && pos + 5 < cap; p++) {
        if (*p == '\'') {
            memcpy(out + pos, "'\\''", 4);
            pos += 4;
        } else {
            out[pos++] = *p;
        }
    }
    if (pos + 1 < cap) out[pos++] = '\'';
    out[pos] = '\0';
}

static bool task_append_output(editor_t *ed, const char *data, size_t len) {
    if (ed->task_output_len + len + 1 > ed->task_output_cap) {
        size_t next = ed->task_output_cap == 0 ? 1024 : ed->task_output_cap;
        while (next < ed->task_output_len + len + 1) next *= 2;
        char *grown = realloc(ed->task_output, next);
        if (grown == NULL) return false;
        ed->task_output = grown;
        ed->task_output_cap = next;
    }
    memcpy(ed->task_output + ed->task_output_len, data, len);
    ed->task_output_len += len;
    ed->task_output[ed->task_output_len] = '\0';
    return true;
}

static void task_parse_errors(editor_t *ed) {
    wf_results_free(&ed->task_errors);
    if (ed->task_output == NULL) return;
    char *copy = strdup(ed->task_output);
    if (copy == NULL) return;
    char *save = NULL;
    for (char *line = strtok_r(copy, "\n", &save); line != NULL;
         line = strtok_r(NULL, "\n", &save)) {
        size_t len = strlen(line);
        if (len > 0 && line[len - 1] == '\r') line[len - 1] = '\0';
        char path[1024];
        int lno = 0, col = 0;
        char *rest = NULL;
        if (sscanf(line, "%1023[^:]:%d:%d:", path, &lno, &col) >= 2) {
            rest = strchr(line, ':');
            rest = rest != NULL ? strchr(rest + 1, ':') : NULL;
            if (rest != NULL) {
                rest = strchr(rest + 1, ':');
            }
        }
        if (rest == NULL || lno <= 0) continue;
        rest++;
        while (*rest == ' ') rest++;
        if (ed->task_errors.count == ed->task_errors.cap) {
            size_t next = ed->task_errors.cap == 0 ? 16 : ed->task_errors.cap * 2;
            wf_match_t *items = realloc(ed->task_errors.items,
                                        next * sizeof(*items));
            if (items == NULL) break;
            ed->task_errors.items = items;
            ed->task_errors.cap = next;
        }
        wf_match_t *m = &ed->task_errors.items[ed->task_errors.count++];
        memset(m, 0, sizeof(*m));
        m->path = strdup(path);
        m->line = lno - 1;
        m->column = col > 0 ? col - 1 : 0;
        m->text = strdup(rest);
    }
    free(copy);
}

static void task_finalize(editor_t *ed, int status) {
    if (WIFEXITED(status)) ed->task_exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) ed->task_exit_code = 128 + WTERMSIG(status);
    else ed->task_exit_code = 1;
    ed->task_running = false;
    ed->task_finished = true;
    task_parse_errors(ed);
    if (ed->task_exit_code == 0) {
        editor_set_message(ed, false, "Task %s finished", ed->task_name);
    } else {
        editor_set_message(ed, true, "Task %s failed (exit %d)%s%zu error%s",
                           ed->task_name, ed->task_exit_code,
                           ed->task_errors.count > 0 ? ", " : "",
                           ed->task_errors.count,
                           ed->task_errors.count == 1 ? "" : "s");
    }
}

static void editor_task_poll(editor_t *ed) {
    if (ed->task_fd >= 0) {
        char buf[4096];
        for (;;) {
            ssize_t n = read(ed->task_fd, buf, sizeof(buf));
            if (n > 0) {
                task_append_output(ed, buf, (size_t)n);
            } else if (n == 0) {
                close(ed->task_fd);
                ed->task_fd = -1;
                break;
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else {
                close(ed->task_fd);
                ed->task_fd = -1;
                break;
            }
        }
    }
    if (ed->task_running && ed->task_pid > 0) {
        int status = 0;
        pid_t r = waitpid(ed->task_pid, &status, WNOHANG);
        if (r == ed->task_pid) {
            ed->task_pid = -1;
            task_finalize(ed, status);
        }
    }
    if (!ed->task_running && ed->task_fd >= 0) {
        close(ed->task_fd);
        ed->task_fd = -1;
    }
}

static void task_stop(editor_t *ed) {
    if (ed->task_pid > 0) {
        kill(-ed->task_pid, SIGTERM);
        kill(ed->task_pid, SIGTERM);
        int status = 0;
        for (int i = 0; i < 50; i++) {
            pid_t r = waitpid(ed->task_pid, &status, WNOHANG);
            if (r == ed->task_pid || r < 0) break;
            struct timespec ts = { 0, 2000000 };
            nanosleep(&ts, NULL);
        }
        if (waitpid(ed->task_pid, &status, WNOHANG) == 0) {
            kill(-ed->task_pid, SIGKILL);
            kill(ed->task_pid, SIGKILL);
            waitpid(ed->task_pid, &status, 0);
        }
        ed->task_pid = -1;
    }
    if (ed->task_fd >= 0) {
        close(ed->task_fd);
        ed->task_fd = -1;
    }
    ed->task_running = false;
}

static bool task_start(editor_t *ed, const char *name, const char *command) {
    if (ed->config.auto_save != AUTO_SAVE_OFF) {
        autosave_dirty(ed);
    }
    if (command == NULL || *command == '\0') {
        editor_set_message(ed, true, "No task command configured");
        return false;
    }
    if (ed->task_running) task_stop(ed);
    wf_results_free(&ed->task_errors);
    ed->task_output_len = 0;
    if (ed->task_output != NULL) ed->task_output[0] = '\0';
    int fds[2];
    if (pipe(fds) != 0) {
        editor_set_message(ed, true, "Could not create task pipe");
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]); close(fds[1]);
        editor_set_message(ed, true, "Could not start task");
        return false;
    }
    if (pid == 0) {
        setpgid(0, 0);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
        close(fds[0]); close(fds[1]);
        execl("/bin/sh", "sh", "-c", command, (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    int flags = fcntl(fds[0], F_GETFL, 0);
    if (flags >= 0) fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
    ed->task_pid = pid;
    ed->task_fd = fds[0];
    ed->task_running = true;
    ed->task_finished = false;
    ed->task_exit_code = -1;
    snprintf(ed->task_name, sizeof(ed->task_name), "%s",
             name != NULL ? name : "task");
    ed->config.show_bottom_panel = true;
    ed->bottom_tab = 2;
    ed->focus = FOCUS_BOTTOM;
    editor_set_message(ed, false, "Running %s: %s", ed->task_name, command);
    return true;
}

static bool task_resolve_command(editor_t *ed, const char *name,
                                 char *out, size_t cap) {
    const config_task_t *cfg = task_find_config(ed, name);
    if (cfg != NULL) {
        snprintf(out, cap, "%s", cfg->command);
        return true;
    }
    if (strcmp(name, "build") == 0) {
        if (access("Makefile", F_OK) == 0 || access("makefile", F_OK) == 0) {
            snprintf(out, cap, "make");
            return true;
        }
        if (access("CMakeLists.txt", F_OK) == 0) {
            snprintf(out, cap, "cmake --build build");
            return true;
        }
        editor_set_message(ed, true,
                           "No build task configured (add task.build = ...)");
        return false;
    }
    if (strcmp(name, "test") == 0) {
        if (access("Makefile", F_OK) == 0 || access("makefile", F_OK) == 0) {
            snprintf(out, cap, "make test");
            return true;
        }
        editor_set_message(ed, true,
                           "No test task configured (add task.test = ...)");
        return false;
    }
    if (strcmp(name, "run") == 0) {
        document_t *doc = cur_doc(ed);
        if (doc == NULL || doc->path == NULL) {
            editor_set_message(ed, true,
                               "No run task configured (add task.run = ...)");
            return false;
        }
        const char *interp = NULL;
        switch (doc->language) {
            case YALTE_LANG_PYTHON: interp = "python3"; break;
            case YALTE_LANG_SHELL: interp = "sh"; break;
            case YALTE_LANG_JAVASCRIPT: interp = "node"; break;
            case YALTE_LANG_RUBY: interp = "ruby"; break;
            case YALTE_LANG_PERL: interp = "perl"; break;
            case YALTE_LANG_LUA: interp = "lua"; break;
            case YALTE_LANG_PHP: interp = "php"; break;
            case YALTE_LANG_POWERSHELL: interp = "pwsh"; break;
            default: break;
        }
        if (interp != NULL) {
            char quoted[1024];
            shell_quote(doc->path, quoted, sizeof(quoted));
            snprintf(out, cap, "%s %s", interp, quoted);
            return true;
        }
        editor_set_message(ed, true,
                           "No run task for this file (add task.run = ...)");
        return false;
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "Unknown task: %s",
             name != NULL ? name : "");
    editor_set_message(ed, true, "%s", msg);
    return false;
}

static void start_task_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_TASK;
    ed->hist_pos = -1;
    ed->comp_active = false;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
}

static void open_task_errors(editor_t *ed) {
    if (ed->task_errors.count == 0) {
        editor_set_message(ed, false, "No parsed task errors");
        return;
    }
    ed->wf_overlay_open = true;
    ed->wf_overlay_kind = 2;
    ed->wf_overlay_sel = 0;
    ed->wf_overlay_scroll = 0;
}

static void git_quote_arg(const char *in, char *out, size_t cap) {
    size_t pos = 0;
    if (pos + 1 < cap) out[pos++] = '\'';
    for (const char *p = in != NULL ? in : ""; *p && pos + 5 < cap; p++) {
        if (*p == '\'') { memcpy(out + pos, "'\\''", 4); pos += 4; }
        else out[pos++] = *p;
    }
    if (pos + 1 < cap) out[pos++] = '\'';
    out[pos] = '\0';
}

static void editor_git_refresh(editor_t *ed) {
    if (ed == NULL) return;
    document_t *doc = cur_doc(ed);
    const char *start = doc != NULL && doc->path != NULL ? doc->path : NULL;
    if (!git_refresh(&ed->git, start)) {
        editor_set_message(ed, false, "Not a git repository");
        return;
    }
    if (doc != NULL && doc->path != NULL) {
        git_load_diff_marks(&ed->git, doc->path, (int)doc->buf.line_count);
    }
}

static bool git_selected_path(editor_t *ed, char *out, size_t cap) {
    if (ed->focus == FOCUS_EXPLORER &&
        ed->explorer.view == EXPLORER_VIEW_GIT &&
        ed->explorer.git_selected >= 0 &&
        (size_t)ed->explorer.git_selected < ed->git.count) {
        git_entry_t *entry = &ed->git.entries[ed->explorer.git_selected];
        char rel[1024];
        snprintf(rel, sizeof(rel), "%s", entry->path);
        snprintf(out, cap, "%s/%s", ed->git.root, rel);
        return true;
    }
    document_t *doc = cur_doc(ed);
    if (doc != NULL && doc->path != NULL) {
        snprintf(out, cap, "%s", doc->path);
        return true;
    }
    return false;
}

static void git_refresh_after(editor_t *ed, const char *message) {
    document_t *doc = cur_doc(ed);
    git_refresh(&ed->git, doc != NULL && doc->path != NULL ? doc->path : NULL);
    if (doc != NULL && doc->path != NULL) {
        git_load_diff_marks(&ed->git, doc->path, (int)doc->buf.line_count);
    }
    editor_set_message(ed, false, "%s", message);
}

static void git_stage_path(editor_t *ed, const char *path, bool unstage) {
    if (!ed->git.in_repo) {
        editor_set_message(ed, true, "Not a git repository");
        return;
    }
    char quote[2048];
    git_quote_arg(path, quote, sizeof(quote));
    char args[2200];
    snprintf(args, sizeof(args), unstage ? "reset -q HEAD -- %s" : "add -- %s",
             quote);
    char out[4096];
    bool ok = false;
    git_run(&ed->git, args, out, sizeof(out), &ok);
    git_refresh_after(ed, ok ? (unstage ? "Unstaged" : "Staged") : "Git command failed");
}

static void git_stage_all(editor_t *ed, bool unstage) {
    if (!ed->git.in_repo) {
        editor_set_message(ed, true, "Not a git repository");
        return;
    }
    char out[4096];
    bool ok = false;
    if (unstage) {
        git_run(&ed->git, "reset -q", out, sizeof(out), &ok);
    } else {
        git_run(&ed->git, "add -A", out, sizeof(out), &ok);
    }
    git_refresh_after(ed, ok ? (unstage ? "Unstaged all" : "Staged all")
                             : "Git command failed");
}

static void git_commit_message(editor_t *ed, const char *msg) {
    if (!ed->git.in_repo) {
        editor_set_message(ed, true, "Not a git repository");
        return;
    }
    char quote[1024];
    git_quote_arg(msg, quote, sizeof(quote));
    char args[1200];
    snprintf(args, sizeof(args), "commit -m %s", quote);
    char out[8192];
    bool ok = false;
    git_run(&ed->git, args, out, sizeof(out), &ok);
    git_refresh_after(ed, ok ? "Committed" : "Commit failed");
}

static void start_git_commit_prompt(editor_t *ed) {
    ed->return_mode = base_return_mode(ed);
    ed->mode = MODE_GIT_COMMIT;
    ed->hist_pos = -1;
    ed->comp_active = false;
    ed->prompt_len = 0;
    ed->prompt[0] = '\0';
}

static void git_checkout_branch(editor_t *ed, const char *branch) {
    if (!ed->git.in_repo || branch == NULL || *branch == '\0') return;
    char quote[512];
    git_quote_arg(branch, quote, sizeof(quote));
    char args[600];
    snprintf(args, sizeof(args), "checkout %s", quote);
    char out[8192];
    bool ok = false;
    git_run(&ed->git, args, out, sizeof(out), &ok);
    git_refresh_after(ed, ok ? "Branch switched" : "Checkout failed");
}

static void git_open_branches(editor_t *ed) {
    if (!ed->git.in_repo) {
        editor_set_message(ed, true, "Not a git repository");
        return;
    }
    if (ed->git.branch_count == 0) git_refresh(&ed->git, NULL);
    if (ed->git.branch_count == 0) {
        editor_set_message(ed, false, "No branches found");
        return;
    }
    ed->wf_overlay_open = true;
    ed->wf_overlay_kind = 3;
    ed->wf_overlay_sel = 0;
    ed->wf_overlay_scroll = 0;
}

static void git_show_diff(editor_t *ed) {
    if (!ed->git.in_repo) {
        editor_set_message(ed, true, "Not a git repository");
        return;
    }
    char out[65536];
    bool ok = false;
    git_run(&ed->git, "diff --no-color", out, sizeof(out), &ok);
    ed->task_output_len = 0;
    task_append_output(ed, out, strlen(out));
    if (ed->task_output_len == 0) {
        task_append_output(ed, "(no unstaged diff)\n", 19);
    }
    ed->config.show_bottom_panel = true;
    ed->bottom_tab = 2;
    ed->focus = FOCUS_BOTTOM;
    editor_set_message(ed, false, "Git diff");
}

typedef struct {
    int start;
    int sep;
    int end;
} conflict_range_t;

static bool line_starts_with_text(const line_t *ln, const char *text,
                                  size_t len) {
    return ln != NULL && ln->len >= len &&
           memcmp(ln->text, text, len) == 0;
}

static int conflict_scan(const document_t *doc, int target,
                         conflict_range_t *out) {
    int found = 0;
    int start = -1, sep = -1;
    for (int li = 0; li < (int)doc->buf.line_count; li++) {
        line_t *ln = buffer_line_at((buffer_t *)&doc->buf, li);
        if (ln == NULL) continue;
        if (line_starts_with_text(ln, "<<<<<<<", 7)) {
            start = li;
            sep = -1;
        } else if (start >= 0 && line_starts_with_text(ln, "=======", 7) &&
                   ln->len == 7) {
            sep = li;
        } else if (start >= 0 && sep >= 0 &&
                   line_starts_with_text(ln, ">>>>>>>", 7)) {
            if (found == target && out != NULL) {
                out->start = start;
                out->sep = sep;
                out->end = li;
            }
            found++;
            start = -1;
            sep = -1;
        }
    }
    return found;
}

static void conflict_move_cursor(editor_t *ed, conflict_range_t *range) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL || range == NULL) return;
    doc->buf.cursor.line = range->start;
    doc->buf.cursor.pos = 0;
    buffer_clamp_cursor(&doc->buf);
    nav_reset_goal(ed);
    clear_selection(ed);
}

static void conflict_sync(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    conflict_range_t range;
    ed->conflict_total = conflict_scan(doc, 0, NULL);
    if (ed->conflict_total == 0) {
        ed->conflict_index = 0;
        ed->mode = ed->return_mode == MODE_INSERT ? MODE_INSERT : MODE_NORMAL;
        editor_set_message(ed, false, "All conflicts resolved");
        return;
    }
    if (ed->conflict_index >= ed->conflict_total) {
        ed->conflict_index = ed->conflict_total - 1;
    }
    if (ed->conflict_index < 0) ed->conflict_index = 0;
    if (conflict_scan(doc, ed->conflict_index, &range) > 0) {
        conflict_move_cursor(ed, &range);
    }
}

static void start_conflict_mode(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    int count = conflict_scan(doc, 0, NULL);
    if (count == 0) {
        editor_set_message(ed, false, "No merge conflicts in current file");
        return;
    }
    ed->return_mode = (ed->mode == MODE_INSERT || ed->mode == MODE_NORMAL)
        ? ed->mode : MODE_NORMAL;
    ed->mode = MODE_CONFLICT;
    ed->conflict_index = 0;
    ed->conflict_total = count;
    ed->focus = FOCUS_EDITOR;
    conflict_sync(ed);
}

static bool conflict_append_line(char **out, size_t *len, size_t *cap,
                                 const line_t *ln) {
    size_t need = ln->len + 1;
    if (*len + need + 1 > *cap) {
        size_t next = *cap == 0 ? 256 : *cap * 2;
        while (next < *len + need + 1) next *= 2;
        char *grown = realloc(*out, next);
        if (grown == NULL) return false;
        *out = grown;
        *cap = next;
    }
    if (ln->len > 0) {
        memcpy(*out + *len, ln->text, ln->len);
        *len += ln->len;
    }
    (*out)[(*len)++] = '\n';
    (*out)[*len] = '\0';
    return true;
}

static void conflict_apply_full_text(editor_t *ed, const char *new_text,
                                     size_t new_len) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    size_t old_len = 0;
    char *old_text = buffer_to_string(&doc->buf, &old_len);
    if (old_text == NULL) return;
    cursor_t saved = doc->buf.cursor;
    undo_t *undo = &doc->undo;
    undo_begin_group(undo);
    undo_op_t op = {
        .kind = UNDO_DOCUMENT,
        .line = 0,
        .pos = 0,
        .text = old_text,
        .text_len = old_len,
        .text2 = (char *)new_text,
        .text2_len = new_len,
        .before = saved,
        .after = saved,
    };
    undo_push(undo, &op);
    buffer_set_text(&doc->buf, new_text, new_len);
    document_mark_syntax_dirty(doc, 0);
    after_change(ed);
    undo_end_group(undo);
    free(old_text);
}

static void conflict_resolve(editor_t *ed, char choice) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    conflict_range_t range;
    if (conflict_scan(doc, ed->conflict_index, &range) <= 0) {
        conflict_sync(ed);
        return;
    }
    char *out = NULL;
    size_t len = 0, cap = 0;
    for (int li = 0; li < (int)doc->buf.line_count; li++) {
        if (li == range.start) {
            if (choice == 'o' || choice == 'b') {
                for (int k = range.start + 1; k < range.sep; k++) {
                    line_t *ln = buffer_line_at(&doc->buf, k);
                    if (ln != NULL) conflict_append_line(&out, &len, &cap, ln);
                }
            }
            if (choice == 't' || choice == 'b') {
                for (int k = range.sep + 1; k < range.end; k++) {
                    line_t *ln = buffer_line_at(&doc->buf, k);
                    if (ln != NULL) conflict_append_line(&out, &len, &cap, ln);
                }
            }
            li = range.end;
            continue;
        }
        line_t *ln = buffer_line_at(&doc->buf, li);
        if (ln != NULL) conflict_append_line(&out, &len, &cap, ln);
    }
    if (out == NULL) {
        out = calloc(1, 1);
        if (out == NULL) return;
    }
    conflict_apply_full_text(ed, out, len);
    free(out);
    if (ed->conflict_index >= conflict_scan(doc, 0, NULL) &&
        ed->conflict_index > 0) {
        ed->conflict_index--;
    }
    conflict_sync(ed);
    if (ed->mode == MODE_CONFLICT) {
        editor_set_message(ed, false, "Resolved conflict (%s)",
                           choice == 'o' ? "ours" :
                           choice == 't' ? "theirs" :
                           choice == 'b' ? "both" : "deleted");
    }
}

static void handle_conflict_key(editor_t *ed, int key) {
    if (key == '\x1b' || key == 'q') {
        ed->mode = ed->return_mode == MODE_INSERT ? MODE_INSERT : MODE_NORMAL;
        editor_set_message(ed, false, "Conflict mode closed");
        return;
    }
    if (key == 'o' || key == 't' || key == 'b' || key == 'x') {
        conflict_resolve(ed, (char)key);
        return;
    }
    if (key == 'n' || key == KEY_DOWN) {
        if (ed->conflict_index + 1 < ed->conflict_total) {
            ed->conflict_index++;
            conflict_sync(ed);
        }
        return;
    }
    if (key == 'p' || key == KEY_UP) {
        if (ed->conflict_index > 0) {
            ed->conflict_index--;
            conflict_sync(ed);
        }
        return;
    }
}

static void editor_terminal_show(editor_t *ed, bool force_new) {
    int rows = ed->ui_bottom_rows > 2 ? ed->ui_bottom_rows - 2 : 8;
    int cols = ed->ui_cols > 0 ? ed->ui_cols : 80;
    shellterm_t *active = shellterm_active(&ed->terms);
    if (force_new || active == NULL || !active->alive) {
        int slot = shellterm_spawn(&ed->terms, rows, cols);
        if (slot < 0) {
            editor_set_message(ed, true, "Could not start terminal session");
            return;
        }
    } else {
        shellterm_resize_active(&ed->terms, rows, cols);
    }
    ed->config.show_bottom_panel = true;
    ed->bottom_tab = 1;
    ed->focus = FOCUS_BOTTOM;
}

static void editor_terminal_focus(editor_t *ed) {
    if (shellterm_active(&ed->terms) == NULL) {
        editor_terminal_show(ed, false);
        return;
    }
    ed->config.show_bottom_panel = true;
    ed->bottom_tab = 1;
    ed->focus = FOCUS_BOTTOM;
}

static void terminal_run_text(editor_t *ed, const char *text, size_t len) {
    if (text == NULL || len == 0) return;
    shellterm_t *active = shellterm_active(&ed->terms);
    if (active == NULL || !active->alive) {
        editor_terminal_show(ed, false);
        active = shellterm_active(&ed->terms);
    }
    if (active == NULL) return;
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r')) len--;
    if (len == 0) return;
    shellterm_send(active, text, len);
    shellterm_send(active, "\r", 1);
}

static void terminal_run_selection(editor_t *ed) {
    if (!ed->sel_active) {
        editor_terminal_focus(ed);
        editor_set_message(ed, false, "No selection; terminal focused");
        return;
    }
    bool had_selection = false;
    copy_selection_internal(ed, &had_selection);
    if (ed->clipboard != NULL && ed->clipboard_len > 0) {
        terminal_run_text(ed, ed->clipboard, ed->clipboard_len);
        ed->config.show_bottom_panel = true;
        ed->bottom_tab = 1;
        editor_set_message(ed, false, "Sent selection to terminal");
    }
}

static void run_terminal_command(editor_t *ed, const char *arg) {
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", arg);
    char *sub = trim_in_place(buf);
    if (*sub == '\0') {
        editor_terminal_focus(ed);
        return;
    }
    if (strcmp(sub, "new") == 0) {
        editor_terminal_show(ed, true);
        editor_set_message(ed, false, "New terminal session");
        return;
    }
    if (strcmp(sub, "next") == 0 || strcmp(sub, "prev") == 0) {
        if (shellterm_active(&ed->terms) == NULL) {
            editor_terminal_show(ed, false);
        } else {
            shellterm_cycle(&ed->terms, strcmp(sub, "next") == 0 ? 1 : -1);
            editor_terminal_focus(ed);
        }
        editor_set_message(ed, false, "Terminal session switched");
        return;
    }
    if (strcmp(sub, "close") == 0) {
        shellterm_close_active(&ed->terms);
        if (shellterm_active(&ed->terms) == NULL) {
            ed->focus = FOCUS_EDITOR;
            editor_set_message(ed, false, "Terminal session closed");
        } else {
            editor_set_message(ed, false, "Terminal session closed");
        }
        return;
    }
    if (strcmp(sub, "run") == 0) {
        terminal_run_selection(ed);
        return;
    }
    if (strncmp(sub, "run ", 4) == 0) {
        const char *cmd = trim_in_place(sub + 4);
        if (*cmd != '\0') {
            terminal_run_text(ed, cmd, strlen(cmd));
            ed->config.show_bottom_panel = true;
            ed->bottom_tab = 1;
            editor_set_message(ed, false, "Sent to terminal");
        }
        return;
    }
    if (strcmp(sub, "send") == 0) {
        terminal_run_selection(ed);
        return;
    }
    if (strncmp(sub, "send ", 5) == 0) {
        const char *cmd = trim_in_place(sub + 5);
        if (*cmd != '\0') {
            terminal_run_text(ed, cmd, strlen(cmd));
            ed->config.show_bottom_panel = true;
            ed->bottom_tab = 1;
        }
        return;
    }
    terminal_run_text(ed, sub, strlen(sub));
    ed->config.show_bottom_panel = true;
    ed->bottom_tab = 1;
    editor_set_message(ed, false, "Sent to terminal");
}

static const config_tool_t *find_tool(const config_tool_t *tools,
                                      size_t count, language_id_t lang) {
    const char *name = language_lsp_id(lang);
    const char *alt = language_name(lang);
    for (size_t i = 0; i < count; i++) {
        const char *tl = tools[i].language;
        if (strcasecmp(tl, "default") == 0 || strcmp(tl, "*") == 0 ||
            strcasecmp(tl, name) == 0 || strcasecmp(tl, alt) == 0) {
            return &tools[i];
        }
    }
    return NULL;
}

static bool capture_command(const char *command, char **out, size_t *out_len,
                            int *exit_code) {
    *out = NULL;
    *out_len = 0;
    if (exit_code != NULL) *exit_code = -1;
    FILE *pipe = popen(command, "r");
    if (pipe == NULL) return false;
    char *buf = NULL;
    size_t len = 0, cap = 0;
    char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), pipe)) > 0) {
        if (len + n + 1 > cap) {
            size_t next = cap == 0 ? 4096 : cap * 2;
            while (next < len + n + 1) next *= 2;
            char *grown = realloc(buf, next);
            if (grown == NULL) { free(buf); pclose(pipe); return false; }
            buf = grown;
            cap = next;
        }
        memcpy(buf + len, chunk, n);
        len += n;
    }
    if (buf == NULL) { buf = calloc(1, 1); if (buf == NULL) { pclose(pipe); return false; } }
    buf[len] = '\0';
    int status = pclose(pipe);
    if (exit_code != NULL) {
        *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    *out = buf;
    *out_len = len;
    return true;
}

static void editor_format_document(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL || doc->path == NULL) {
        editor_set_message(ed, true, "Formatter requires a file on disk");
        return;
    }
    const config_tool_t *tool = find_tool(ed->config.formatters,
                                          ed->config.formatter_count,
                                          doc->language);
    if (tool == NULL) {
        if (ed->lsp != NULL && ed->config.lsp_enabled) {
            run_lsp_command(ed, "format");
        } else {
            editor_set_message(ed, true,
                "No formatter configured (add formatter.%s = command)",
                language_lsp_id(doc->language));
        }
        return;
    }
    char quoted[2048];
    shell_quote(doc->path, quoted, sizeof(quoted));
    char command[4096];
    snprintf(command, sizeof(command), "%s %s 2>/dev/null",
             tool->command, quoted);
    char *out = NULL;
    size_t out_len = 0;
    int exit_code = -1;
    if (!capture_command(command, &out, &out_len, &exit_code)) {
        editor_set_message(ed, true, "Formatter failed to run");
        return;
    }
    if (exit_code == 0 && out_len > 0) {
        conflict_apply_full_text(ed, out, out_len);
        editor_set_message(ed, false, "Formatted %s", document_path_text(doc));
    } else if (exit_code == 0) {
        reload_current(ed);
        editor_set_message(ed, false, "Formatted %s", document_path_text(doc));
    } else {
        editor_set_message(ed, true, "Formatter exited with status %d",
                           exit_code);
    }
    free(out);
}

static void editor_lint_file(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL || doc->path == NULL) {
        editor_set_message(ed, true, "Linter requires a file on disk");
        return;
    }
    const config_tool_t *tool = find_tool(ed->config.linters,
                                          ed->config.linter_count,
                                          doc->language);
    if (tool == NULL) {
        editor_set_message(ed, true,
            "No linter configured (add linter.%s = command)",
            language_lsp_id(doc->language));
        return;
    }
    char quoted[2048];
    shell_quote(doc->path, quoted, sizeof(quoted));
    char command[4096];
    snprintf(command, sizeof(command), "%s %s 2>&1", tool->command, quoted);
    char *out = NULL;
    size_t out_len = 0;
    int exit_code = -1;
    if (!capture_command(command, &out, &out_len, &exit_code)) {
        editor_set_message(ed, true, "Linter failed to run");
        return;
    }
    free(ed->task_output);
    ed->task_output = out;
    ed->task_output_len = out_len;
    ed->task_output_cap = out_len + 1;
    task_parse_errors(ed);
    ed->config.show_bottom_panel = true;
    ed->bottom_tab = ed->task_errors.count > 0 ? 0 : 2;
    editor_set_message(ed, false, "Lint: %zu problem%s (exit %d)",
                       ed->task_errors.count,
                       ed->task_errors.count == 1 ? "" : "s", exit_code);
}

static void dap_ui_output(void *ctx, const char *text) {
    editor_t *ed = ctx;
    task_append_output(ed, text, strlen(text));
}

static void dap_ui_stopped(void *ctx, const char *reason, int thread_id) {
    editor_t *ed = ctx;
    ed->dap.stopped = true;
    ed->dap.stop_thread = thread_id;
    editor_set_message(ed, false, "Debugger paused (%s, thread %d)",
                       reason != NULL ? reason : "stopped", thread_id);
}

static void dap_ui_terminated(void *ctx) {
    editor_t *ed = ctx;
    editor_set_message(ed, false, "Debugger terminated");
}

static const config_tool_t *dap_tool_for(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    language_id_t lang = doc != NULL ? doc->language : YALTE_LANG_PLAIN;
    const config_tool_t *tool = find_tool(ed->config.dap_servers,
                                          ed->config.dap_count, lang);
    if (tool == NULL) {
        tool = find_tool(ed->config.dap_servers, ed->config.dap_count,
                         YALTE_LANG_PLAIN);
    }
    return tool;
}

static void editor_dap_stop(editor_t *ed) {
    if (ed->dap.running) {
        char *resp = NULL;
        bool ok = false;
        dap_request(&ed->dap, "disconnect", "{\"terminateDebuggee\":true}",
                    &resp, &ok, 300);
        free(resp);
    }
    dap_stop(&ed->dap);
    editor_set_message(ed, false, "Debugger stopped");
}

static void editor_dap_start(editor_t *ed) {
    document_t *doc = cur_doc(ed);
    if (doc == NULL || doc->path == NULL) {
        editor_set_message(ed, true, "Debugger requires a file on disk");
        return;
    }
    const config_tool_t *tool = dap_tool_for(ed);
    if (tool == NULL) {
        editor_set_message(ed, true,
            "No DAP adapter configured (add dap.%s = command)",
            language_lsp_id(doc->language));
        return;
    }
    if (ed->dap.running) dap_stop(&ed->dap);
    if (!dap_start(&ed->dap, tool->command, ed, dap_ui_output,
                   dap_ui_stopped, dap_ui_terminated)) {
        editor_set_message(ed, true, "Could not start DAP adapter");
        return;
    }
    char *resp = NULL;
    bool ok = false;
    dap_request(&ed->dap, "initialize",
                "{\"adapterID\":\"yalte\",\"clientID\":\"yalte\",\"linesStartAt1\":true,\"columnsStartAt1\":true}",
                &resp, &ok, 1500);
    free(resp); resp = NULL;
    char escaped[2048];
    size_t ep = 0;
    for (const char *p = doc->path; *p && ep + 3 < sizeof(escaped); p++) {
        if (*p == '"' || *p == '\\') escaped[ep++] = '\\';
        escaped[ep++] = *p;
    }
    escaped[ep] = '\0';
    char args[3072];
    snprintf(args, sizeof(args),
             "{\"program\":\"%s\",\"args\":[],\"stopOnEntry\":true}", escaped);
    dap_request(&ed->dap, "launch", args, &resp, &ok, 1500);
    free(resp); resp = NULL;
    dap_sync_breakpoints(&ed->dap, doc->path);
    dap_request(&ed->dap, "configurationDone", "{}", &resp, &ok, 1000);
    free(resp);
    editor_set_message(ed, false, "Debugger started (%s)",
                       language_lsp_id(doc->language));
}


static void editor_dap_stack(editor_t *ed) {
    if (!ed->dap.running) {
        editor_set_message(ed, true, "Debugger is not running");
        return;
    }
    int thread = ed->dap.stop_thread > 0 ? ed->dap.stop_thread : 1;
    char args[128];
    snprintf(args, sizeof(args), "{\"threadId\":%d}", thread);
    char *resp = NULL;
    bool ok = false;
    if (!dap_request(&ed->dap, "stackTrace", args, &resp, &ok, 1500) || !ok) {
        editor_set_message(ed, true, "Call stack request failed");
        free(resp);
        return;
    }
    json_value_t *v = json_parse(resp, strlen(resp));
    task_append_output(ed, "Call Stack\n", 11);
    if (v != NULL) {
        const json_value_t *body = json_object_get(v, "body");
        const json_value_t *frames = body != NULL
            ? json_object_get(body, "stackFrames") : NULL;
        size_t n = json_array_size(frames);
        for (size_t i = 0; i < n; i++) {
            const json_value_t *f = json_array_get(frames, i);
            const char *name = json_get_string(f, "name", "?");
            int line = json_get_int(f, "line", 0);
            char line_buf[512];
            snprintf(line_buf, sizeof(line_buf), "  #%zu %s (line %d)\n",
                     i, name, line);
            task_append_output(ed, line_buf, strlen(line_buf));
        }
        json_free(v);
    }
    free(resp);
    ed->config.show_bottom_panel = true;
    ed->bottom_tab = 2;
    editor_set_message(ed, false, "Call stack updated");
}

static void editor_dap_variables(editor_t *ed) {
    if (!ed->dap.running) {
        editor_set_message(ed, true, "Debugger is not running");
        return;
    }
    int thread = ed->dap.stop_thread > 0 ? ed->dap.stop_thread : 1;
    char args[128];
    snprintf(args, sizeof(args), "{\"threadId\":%d}", thread);
    char *resp = NULL;
    bool ok = false;
    int frame_id = -1;
    if (dap_request(&ed->dap, "stackTrace", args, &resp, &ok, 1500) && ok) {
        json_value_t *v = json_parse(resp, strlen(resp));
        if (v != NULL) {
            const json_value_t *body = json_object_get(v, "body");
            const json_value_t *frames = body != NULL
                ? json_object_get(body, "stackFrames") : NULL;
            const json_value_t *f0 = json_array_get(frames, 0);
            if (f0 != NULL) frame_id = json_get_int(f0, "id", -1);
            json_free(v);
        }
    }
    free(resp); resp = NULL;
    task_append_output(ed, "Variables\n", 10);
    if (frame_id >= 0) {
        snprintf(args, sizeof(args), "{\"frameId\":%d}", frame_id);
        if (dap_request(&ed->dap, "scopes", args, &resp, &ok, 1500) && ok) {
            json_value_t *v = json_parse(resp, strlen(resp));
            const json_value_t *scopes = NULL;
            if (v != NULL) {
                const json_value_t *body = json_object_get(v, "body");
                scopes = body != NULL ? json_object_get(body, "scopes") : NULL;
                size_t sn = json_array_size(scopes);
                for (size_t si = 0; si < sn; si++) {
                    const json_value_t *sc = json_array_get(scopes, si);
                    int ref = json_get_int(sc, "variablesReference", 0);
                    const char *scname = json_get_string(sc, "name", "");
                    if (ref <= 0) continue;
                    char vargs[128];
                    snprintf(vargs, sizeof(vargs),
                             "{\"variablesReference\":%d}", ref);
                    char *vresp = NULL;
                    bool vok = false;
                    if (dap_request(&ed->dap, "variables", vargs, &vresp,
                                    &vok, 1500) && vok) {
                        json_value_t *vv = json_parse(vresp, strlen(vresp));
                        if (vv != NULL) {
                            const json_value_t *vb = json_object_get(vv, "body");
                            const json_value_t *vars = vb != NULL
                                ? json_object_get(vb, "variables") : NULL;
                            size_t vn = json_array_size(vars);
                            for (size_t vi = 0; vi < vn; vi++) {
                                const json_value_t *var = json_array_get(vars, vi);
                                const char *vn_name = json_get_string(var, "name", "");
                                const char *vn_val = json_get_string(var, "value", "");
                                char line_buf[768];
                                snprintf(line_buf, sizeof(line_buf), "  %s.%s = %s\n",
                                         scname, vn_name, vn_val);
                                task_append_output(ed, line_buf, strlen(line_buf));
                            }
                            json_free(vv);
                        }
                    }
                    free(vresp);
                }
                json_free(v);
            }
        }
    }
    free(resp);
    ed->config.show_bottom_panel = true;
    ed->bottom_tab = 2;
    editor_set_message(ed, false, "Variables updated");
}

static void editor_dap_command(editor_t *ed, const char *arg) {
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", arg);
    char *sub = trim_in_place(buf);
    if (*sub == '\0' || strcmp(sub, "start") == 0) {
        editor_dap_start(ed);
        return;
    }
    if (strcmp(sub, "stop") == 0) { editor_dap_stop(ed); return; }
    if (!ed->dap.running) {
        editor_set_message(ed, true, "Debugger is not running");
        return;
    }
    int thread = ed->dap.stop_thread > 0 ? ed->dap.stop_thread : 1;
    if (strcmp(sub, "continue") == 0 || strcmp(sub, "c") == 0 ||
        strcmp(sub, "next") == 0 || strcmp(sub, "n") == 0 ||
        strcmp(sub, "stepin") == 0 || strcmp(sub, "step-out") == 0 ||
        strcmp(sub, "stepout") == 0) {
        const char *cmd = "continue";
        if (strcmp(sub, "next") == 0 || strcmp(sub, "n") == 0) cmd = "next";
        else if (strcmp(sub, "stepin") == 0) cmd = "stepIn";
        else if (strcmp(sub, "step-out") == 0 || strcmp(sub, "stepout") == 0)
            cmd = "stepOut";
        char args[128];
        snprintf(args, sizeof(args), "{\"threadId\":%d}", thread);
        ed->dap.stopped = false;
        char *resp = NULL;
        bool ok = false;
        dap_request(&ed->dap, cmd, args, &resp, &ok, 1000);
        free(resp);
        if (!ed->dap.stopped) {
            editor_set_message(ed, false, "Debugger: %s", cmd);
        }
        return;
    }
    if (strcmp(sub, "stack") == 0 || strcmp(sub, "callstack") == 0 ||
        strcmp(sub, "backtrace") == 0) {
        editor_dap_stack(ed);
        return;
    }
    if (strcmp(sub, "vars") == 0 || strcmp(sub, "variables") == 0) {
        editor_dap_variables(ed);
        return;
    }
    editor_set_message(ed, true,
        "Usage: :debug [start|stop|continue|next|stepin|stepout|stack|vars]");
}

static void run_git_command(editor_t *ed, const char *arg) {
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", arg);
    char *sub = trim_in_place(buf);
    if (*sub == '\0' || strcmp(sub, "status") == 0 ||
        strcmp(sub, "refresh") == 0) {
        document_t *doc = cur_doc(ed);
        if (!git_refresh(&ed->git, doc != NULL && doc->path != NULL ? doc->path : NULL)) {
            editor_set_message(ed, false, "Not a git repository");
        } else if (doc != NULL && doc->path != NULL) {
            git_load_diff_marks(&ed->git, doc->path, (int)doc->buf.line_count);
        }
        editor_set_message(ed, false, "Git: %s, %zu change%s",
                           ed->git.branch[0] ? ed->git.branch : "repository",
                           ed->git.count, ed->git.count == 1 ? "" : "s");
        return;
    }
    if (strncmp(sub, "stage-all", 9) == 0) { git_stage_all(ed, false); return; }
    if (strncmp(sub, "unstage-all", 11) == 0) { git_stage_all(ed, true); return; }
    if (strcmp(sub, "stage") == 0 || strncmp(sub, "stage ", 6) == 0) {
        char path[1024];
        const char *given = strchr(sub, ' ');
        if (given != NULL) {
            snprintf(path, sizeof(path), "%s", trim_in_place((char *)given + 1));
            git_stage_path(ed, path, false);
        } else if (git_selected_path(ed, path, sizeof(path))) {
            git_stage_path(ed, path, false);
        }
        return;
    }
    if (strcmp(sub, "unstage") == 0 || strncmp(sub, "unstage ", 8) == 0) {
        char path[1024];
        const char *given = strchr(sub, ' ');
        if (given != NULL) {
            snprintf(path, sizeof(path), "%s", trim_in_place((char *)given + 1));
            git_stage_path(ed, path, true);
        } else if (git_selected_path(ed, path, sizeof(path))) {
            git_stage_path(ed, path, true);
        } else if (ed->git.in_repo) {
            char out[4096];
            bool ok = false;
            git_run(&ed->git, "reset -q HEAD -- .", out, sizeof(out), &ok);
            git_refresh_after(ed, ok ? "Unstaged" : "Git command failed");
        }
        return;
    }
    if (strncmp(sub, "commit", 6) == 0) {
        const char *msg = strchr(sub, ' ');
        if (msg == NULL || *(msg + 1) == '\0') start_git_commit_prompt(ed);
        else git_commit_message(ed, trim_in_place((char *)msg + 1));
        return;
    }
    if (strcmp(sub, "branches") == 0 || strcmp(sub, "branch") == 0) {
        git_open_branches(ed);
        return;
    }
    if (strncmp(sub, "checkout ", 9) == 0 || strncmp(sub, "switch ", 7) == 0) {
        const char *name = strchr(sub, ' ');
        git_checkout_branch(ed, name != NULL ? trim_in_place((char *)name + 1) : "");
        return;
    }
    if (strcmp(sub, "diff") == 0) { git_show_diff(ed); return; }
    if (strcmp(sub, "conflicts") == 0 || strcmp(sub, "conflict") == 0) {
        start_conflict_mode(ed);
        return;
    }
    editor_set_message(ed, true,
        "Usage: :git status|refresh|stage [path]|unstage [path]|stage-all|unstage-all|commit <msg>|branches|checkout <branch>|diff");
}

static void run_command(editor_t *ed, char *cmd_line) {
    char *cmd = trim_in_place(cmd_line);
    if (*cmd == '\0') {
        return;
    }
    if (strncmp(cmd, "rs/", 3) == 0 || strncmp(cmd, "%rs/", 4) == 0) {
        run_regex_replace_command(ed, cmd);
        return;
    }
    if ((cmd[0] == 's' && cmd[1] == '/') ||
        (cmd[0] == '%' && cmd[1] == 's' && cmd[2] == '/')) {
        run_replace_command(ed, cmd);
        return;
    }

    char *arg = cmd;
    while (*arg != '\0' && !isspace((unsigned char)*arg)) {
        arg++;
    }
    if (*arg != '\0') {
        *arg++ = '\0';
        arg = trim_in_place(arg);
    }

    if (strcmp(cmd, "w") == 0) {
        if (*arg != '\0') {
            save_as_file(ed, arg);
        } else {
            try_save(ed);
        }
        return;
    }
    if (strcmp(cmd, "w!") == 0) {
        if (*arg != '\0') {
            save_as_file(ed, arg);
        } else {
            try_save_force(ed);
        }
        return;
    }
    if (strcmp(cmd, "q") == 0) {
        close_current(ed, false);
        return;
    }
    if (strcmp(cmd, "q!") == 0) {
        close_current(ed, true);
        return;
    }
    if (strcmp(cmd, "wq") == 0 || strcmp(cmd, "wq!") == 0) {
        bool force = strcmp(cmd, "wq!") == 0;
        bool saved;
        if (*arg != '\0') {
            saved = save_as_file(ed, arg);
        } else {
            saved = force ? try_save_force(ed) : try_save(ed);
        }
        if (saved) {
            close_current(ed, true);
        }
        return;
    }
    if (strcmp(cmd, "h") == 0 || strcmp(cmd, "help") == 0) {
        ed->help_visible = true;
        return;
    }
    if (strcmp(cmd, "new") == 0) {
        new_untitled(ed);
        return;
    }
    if (strcmp(cmd, "e!") == 0 || strcmp(cmd, "edit!") == 0) {
        if (*arg != '\0') {
            editor_set_message(ed, true, "Usage: :e! (no path argument)");
        } else {
            reload_current(ed);
        }
        return;
    }
    if (strcmp(cmd, "e") == 0 || strcmp(cmd, "edit") == 0) {
        if (*arg == '\0') {
            editor_set_message(ed, true, "Usage: :e path");
        } else if (!editor_open_path(ed, arg)) {
            editor_set_message(ed, true, "Error: could not open %s", arg);
        }
        return;
    }
    if (strcmp(cmd, "bn") == 0 || strcmp(cmd, "bnext") == 0) {
        switch_to_tab(ed, ed->active + 1);
        return;
    }
    if (strcmp(cmd, "bp") == 0 || strcmp(cmd, "bprev") == 0) {
        switch_to_tab(ed, ed->active - 1);
        return;
    }
    if (strcmp(cmd, "close") == 0 || strcmp(cmd, "bd") == 0 ||
        strcmp(cmd, "bdelete") == 0) {
        close_current(ed, false);
        return;
    }
    if (strcmp(cmd, "qa") == 0 || strcmp(cmd, "qall") == 0) {
        if (any_dirty(ed)) {
            editor_set_message(ed, true,
                               "Unsaved changes - save with :w first (or :qa!)");
        } else {
            ed->running = false;
        }
        return;
    }
    if (strcmp(cmd, "qa!") == 0 || strcmp(cmd, "qall!") == 0) {
        ed->running = false;
        return;
    }
    if (strcmp(cmd, "wqa") == 0 || strcmp(cmd, "xa") == 0) {
        for (size_t i = 0; i < ed->doc_count; i++) {
            document_t *doc = &ed->docs[i];
            if (!document_is_dirty(doc)) {
                continue;
            }
            if (doc->path == NULL) {
                switch_to_tab(ed, (int)i);
                editor_set_message(ed, true,
                                   "Untitled tab has no path - use :w path");
                return;
            }
            if (doc->read_only || !document_write(doc)) {
                switch_to_tab(ed, (int)i);
                editor_set_message(ed, true, "Error: could not write %s",
                                   document_path_text(doc));
                return;
            }
        }
        ed->running = false;
        return;
    }
    if (strcmp(cmd, "grep") == 0 || strcmp(cmd, "find") == 0) {
        if (*arg == '\0') {
            start_project_find_prompt(ed);
        } else {
            run_project_search(ed, trim_in_place(arg));
        }
        return;
    }
    if (strcmp(cmd, "greplace") == 0 || strcmp(cmd, "replace") == 0) {
        if (*arg == '\0') {
            start_project_replace_find_prompt(ed);
            return;
        }
        char *sep = strstr(arg, "=>");
        if (sep == NULL) {
            char *space = strpbrk(arg, " \t");
            if (space == NULL) {
                editor_set_message(ed, true,
                                   "Usage: :greplace old => new");
                return;
            }
            *space = '\0';
            run_project_replace(ed, arg, trim_in_place(space + 1));
        } else {
            *sep = '\0';
            run_project_replace(ed, trim_in_place(arg),
                                trim_in_place(sep + 2));
        }
        return;
    }
    if (strcmp(cmd, "recent") == 0) {
        open_recent_overlay(ed);
        return;
    }
    if (strcmp(cmd, "snippets") == 0) {
        snippets_load(ed);
        editor_set_message(ed, false, "Snippets reloaded (%zu)", ed->snippet_count);
        return;
    }
    if (strcmp(cmd, "snippet") == 0) {
        char *t = trim_in_place(arg);
        if (*t == '\0') start_snippet_prompt(ed);
        else {
            document_t *doc = cur_doc(ed);
            const char *snip = doc != NULL
                ? snippet_lookup(ed, doc->language, t) : NULL;
            if (snip != NULL) insert_snippet(ed, snip);
            else editor_set_message(ed, true, "Unknown snippet: %s", t);
        }
        return;
    }
    if (strcmp(cmd, "cd") == 0 || strcmp(cmd, "open-folder") == 0) {
        char b[512];
        snprintf(b, sizeof(b), "%s", arg);
        char *v = trim_in_place(b);
        if (*v == '\0') start_open_folder_prompt(ed);
        else editor_open_folder(ed, v);
        return;
    }
    if (strcmp(cmd, "wrap") == 0) {
        char b[32];
        snprintf(b, sizeof(b), "%s", arg);
        char *v = trim_in_place(b);
        if (strcmp(v, "on") == 0) ed->config.word_wrap = true;
        else if (strcmp(v, "off") == 0) ed->config.word_wrap = false;
        else ed->config.word_wrap = !ed->config.word_wrap;
        editor_set_message(ed, false, "Word wrap: %s",
                           ed->config.word_wrap ? "on" : "off");
        return;
    }
    if (strcmp(cmd, "format") == 0) {
        editor_format_document(ed);
        return;
    }
    if (strcmp(cmd, "lint") == 0) {
        editor_lint_file(ed);
        return;
    }
    if (strcmp(cmd, "debug") == 0) {
        editor_dap_command(ed, arg);
        return;
    }
    if (strcmp(cmd, "break") == 0 || strcmp(cmd, "breakpoint") == 0) {
        document_t *doc = cur_doc(ed);
        if (doc == NULL || doc->path == NULL) {
            editor_set_message(ed, true, "Breakpoints require a file on disk");
        } else {
            bool added = dap_toggle_breakpoint(&ed->dap, doc->path,
                                               doc->buf.cursor.line);
            editor_set_message(ed, false, "%s line %d",
                               added ? "Breakpoint added at" : "Breakpoint removed at",
                               doc->buf.cursor.line + 1);
        }
        return;
    }
    if (strcmp(cmd, "breaks") == 0 || strcmp(cmd, "breakpoints") == 0) {
        ed->task_output_len = 0;
        if (ed->task_output != NULL) ed->task_output[0] = '\0';
        task_append_output(ed, "Breakpoints\n", 12);
        for (size_t i = 0; i < ed->dap.breakpoint_count; i++) {
            char b[1200];
            snprintf(b, sizeof(b), "  %s:%d\n", ed->dap.breakpoints[i].path,
                     ed->dap.breakpoints[i].line + 1);
            task_append_output(ed, b, strlen(b));
        }
        ed->config.show_bottom_panel = true;
        ed->bottom_tab = 2;
        editor_set_message(ed, false, "%zu breakpoint%s",
                           ed->dap.breakpoint_count,
                           ed->dap.breakpoint_count == 1 ? "" : "s");
        return;
    }
    if (strcmp(cmd, "plugins") == 0) {
        editor_set_message(ed, false, "Plugins: %zu loaded, %zu commands",
                           ed->plugins.handle_count,
                           ed->plugins.command_count);
        return;
    }
    if (plugin_manager_execute(&ed->plugins, cmd, arg)) return;
    if (strcmp(cmd, "index") == 0) {
        project_index_poll(ed);
        if (*arg != '\0' && strcmp(arg, "rebuild") == 0) {
            quick_list_free(&ed->project_index);
            ed->project_index_ready = false;
            project_index_start(ed);
            editor_set_message(ed, false, "Project index rebuilding");
        } else {
            editor_set_message(ed, false, "Project index: %zu files (%s)",
                               ed->project_index.count,
                               ed->project_index_ready ? "ready" : "building");
        }
        return;
    }
    if (strcmp(cmd, "bookmark") == 0 || strcmp(cmd, "bm") == 0) {
        bookmark_toggle(ed);
        return;
    }
    if (strcmp(cmd, "bookmarks") == 0) {
        open_bookmarks_overlay(ed);
        return;
    }
    if (strcmp(cmd, "jumps") == 0 || strcmp(cmd, "jumplist") == 0) {
        open_jumps_overlay(ed);
        return;
    }
    if (strcmp(cmd, "keys") == 0 || strcmp(cmd, "shortcuts") == 0) {
        open_shortcuts_overlay(ed);
        return;
    }
    if (strcmp(cmd, "locale") == 0) {
        if (*arg != '\0') {
            snprintf(ed->config.locale, sizeof(ed->config.locale), "%s", arg);
        }
        locale_set(ed->config.locale);
        editor_set_message(ed, false, "Locale: %s", locale_current());
        return;
    }
    if (strcmp(cmd, "bind") == 0) {
        char buf[256];
        snprintf(buf, sizeof(buf), "%s", arg);
        char *action_name = trim_in_place(buf);
        char *key = strchr(action_name, ' ');
        if (key == NULL) {
            editor_set_message(ed, true, "Usage: :bind <action> <key>");
            return;
        }
        *key++ = '\0';
        key = trim_in_place(key);
        char opt[128];
        snprintf(opt, sizeof(opt), "key.%s", action_name);
        if (!config_set_option(&ed->config, opt, key)) {
            editor_set_message(ed, true, "Invalid binding");
            return;
        }
        keymap_init(&ed->config);
        editor_set_message(ed, false, "Bound %s to %s", action_name, key);
        return;
    }
    if (strcmp(cmd, "palette") == 0 || strcmp(cmd, "commands") == 0 ||
        strcmp(cmd, "actions") == 0) {
        open_command_palette(ed);
        return;
    }
    if (strcmp(cmd, "terminal") == 0 || strcmp(cmd, "term") == 0) {
        run_terminal_command(ed, arg);
        return;
    }
    if (strcmp(cmd, "conflicts") == 0 || strcmp(cmd, "conflict") == 0) {
        start_conflict_mode(ed);
        return;
    }
    if (strcmp(cmd, "git") == 0) {
        run_git_command(ed, arg);
        return;
    }
    if (strcmp(cmd, "build") == 0 || strcmp(cmd, "run") == 0 ||
        strcmp(cmd, "test") == 0) {
        char command[512];
        if (task_resolve_command(ed, cmd, command, sizeof(command))) {
            task_start(ed, cmd, command);
        }
        return;
    }
    if (strcmp(cmd, "task") == 0 || strcmp(cmd, "tasks") == 0) {
        char *t = trim_in_place(arg);
        if (*t == '\0') {
            start_task_prompt(ed);
        } else {
            char command[512];
            if (task_resolve_command(ed, t, command, sizeof(command))) {
                task_start(ed, t, command);
            }
        }
        return;
    }
    if (strcmp(cmd, "task-stop") == 0 || strcmp(cmd, "stop") == 0) {
        task_stop(ed);
        editor_set_message(ed, false, "Task stopped");
        return;
    }
    if (strcmp(cmd, "output") == 0 || strcmp(cmd, "errors") == 0) {
        if (strcmp(cmd, "errors") == 0) open_task_errors(ed);
        else {
            ed->config.show_bottom_panel = true;
            ed->bottom_tab = 2;
            ed->focus = FOCUS_BOTTOM;
        }
        return;
    }
    if (strcmp(cmd, "vsplit") == 0 || strcmp(cmd, "split") == 0) {
        split_open_vertical(ed);
        return;
    }
    if (strcmp(cmd, "only") == 0 || strcmp(cmd, "close-split") == 0 ||
        strcmp(cmd, "splitclose") == 0) {
        split_close(ed);
        editor_set_message(ed, false, "Split closed");
        return;
    }
    if (strcmp(cmd, "fold") == 0) {
        doc_toggle_fold(ed);
        return;
    }
    if (strcmp(cmd, "focus-other") == 0 || strcmp(cmd, "wincmd") == 0) {
        split_focus_other(ed);
        return;
    }
    if (strcmp(cmd, "comment") == 0) {
        toggle_comment(ed);
        return;
    }
    if (strcmp(cmd, "surround") == 0) {
        char *t = trim_in_place(arg);
        if (*t != '\0') surround_selection(ed, *t);
        else start_surround_prompt(ed);
        return;
    }
    if (strcmp(cmd, "complete-word") == 0 || strcmp(cmd, "complete") == 0) {
        complete_word(ed);
        return;
    }
    if (strcmp(cmd, "config") == 0) {
        run_config_command(ed, arg);
        return;
    }
    if (strcmp(cmd, "lsp") == 0) {
        run_lsp_command(ed, arg);
        return;
    }
    if (strcmp(cmd, "set") == 0) {
        run_set_command(ed, arg);
        return;
    }

    char *end = NULL;
    long line = strtol(cmd, &end, 10);
    if (end != cmd && *end == '\0') {
        if (line < 1) {
            editor_set_message(ed, true, "Invalid line number: %s", cmd);
            return;
        }
        if ((size_t)line > ed->buf->line_count) {
            line = (long)ed->buf->line_count;
        }
        jump_record(ed);
        ed->buf->cursor.line = (int)line - 1;
        ed->buf->cursor.pos = 0;
        nav_reset_goal(ed);
        return;
    }

    editor_set_message(ed, true, "Unknown command: %s", cmd);
}

static void handle_prompt_key(editor_t *ed, int key) {
    if (key == '\x1b') {
        cancel_prompt(ed);
        return;
    }

    if (key == '\t') {
        complete_prompt(ed);
        return;
    }

    if (key == KEY_UP || key == KEY_DOWN) {
        int dir = (key == KEY_UP) ? -1 : 1;
        ed->comp_active = false;
        if (ed->mode == MODE_COMMAND) {
            history_step(ed, ed->cmd_hist, ed->cmd_hist_count, dir);
        } else if (ed->mode == MODE_SEARCH) {
            history_step(ed, ed->search_hist, ed->search_hist_count, dir);
        }
        return;
    }

    ed->comp_active = false;

    if (key == '\r' || key == '\n') {
        ed->prompt[ed->prompt_len] = '\0';
        editor_mode_t return_mode = ed->return_mode;

        if (ed->mode == MODE_COMMAND) {
            char cmd_buf[PROMPT_CAP];
            snprintf(cmd_buf, sizeof(cmd_buf), "%s", ed->prompt);
            history_push(ed->cmd_hist, &ed->cmd_hist_count, cmd_buf);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            ed->hist_pos = -1;
            run_command(ed, cmd_buf);
        } else if (ed->mode == MODE_SEARCH) {
            char query[PROMPT_CAP];
            size_t qlen = ed->prompt_len;
            memcpy(query, ed->prompt, qlen + 1);

            bool repeat = (qlen == ed->search_len &&
                           memcmp(query, ed->search_query, qlen) == 0);

            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            ed->hist_pos = -1;

            if (qlen > 0) {
                history_push(ed->search_hist, &ed->search_hist_count, query);
                memcpy(ed->search_query, query, qlen + 1);
                ed->search_len = qlen;
                editor_search(ed, query, qlen, repeat);
            }
        } else if (ed->mode == MODE_PROJECT_FIND) {
            char query[PROMPT_CAP];
            snprintf(query, sizeof(query), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            ed->hist_pos = -1;
            char *trimmed = trim_in_place(query);
            if (*trimmed != '\0') {
                run_project_search(ed, trimmed);
            }
        } else if (ed->mode == MODE_PROJECT_REPLACE_FIND) {
            snprintf(ed->wf_replace_old, sizeof(ed->wf_replace_old), "%s",
                     ed->prompt);
            char *trimmed = trim_in_place(ed->wf_replace_old);
            if (*trimmed != '\0') {
                memmove(ed->wf_replace_old, trimmed,
                        strlen(trimmed) + 1);
                start_project_replace_with_prompt(ed);
            } else {
                ed->mode = return_mode;
                ed->prompt_len = 0;
                ed->prompt[0] = '\0';
            }
        } else if (ed->mode == MODE_PROJECT_REPLACE_WITH) {
            char replacement[PROMPT_CAP];
            snprintf(replacement, sizeof(replacement), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            ed->hist_pos = -1;
            run_project_replace(ed, ed->wf_replace_old, replacement);
        } else if (ed->mode == MODE_GIT_COMMIT) {
            char message[PROMPT_CAP];
            snprintf(message, sizeof(message), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            char *trimmed = trim_in_place(message);
            if (*trimmed != '\0') git_commit_message(ed, trimmed);
        } else if (ed->mode == MODE_TASK) {
            char name[PROMPT_CAP];
            snprintf(name, sizeof(name), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            char *trimmed = trim_in_place(name);
            char command[512];
            if (*trimmed != '\0' &&
                task_resolve_command(ed, trimmed, command, sizeof(command))) {
                task_start(ed, trimmed, command);
            }
        } else if (ed->mode == MODE_SNIPPET) {
            char trigger[PROMPT_CAP];
            snprintf(trigger, sizeof(trigger), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            char *trimmed = trim_in_place(trigger);
            document_t *doc = cur_doc(ed);
            const char *snip = doc != NULL
                ? snippet_lookup(ed, doc->language, trimmed) : NULL;
            if (snip != NULL) insert_snippet(ed, snip);
            else editor_set_message(ed, true, "Unknown snippet: %s", trimmed);
        } else if (ed->mode == MODE_SURROUND) {
            char pair = '\0';
            for (int i = 0; ed->prompt[i]; i++) {
                if (ed->prompt[i] != ' ' && ed->prompt[i] != '\t') {
                    pair = ed->prompt[i];
                    break;
                }
            }
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            if (pair != '\0') surround_selection(ed, pair);
        } else if (ed->mode == MODE_RENAME) {
            char name[PROMPT_CAP];
            snprintf(name, sizeof(name), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            ed->hist_pos = -1;
            char *trimmed = trim_in_place(name);
            if (*trimmed != '\0' && ed->lsp != NULL) {
                lsp_request_rename(ed->lsp, cur_doc(ed), trimmed);
            }
        } else if (ed->mode == MODE_WORKSPACE_SYMBOL) {
            char query[PROMPT_CAP];
            snprintf(query, sizeof(query), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            ed->hist_pos = -1;
            if (ed->lsp != NULL) {
                lsp_request_workspace_symbols(ed->lsp, trim_in_place(query));
            }
        } else if (ed->mode == MODE_OPEN) {
            char path[PROMPT_CAP];
            snprintf(path, sizeof(path), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            char *trimmed = trim_in_place(path);
            if (*trimmed != '\0' && !editor_open_path(ed, trimmed)) {
                editor_set_message(ed, true, "Error: could not open %s", trimmed);
            }
        } else if (ed->mode == MODE_OPEN_FOLDER) {
            char path[PROMPT_CAP];
            snprintf(path, sizeof(path), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            char *trimmed = trim_in_place(path);
            if (*trimmed != '\0') editor_open_folder(ed, trimmed);
        } else if (ed->mode == MODE_SAVE_AS) {
            char path[PROMPT_CAP];
            snprintf(path, sizeof(path), "%s", ed->prompt);
            ed->mode = return_mode;
            ed->prompt_len = 0;
            ed->prompt[0] = '\0';
            char *trimmed = trim_in_place(path);
            if (*trimmed != '\0') {
                save_as_file(ed, trimmed);
            }
        }
        return;
    }

    if (key == 127 || key == 8) {
        if (ed->prompt_len > 0) {
            ed->prompt_len--;
            ed->prompt[ed->prompt_len] = '\0';
            ed->hist_pos = -1;
        }
        return;
    }

    if (key == CTRL_KEY('u')) {
        ed->prompt_len = 0;
        ed->prompt[0] = '\0';
        ed->hist_pos = -1;
        return;
    }

    if (key >= 32 && key <= 126) {
        if (ed->prompt_len < PROMPT_CAP - 1) {
            ed->prompt[ed->prompt_len++] = (char)key;
            ed->prompt[ed->prompt_len] = '\0';
            ed->hist_pos = -1;
        }
    }
}

/* ----- menus ----- */

static const menu_def_t *active_menu(const editor_t *ed) {
    if (ed->menu_index < 0 || (size_t)ed->menu_index >= menu_count()) {
        return NULL;
    }
    return menu_at((size_t)ed->menu_index);
}

static void close_menu(editor_t *ed) {
    ed->menu_state = MENU_CLOSED;
    ed->menu_index = -1;
    ed->menu_sel = 0;
}

static void open_menu(editor_t *ed, int index, bool dropdown) {
    if (index < 0 || (size_t)index >= menu_count()) {
        return;
    }
    cancel_prompt(ed);
    ed->menu_index = index;
    ed->menu_sel = 0;
    if (dropdown) {
        const menu_def_t *menu = menu_at((size_t)index);
        ed->menu_sel = menu_first_selectable(menu, 0, 1);
        if (ed->menu_sel < 0) {
            ed->menu_sel = 0;
        }
        ed->menu_state = MENU_DROPDOWN;
    } else {
        ed->menu_state = MENU_BAR_FOCUS;
    }
}

static void run_menu_action(editor_t *ed, action_id_t action) {
    close_menu(ed);
    if (action != ACT_NONE) {
        editor_do_action(ed, action);
    }
}

static void handle_menu_key(editor_t *ed, int key) {
    size_t count = menu_count();
    if (count == 0) {
        close_menu(ed);
        return;
    }
    int count_i = (int)count;

    if (ed->menu_state == MENU_BAR_FOCUS) {
        if (key == '\x1b' || key == KEY_F10) {
            close_menu(ed);
            return;
        }
        if (key == KEY_LEFT) {
            ed->menu_index = (ed->menu_index - 1 + count_i) % count_i;
            return;
        }
        if (key == KEY_RIGHT || key == '\t') {
            ed->menu_index = (ed->menu_index + 1) % count_i;
            return;
        }
        if (key == KEY_DOWN || key == '\r' || key == '\n' || key == ' ') {
            open_menu(ed, ed->menu_index, true);
            return;
        }
        if (key == KEY_UP) {
            open_menu(ed, ed->menu_index, true);
            const menu_def_t *menu = active_menu(ed);
            int last = menu_first_selectable(menu, (int)menu->item_count - 1, -1);
            if (last >= 0) {
                ed->menu_sel = last;
            }
            return;
        }
        int hotkey = -1;
        if (KEY_IS_ALT(key)) {
            hotkey = KEY_ALT_CHAR(key);
        } else if (key >= 32 && key <= 126) {
            hotkey = key;
        }
        if (hotkey >= 0) {
            int idx = menu_find_hotkey(hotkey);
            if (idx >= 0) {
                open_menu(ed, idx, true);
            }
        }
        return;
    }

    /* MENU_DROPDOWN */
    const menu_def_t *menu = active_menu(ed);
    if (menu == NULL) {
        close_menu(ed);
        return;
    }
    if (key == '\x1b') {
        close_menu(ed);
        return;
    }
    if (key == KEY_UP) {
        ed->menu_sel = menu_first_selectable(menu, ed->menu_sel - 1, -1);
        return;
    }
    if (key == KEY_DOWN) {
        ed->menu_sel = menu_first_selectable(menu, ed->menu_sel + 1, 1);
        return;
    }
    if (key == KEY_HOME) {
        ed->menu_sel = menu_first_selectable(menu, 0, 1);
        return;
    }
    if (key == KEY_END) {
        ed->menu_sel = menu_first_selectable(menu, (int)menu->item_count - 1, -1);
        return;
    }
    if (key == KEY_LEFT) {
        int next = (ed->menu_index - 1 + count_i) % count_i;
        open_menu(ed, next, true);
        return;
    }
    if (key == KEY_RIGHT) {
        int next = (ed->menu_index + 1) % count_i;
        open_menu(ed, next, true);
        return;
    }
    if (KEY_IS_ALT(key)) {
        int idx = menu_find_hotkey(KEY_ALT_CHAR(key));
        if (idx >= 0) {
            open_menu(ed, idx, true);
        }
        return;
    }
    if (key == '\r' || key == '\n' || key == ' ') {
        if (menu_item_selectable(menu, ed->menu_sel)) {
            action_id_t action = menu->items[ed->menu_sel].action;
            run_menu_action(ed, action);
        }
        return;
    }
}

/* ----- mouse ----- */

static uint32_t editor_utf8_decode(const char *s, size_t len, size_t pos,
                                   size_t *nbytes) {
    unsigned char c = (unsigned char)s[pos];
    if (c < 0x80) { *nbytes = 1; return c; }
    if ((c & 0xe0) == 0xc0 && pos + 1 < len) {
        *nbytes = 2;
        return ((uint32_t)(c & 0x1f) << 6) |
               ((unsigned char)s[pos + 1] & 0x3f);
    }
    if ((c & 0xf0) == 0xe0 && pos + 2 < len) {
        *nbytes = 3;
        return ((uint32_t)(c & 0x0f) << 12) |
               (((unsigned char)s[pos + 1] & 0x3f) << 6) |
               ((unsigned char)s[pos + 2] & 0x3f);
    }
    if ((c & 0xf8) == 0xf0 && pos + 3 < len) {
        *nbytes = 4;
        return ((uint32_t)(c & 0x07) << 18) |
               (((unsigned char)s[pos + 1] & 0x3f) << 12) |
               (((unsigned char)s[pos + 2] & 0x3f) << 6) |
               ((unsigned char)s[pos + 3] & 0x3f);
    }
    *nbytes = 1;
    return 0xfffd;
}

static int editor_cp_width(uint32_t cp) {
    if (cp >= 0x0300 && cp <= 0x036f) return 0;
    if ((cp >= 0x1100 && cp <= 0x115f) ||
        (cp >= 0x2e80 && cp <= 0xa4cf) ||
        (cp >= 0xac00 && cp <= 0xd7a3) ||
        (cp >= 0xf900 && cp <= 0xfaff) ||
        (cp >= 0xfe10 && cp <= 0xfe6f) ||
        (cp >= 0xff00 && cp <= 0xff60) ||
        (cp >= 0xffe0 && cp <= 0xffe6) ||
        (cp >= 0x1f300 && cp <= 0x1faff) ||
        (cp >= 0x20000 && cp <= 0x3fffd)) return 2;
    return 1;
}

static int pos_for_visual_col(const line_t *line, int target, int tab_width) {
    int vis = 0;
    for (size_t i = 0; i < line->len; ) {
        int width = 1;
        size_t nbytes = 1;
        if (line->text[i] == '\t') {
            width = tab_width - (vis % tab_width);
        } else {
            uint32_t cp = editor_utf8_decode(line->text, line->len, i, &nbytes);
            width = editor_cp_width(cp);
            if (width < 1) width = 1;
        }
        if (target < vis + width) {
            return (int)i;
        }
        vis += width;
        i += nbytes;
    }
    return (int)line->len;
}

static int menu_index_at_col(const editor_t *ed, int col) {
    for (size_t i = 0; i < menu_count() && i < 16; i++) {
        if (ed->ui_menu_x0[i] > 0 && col >= ed->ui_menu_x0[i] &&
            col <= ed->ui_menu_x1[i]) {
            return (int)i;
        }
    }
    return -1;
}

static void cursor_at_mouse(editor_t *ed, int row, int col, cursor_t *out,
                            bool *ok) {
    *ok = false;
    document_t *doc = cur_doc(ed);
    if (doc == NULL || row < ed->ui_editor_top ||
        row >= ed->ui_editor_top + ed->ui_editor_rows) {
        return;
    }
    if (col < ed->ui_editor_left ||
        col >= ed->ui_editor_left + ed->ui_editor_width) {
        return;
    }
    int col_in_editor = ed->ui_editor_left;
    if (ed->split_open && ed->doc_count > 1) {
        int total_w = ed->ui_editor_width;
        int left_w = editor_split_left_width(total_w, ed->split_percent);
        int rel = col - ed->ui_editor_left;
        int want = rel >= left_w + 1 ? 1 : 0;
        if (rel == left_w) return;
        if (want != ed->split_focus) {
            if (ed->split_focus == 0) ed->pane_docs[0] = ed->active;
            else ed->pane_docs[1] = ed->active;
            ed->split_focus = want;
            int target = ed->pane_docs[want];
            if (target >= 0 && (size_t)target < ed->doc_count) {
                ed->active = target;
                sync_active(ed);
            }
        }
        if (want == 1) col_in_editor = ed->ui_editor_left + left_w + 1;
        doc = cur_doc(ed);
        if (doc == NULL) return;
    }
    buffer_t *buf = &doc->buf;
    if (buf->line_count == 0) {
        return;
    }
    int line_index = doc->scroll_top + (row - ed->ui_editor_top);
    if (line_index < 0) {
        line_index = 0;
    }
    if ((size_t)line_index >= buf->line_count) {
        line_index = (int)buf->line_count - 1;
    }
    line_t *line = buffer_line_at(buf, line_index);
    if (line == NULL) {
        return;
    }
    int tab_width = ed->config.tab_width > 0 ? ed->config.tab_width : 8;
    if (ed->config.word_wrap && doc->wrap_valid) {
        int vrow = doc->scroll_top + (row - ed->ui_editor_top);
        int seg_start = 0;
        int wline = wrap_row_line(doc, vrow, &seg_start, NULL);
        if (wline < 0) return;
        line_t *wl = buffer_line_at(buf, wline);
        if (wl == NULL) return;
        int rel = (col - col_in_editor) - doc->gutter;
        if (rel < 0) rel = 0;
        out->line = wline;
        out->pos = wrap_pos_for_visual_col(wl, seg_start + rel, tab_width);
        *ok = true;
        return;
    }
    int target = (col - col_in_editor) - doc->gutter + doc->left_col;
    if (target < 0) {
        target = 0;
    }
    out->line = line_index;
    out->pos = pos_for_visual_col(line, target, tab_width);
    *ok = true;
}

static void handle_mouse(editor_t *ed, const input_event_t *ev) {
    int button = ev->mouse_button;
    bool wheel = (button & 64) != 0;
    int row = ev->mouse_row;
    int col = ev->mouse_col;

    if (ev->mouse_release) {
        if (ed->mouse_selecting) {
            ed->mouse_selecting = false;
        }
        ed->resizing_explorer = false;
        ed->resizing_bottom = false;
        ed->resizing_split = false;
        return;
    }

    if ((button & 32) != 0 && !wheel) {
        if (ed->resizing_split && ed->split_open &&
            ed->doc_count > 1 && ed->ui_editor_width >= 10) {
            int rel = col - ed->ui_editor_left;
            int max = ed->ui_editor_width - 1;
            if (max > 0) {
                int percent = rel * 100 / max;
                if (percent < 15) percent = 15;
                if (percent > 85) percent = 85;
                ed->split_percent = percent;
            }
            return;
        }
        if (ed->resizing_explorer) {
            int cols = ed->ui_cols;
            int width;
            if (ed->config.explorer_position == SIDEBAR_LEFT) {
                width = col - 1;
            } else {
                width = cols - col;
            }
            int max_width = cols - 21;
            if (max_width > 60) {
                max_width = 60;
            }
            if (width < 12) {
                width = 12;
            }
            if (width > max_width) {
                width = max_width;
            }
            if (max_width >= 12) {
                ed->config.explorer_width = width;
            }
            return;
        }
        if (ed->resizing_bottom) {
            int rows = ed->ui_rows;
            int page_rows = rows - ed->ui_content_top;
            int max_height = page_rows - 3;
            int height = rows - row;
            if (height < 4) {
                height = 4;
            }
            if (height > max_height) {
                height = max_height;
            }
            if (max_height >= 4) {
                ed->config.bottom_panel_height = height;
            }
            return;
        }
        if (ed->mouse_selecting && (button & 3) == 0 &&
            !ed->help_visible && ed->menu_state == MENU_CLOSED &&
            !ed->quick_open && !is_prompt_mode(ed->mode)) {
            int r = row, c = col;
            int top = ed->ui_editor_top;
            int bottom = top + ed->ui_editor_rows - 1;
            int left = ed->ui_editor_left;
            int right = left + ed->ui_editor_width - 1;
            document_t *sd = cur_doc(ed);
            if (sd != NULL && (r < top || r > bottom)) {
                int delta = r < top ? r - top : r - bottom;
                if (delta < -5) delta = -5;
                if (delta > 5) delta = 5;
                if (ed->config.word_wrap && sd->wrap_valid) {
                    int total = (int)wrap_total_rows(sd);
                    int max_top = total - ed->ui_editor_rows;
                    if (max_top < 0) max_top = 0;
                    sd->scroll_top += delta;
                    if (sd->scroll_top < 0) sd->scroll_top = 0;
                    if (sd->scroll_top > max_top) sd->scroll_top = max_top;
                } else {
                    sd->scroll_top += delta;
                    if (sd->scroll_top < 0) sd->scroll_top = 0;
                    int max_top = (int)sd->buf.line_count - 1;
                    if (max_top < 0) max_top = 0;
                    if (sd->scroll_top > max_top) sd->scroll_top = max_top;
                }
                if (r < top) r = top;
                if (r > bottom) r = bottom;
            }
            if (c < left) c = left;
            if (c > right) c = right;
            cursor_t target;
            bool ok = false;
            cursor_at_mouse(ed, r, c, &target, &ok);
            if (ok) {
                ed->buf->cursor = target;
                buffer_clamp_cursor(ed->buf);
                nav_reset_goal(ed);
                ed->sel_active =
                    cursor_cmp(ed->sel_anchor, ed->buf->cursor) != 0;
            }
        }
        return;
    }

    if (wheel) {
        int dir = (button & 1) ? 1 : -1;
        if (ed->menu_state == MENU_DROPDOWN) {
            const menu_def_t *menu = active_menu(ed);
            if (menu != NULL) {
                ed->menu_sel = menu_first_selectable(menu, ed->menu_sel + dir, dir);
            }
        } else if (ed->quick_open) {
            handle_quick_open_key(ed, dir > 0 ? KEY_DOWN : KEY_UP);
        } else if (ed->config_editor_open) {
            int count = settings_count();
            ed->config_editor_sel += dir * 3;
            if (ed->config_editor_sel < 0) {
                ed->config_editor_sel = 0;
            }
            if (ed->config_editor_sel >= count) {
                ed->config_editor_sel = count > 0 ? count - 1 : 0;
            }
        } else if (ed->ui_explorer_x0 > 0 &&
                   row >= ed->ui_explorer_top &&
                   row < ed->ui_explorer_top + ed->ui_explorer_rows &&
                   col >= ed->ui_explorer_x0 && col <= ed->ui_explorer_x1) {
            if (ed->explorer.view == EXPLORER_VIEW_GIT) {
                ed->explorer.git_selected += dir * 3;
                if (ed->explorer.git_selected < 0) ed->explorer.git_selected = 0;
                if (ed->git.count > 0 &&
                    (size_t)ed->explorer.git_selected >= ed->git.count) {
                    ed->explorer.git_selected = (int)ed->git.count - 1;
                }
            } else if (ed->explorer.view == EXPLORER_VIEW_OUTLINE) {
                document_t *adoc = cur_doc(ed);
                size_t count = ed->lsp != NULL
                    ? lsp_outline_count(ed->lsp, adoc) : 0;
                ed->explorer.outline_selected += dir * 3;
                if (ed->explorer.outline_selected < 0) {
                    ed->explorer.outline_selected = 0;
                }
                if (count > 0 &&
                    (size_t)ed->explorer.outline_selected >= count) {
                    ed->explorer.outline_selected = (int)count - 1;
                }
            } else {
                explorer_move(&ed->explorer, dir * 3);
            }
        } else if (ed->ui_bottom_top > 0 && row >= ed->ui_bottom_top &&
                   row < ed->ui_rows) {
            if (ed->bottom_tab == 1) {
                shellterm_t *term = shellterm_active(&ed->terms);
                if (term != NULL) shellterm_scroll(term, -dir * 3);
            }
            return;
        } else if (!ed->help_visible &&
                   (ed->mode == MODE_INSERT || ed->mode == MODE_NORMAL)) {
            if (ed->split_open && col >= ed->ui_editor_left &&
                col < ed->ui_editor_left + ed->ui_editor_width) {
                int rel = col - ed->ui_editor_left;
                int left_w = editor_split_left_width(ed->ui_editor_width,
                                                     ed->split_percent);
                int want = rel >= left_w + 1 ? 1 : 0;
                if (want != ed->split_focus) {
                    split_focus_other(ed);
                }
            }
            move_vertical(ed, dir * 3);
        }
        return;
    }
    if (!wheel && (button & 3) == 1) {
        if (ed->ui_tab_row > 0 && row == ed->ui_tab_row) {
            for (size_t i = 0; i < ed->doc_count; i++) {
                if (ed->docs[i].hit_x0 > 0 && col >= ed->docs[i].hit_x0 &&
                    col <= ed->docs[i].hit_x1) {
                    switch_to_tab(ed, (int)i);
                    close_current(ed, false);
                    return;
                }
            }
        }
        return;
    }
    if ((button & 3) != 0) {
        return;
    }
    ed->mouse_selecting = false;

    if (ed->help_visible) {
        ed->help_visible = false;
        ed->quit_armed = false;
        return;
    }

    if (row == 1) {
        int idx = menu_index_at_col(ed, col);
        if (idx >= 0) {
            if (ed->menu_state == MENU_DROPDOWN && ed->menu_index == idx) {
                close_menu(ed);
            } else {
                if (ed->quick_open) {
                    close_quick_open(ed);
                }
                open_menu(ed, idx, true);
            }
            return;
        }
        if (ed->menu_state != MENU_CLOSED) {
            close_menu(ed);
        }
        return;
    }

    if (ed->menu_state == MENU_DROPDOWN) {
        const menu_def_t *menu = active_menu(ed);
        if (menu != NULL && row >= ed->ui_content_top &&
            row < ed->ui_rows) {
            int item = row - ed->ui_content_top;
            if (item >= 0 && (size_t)item < menu->item_count &&
                menu_item_selectable(menu, item)) {
                action_id_t action = menu->items[item].action;
                run_menu_action(ed, action);
                return;
            }
        }
        close_menu(ed);
        return;
    }
    if (ed->menu_state == MENU_BAR_FOCUS) {
        close_menu(ed);
        return;
    }

    if (ed->quick_open) {
        if (row > ed->ui_content_top && row < ed->ui_rows &&
            ed->quick_view.count > 0) {
            int list_rows = ed->ui_rows - ed->ui_content_top - 1;
            if (list_rows > 6) list_rows -= 3;
            int n = (int)ed->quick_view.count;
            int sel = ed->quick_sel;
            if (sel < 0) {
                sel = 0;
            }
            if (sel >= n) {
                sel = n - 1;
            }
            int start = 0;
            if (list_rows > 0 && sel >= list_rows) {
                start = sel - list_rows + 1;
            }
            int index = start + (row - (ed->ui_content_top + 1));
            if (index >= 0 && index < n) {
                ed->quick_sel = index;
                activate_quick_selection(ed);
            }
        }
        return;
    }

    if (ed->ui_tab_row > 0 && row == ed->ui_tab_row) {
        for (size_t i = 0; i < ed->doc_count; i++) {
            if (ed->docs[i].hit_x0 > 0 && col >= ed->docs[i].hit_x0 &&
                col <= ed->docs[i].hit_x1) {
                switch_to_tab(ed, (int)i);
                return;
            }
        }
        return;
    }

    if (is_prompt_mode(ed->mode)) {
        return;
    }
    if (ed->config_editor_open) {
        if (row >= ed->ui_config_list_top &&
            row < ed->ui_config_list_top + ed->ui_config_list_rows) {
            int index = ed->config_editor_scroll +
                        (row - ed->ui_config_list_top);
            if (index >= 0 && index < settings_count()) {
                ed->config_editor_sel = index;
                if (col > 30) {
                    /*
                     * Clicking the value side cycles the setting; clicking the
                     * label side only selects it.
                     */
                    (void)settings_adjust(&ed->config, index, 1);
                    if (ed->config.explorer_view != EXPLORER_VIEW_COUNT) {
                        ed->explorer.view = ed->config.explorer_view;
                    }
                    terminal_set_mouse(ed->config.mouse);
                }
            }
        }
        return;
    }
    if (ed->split_open && ed->doc_count > 1 &&
        ed->ui_editor_width >= 10 && row >= ed->ui_editor_top &&
        row < ed->ui_editor_top + ed->ui_editor_rows) {
        int left_w = editor_split_left_width(ed->ui_editor_width,
                                             ed->split_percent);
        if (col == ed->ui_editor_left + left_w) {
            ed->resizing_split = true;
            ed->resizing_explorer = false;
            ed->resizing_bottom = false;
            return;
        }
    }
    if (ed->ui_explorer_border_x > 0 &&
        col == ed->ui_explorer_border_x &&
        row >= ed->ui_explorer_top &&
        row < ed->ui_explorer_top + ed->ui_explorer_rows) {
        ed->resizing_explorer = true;
        ed->resizing_bottom = false;
        return;
    }
    if (ed->ui_bottom_border_row > 0 &&
        row == ed->ui_bottom_border_row) {
        ed->resizing_bottom = true;
        ed->resizing_explorer = false;
        return;
    }
    if (ed->ui_bottom_top > 0 && row >= ed->ui_bottom_top &&
        row < ed->ui_rows) {
        ed->focus = FOCUS_BOTTOM;
        if (row == ed->ui_bottom_top + 1) {
            for (int i = 0; i < 3; i++) {
                if (ed->ui_bottom_tab_x0[i] > 0 &&
                    col >= ed->ui_bottom_tab_x0[i] &&
                    col <= ed->ui_bottom_tab_x1[i]) {
                    ed->bottom_tab = i;
                    if (i == 1) {
                        if (shellterm_active(&ed->terms) == NULL) {
                            editor_terminal_show(ed, false);
                        } else {
                            int rows = ed->ui_bottom_rows > 2 ? ed->ui_bottom_rows - 2 : 8;
                            shellterm_resize_active(&ed->terms, rows, ed->ui_cols);
                        }
                    }
                    break;
                }
            }
        }
        return;
    }
    if (ed->ui_explorer_x0 > 0 && row >= ed->ui_explorer_top &&
        row < ed->ui_explorer_top + ed->ui_explorer_rows &&
        col >= ed->ui_explorer_x0 && col <= ed->ui_explorer_x1) {
        ed->focus = FOCUS_EXPLORER;
        if (row == ed->ui_explorer_top) {
            for (int i = 0; i < EXPLORER_VIEW_COUNT; i++) {
                if (ed->ui_explorer_tab_x0[i] > 0 &&
                    col >= ed->ui_explorer_tab_x0[i] &&
                    col <= ed->ui_explorer_tab_x1[i]) {
                    ed->explorer.view = (explorer_view_t)i;
                    ed->config.explorer_view = ed->explorer.view;
                    break;
                }
            }
            return;
        }
        if (row > ed->ui_explorer_top + 1 &&
            ed->explorer.view == EXPLORER_VIEW_FILES) {
            int index = ed->explorer.scroll_top +
                        (row - ed->ui_explorer_top - 2);
            if (index >= 0 && (size_t)index < ed->explorer.count) {
                ed->explorer.selected = index;
                const explorer_node_t *node =
                    &ed->explorer.nodes[index];
                if (node->is_dir) {
                    explorer_toggle(&ed->explorer);
                } else if (editor_open_path(ed, node->path)) {
                    ed->focus = FOCUS_EDITOR;
                }
            }
        } else if (row > ed->ui_explorer_top + 1 &&
                   ed->explorer.view == EXPLORER_VIEW_GIT &&
                   ed->git.in_repo) {
            int index = ed->explorer.git_scroll +
                        (row - ed->ui_explorer_top - 2);
            if (index >= 0 && (size_t)index < ed->git.count) {
                ed->explorer.git_selected = index;
                char path[2048];
                snprintf(path, sizeof(path), "%s/%s", ed->git.root,
                         ed->git.entries[index].path);
                if (editor_open_path(ed, path)) {
                    git_load_diff_marks(&ed->git, path,
                                        (int)cur_doc(ed)->buf.line_count);
                    ed->focus = FOCUS_EDITOR;
                }
            }
        } else if (row > ed->ui_explorer_top + 1 &&
                   ed->explorer.view == EXPLORER_VIEW_OUTLINE &&
                   ed->lsp != NULL) {
            document_t *adoc = cur_doc(ed);
            size_t count = lsp_outline_count(ed->lsp, adoc);
            int index = ed->explorer.outline_scroll +
                        (row - ed->ui_explorer_top - 2);
            if (index >= 0 && (size_t)index < count) {
                ed->explorer.outline_selected = index;
                const lsp_outline_symbol_t *sym =
                    lsp_outline_at(ed->lsp, adoc, (size_t)index);
                if (sym != NULL) {
                    editor_lsp_goto_location(ed, NULL, sym->line, sym->character);
                }
            }
        }
        return;
    }
    cursor_t target;
    bool ok = false;
    cursor_at_mouse(ed, row, col, &target, &ok);
    if (!ok) {
        return;
    }
    ed->focus = FOCUS_EDITOR;
    buffer_t *buf = ed->buf;
    bool shift_click = (button & 4) != 0;
    time_t click_now = time(NULL);
    bool double_click = !shift_click &&
        ed->last_click_line == target.line &&
        ed->last_click_pos == target.pos &&
        click_now - ed->last_click_time <= 1;
    ed->last_click_line = target.line;
    ed->last_click_pos = target.pos;
    ed->last_click_time = click_now;
    if (double_click) {
        line_t *ln = buffer_line_at(buf, target.line);
        if (ln != NULL) {
            int a = target.pos;
            int b = target.pos;
            while (a > 0 && (isalnum((unsigned char)ln->text[a - 1]) ||
                             ln->text[a - 1] == '_')) a--;
            while (b < (int)ln->len &&
                   (isalnum((unsigned char)ln->text[b]) ||
                    ln->text[b] == '_')) b++;
            ed->sel_anchor = (cursor_t){ target.line, a };
            buf->cursor = (cursor_t){ target.line, b };
            buffer_clamp_cursor(buf);
            nav_reset_goal(ed);
            ed->sel_active = b > a;
            ed->mouse_selecting = false;
            return;
        }
    }
    if (shift_click) {
        if (!ed->sel_active) {
            ed->sel_anchor = buf->cursor;
        }
        buf->cursor = target;
        buffer_clamp_cursor(buf);
        nav_reset_goal(ed);
        ed->sel_active = cursor_cmp(ed->sel_anchor, buf->cursor) != 0;
    } else {
        buf->cursor = target;
        buffer_clamp_cursor(buf);
        nav_reset_goal(ed);
        ed->sel_anchor = buf->cursor;
        ed->sel_active = false;
    }
    ed->mouse_selecting = true;
}

/* ----- actions ----- */

static const char *theme_name(theme_t theme) {
    switch (theme) {
        case THEME_DEFAULT: return "default";
        case THEME_MIDNIGHT: return "midnight";
        case THEME_FOREST: return "forest";
        case THEME_AMBER: return "amber";
        case THEME_OCEAN: return "ocean";
        case THEME_SUNSET: return "sunset";
        case THEME_MONO: return "mono";
    }
    return "default";
}

static const char *color_mode_name(color_mode_t mode) {
    switch (mode) {
        case COLOR_AUTO: return "auto";
        case COLOR_256: return "256";
        case COLOR_16: return "16";
        case COLOR_TRUECOLOR: return "truecolor";
        case COLOR_OFF: return "off";
    }
    return "auto";
}

static const char *line_numbers_name(line_numbers_t mode) {
    switch (mode) {
        case LINE_NUMBERS_ABSOLUTE: return "absolute";
        case LINE_NUMBERS_RELATIVE: return "relative";
        case LINE_NUMBERS_OFF: return "off";
    }
    return "absolute";
}

void editor_do_action(editor_t *ed, action_id_t action) {
    switch (action) {
        case ACT_SAVE:
            try_save(ed);
            break;
        case ACT_SAVE_AS: {
            document_t *doc = cur_doc(ed);
            const char *prefill = doc != NULL
                ? (doc->path != NULL ? doc->path : doc->untitled)
                : "";
            start_save_as_prompt(ed, prefill);
            break;
        }
        case ACT_QUIT:
            request_quit_shortcut(ed);
            break;
        case ACT_CLOSE_TAB:
            close_current(ed, false);
            break;
        case ACT_NEW_TAB:
            new_untitled(ed);
            break;
        case ACT_OPEN_FILE:
            start_open_prompt(ed);
            break;
        case ACT_OPEN_FOLDER:
            start_open_folder_prompt(ed);
            break;
        case ACT_QUICK_OPEN:
            start_quick_open(ed);
            break;
        case ACT_NEXT_TAB:
            switch_to_tab(ed, ed->active + 1);
            break;
        case ACT_PREV_TAB:
            switch_to_tab(ed, ed->active - 1);
            break;
        case ACT_UNDO:
            editor_undo(ed);
            break;
        case ACT_REDO:
            editor_redo(ed);
            break;
        case ACT_DUPLICATE_LINE:
            duplicate_line(ed);
            break;
        case ACT_DELETE_LINE:
            delete_line(ed);
            break;
        case ACT_MOVE_LINE_UP:
            move_line(ed, -1);
            break;
        case ACT_MOVE_LINE_DOWN:
            move_line(ed, 1);
            break;
        case ACT_INDENT_LINE:
            indent_lines(ed, true);
            break;
        case ACT_DEDENT_LINE:
            indent_lines(ed, false);
            break;
        case ACT_COPY:
            copy_selection(ed);
            break;
        case ACT_CUT:
            cut_selection(ed);
            break;
        case ACT_PASTE:
            paste_clipboard(ed);
            break;
        case ACT_SELECT_ALL:
            select_all(ed);
            break;
        case ACT_DELETE_WORD_BACK:
            delete_word_back(ed);
            break;
        case ACT_DELETE_WORD_FORWARD:
            delete_word_forward(ed);
            break;
        case ACT_SEARCH:
            start_search_prompt(ed, true);
            break;
        case ACT_SEARCH_NEXT:
            if (ed->search_len > 0) {
                editor_search(ed, ed->search_query, ed->search_len, true);
            } else {
                start_search_prompt(ed, false);
            }
            break;
        case ACT_COMMAND_LINE:
            start_command_prompt(ed);
            break;
        case ACT_HELP:
            ed->help_visible = true;
            break;
        case ACT_INSERT_MODE:
            ed->mode = MODE_INSERT;
            break;
        case ACT_NORMAL_MODE:
            ed->mode = MODE_NORMAL;
            break;
        case ACT_CYCLE_LINE_NUMBERS:
            ed->config.line_numbers =
                (line_numbers_t)((ed->config.line_numbers + 1) % 3);
            editor_set_message(ed, false, "Line numbers: %s",
                               line_numbers_name(ed->config.line_numbers));
            break;
        case ACT_CYCLE_THEME:
            ed->config.theme =
                (theme_t)((ed->config.theme + 1) % 7);
            editor_set_message(ed, false, "Theme: %s",
                               theme_name(ed->config.theme));
            break;
        case ACT_CYCLE_COLORS:
            ed->config.colors =
                (color_mode_t)((ed->config.colors + 1) % 5);
            editor_set_message(ed, false, "Colors: %s",
                               color_mode_name(ed->config.colors));
            break;
        case ACT_TOGGLE_WORD_WRAP:
            ed->config.word_wrap = !ed->config.word_wrap;
            editor_set_message(ed, false, "Word wrap: %s",
                               ed->config.word_wrap ? "on" : "off");
            break;
        case ACT_TOGGLE_TAB_BAR:
            ed->config.show_tabs = !ed->config.show_tabs;
            editor_set_message(ed, false, "Tab bar: %s",
                               ed->config.show_tabs ? "on" : "off");
            break;
        case ACT_FILE_START:
            move_file_start(ed);
            break;
        case ACT_FILE_END:
            move_file_end(ed);
            break;
        case ACT_FOCUS_MENU:
            cancel_prompt(ed);
            if (ed->quick_open) {
                close_quick_open(ed);
            }
            open_menu(ed, 0, false);
            break;
        case ACT_TOGGLE_EXPLORER:
            ed->config.show_explorer = !ed->config.show_explorer;
            if (ed->config.show_explorer) {
                ed->focus = FOCUS_EXPLORER;
            } else if (ed->focus == FOCUS_EXPLORER) {
                ed->focus = FOCUS_EDITOR;
            }
            editor_set_message(ed, false, "Explorer: %s (%s)",
                               ed->config.show_explorer ? "on" : "off",
                               ed->config.explorer_position == SIDEBAR_LEFT
                                   ? "left" : "right");
            break;
        case ACT_CYCLE_EXPLORER_POSITION:
            ed->config.explorer_position =
                ed->config.explorer_position == SIDEBAR_LEFT
                    ? SIDEBAR_RIGHT : SIDEBAR_LEFT;
            editor_set_message(ed, false, "Explorer side: %s",
                               ed->config.explorer_position == SIDEBAR_LEFT
                                   ? "left" : "right");
            break;
        case ACT_CYCLE_EXPLORER_VIEW:
            ed->config.show_explorer = true;
            ed->focus = FOCUS_EXPLORER;
            explorer_cycle_view(&ed->explorer, 1);
            ed->config.explorer_view = ed->explorer.view;
            editor_set_message(ed, false, "Explorer view: %s",
                               explorer_view_name(ed->explorer.view));
            break;
        case ACT_EXPLORER_NARROWER:
            if (ed->config.explorer_width > 12) {
                ed->config.explorer_width -= 2;
                if (ed->config.explorer_width < 12) {
                    ed->config.explorer_width = 12;
                }
            }
            editor_set_message(ed, false, "Explorer width: %d",
                               ed->config.explorer_width);
            break;
        case ACT_EXPLORER_WIDER:
            if (ed->config.explorer_width < 60) {
                ed->config.explorer_width += 2;
                if (ed->config.explorer_width > 60) {
                    ed->config.explorer_width = 60;
                }
            }
            editor_set_message(ed, false, "Explorer width: %d",
                               ed->config.explorer_width);
            break;
        case ACT_TOGGLE_BOTTOM_PANEL:
            ed->config.show_bottom_panel = !ed->config.show_bottom_panel;
            if (ed->config.show_bottom_panel) {
                ed->focus = FOCUS_BOTTOM;
            } else if (ed->focus == FOCUS_BOTTOM) {
                ed->focus = FOCUS_EDITOR;
            }
            editor_set_message(ed, false, "Bottom panel: %s",
                               ed->config.show_bottom_panel ? "on" : "off");
            break;
        case ACT_BOTTOM_SHORTER:
            if (ed->config.bottom_panel_height > 4) {
                ed->config.bottom_panel_height--;
            }
            editor_set_message(ed, false, "Bottom panel height: %d",
                               ed->config.bottom_panel_height);
            break;
        case ACT_BOTTOM_TALLER:
            if (ed->config.bottom_panel_height < 30) {
                ed->config.bottom_panel_height++;
            }
            editor_set_message(ed, false, "Bottom panel height: %d",
                               ed->config.bottom_panel_height);
            break;
        case ACT_FOCUS_NEXT_PANE:
            if (ed->focus == FOCUS_EDITOR) {
                if (ed->config.show_explorer) {
                    ed->focus = FOCUS_EXPLORER;
                } else if (ed->config.show_bottom_panel) {
                    ed->focus = FOCUS_BOTTOM;
                } else {
                    editor_set_message(ed, false,
                                       "No side or bottom pane is open");
                }
            } else if (ed->focus == FOCUS_EXPLORER) {
                if (ed->config.show_bottom_panel) {
                    ed->focus = FOCUS_BOTTOM;
                } else {
                    ed->focus = FOCUS_EDITOR;
                }
            } else {
                ed->focus = FOCUS_EDITOR;
            }
            break;
        case ACT_PANE_SHRINK:
            if (ed->focus == FOCUS_EXPLORER) {
                if (ed->config.explorer_width > 12) {
                    ed->config.explorer_width -= 2;
                    if (ed->config.explorer_width < 12) {
                        ed->config.explorer_width = 12;
                    }
                }
                editor_set_message(ed, false, "Explorer width: %d",
                                   ed->config.explorer_width);
            } else if (ed->focus == FOCUS_BOTTOM) {
                if (ed->config.bottom_panel_height > 4) {
                    ed->config.bottom_panel_height--;
                }
                editor_set_message(ed, false, "Bottom panel height: %d",
                                   ed->config.bottom_panel_height);
            } else {
                editor_set_message(ed, false,
                                   "Focus a pane with F6 before resizing");
            }
            break;
        case ACT_PANE_GROW:
            if (ed->focus == FOCUS_EXPLORER) {
                if (ed->config.explorer_width < 60) {
                    ed->config.explorer_width += 2;
                    if (ed->config.explorer_width > 60) {
                        ed->config.explorer_width = 60;
                    }
                }
                editor_set_message(ed, false, "Explorer width: %d",
                                   ed->config.explorer_width);
            } else if (ed->focus == FOCUS_BOTTOM) {
                if (ed->config.bottom_panel_height < 30) {
                    ed->config.bottom_panel_height++;
                }
                editor_set_message(ed, false, "Bottom panel height: %d",
                                   ed->config.bottom_panel_height);
            } else {
                editor_set_message(ed, false,
                                   "Focus a pane with F6 before resizing");
            }
            break;
        case ACT_OPEN_CONFIG_EDITOR:
            open_config_editor(ed);
            break;
        case ACT_CONFIG_RELOAD:
            reload_editor_config(ed);
            break;
        case ACT_CONFIG_PATHS:
            show_config_paths(ed);
            break;
        case ACT_CONFIG_OPEN_PROJECT:
            open_project_config(ed);
            break;
        case ACT_CONFIG_OPEN_USER:
            open_user_config(ed);
            break;
        case ACT_COMMAND_PALETTE:
            open_command_palette(ed);
            break;
        case ACT_BOOKMARK_TOGGLE:
            bookmark_toggle(ed);
            break;
        case ACT_BOOKMARK_LIST:
            open_bookmarks_overlay(ed);
            break;
        case ACT_JUMP_LIST:
            open_jumps_overlay(ed);
            break;
        case ACT_TOGGLE_NERD_FONT:
            ed->config.nerd_font = !ed->config.nerd_font;
            editor_set_message(ed, false, "Nerd Font icons: %s",
                               ed->config.nerd_font ? "on" : "off");
            break;
        case ACT_TOGGLE_OSC52:
            ed->config.osc52_clipboard = !ed->config.osc52_clipboard;
            editor_set_message(ed, false, "OSC52 clipboard: %s",
                               ed->config.osc52_clipboard ? "on" : "off");
            break;
        case ACT_FORMAT_DOCUMENT:
            editor_format_document(ed);
            break;
        case ACT_LINT:
            editor_lint_file(ed);
            break;
        case ACT_DAP_TOGGLE_BREAKPOINT: {
            document_t *bdoc = cur_doc(ed);
            if (bdoc != NULL && bdoc->path != NULL) {
                bool added = dap_toggle_breakpoint(&ed->dap, bdoc->path,
                                                   bdoc->buf.cursor.line);
                editor_set_message(ed, false, "%s line %d",
                    added ? "Breakpoint added at" : "Breakpoint removed at",
                    bdoc->buf.cursor.line + 1);
            }
            break;
        }
        case ACT_DAP_START: editor_dap_start(ed); break;
        case ACT_DAP_STOP: editor_dap_stop(ed); break;
        case ACT_DAP_CONTINUE: editor_dap_command(ed, "continue"); break;
        case ACT_DAP_NEXT: editor_dap_command(ed, "next"); break;
        case ACT_DAP_STEP_IN: editor_dap_command(ed, "stepin"); break;
        case ACT_DAP_STEP_OUT: editor_dap_command(ed, "stepout"); break;
        case ACT_DAP_VARIABLES: editor_dap_variables(ed); break;
        case ACT_DAP_CALL_STACK: editor_dap_stack(ed); break;
        case ACT_CONFLICT_RESOLVER:
            start_conflict_mode(ed);
            break;
        case ACT_TERMINAL_NEW:
            editor_terminal_show(ed, true);
            editor_set_message(ed, false, "New terminal session");
            break;
        case ACT_TERMINAL_NEXT:
            if (shellterm_active(&ed->terms) == NULL) {
                editor_terminal_show(ed, false);
            } else {
                shellterm_cycle(&ed->terms, 1);
                editor_terminal_focus(ed);
            }
            editor_set_message(ed, false, "Terminal session switched");
            break;
        case ACT_TERMINAL_CLOSE:
            shellterm_close_active(&ed->terms);
            if (shellterm_active(&ed->terms) == NULL) ed->focus = FOCUS_EDITOR;
            editor_set_message(ed, false, "Terminal session closed");
            break;
        case ACT_TERMINAL_RUN_SELECTION:
            terminal_run_selection(ed);
            break;
        case ACT_GIT_STATUS:
        case ACT_GIT_REFRESH:
            editor_git_refresh(ed);
            editor_set_message(ed, false, "Git: %s, %zu change%s",
                               ed->git.branch[0] ? ed->git.branch : "repository",
                               ed->git.count, ed->git.count == 1 ? "" : "s");
            break;
        case ACT_GIT_STAGE: {
            char path[1024];
            if (git_selected_path(ed, path, sizeof(path))) git_stage_path(ed, path, false);
            else editor_set_message(ed, true, "No file to stage");
            break;
        }
        case ACT_GIT_UNSTAGE: {
            char path[1024];
            if (git_selected_path(ed, path, sizeof(path))) git_stage_path(ed, path, true);
            else editor_set_message(ed, true, "No file to unstage");
            break;
        }
        case ACT_GIT_COMMIT:
            start_git_commit_prompt(ed);
            break;
        case ACT_GIT_BRANCHES:
            git_open_branches(ed);
            break;
        case ACT_GIT_DIFF:
            git_show_diff(ed);
            break;
        case ACT_TASK_BUILD:
        case ACT_TASK_RUN:
        case ACT_TASK_TEST: {
            const char *name = action == ACT_TASK_BUILD ? "build" :
                               action == ACT_TASK_RUN ? "run" : "test";
            char command[512];
            if (task_resolve_command(ed, name, command, sizeof(command))) {
                task_start(ed, name, command);
            }
            break;
        }
        case ACT_TASK_CUSTOM:
            start_task_prompt(ed);
            break;
        case ACT_TASK_STOP:
            task_stop(ed);
            editor_set_message(ed, false, "Task stopped");
            break;
        case ACT_TASK_OUTPUT:
            ed->config.show_bottom_panel = true;
            ed->bottom_tab = 2;
            ed->focus = FOCUS_BOTTOM;
            break;
        case ACT_TASK_ERRORS:
            open_task_errors(ed);
            break;
        case ACT_LSP_TOGGLE:
            ed->config.lsp_enabled = !ed->config.lsp_enabled;
            if (ed->config.lsp_enabled) {
                lsp_start(ed->lsp);
            } else {
                lsp_stop(ed->lsp);
                if (ed->lsp != NULL) lsp_popup_close(ed->lsp);
                editor_set_message(ed, false, locale_tr("msg.lsp_disabled", "LSP disabled"));
            }
            break;
        case ACT_LSP_COMPLETION:
            lsp_request_completion(ed->lsp, cur_doc(ed));
            break;
        case ACT_LSP_HOVER:
            lsp_request_hover(ed->lsp, cur_doc(ed));
            break;
        case ACT_LSP_DEFINITION:
            lsp_request_definition(ed->lsp, cur_doc(ed), 1);
            break;
        case ACT_LSP_DECLARATION:
            lsp_request_definition(ed->lsp, cur_doc(ed), 2);
            break;
        case ACT_LSP_TYPE_DEF:
            lsp_request_definition(ed->lsp, cur_doc(ed), 3);
            break;
        case ACT_LSP_IMPLEMENTATION:
            lsp_request_definition(ed->lsp, cur_doc(ed), 4);
            break;
        case ACT_LSP_REFERENCES:
            lsp_request_references(ed->lsp, cur_doc(ed));
            break;
        case ACT_LSP_RENAME:
            start_rename_prompt(ed);
            break;
        case ACT_LSP_FORMAT:
            lsp_request_format(ed->lsp, cur_doc(ed));
            break;
        case ACT_LSP_CODE_ACTION:
            lsp_request_code_actions(ed->lsp, cur_doc(ed));
            break;
        case ACT_LSP_DOC_SYMBOLS:
            lsp_request_document_symbols(ed->lsp, cur_doc(ed));
            break;
        case ACT_LSP_WS_SYMBOLS:
            start_ws_symbol_prompt(ed);
            break;
        case ACT_LSP_SIGNATURE:
            lsp_request_signature(ed->lsp, cur_doc(ed));
            break;
        case ACT_LSP_START:
            lsp_start(ed->lsp);
            break;
        case ACT_LSP_STOP:
            lsp_stop(ed->lsp);
            editor_set_message(ed, false, locale_tr("msg.lsp_stopped", "LSP servers stopped"));
            break;
        case ACT_LSP_RESTART:
            lsp_restart(ed->lsp);
            break;
        case ACT_LSP_STATUS:
            lsp_server_status(ed->lsp);
            break;
        case ACT_LSP_INCOMING_CALLS:
            lsp_request_incoming_calls(ed->lsp, cur_doc(ed));
            break;
        case ACT_LSP_OUTGOING_CALLS:
            lsp_request_outgoing_calls(ed->lsp, cur_doc(ed));
            break;
        case ACT_PROJECT_FIND:
            start_project_find_prompt(ed);
            break;
        case ACT_PROJECT_REPLACE:
            start_project_replace_find_prompt(ed);
            break;
        case ACT_RECENT_FILES:
            open_recent_overlay(ed);
            break;
        case ACT_TOGGLE_COMMENT:
            toggle_comment(ed);
            break;
        case ACT_SURROUND:
            start_surround_prompt(ed);
            break;
        case ACT_WORD_COMPLETE:
            complete_word(ed);
            break;
        case ACT_SNIPPET:
            start_snippet_prompt(ed);
            break;
        case ACT_ADD_CURSOR_BELOW:
            multi_cursor_add(ed, 1);
            break;
        case ACT_ADD_CURSOR_ABOVE:
            multi_cursor_add(ed, -1);
            break;
        case ACT_CLEAR_CURSORS:
            multi_cursor_clear(ed);
            break;
        case ACT_SPLIT_VERTICAL:
            split_open_vertical(ed);
            break;
        case ACT_CLOSE_SPLIT:
            split_close(ed);
            editor_set_message(ed, false, "Split closed");
            break;
        case ACT_FOCUS_OTHER_PANE:
            split_focus_other(ed);
            break;
        case ACT_TOGGLE_FOLD:
            doc_toggle_fold(ed);
            break;
        case ACT_TAB_MOVE_LEFT:
        case ACT_TAB_MOVE_RIGHT: {
            int delta = action == ACT_TAB_MOVE_LEFT ? -1 : 1;
            int target = ed->active + delta;
            if (target >= 0 && (size_t)target < ed->doc_count) {
                document_t *old_active = &ed->docs[ed->active];
                document_t *old_target = &ed->docs[target];
                document_t tmp = *old_active;
                *old_active = *old_target;
                *old_target = tmp;
                if (ed->lsp != NULL) {
                    lsp_rebind_documents(ed->lsp, old_active, old_target);
                }
                ed->active = target;
                sync_active(ed);
                editor_set_message(ed, false, "Moved tab");
            }
            break;
        }
        case ACT_NONE:
        default:
            break;
    }
}

/* ----- dispatch ----- */

static bool handle_global_key(editor_t *ed, int key) {
    action_id_t action = keymap_lookup(key);
    if (action != ACT_NONE) {
        end_typing_group(ed);
        editor_do_action(ed, action);
        return true;
    }
    return false;
}

static int map_shift_key(int key, bool *extend) {
    *extend = false;
    switch (key) {
        case KEY_SHIFT_UP: *extend = true; return KEY_UP;
        case KEY_SHIFT_DOWN: *extend = true; return KEY_DOWN;
        case KEY_SHIFT_LEFT: *extend = true; return KEY_LEFT;
        case KEY_SHIFT_RIGHT: *extend = true; return KEY_RIGHT;
        case KEY_SHIFT_HOME: *extend = true; return KEY_HOME;
        case KEY_SHIFT_END: *extend = true; return KEY_END;
        case KEY_SHIFT_PGUP: *extend = true; return KEY_PGUP;
        case KEY_SHIFT_PGDN: *extend = true; return KEY_PGDN;
        case KEY_CTRL_SHIFT_LEFT: *extend = true; return KEY_CTRL_LEFT;
        case KEY_CTRL_SHIFT_RIGHT: *extend = true; return KEY_CTRL_RIGHT;
        case KEY_CTRL_SHIFT_HOME: *extend = true; return KEY_CTRL_HOME;
        case KEY_CTRL_SHIFT_END: *extend = true; return KEY_CTRL_END;
        default: return key;
    }
}

static void selection_prepare_move(editor_t *ed, bool extend) {
    buffer_clamp_cursor(ed->buf);
    if (extend) {
        if (!ed->sel_active) {
            ed->sel_anchor = ed->buf->cursor;
            ed->sel_active = true;
        }
    } else {
        clear_selection(ed);
    }
}

static void selection_finish_move(editor_t *ed) {
    if (ed->sel_active &&
        cursor_cmp(ed->sel_anchor, ed->buf->cursor) == 0) {
        clear_selection(ed);
    }
}

static bool handle_navigation_key(editor_t *ed, int key) {
    bool extend = false;
    int base = map_shift_key(key, &extend);
    if (base == KEY_DELETE) {
        do_delete(ed);
        return true;
    }
    bool nav_key = base == KEY_UP || base == KEY_DOWN ||
                   base == KEY_LEFT || base == KEY_RIGHT ||
                   base == KEY_HOME || base == KEY_END ||
                   base == KEY_PGUP || base == KEY_PGDN ||
                   base == KEY_CTRL_LEFT || base == KEY_CTRL_RIGHT ||
                   base == KEY_CTRL_HOME || base == KEY_CTRL_END ||
                   base == KEY_CTRL_UP || base == KEY_CTRL_DOWN;
    if (!extend && ed->sel_active && nav_key) {
        cursor_t a = ed->sel_anchor;
        cursor_t b = ed->buf->cursor;
        if (cursor_cmp(a, b) > 0) {
            cursor_t tmp = a;
            a = b;
            b = tmp;
        }
        bool collapse = false;
        bool horizontal = false;
        if (base == KEY_LEFT || base == KEY_CTRL_LEFT) {
            ed->buf->cursor = a;
            collapse = true;
            horizontal = true;
        } else if (base == KEY_RIGHT || base == KEY_CTRL_RIGHT) {
            ed->buf->cursor = b;
            collapse = true;
            horizontal = true;
        } else if (base == KEY_UP || base == KEY_PGUP) {
            ed->buf->cursor = a;
            collapse = true;
        } else if (base == KEY_DOWN || base == KEY_PGDN) {
            ed->buf->cursor = b;
            collapse = true;
        }
        if (collapse) {
            buffer_clamp_cursor(ed->buf);
            clear_selection(ed);
            nav_reset_goal(ed);
            if (horizontal) {
                return true;
            }
        } else {
            clear_selection(ed);
        }
    }
    switch (base) {
        case KEY_UP:
            selection_prepare_move(ed, extend);
            move_vertical(ed, -1);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_DOWN:
            selection_prepare_move(ed, extend);
            move_vertical(ed, 1);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_LEFT:
            selection_prepare_move(ed, extend);
            move_left(ed);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_RIGHT:
            selection_prepare_move(ed, extend);
            move_right(ed);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_HOME:
            selection_prepare_move(ed, extend);
            move_home(ed);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_END:
            selection_prepare_move(ed, extend);
            move_end(ed);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_PGUP:
            selection_prepare_move(ed, extend);
            move_page(ed, -1);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_PGDN:
            selection_prepare_move(ed, extend);
            move_page(ed, 1);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_CTRL_LEFT:
            selection_prepare_move(ed, extend);
            move_word_left(ed);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_CTRL_RIGHT:
            selection_prepare_move(ed, extend);
            move_word_right(ed);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_CTRL_HOME:
            selection_prepare_move(ed, extend);
            move_file_start(ed);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_CTRL_END:
            selection_prepare_move(ed, extend);
            move_file_end(ed);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_CTRL_UP:
            selection_prepare_move(ed, extend);
            move_paragraph(ed, -1);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        case KEY_CTRL_DOWN:
            selection_prepare_move(ed, extend);
            move_paragraph(ed, 1);
            if (extend) {
                selection_finish_move(ed);
            }
            return true;
        default:
            return false;
    }
}
static void handle_insert_key(editor_t *ed, int key) {
    if (key == '\x1b') {
        clear_selection(ed);
        clear_search_highlight(ed);
        if (ed->lsp != NULL) {
            lsp_cancel_completion(ed->lsp, cur_doc(ed));
        }
        multi_cursor_clear(ed);
        ed->snippet_session_active = false;
        ed->mode = MODE_NORMAL;
        return;
    }
    if (handle_global_key(ed, key)) {
        return;
    }
    if (handle_navigation_key(ed, key)) {
        return;
    }
    document_t *ro_doc = cur_doc(ed);
    if (ro_doc != NULL && ro_doc->read_only) {
        editor_set_message(ed, true, "Read-only file (use :w path to save elsewhere)");
        return;
    }

    if (ed->snippet_session_active && (key == '\t' || key == KEY_BACKTAB)) {
        if (ed->snippet_tab_count > 0) {
            if (key == '\t') {
                ed->snippet_tab_index++;
                if (ed->snippet_tab_index >= ed->snippet_tab_count) {
                    ed->snippet_session_active = false;
                    clear_selection(ed);
                }
            } else if (ed->snippet_tab_index > 0) {
                ed->snippet_tab_index--;
            }
            if (ed->snippet_session_active) {
                snippet_tabstop_t *t =
                    &ed->snippet_tabs[ed->snippet_tab_index];
                line_t *ln = buffer_line_at(ed->buf, t->line);
                if (ln != NULL) {
                    if ((size_t)t->end > ln->len) t->end = (int)ln->len;
                    ed->sel_anchor = (cursor_t){ t->line, t->start };
                    ed->buf->cursor = (cursor_t){ t->line, t->end };
                    ed->sel_active = t->end > t->start;
                }
            }
        }
        return;
    }
    if (key == KEY_BACKTAB) {
        editor_do_action(ed, ACT_DEDENT_LINE);
        return;
    }

    if (key == '\r' || key == '\n') {
        if (ed->lsp != NULL) lsp_cancel_completion(ed->lsp, cur_doc(ed));
        insert_newline(ed);
    } else if (key == 127 || key == 8) {
        if (ed->lsp != NULL) lsp_cancel_completion(ed->lsp, cur_doc(ed));
        do_backspace(ed);
    } else if (key == '\t') {
        if (ed->config.auto_indent && ed->buf != NULL) {
            buffer_clamp_cursor(ed->buf);
            line_t *ln = buffer_line_at(ed->buf, ed->buf->cursor.line);
            cursor_t start = ed->buf->cursor;
            if (ln != NULL) {
                int p = start.pos;
                while (p > 0 && (isalnum((unsigned char)ln->text[p - 1]) ||
                                 ln->text[p - 1] == '_')) p--;
                size_t plen = (size_t)(start.pos - p);
                if (plen > 0 && plen < 64) {
                    char trigger[64];
                    memcpy(trigger, ln->text + p, plen);
                    trigger[plen] = '\0';
                    document_t *doc = cur_doc(ed);
                    const char *snip = doc != NULL
                        ? snippet_lookup(ed, doc->language, trigger) : NULL;
                    if (snip != NULL) {
                        ed->buf->cursor = (cursor_t){ start.line, p };
                        ed->sel_anchor = (cursor_t){ start.line, p };
                        ed->buf->cursor = start;
                        ed->sel_active = true;
                        delete_selection_ops(ed);
                        insert_snippet(ed, snip);
                        return;
                    }
                }
            }
        }
        begin_typing_group(ed);
        insert_char(ed, '\t');
    } else if (key >= 32 && key <= 126) {
        if (ed->snippet_session_active) {
            /* Editing leaves the active tabstop sequence. */
            ed->snippet_session_active = false;
        }
        begin_typing_group(ed);
        insert_char(ed, (char)key);
    }
}

static void handle_normal_key(editor_t *ed, int key) {
    if (key == '\x1b') {
        clear_selection(ed);
        clear_search_highlight(ed);
        ed->pending_g = false;
        ed->pending_z = false;
        multi_cursor_clear(ed);
        open_menu(ed, 0, false);
        return;
    }
    if (ed->pending_z) {
        ed->pending_z = false;
        if (key == 'a' && doc_toggle_fold(ed)) {
            return;
        }
    }
    if (key == 'z') {
        ed->pending_z = true;
        return;
    }
    if (ed->pending_g) {
        ed->pending_g = false;
        if (key == 'd') {
            lsp_request_definition(ed->lsp, cur_doc(ed), 1);
        } else if (key == 'D') {
            lsp_request_definition(ed->lsp, cur_doc(ed), 2);
        } else if (key == 'y') {
            lsp_request_definition(ed->lsp, cur_doc(ed), 3);
        } else if (key == 'i') {
            lsp_request_definition(ed->lsp, cur_doc(ed), 4);
        } else if (key == 'r') {
            lsp_request_references(ed->lsp, cur_doc(ed));
        } else if (key == 'c') {
            toggle_comment(ed);
        } else if (key == 's') {
            start_snippet_prompt(ed);
        }
        return;
    }
    if (handle_global_key(ed, key)) {
        return;
    }
    if (key == 'g') {
        ed->pending_g = true;
        return;
    }
    if (key == 'K') {
        lsp_request_hover(ed->lsp, cur_doc(ed));
        return;
    }
    if (handle_navigation_key(ed, key)) {
        return;
    }

    switch (key) {
        case '%':
            jump_matching_bracket(ed);
            return;
        case 'S':
            start_surround_prompt(ed);
            return;
        case '\t':
            editor_do_action(ed, ACT_INDENT_LINE);
            return;
        case KEY_BACKTAB:
            editor_do_action(ed, ACT_DEDENT_LINE);
            return;
        case 'i':
            clear_selection(ed);
            ed->mode = MODE_INSERT;
            return;
        case 'a':
            clear_selection(ed);
            move_right(ed);
            ed->mode = MODE_INSERT;
            return;
        case 'I':
            clear_selection(ed);
            move_first_nonblank(ed);
            ed->mode = MODE_INSERT;
            return;
        case 'A':
            clear_selection(ed);
            move_end(ed);
            ed->mode = MODE_INSERT;
            return;
        case ':':
            clear_selection(ed);
            start_command_prompt(ed);
            return;
        case '/':
            clear_selection(ed);
            start_search_prompt(ed, false);
            return;
        default:
            return;
    }
}

static void activate_explorer_node(editor_t *ed, size_t index) {
    if (index >= ed->explorer.count) {
        return;
    }
    ed->explorer.selected = (int)index;
    explorer_node_t *node = &ed->explorer.nodes[index];
    if (node->is_dir) {
        explorer_toggle(&ed->explorer);
        return;
    }
    if (editor_open_path(ed, node->path)) {
        ed->focus = FOCUS_EDITOR;
    }
}

static void handle_explorer_key(editor_t *ed, int key) {
    if (key == '\x1b') {
        ed->focus = FOCUS_EDITOR;
        return;
    }
    if (handle_global_key(ed, key)) {
        return;
    }
    if (key == ':') {
        start_command_prompt(ed);
        return;
    }
    if (key == '/') {
        ed->focus = FOCUS_EDITOR;
        start_search_prompt(ed, false);
        return;
    }
    explorer_t *ex = &ed->explorer;
    if (key == '\t') {
        explorer_cycle_view(ex, 1);
        ed->config.explorer_view = ex->view;
        return;
    }
    if (key == KEY_BACKTAB) {
        explorer_cycle_view(ex, -1);
        ed->config.explorer_view = ex->view;
        return;
    }
    if (key >= '1' && key <= '3') {
        ex->view = (explorer_view_t)(key - '1');
        ed->config.explorer_view = ex->view;
        return;
    }
    if (key == '+' || key == '=') {
        if (ed->config.explorer_width < 60) {
            ed->config.explorer_width += 2;
            if (ed->config.explorer_width > 60) {
                ed->config.explorer_width = 60;
            }
        }
        editor_set_message(ed, false, "Explorer width: %d",
                           ed->config.explorer_width);
        return;
    }
    if (key == '-' || key == '_') {
        if (ed->config.explorer_width > 12) {
            ed->config.explorer_width -= 2;
            if (ed->config.explorer_width < 12) {
                ed->config.explorer_width = 12;
            }
        }
        editor_set_message(ed, false, "Explorer width: %d",
                           ed->config.explorer_width);
        return;
    }
    if (ex->view == EXPLORER_VIEW_GIT) {
        size_t count = ed->git.in_repo ? ed->git.count : 0;
        if (key == KEY_UP || key == 'k') {
            if (ex->git_selected > 0) ex->git_selected--;
            return;
        }
        if (key == KEY_DOWN || key == 'j') {
            if (count > 0 && (size_t)ex->git_selected + 1 < count) ex->git_selected++;
            return;
        }
        if (key == KEY_HOME || key == 'g') { ex->git_selected = 0; return; }
        if (key == KEY_END || key == 'G') {
            ex->git_selected = count > 0 ? (int)count - 1 : 0;
            return;
        }
        if (key == '\r' || key == '\n' || key == ' ' ||
            key == KEY_RIGHT || key == 'l') {
            if (count > 0 && ex->git_selected >= 0 &&
                (size_t)ex->git_selected < count) {
                char path[2048];
                snprintf(path, sizeof(path), "%s/%s",
                         ed->git.root, ed->git.entries[ex->git_selected].path);
                if (editor_open_path(ed, path)) {
                    git_load_diff_marks(&ed->git, path,
                        (int)cur_doc(ed)->buf.line_count);
                    ed->focus = FOCUS_EDITOR;
                }
            }
            return;
        }
        if (key == 's') {
            if (count > 0) {
                char path[2048];
                snprintf(path, sizeof(path), "%s/%s",
                         ed->git.root, ed->git.entries[ex->git_selected].path);
                git_stage_path(ed, path, false);
            }
            return;
        }
        if (key == 'u') {
            if (count > 0) {
                char path[2048];
                snprintf(path, sizeof(path), "%s/%s",
                         ed->git.root, ed->git.entries[ex->git_selected].path);
                git_stage_path(ed, path, true);
            }
            return;
        }
        if (key == 'S') { git_stage_all(ed, false); return; }
        if (key == 'U') { git_stage_all(ed, true); return; }
        if (key == 'c') { start_git_commit_prompt(ed); return; }
        if (key == 'b') { git_open_branches(ed); return; }
        if (key == 'r' || key == 'R') {
            editor_git_refresh(ed);
            editor_set_message(ed, false, "Git refreshed");
            return;
        }
        if (key == 'd') { git_show_diff(ed); return; }
        if (key == 'm') { start_conflict_mode(ed); return; }
        return;
    }
    if (ex->view == EXPLORER_VIEW_OUTLINE) {
        document_t *adoc = cur_doc(ed);
        size_t count = ed->lsp != NULL
            ? lsp_outline_count(ed->lsp, adoc) : 0;
        if (key == KEY_UP || key == 'k') {
            if (ex->outline_selected > 0) ex->outline_selected--;
            return;
        }
        if (key == KEY_DOWN || key == 'j') {
            if (ex->outline_selected + 1 < (int)count) {
                ex->outline_selected++;
            }
            return;
        }
        if (key == KEY_HOME || key == 'g') {
            ex->outline_selected = 0;
            return;
        }
        if (key == KEY_END || key == 'G') {
            ex->outline_selected = count > 0 ? (int)count - 1 : 0;
            return;
        }
        if (key == KEY_PGUP) {
            ex->outline_selected -= 8;
            if (ex->outline_selected < 0) ex->outline_selected = 0;
            return;
        }
        if (key == KEY_PGDN) {
            ex->outline_selected += 8;
            if (count > 0 && (size_t)ex->outline_selected >= count) {
                ex->outline_selected = (int)count - 1;
            }
            return;
        }
        if (key == '\r' || key == '\n' || key == ' ' ||
            key == KEY_RIGHT || key == 'l') {
            if (ed->lsp != NULL && count > 0) {
                const lsp_outline_symbol_t *sym =
                    lsp_outline_at(ed->lsp, adoc,
                                   (size_t)ex->outline_selected);
                if (sym != NULL) {
                    editor_lsp_goto_location(ed, NULL, sym->line,
                                             sym->character);
                }
            }
            return;
        }
        return;
    }
    if (ex->view != EXPLORER_VIEW_FILES) {
        return;
    }
    if (key == 'j') {
        key = KEY_DOWN;
    } else if (key == 'k') {
        key = KEY_UP;
    } else if (key == 'h') {
        key = KEY_LEFT;
    } else if (key == 'l') {
        key = KEY_RIGHT;
    } else if (key == 'g') {
        ex->selected = 0;
        return;
    } else if (key == 'G') {
        if (ex->count > 0) {
            ex->selected = (int)ex->count - 1;
        }
        return;
    }
    if (key == KEY_UP) {
        explorer_move(ex, -1);
        return;
    }
    if (key == KEY_DOWN) {
        explorer_move(ex, 1);
        return;
    }
    if (key == KEY_HOME || key == KEY_PGUP) {
        ex->selected = 0;
        return;
    }
    if (key == KEY_END || key == KEY_PGDN) {
        if (ex->count > 0) {
            ex->selected = (int)ex->count - 1;
        }
        return;
    }
    if (key == KEY_RIGHT) {
        const explorer_node_t *node = explorer_selected(ex);
        if (node == NULL || !node->is_dir) {
            return;
        }
        if (!node->expanded) {
            explorer_expand(ex);
        } else if ((size_t)ex->selected + 1 < ex->count &&
                   ex->nodes[ex->selected + 1].depth > node->depth) {
            ex->selected++;
        }
        return;
    }
    if (key == KEY_LEFT) {
        const explorer_node_t *node = explorer_selected(ex);
        if (node == NULL) {
            return;
        }
        if (node->is_dir && node->expanded) {
            explorer_collapse(ex);
            return;
        }
        int depth = node->depth;
        for (int i = ex->selected - 1; i >= 0; i--) {
            if (ex->nodes[i].depth < depth) {
                ex->selected = i;
                break;
            }
        }
        return;
    }
    if (key == '\r' || key == '\n' || key == ' ') {
        activate_explorer_node(ed, (size_t)ex->selected);
        return;
    }
    if (key == 'r' || key == 'R') {
        explorer_refresh(ex);
        editor_set_message(ed, false, "Explorer refreshed");
        return;
    }
}

static void handle_bottom_panel_key(editor_t *ed, int key) {
    if (ed->bottom_tab == 1) {
        if (key == '\x1b') {
            ed->focus = FOCUS_EDITOR;
            return;
        }
        shellterm_t *term = shellterm_active(&ed->terms);
        if (term == NULL || !term->alive) {
            editor_terminal_show(ed, false);
            term = shellterm_active(&ed->terms);
        }
        if (term != NULL) shellterm_send_key(term, key);
        return;
    }
    if (key == '\x1b') {
        ed->focus = FOCUS_EDITOR;
        return;
    }
    if (handle_global_key(ed, key)) {
        return;
    }
    if (key == ':') {
        start_command_prompt(ed);
        return;
    }
    if (key == '/') {
        ed->focus = FOCUS_EDITOR;
        start_search_prompt(ed, false);
        return;
    }
    if (key == '+' || key == '=') {
        if (ed->config.bottom_panel_height < 30) {
            ed->config.bottom_panel_height++;
        }
        editor_set_message(ed, false, "Bottom panel height: %d",
                           ed->config.bottom_panel_height);
        return;
    }
    if (key == '-' || key == '_') {
        if (ed->config.bottom_panel_height > 4) {
            ed->config.bottom_panel_height--;
        }
        editor_set_message(ed, false, "Bottom panel height: %d",
                           ed->config.bottom_panel_height);
        return;
    }
    if (key == '\t' || key == KEY_RIGHT || key == KEY_DOWN ||
        key == 'l') {
        ed->bottom_tab = (ed->bottom_tab + 1) % 3;
        if (ed->bottom_tab == 1) editor_terminal_focus(ed);
        return;
    }
    if (key == KEY_BACKTAB || key == KEY_LEFT || key == KEY_UP ||
        key == 'h') {
        ed->bottom_tab = (ed->bottom_tab + 1) % 3;
        return;
    }
    if (key == '1' || key == 'p' || key == 'P') {
        ed->bottom_tab = 0;
        return;
    }
    if (key == '2' || key == 't' || key == 'T') {
        editor_terminal_focus(ed);
        return;
    }
    if (key == '3' || key == 'o' || key == 'O') {
        ed->bottom_tab = 2;
        return;
    }
}

static void config_editor_adjust(editor_t *ed, int delta) {
    int index = ed->config_editor_sel;
    int count = settings_count();
    if (index < 0 || index >= count) {
        return;
    }
    bool mouse_before = ed->config.mouse;
    if (!settings_adjust(&ed->config, index, delta)) {
        return;
    }
    if (ed->config.mouse != mouse_before) {
        terminal_set_mouse(ed->config.mouse);
    }
    if (index == SETTING_EXPLORER_VIEW) {
        ed->explorer.view = ed->config.explorer_view;
    }
    if (index == SETTING_LOCALE) {
        locale_set(ed->config.locale);
    }
    apply_resource_limits(ed);
    if (index == SETTING_LSP_ENABLED) {
        if (!ed->config.lsp_enabled) {
            lsp_stop(ed->lsp);
        } else {
            lsp_start(ed->lsp);
        }
    }
    if (!ed->config.show_explorer && ed->focus == FOCUS_EXPLORER) {
        ed->focus = FOCUS_EDITOR;
    }
    if (!ed->config.show_bottom_panel && ed->focus == FOCUS_BOTTOM) {
        ed->focus = FOCUS_EDITOR;
    }
}

static void handle_config_editor_key(editor_t *ed, int key) {
    if (key == '\x1b' || key == 'q') {
        ed->config_editor_open = false;
        return;
    }
    int count = settings_count();
    if (key == KEY_UP || key == 'k') {
        if (ed->config_editor_sel > 0) {
            ed->config_editor_sel--;
        }
        return;
    }
    if (key == KEY_DOWN || key == 'j') {
        if (ed->config_editor_sel + 1 < count) {
            ed->config_editor_sel++;
        }
        return;
    }
    if (key == KEY_HOME || key == 'g') {
        ed->config_editor_sel = 0;
        return;
    }
    if (key == KEY_END || key == 'G') {
        ed->config_editor_sel = count > 0 ? count - 1 : 0;
        return;
    }
    if (key == KEY_PGUP) {
        ed->config_editor_sel -= 8;
        if (ed->config_editor_sel < 0) ed->config_editor_sel = 0;
        return;
    }
    if (key == KEY_PGDN) {
        ed->config_editor_sel += 8;
        if (ed->config_editor_sel >= count) {
            ed->config_editor_sel = count > 0 ? count - 1 : 0;
        }
        return;
    }
    if (key == KEY_LEFT || key == 'h') {
        config_editor_adjust(ed, -1);
        return;
    }
    if (key == KEY_RIGHT || key == 'l' || key == '\r' || key == '\n' ||
        key == ' ') {
        config_editor_adjust(ed, 1);
        return;
    }
    if (key == 's' || key == 'S') {
        if (ed->config_editor_project) save_ui_config(ed, true);
        else save_ui_config(ed, false);
        return;
    }
    if (key == 'p' || key == 'P') {
        save_ui_config(ed, true);
        ed->config_editor_project = true;
        return;
    }
    if (key == 't' || key == 'T') {
        ed->config_editor_project = !ed->config_editor_project;
        editor_set_message(ed, false, "Config target: %s",
                           ed->config_editor_project ? "project" : "user");
        return;
    }
    if (key == 'c' || key == 'C') {
        save_ui_config(ed, true);
        ed->config_editor_project = true;
        editor_set_message(ed, false, "Copied config to project .yalte/config.ini");
        return;
    }
    if (key == 'r' || key == 'R') {
        reload_editor_config(ed);
        return;
    }
    if (handle_global_key(ed, key)) {
        return;
    }
}

static bool handle_lsp_popup_key(editor_t *ed, int key) {
    if (ed->lsp == NULL || !lsp_popup_active(ed->lsp)) {
        return false;
    }
    const lsp_popup_t *popup = lsp_popup_get(ed->lsp);
    if (key == '\x1b') {
        lsp_popup_close(ed->lsp);
        return true;
    }
    if (key == KEY_UP || key == 'k') {
        lsp_popup_move(ed->lsp, -1);
        return true;
    }
    if (key == KEY_DOWN || key == 'j') {
        lsp_popup_move(ed->lsp, 1);
        return true;
    }
    if (key == KEY_PGUP) {
        lsp_popup_move(ed->lsp, -8);
        return true;
    }
    if (key == KEY_PGDN) {
        lsp_popup_move(ed->lsp, 8);
        return true;
    }
    if ((key == '\r' || key == '\n' || key == '\t') &&
        popup != NULL) {
        lsp_popup_accept(ed, ed->lsp);
        return true;
    }
    lsp_popup_close(ed->lsp);
    return false;
}

static size_t workflow_overlay_count(editor_t *ed) {
    if (ed->wf_overlay_kind == 0) return ed->wf_results.count;
    if (ed->wf_overlay_kind == 2) return ed->task_errors.count;
    if (ed->wf_overlay_kind == 3) return ed->git.branch_count;
    if (ed->wf_overlay_kind == 4) return (size_t)ed->palette_count;
    if (ed->wf_overlay_kind == 5) return ed->bookmark_count;
    if (ed->wf_overlay_kind == 6) return ed->jump_count;
    if (ed->wf_overlay_kind == 7) return action_count();
    return ed->wf_recent.count;
}

static void handle_workflow_overlay_key(editor_t *ed, int key) {
    size_t count = workflow_overlay_count(ed);
    if (ed->wf_overlay_kind == 4) {
        if (key == '\x1b') {
            close_workflow_overlay(ed);
            return;
        }
        if ((key == 127 || key == 8) && ed->palette_query_len > 0) {
            ed->palette_query[--ed->palette_query_len] = '\0';
            ed->wf_overlay_sel = 0;
            palette_refresh(ed);
            return;
        }
        if (key >= 32 && key < 127) {
            if (ed->palette_query_len + 1 < sizeof(ed->palette_query)) {
                ed->palette_query[ed->palette_query_len++] = (char)key;
                ed->palette_query[ed->palette_query_len] = '\0';
                ed->wf_overlay_sel = 0;
                palette_refresh(ed);
            }
            return;
        }
    } else if (ed->wf_overlay_kind == 5 && key == 'd') {
        if (count > 0 && ed->wf_overlay_sel >= 0 &&
            (size_t)ed->wf_overlay_sel < count) {
            size_t i = (size_t)ed->wf_overlay_sel;
            memmove(&ed->bookmarks[i], &ed->bookmarks[i + 1],
                    (ed->bookmark_count - i - 1) * sizeof(jump_pos_t));
            ed->bookmark_count--;
            bookmark_save(ed);
            if (ed->bookmark_count == 0) close_workflow_overlay(ed);
        }
        return;
    } else if (key == '\x1b' || key == 'q') {
        close_workflow_overlay(ed);
        return;
    }
    if (key == KEY_UP || key == 'k') {
        if (ed->wf_overlay_sel > 0) ed->wf_overlay_sel--;
        return;
    }
    if (key == KEY_DOWN || key == 'j') {
        if (count > 0 && (size_t)ed->wf_overlay_sel + 1 < count) {
            ed->wf_overlay_sel++;
        }
        return;
    }
    if (key == KEY_PGUP) {
        ed->wf_overlay_sel -= 10;
        if (ed->wf_overlay_sel < 0) ed->wf_overlay_sel = 0;
        return;
    }
    if (key == KEY_PGDN) {
        ed->wf_overlay_sel += 10;
        if (count > 0 && (size_t)ed->wf_overlay_sel >= count) {
            ed->wf_overlay_sel = (int)count - 1;
        }
        return;
    }
    if (key == KEY_HOME) {
        ed->wf_overlay_sel = 0;
        return;
    }
    if (key == KEY_END) {
        ed->wf_overlay_sel = count > 0 ? (int)count - 1 : 0;
        return;
    }
    if (key == '\r' || key == '\n') {
        if (count == 0 || ed->wf_overlay_sel < 0 ||
            (size_t)ed->wf_overlay_sel >= count) {
            close_workflow_overlay(ed);
            return;
        }
        if (ed->wf_overlay_kind == 4) {
            action_id_t action =
                ed->palette_items[ed->wf_overlay_sel];
            close_workflow_overlay(ed);
            editor_do_action(ed, action);
        } else if (ed->wf_overlay_kind == 5 || ed->wf_overlay_kind == 6) {
            jump_pos_t target = ed->wf_overlay_kind == 5
                ? ed->bookmarks[ed->wf_overlay_sel]
                : ed->jumplist[ed->wf_overlay_sel];
            close_workflow_overlay(ed);
            jump_record(ed);
            if (editor_open_path(ed, target.path)) {
                document_t *doc = cur_doc(ed);
                if (doc != NULL) {
                    doc->buf.cursor.line = target.line;
                    doc->buf.cursor.pos = target.col;
                    buffer_clamp_cursor(&doc->buf);
                    nav_reset_goal(ed);
                    clear_selection(ed);
                }
                ed->focus = FOCUS_EDITOR;
            }
        } else if (ed->wf_overlay_kind == 7) {
            const action_def_t *adef = action_at((size_t)ed->wf_overlay_sel + 1);
            action_id_t action = adef != NULL ? adef->id : ACT_NONE;
            close_workflow_overlay(ed);
            if (action != ACT_NONE) editor_do_action(ed, action);
        } else if (ed->wf_overlay_kind == 0 || ed->wf_overlay_kind == 2) {
            wf_match_t *match = (ed->wf_overlay_kind == 0
                ? &ed->wf_results.items[ed->wf_overlay_sel]
                : &ed->task_errors.items[ed->wf_overlay_sel]);
            char path[2048];
            snprintf(path, sizeof(path), "%s", match->path);
            int line = match->line;
            int col = match->column;
            close_workflow_overlay(ed);
            jump_record(ed);
            if (editor_open_path(ed, path)) {
                document_t *doc = cur_doc(ed);
                if (doc != NULL) {
                    doc->buf.cursor.line = line;
                    doc->buf.cursor.pos = col;
                    buffer_clamp_cursor(&doc->buf);
                    nav_reset_goal(ed);
                    clear_selection(ed);
                }
                ed->focus = FOCUS_EDITOR;
            }
        } else if (ed->wf_overlay_kind == 3) {
            char branch[256];
            snprintf(branch, sizeof(branch), "%s",
                     ed->git.branches[ed->wf_overlay_sel]);
            close_workflow_overlay(ed);
            if (branch[0] != '\0') git_checkout_branch(ed, branch);
        } else {
            char *path = ed->wf_recent.paths[ed->wf_overlay_sel];
            char chosen[1024];
            snprintf(chosen, sizeof(chosen), "%s", path != NULL ? path : "");
            close_workflow_overlay(ed);
            if (chosen[0] != '\0') {
                editor_open_path(ed, chosen);
                ed->focus = FOCUS_EDITOR;
            }
        }
        return;
    }
}

static void handle_key(editor_t *ed, int key) {
    if (ed->config_editor_open) {
        handle_config_editor_key(ed, key);
    } else if (is_prompt_mode(ed->mode)) {
        handle_prompt_key(ed, key);
    } else if (ed->wf_overlay_open) {
        handle_workflow_overlay_key(ed, key);
    } else if (ed->lsp != NULL && lsp_popup_active(ed->lsp)) {
        if (handle_lsp_popup_key(ed, key)) {
            return;
        }
        if (ed->focus == FOCUS_EXPLORER) {
            handle_explorer_key(ed, key);
        } else if (ed->focus == FOCUS_BOTTOM) {
            handle_bottom_panel_key(ed, key);
        } else if (ed->mode == MODE_NORMAL) {
            handle_normal_key(ed, key);
        } else {
            handle_insert_key(ed, key);
        }
    } else if (ed->mode == MODE_CONFLICT) {
        handle_conflict_key(ed, key);
    } else if (ed->focus == FOCUS_EXPLORER) {
        handle_explorer_key(ed, key);
    } else if (ed->focus == FOCUS_BOTTOM) {
        handle_bottom_panel_key(ed, key);
    } else if (ed->mode == MODE_NORMAL) {
        handle_normal_key(ed, key);
    } else {
        handle_insert_key(ed, key);
    }
}

bool editor_frontend_open_path(editor_t *ed, const char *path) {
    if (ed == NULL || path == NULL) return false;
    return editor_open_path(ed, path);
}

void editor_frontend_new_tab(editor_t *ed) {
    if (ed == NULL) return;
    new_untitled(ed);
}

void editor_frontend_switch_tab(editor_t *ed, int index) {
    if (ed == NULL || index < 0 || (size_t)index >= ed->doc_count) return;
    if (ed->active == index) return;
    switch_to_tab(ed, index);
}

bool editor_frontend_close_tab(editor_t *ed, bool force) {
    if (ed == NULL) return false;
    size_t before = ed->doc_count;
    close_current(ed, force);
    bool closed = ed->doc_count != before;
    ed->running = true;
    return closed;
}

bool editor_frontend_save(editor_t *ed, const char *path) {
    if (ed == NULL) return false;
    if (path != NULL && *path != '\0') return save_as_file(ed, path);
    return try_save(ed);
}

bool editor_frontend_execute(editor_t *ed, const char *command) {
    if (ed == NULL || command == NULL) return false;
    char buf[PROMPT_CAP];
    snprintf(buf, sizeof(buf), "%s", command);
    ed->mode = MODE_NORMAL;
    run_command(ed, buf);
    return true;
}


void editor_frontend_sync_text(editor_t *ed, const char *text, size_t len,
                               int line, int byte_col, bool modified) {
    if (ed == NULL) return;
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    buffer_set_text(&doc->buf, text != NULL ? text : "", len);
    if (line < 0) line = 0;
    if ((size_t)line >= doc->buf.line_count) line = (int)doc->buf.line_count - 1;
    if (line < 0) line = 0;
    doc->buf.cursor.line = line;
    doc->buf.cursor.pos = byte_col < 0 ? 0 : byte_col;
    buffer_clamp_cursor(&doc->buf);
    doc->highlights_dirty = true;
    doc->syntax_dirty_line = 0;
    wrap_invalidate(doc);
    if (doc->fold_line_count != doc->buf.line_count) doc_clear_folds(doc);
    if (ed->lsp != NULL) lsp_notify_change(ed->lsp, doc);
    if (modified) {
        doc->undo.saved_valid = false;
    } else {
        undo_mark_saved(&doc->undo);
        doc->buf.dirty = false;
    }
}

void editor_frontend_sync_cursor(editor_t *ed, int line, int byte_col) {
    if (ed == NULL) return;
    document_t *doc = cur_doc(ed);
    if (doc == NULL) return;
    if (line < 0) line = 0;
    if ((size_t)line >= doc->buf.line_count) line = (int)doc->buf.line_count - 1;
    if (line < 0) line = 0;
    doc->buf.cursor.line = line;
    doc->buf.cursor.pos = byte_col < 0 ? 0 : byte_col;
    buffer_clamp_cursor(&doc->buf);
    if (ed->lsp != NULL) {
        lsp_schedule_auto_completion(ed->lsp, doc);
    }
}

void editor_frontend_set_config(editor_t *ed, const config_t *cfg) {
    if (ed == NULL || cfg == NULL) return;
    ed->config = *cfg;
    apply_resource_limits(ed);
    locale_set(ed->config.locale);
    keymap_init(&ed->config);
    terminal_set_mouse(ed->config.mouse);
}

void editor_frontend_load_plugins(editor_t *ed) {
    if (ed != NULL) plugin_manager_load(&ed->plugins);
}

static void editor_autosave_tick_public(editor_t *ed) {
    if (ed->config.auto_save == AUTO_SAVE_AFTER_DELAY &&
        ed->autosave_dirty_since != 0 &&
        time(NULL) - ed->autosave_dirty_since >= ed->config.auto_save_delay) {
        autosave_dirty(ed);
    }
}

void editor_frontend_git_refresh(editor_t *ed) {
    if (ed == NULL) return;
    document_t *doc = cur_doc(ed);
    editor_git_refresh(ed);
    (void)doc;
}

void editor_frontend_tick(editor_t *ed) {
    if (ed == NULL) return;
    editor_task_poll(ed);
    if (ed->dap.running) dap_poll(&ed->dap);
    shellterm_pump(&ed->terms);
    if (ed->lsp != NULL) {
        lsp_tick(ed->lsp);
        int fds[16];
        int n = lsp_collect_fds(ed->lsp, fds, 16);
        if (n > 0) {
            struct pollfd pfds[16];
            for (int i = 0; i < n; i++) {
                pfds[i].fd = fds[i];
                pfds[i].events = POLLIN;
                pfds[i].revents = 0;
            }
            if (poll(pfds, (nfds_t)n, 0) > 0) {
                for (int i = 0; i < n; i++) {
                    if (pfds[i].revents & (POLLIN | POLLHUP | POLLERR))
                        lsp_process_fd(ed->lsp, fds[i]);
                }
            }
            lsp_tick(ed->lsp);
        }
    }
    editor_autosave_tick_public(ed);
    config_watch_poll(ed);
}

void editor_run(editor_t *ed) {
    terminal_install_winch();
    terminal_enter_ui();
    terminal_set_mouse(ed->config.mouse);
    {
        document_t *doc = cur_doc(ed);
        const char *start = doc != NULL && doc->path != NULL ? doc->path : NULL;
        if (git_refresh(&ed->git, start) && doc != NULL && doc->path != NULL) {
            git_load_diff_marks(&ed->git, doc->path,
                                (int)doc->buf.line_count);
        }
    }

    plugin_manager_load(&ed->plugins);
    project_index_start(ed);
    while (ed->running) {
        project_index_poll(ed);
        if (ed->dap.running) dap_poll(&ed->dap);
        config_watch_poll(ed);
        if (ed->config.auto_save == AUTO_SAVE_AFTER_DELAY &&
            ed->autosave_dirty_since != 0 &&
            time(NULL) - ed->autosave_dirty_since >= ed->config.auto_save_delay) {
            autosave_dirty(ed);
        }
        editor_task_poll(ed);
        shellterm_pump(&ed->terms);
        if (ed->lsp != NULL) {
            lsp_tick(ed->lsp);
        }
        render_editor(ed);

        input_event_t ev = {0};
        for (;;) {
            int lsp_fds[16];
            int lsp_count = ed->lsp != NULL
                ? lsp_collect_fds(ed->lsp, lsp_fds, 16) : 0;
            struct pollfd pfds[18];
            pfds[0].fd = STDIN_FILENO;
            pfds[0].events = POLLIN;
            pfds[0].revents = 0;
            for (int i = 0; i < lsp_count; i++) {
                pfds[i + 1].fd = lsp_fds[i];
                pfds[i + 1].events = POLLIN;
                pfds[i + 1].revents = 0;
            }
            int task_slot = -1;
            if (ed->task_fd >= 0) {
                task_slot = lsp_count + 1;
                pfds[task_slot].fd = ed->task_fd;
                pfds[task_slot].events = POLLIN;
                pfds[task_slot].revents = 0;
            }
            int timeout = ed->lsp != NULL ? lsp_next_timeout(ed->lsp) : -1;
            if (ed->task_running && (timeout < 0 || timeout > 50)) timeout = 50;
            if (shellterm_has_alive(&ed->terms) && (timeout < 0 || timeout > 30)) timeout = 30;
            if (ed->config.auto_save == AUTO_SAVE_AFTER_DELAY &&
                ed->autosave_dirty_since != 0 && (timeout < 0 || timeout > 250)) {
                timeout = 250;
            }
            if (ed->project_index_fd >= 0 && (timeout < 0 || timeout > 50)) timeout = 50;
            if (ed->dap.running && (timeout < 0 || timeout > 50)) timeout = 50;
            if (timeout < 0 || timeout > 500) timeout = 500;
            int pr = poll(pfds, (nfds_t)(lsp_count + 1 + (task_slot >= 0 ? 1 : 0)), timeout);
            if (pr < 0) {
                if (errno == EINTR) {
                    if (terminal_consume_resize()) {
                        ev.key = KEY_RESIZE;
                        break;
                    }
                    continue;
                }
                ev.key = KEY_NONE;
                break;
            }
            if (pr == 0) {
                if (ed->lsp != NULL) lsp_tick(ed->lsp);
                editor_task_poll(ed);
                shellterm_pump(&ed->terms);
                ev.key = KEY_NONE;
                break;
            }
            for (int i = 0; i < lsp_count; i++) {
                if (pfds[i + 1].revents & (POLLIN | POLLHUP | POLLERR)) {
                    lsp_process_fd(ed->lsp, lsp_fds[i]);
                }
            }
            if (task_slot >= 0 &&
                (pfds[task_slot].revents & (POLLIN | POLLHUP | POLLERR))) {
                editor_task_poll(ed);
            }
            if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
                ev = input_read_event();
                break;
            }
            if (ed->lsp != NULL) lsp_tick(ed->lsp);
            ev.key = KEY_NONE;
            break;
        }
        int key = ev.key;
        if (key == KEY_EOF) {
            ed->running = false;
            break;
        }
        if (key == KEY_RESIZE) {
            continue;
        }
        if (key == KEY_NONE) {
            continue;
        }

        ed->message[0] = '\0';
        ed->message_error = false;
        ed->match_active = false;
        ed->match_line = -1;

        if (key == KEY_PASTE) {
            end_typing_group(ed);
            if (ed->focus == FOCUS_BOTTOM && ed->bottom_tab == 1 &&
                ed->menu_state == MENU_CLOSED && !ed->quick_open &&
                !ed->help_visible && !is_prompt_mode(ed->mode) &&
                ev.paste_text != NULL) {
                shellterm_t *term = shellterm_active(&ed->terms);
                if (term == NULL || !term->alive) {
                    editor_terminal_show(ed, false);
                    term = shellterm_active(&ed->terms);
                }
                if (term != NULL) shellterm_paste(term, ev.paste_text, ev.paste_len);
                free(ev.paste_text);
                continue;
            }
            if (ed->help_visible) {
                ed->help_visible = false;
                ed->quit_armed = false;
            } else if (ed->menu_state == MENU_CLOSED && !ed->quick_open &&
                       !is_prompt_mode(ed->mode) && ev.paste_text != NULL) {
                paste_text_into_buffer(ed, ev.paste_text, ev.paste_len);
                editor_set_message(ed, false, "Pasted %zu bytes",
                                   ev.paste_len);
            }
            free(ev.paste_text);
            continue;
        }

        if (ed->help_visible) {
            ed->help_visible = false;
            ed->quit_armed = false;
            continue;
        }

        if (key == KEY_MOUSE) {
            end_typing_group(ed);
            handle_mouse(ed, &ev);
            continue;
        }

        ed->mouse_selecting = false;
        if (ed->typing_group_active) {
            bool typing_char = ed->mode == MODE_INSERT &&
                               !ed->sel_active &&
                               !ed->help_visible &&
                               ed->menu_state == MENU_CLOSED &&
                               !ed->quick_open &&
                               (key == '\t' ||
                                (key >= 32 && key <= 126));
            if (!typing_char) {
                end_typing_group(ed);
            }
        }

        if (ed->focus == FOCUS_BOTTOM && ed->bottom_tab == 1 &&
            !ed->help_visible && !ed->quick_open &&
            ed->menu_state == MENU_CLOSED && !is_prompt_mode(ed->mode) &&
            (KEY_IS_ALT(key) || key == KEY_ALT_LEFT || key == KEY_ALT_RIGHT ||
             key == KEY_ALT_UP || key == KEY_ALT_DOWN)) {
            shellterm_t *term = shellterm_active(&ed->terms);
            if (term != NULL) shellterm_send_key(term, key);
            continue;
        }
        if (key == KEY_ALT_LEFT || key == KEY_ALT_RIGHT) {
            action_id_t tab_action = keymap_lookup(key);
            if (tab_action == ACT_NONE) {
                tab_action = key == KEY_ALT_LEFT
                    ? ACT_PREV_TAB : ACT_NEXT_TAB;
            }
            if (tab_action == ACT_PREV_TAB || tab_action == ACT_NEXT_TAB) {
                if (ed->quick_open) {
                    close_quick_open(ed);
                }
                if (ed->menu_state != MENU_CLOSED) {
                    close_menu(ed);
                }
                editor_do_action(ed, tab_action);
                continue;
            }
        }

        if (KEY_IS_ALT(key)) {
            int ch = KEY_ALT_CHAR(key);
            if (ch >= '1' && ch <= '9') {
                if (ed->quick_open) {
                    close_quick_open(ed);
                }
                if (ed->menu_state != MENU_CLOSED) {
                    close_menu(ed);
                }
                switch_to_tab(ed, ch - '1');
                continue;
            }
            int mi = menu_find_hotkey(ch);
            if (mi >= 0) {
                if (ed->quick_open) {
                    close_quick_open(ed);
                }
                open_menu(ed, mi, true);
                continue;
            }
            action_id_t alt_action = keymap_lookup(key);
            if (alt_action != ACT_NONE) {
                editor_do_action(ed, alt_action);
            }
            continue;
        }

        if (ed->menu_state != MENU_CLOSED) {
            handle_menu_key(ed, key);
            continue;
        }

        if (ed->quick_open) {
            handle_quick_open_key(ed, key);
            continue;
        }

        if (key == KEY_NONE) {
            continue;
        }

        bool quit_key = (ed->mode == MODE_INSERT || ed->mode == MODE_NORMAL) &&
                        keymap_lookup(key) == ACT_QUIT;
        if (!quit_key) {
            ed->quit_armed = false;
        }

        handle_key(ed, key);
    }

    terminal_set_mouse(false);
    render_shutdown();
    terminal_leave_ui();
}
