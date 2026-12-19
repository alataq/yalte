#define _POSIX_C_SOURCE 200809L

#include "actions.h"
#include "buffer.h"
#include "config.h"
#include "document.h"
#include "explorer.h"
#include "highlight.h"
#include "input.h"
#include "json.h"
#include "paths.h"
#include "quick_open.h"
#include "syntax.h"
#include "undo.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void test_buffer_and_undo(void) {
    buffer_t buf;
    undo_t u;
    assert(sizeof(line_t) <= 24);
    assert(buffer_new_blank(&buf));
    undo_init(&u);

    assert(buf.line_count == 1);
    assert(!undo_is_dirty(&u));

    /* Insert "ab", split, insert "c" */
    assert(buffer_insert_char(&buf, 0, 0, 'a'));
    undo_push(&u, &(undo_op_t){
        .kind = UNDO_INSERT, .line = 0, .pos = 0, .ch = 'a',
        .before = {0, 0}, .after = {0, 1}
    });
    assert(buffer_insert_char(&buf, 0, 1, 'b'));
    undo_push(&u, &(undo_op_t){
        .kind = UNDO_INSERT, .line = 0, .pos = 1, .ch = 'b',
        .before = {0, 1}, .after = {0, 2}
    });
    assert(buffer_split_line(&buf, buffer_line_at(&buf, 0), 1));
    undo_push(&u, &(undo_op_t){
        .kind = UNDO_SPLIT, .line = 0, .pos = 1, .ch = 0,
        .before = {0, 1}, .after = {1, 0}
    });
    assert(buf.line_count == 2);
    assert(strcmp(buffer_line_at(&buf, 0)->text, "a") == 0);
    assert(strcmp(buffer_line_at(&buf, 1)->text, "b") == 0);
    assert(undo_is_dirty(&u));

    undo_mark_saved(&u);
    assert(!undo_is_dirty(&u));

    assert(undo_undo(&u, &buf));
    assert(buf.line_count == 1);
    assert(strcmp(buffer_line_at(&buf, 0)->text, "ab") == 0);
    assert(undo_is_dirty(&u));

    assert(undo_redo(&u, &buf));
    assert(buf.line_count == 2);
    assert(!undo_is_dirty(&u));

    /* Truncate redo branch past saved_index */
    assert(undo_undo(&u, &buf));
    assert(buffer_insert_char(&buf, 0, 2, 'Z'));
    undo_push(&u, &(undo_op_t){
        .kind = UNDO_INSERT, .line = 0, .pos = 2, .ch = 'Z',
        .before = {0, 2}, .after = {0, 3}
    });
    assert(!u.saved_valid);
    assert(undo_is_dirty(&u));
    assert(!undo_redo(&u, &buf));

    /* CRLF load and write */
    FILE *tmp = tmpfile();
    assert(tmp != NULL);
    fputs("one\r\ntwo\r\n", tmp);
    rewind(tmp);
    buffer_t loaded;
    buffer_init(&loaded);
    assert(buffer_load_from_file(&loaded, tmp));
    assert(loaded.line_count == 2);
    assert(strcmp(buffer_line_at(&loaded, 0)->text, "one") == 0);
    assert(strcmp(buffer_line_at(&loaded, 1)->text, "two") == 0);
    fclose(tmp);

    buffer_free(&loaded);

    /* Grouped undo: two inserts undone/redone together */
    buffer_t gbuf;
    undo_t gu;
    assert(buffer_new_blank(&gbuf));
    undo_init(&gu);
    undo_begin_group(&gu);
    assert(buffer_insert_char(&gbuf, 0, 0, 'a'));
    undo_push(&gu, &(undo_op_t){
        .kind = UNDO_INSERT, .line = 0, .pos = 0, .ch = 'a',
        .before = {0, 0}, .after = {0, 1}
    });
    assert(buffer_insert_char(&gbuf, 0, 1, 'b'));
    undo_push(&gu, &(undo_op_t){
        .kind = UNDO_INSERT, .line = 0, .pos = 1, .ch = 'b',
        .before = {0, 1}, .after = {0, 2}
    });
    undo_end_group(&gu);
    assert(undo_undo(&gu, &gbuf));
    assert(strcmp(buffer_line_at(&gbuf, 0)->text, "") == 0);
    assert(undo_redo(&gu, &gbuf));
    assert(strcmp(buffer_line_at(&gbuf, 0)->text, "ab") == 0);
    undo_free(&gu);
    buffer_free(&gbuf);

    undo_free(&u);
    buffer_free(&buf);
}

static void test_actions_and_config(void) {
    assert(key_parse("Ctrl+S") == ('S' - 'A' + 1));
    assert(key_parse("F1") == KEY_F1);
    assert(key_parse("F12") == KEY_F12);
    assert(key_parse("F13") == KEY_NONE);
    assert(key_parse("F1abc") == KEY_NONE);
    assert(key_parse("Alt+F") == KEY_ALT('F'));
    assert(key_parse("Alt+Left") == KEY_ALT_LEFT);
    assert(key_parse("Alt+Right") == KEY_ALT_RIGHT);
    assert(key_parse("Alt+Up") == KEY_ALT_UP);
    assert(key_parse("Alt+Down") == KEY_ALT_DOWN);
    assert(key_parse("Delete") == KEY_DELETE);
    assert(key_parse("Shift+Tab") == KEY_BACKTAB);
    assert(key_parse("Shift+Left") == KEY_NONE);
    assert(key_parse("Ctrl+Backspace") == KEY_CTRL_BACKSPACE);
    assert(key_parse("Ctrl+Delete") == KEY_CTRL_DELETE);
    assert(key_parse("Ctrl+Alt+S") == KEY_NONE);
    assert(key_parse("Ctrl+PgUp") == KEY_CTRL_PGUP);
    assert(key_parse("Ctrl+PgDn") == KEY_CTRL_PGDN);

    char dir[] = "/tmp/yalte_unit_cfg_XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char ini[256];
    snprintf(ini, sizeof(ini), "%s/yalte.ini", dir);
    FILE *f = fopen(ini, "w");
    assert(f != NULL);
    fputs("KEY.save = Ctrl+X\nkey.undo = none\ntheme = amber\ntab_bar = off\n"
          "auto_indent = off\nignorecase = on\nhlsearch = off\n"
          "wrapscan = off\n", f);
    fclose(f);

    setenv("YALTE_CONFIG", ini, 1);
    config_t cfg;
    config_init(&cfg);
    config_load(&cfg);
    unsetenv("YALTE_CONFIG");

    assert(cfg.theme == THEME_AMBER);
    assert(!cfg.show_tabs);
    assert(!cfg.auto_indent);
    assert(cfg.ignore_case);
    assert(!cfg.hl_search);
    assert(!cfg.wrap_scan);
    keymap_init(&cfg);
    assert(keymap_lookup('X' - 'A' + 1) == ACT_SAVE);
    assert(keymap_lookup('S' - 'A' + 1) == ACT_NONE);
    assert(keymap_lookup('Z' - 'A' + 1) == ACT_NONE);
    assert(keymap_lookup('C' - 'A' + 1) == ACT_COPY);
    assert(keymap_lookup('X' - 'A' + 1) == ACT_SAVE);
    assert(keymap_lookup('V' - 'A' + 1) == ACT_PASTE);
    assert(keymap_lookup('A' - 'A' + 1) == ACT_SELECT_ALL);
    assert(keymap_lookup(KEY_CTRL_BACKSPACE) == ACT_DELETE_WORD_BACK);
    assert(keymap_lookup(KEY_CTRL_DELETE) == ACT_DELETE_WORD_FORWARD);
    assert(keymap_lookup(KEY_BACKTAB) == ACT_NONE);
    keymap_init(&cfg);
    assert(keymap_lookup('B' - 'A' + 1) == ACT_TOGGLE_EXPLORER);
    assert(keymap_lookup('J' - 'A' + 1) == ACT_TOGGLE_BOTTOM_PANEL);
    assert(action_find("cycle_explorer_view") == ACT_CYCLE_EXPLORER_VIEW);
    assert(action_find("explorer_narrower") == ACT_EXPLORER_NARROWER);
    assert(action_find("explorer_wider") == ACT_EXPLORER_WIDER);
    assert(action_find("bottom_shorter") == ACT_BOTTOM_SHORTER);
    assert(action_find("bottom_taller") == ACT_BOTTOM_TALLER);
    assert(action_find("focus_next_pane") == ACT_FOCUS_NEXT_PANE);
    assert(action_find("pane_shrink") == ACT_PANE_SHRINK);
    assert(action_find("pane_grow") == ACT_PANE_GROW);
    assert(action_find("config_editor") == ACT_OPEN_CONFIG_EDITOR);
    assert(action_find("project_find") == ACT_PROJECT_FIND);
    assert(action_find("project_replace") == ACT_PROJECT_REPLACE);
    assert(action_find("recent_files") == ACT_RECENT_FILES);
    assert(action_find("toggle_comment") == ACT_TOGGLE_COMMENT);
    assert(action_find("surround") == ACT_SURROUND);
    assert(action_find("word_complete") == ACT_WORD_COMPLETE);
    assert(keymap_lookup(KEY_F9) == ACT_WORD_COMPLETE);
    assert(action_find("task_build") == ACT_TASK_BUILD);
    assert(action_find("task_run") == ACT_TASK_RUN);
    assert(action_find("lsp_completion") == ACT_LSP_COMPLETION);
    assert(action_find("lsp_hover") == ACT_LSP_HOVER);
    assert(action_find("lsp_definition") == ACT_LSP_DEFINITION);
    assert(action_find("lsp_rename") == ACT_LSP_RENAME);
    assert(keymap_lookup(KEY_CTRL_SPACE) == ACT_LSP_COMPLETION);
    assert(keymap_lookup(KEY_F2) == ACT_LSP_HOVER);
    assert(keymap_lookup(KEY_F12) == ACT_LSP_DEFINITION);
    assert(action_find("config_reload") == ACT_CONFIG_RELOAD);
    assert(action_find("config_open_project") == ACT_CONFIG_OPEN_PROJECT);
    assert(action_find("config_open_user") == ACT_CONFIG_OPEN_USER);
    assert(keymap_lookup('T' - 'A' + 1) == ACT_NEW_TAB);
    assert(keymap_lookup('R' - 'A' + 1) == ACT_REDO);
    assert(keymap_lookup(KEY_CTRL_PGUP) == ACT_PREV_TAB);
    assert(keymap_lookup(KEY_CTRL_PGDN) == ACT_NEXT_TAB);
    assert(keymap_lookup(KEY_F4) == ACT_CYCLE_EXPLORER_VIEW);
    assert(keymap_lookup(KEY_F6) == ACT_FOCUS_NEXT_PANE);
    assert(keymap_lookup(KEY_F7) == ACT_PANE_SHRINK);
    assert(keymap_lookup(KEY_F8) == ACT_PANE_GROW);

    unlink(ini);
    rmdir(dir);
}

static void test_document_and_quick_open(void) {
    char dir[] = "/tmp/yalte_unit_doc_XXXXXX";
    assert(mkdtemp(dir) != NULL);

    char sub[256];
    snprintf(sub, sizeof(sub), "%s/sub", dir);
    assert(mkdir(sub, 0755) == 0);

    char file_a[512];
    snprintf(file_a, sizeof(file_a), "%s/alpha.txt", sub);
    FILE *f = fopen(file_a, "w");
    assert(f != NULL);
    fputs("hello\n", f);
    fclose(f);

    /* quick_scan_dir on a non-cwd directory */
    quick_list_t ql;
    quick_list_init(&ql);
    quick_scan_dir(&ql, sub);
    assert(ql.count == 1);
    assert(strcmp(ql.paths[0], "alpha.txt") == 0);
    quick_list_free(&ql);

    /* Directory open fails */
    document_t doc;
    bool created = false;
    assert(!document_open(&doc, sub, &created));

    /* Nonexistent parent directory fails */
    char bad_path[256];
    snprintf(bad_path, sizeof(bad_path), "%s/missing_dir/x.txt", dir);
    assert(!document_open(&doc, bad_path, &created));

    /* Deferred creation: nonexistent file in existing dir does not touch disk */
    char new_path[256];
    snprintf(new_path, sizeof(new_path), "%s/deferred.txt", dir);
    assert(document_open(&doc, new_path, &created));
    assert(created);
    assert(access(new_path, F_OK) != 0);
    assert(document_write(&doc));
    assert(access(new_path, F_OK) == 0);
    document_free(&doc);

    /* Read-only fallback */
    assert(chmod(file_a, 0444) == 0);
    assert(document_open(&doc, file_a, &created));
    assert(!created);
    if (geteuid() != 0) {
        assert(doc.read_only);
        assert(!document_write(&doc));
    }
    assert(chmod(file_a, 0644) == 0);
    doc.read_only = true;
    assert(buffer_set_line(&doc.buf, 0, "forced", 6));
    assert(document_force_write(&doc));
    assert(!doc.read_only);
    FILE *rf = fopen(file_a, "r");
    assert(rf != NULL);
    char forced[32] = {0};
    assert(fread(forced, 1, sizeof(forced) - 1, rf) == 7);
    fclose(rf);
    assert(strcmp(forced, "forced\n") == 0);
    document_free(&doc);
    assert(chmod(file_a, 0644) == 0);

    unlink(new_path);
    unlink(file_a);
    rmdir(sub);
    rmdir(dir);
}

static void test_languages_and_lsp_layer(void) {
    assert(language_detect("foo.c", NULL) == YALTE_LANG_C);
    assert(language_detect("foo.cpp", NULL) == YALTE_LANG_CPP);
    assert(language_detect("foo.ts", NULL) == YALTE_LANG_TYPESCRIPT);
    assert(language_detect("foo.rs", NULL) == YALTE_LANG_RUST);
    assert(language_detect("foo.html", NULL) == YALTE_LANG_HTML);
    assert(language_detect("Makefile", NULL) == YALTE_LANG_SHELL);
    assert(language_detect("script", "#!/usr/bin/env python3") ==
           YALTE_LANG_PYTHON);
    assert(language_detect("foo.unknown", NULL) == YALTE_LANG_PLAIN);
    assert(language_detect("foo.snippet", NULL) == YALTE_LANG_SNIPPET);
    assert(strcmp(language_lsp_id(YALTE_LANG_TYPESCRIPT), "typescript") == 0);
    assert(strcmp(language_name(YALTE_LANG_RUST), "Rust") == 0);

    document_t doc;
    document_init_untitled(&doc, "lsp-layer");
    doc.language = YALTE_LANG_RUST;
    assert(buffer_set_line(&doc.buf, 0,
                           "fn main() { let x: i32 = 42; let s = \"hi\"; }",
                           45));
    assert(highlight_layer_add(&doc.highlights, 0, 0, 2,
                               HL_KIND_SYNTAX_TYPE, HL_PRIORITY_LSP));
    syntax_highlight_document(&doc);
    assert(doc.syntax.count > 0);
    assert(doc.highlights.count == 1);
    int priority = 0;
    assert(highlight_layer_pick(&doc.syntax, 0, 0, &priority) ==
           HL_KIND_SYNTAX_KEYWORD);
    assert(highlight_layer_pick(&doc.highlights, 0, 0, &priority) ==
           HL_KIND_SYNTAX_TYPE);
    assert(priority == HL_PRIORITY_LSP);

    /* Syntax refreshes never clear external/LSP spans. */
    doc.syntax_enabled = false;
    doc.highlights_dirty = true;
    syntax_highlight_document(&doc);
    assert(doc.syntax.count == 0);
    assert(doc.highlights.count == 1);
    document_free(&doc);
}

static void test_highlight_layer(void) {
    highlight_layer_t layer;
    highlight_layer_init(&layer);

    assert(highlight_layer_add_kind(&layer, 0, 0, 3, HL_KIND_SYNTAX_KEYWORD));
    assert(highlight_layer_add(&layer, 0, 1, 4, HL_KIND_SYNTAX_STRING, 20));
    assert(highlight_layer_add_kind(&layer, 0, 2, 5, HL_KIND_SELECTION));
    assert(highlight_layer_add(&layer, 1, 0, 2, HL_KIND_SYNTAX_COMMENT, 5));
    assert(highlight_layer_add_kind(&layer, 2, 0, 2, HL_KIND_SEARCH_OTHER));
    assert(!highlight_layer_add(&layer, -1, 0, 1, HL_KIND_SYNTAX_KEYWORD, 1));
    assert(!highlight_layer_add(&layer, 0, 2, 2, HL_KIND_SYNTAX_KEYWORD, 1));
    assert(!highlight_layer_add(&layer, 0, 0, 1, HL_KIND_NONE, 1));

    highlight_layer_sort(&layer);
    int priority = -1;
    assert(highlight_layer_pick(&layer, 0, 0, &priority) == HL_KIND_SYNTAX_KEYWORD);
    assert(priority == HL_PRIORITY_SYNTAX);
    assert(highlight_layer_pick(&layer, 0, 1, &priority) == HL_KIND_SYNTAX_STRING);
    assert(priority == 20);
    assert(highlight_layer_pick(&layer, 0, 2, &priority) == HL_KIND_SELECTION);
    assert(priority == HL_PRIORITY_SELECTION);
    assert(highlight_layer_pick(&layer, 0, 4, &priority) == HL_KIND_SELECTION);
    assert(highlight_layer_pick(&layer, 0, 5, &priority) == HL_KIND_NONE);
    assert(highlight_layer_pick(&layer, 1, 1, &priority) == HL_KIND_SYNTAX_COMMENT);
    assert(priority == 5);
    assert(highlight_layer_pick(&layer, 2, 0, &priority) == HL_KIND_SEARCH_OTHER);
    assert(highlight_layer_pick(&layer, 3, 0, &priority) == HL_KIND_NONE);

    highlight_layer_clear(&layer);
    assert(layer.count == 0);
    assert(highlight_layer_pick(&layer, 0, 0, &priority) == HL_KIND_NONE);
    highlight_layer_free(&layer);
}

static void test_syntax_incremental_and_brackets(void) {
    assert(sizeof(highlight_span_t) <= 16);
    assert(highlight_default_priority(HL_KIND_SYNTAX_BRACKET_1) ==
           HL_PRIORITY_SYNTAX);

    int priority = 0;
    document_t snippet_doc;
    document_init_untitled(&snippet_doc, "snippet");
    snippet_doc.language = YALTE_LANG_SNIPPET;
    assert(buffer_set_line(&snippet_doc.buf, 0,
                           "for ${1:item} in $2:\n\n$0", 24));
    snippet_doc.highlights_dirty = true;
    syntax_highlight_document(&snippet_doc);
    assert(highlight_layer_pick(&snippet_doc.syntax, 0, 4, &priority) ==
           HL_KIND_SYNTAX_VARIABLE);
    assert(highlight_layer_pick(&snippet_doc.syntax, 0, 17, &priority) ==
           HL_KIND_SYNTAX_VARIABLE);
    document_free(&snippet_doc);

    document_t include_doc;
    document_init_untitled(&include_doc, "include-header");
    include_doc.language = YALTE_LANG_C;
    assert(buffer_set_line(&include_doc.buf, 0, "#include <string.h>", 19));
    include_doc.highlights_dirty = true;
    syntax_highlight_document(&include_doc);
    assert(highlight_layer_pick(&include_doc.syntax, 0, 0, &priority) ==
           HL_KIND_SYNTAX_KEYWORD);
    assert(highlight_layer_pick(&include_doc.syntax, 0, 10, &priority) ==
           HL_KIND_SYNTAX_STRING);
    document_free(&include_doc);

    document_t doc;
    document_init_untitled(&doc, "syntax-cache");
    doc.language = YALTE_LANG_C;
    assert(buffer_set_line(&doc.buf, 0, "int main((x)) { return 0; }", 27));
    assert(buffer_insert_line_at(&doc.buf, 1, "return 1;", 9));
    assert(buffer_insert_line_at(&doc.buf, 2, "int b = 2;", 10));
    doc.highlights_dirty = true;
    syntax_highlight_document(&doc);

    assert(highlight_layer_pick(&doc.syntax, 0, 8, &priority) ==
           HL_KIND_SYNTAX_BRACKET_1);
    assert(highlight_layer_pick(&doc.syntax, 0, 9, &priority) ==
           HL_KIND_SYNTAX_BRACKET_2);
    assert(highlight_layer_pick(&doc.syntax, 0, 11, &priority) ==
           HL_KIND_SYNTAX_BRACKET_2);
    assert(highlight_layer_pick(&doc.syntax, 0, 14, &priority) ==
           HL_KIND_SYNTAX_BRACKET_1);
    assert(highlight_layer_pick(&doc.syntax, 1, 0, &priority) ==
           HL_KIND_SYNTAX_KEYWORD);
    size_t before = doc.syntax.count;

    /* No-op refresh keeps the incremental cache and span layer intact. */
    doc.highlights_dirty = true;
    syntax_highlight_document(&doc);
    assert(doc.syntax.count == before);

    /* Same-line edit: incremental suffix refresh sees the new comment. */
    assert(buffer_set_line(&doc.buf, 1, "// note", 7));
    doc.highlights_dirty = true;
    syntax_highlight_document(&doc);
    assert(highlight_layer_pick(&doc.syntax, 1, 0, &priority) ==
           HL_KIND_SYNTAX_COMMENT);
    assert(highlight_layer_pick(&doc.syntax, 2, 0, &priority) ==
           HL_KIND_SYNTAX_TYPE);

    /* Line insertion shifts later spans. */
    assert(buffer_insert_line_at(&doc.buf, 1, "int z = 0;", 10));
    doc.highlights_dirty = true;
    syntax_highlight_document(&doc);
    assert(highlight_layer_pick(&doc.syntax, 1, 0, &priority) ==
           HL_KIND_SYNTAX_TYPE);
    assert(highlight_layer_pick(&doc.syntax, 2, 0, &priority) ==
           HL_KIND_SYNTAX_COMMENT);
    assert(highlight_layer_pick(&doc.syntax, 3, 0, &priority) ==
           HL_KIND_SYNTAX_TYPE);

    /* Line deletion removes stale spans and keeps the rest aligned. */
    assert(buffer_remove_line_at(&doc.buf, 1));
    doc.highlights_dirty = true;
    syntax_highlight_document(&doc);
    assert(highlight_layer_pick(&doc.syntax, 1, 0, &priority) ==
           HL_KIND_SYNTAX_COMMENT);
    assert(highlight_layer_pick(&doc.syntax, 2, 0, &priority) ==
           HL_KIND_SYNTAX_TYPE);
    assert(highlight_layer_pick(&doc.syntax, 3, 0, &priority) ==
           HL_KIND_NONE);
    document_free(&doc);
}

static void test_explorer_and_pane_config(void) {
    char dir[] = "/tmp/yalte_unit_explorer_XXXXXX";
    assert(mkdtemp(dir) != NULL);

    char sub[256];
    snprintf(sub, sizeof(sub), "%s/adir", dir);
    assert(mkdir(sub, 0755) == 0);
    char inside[320];
    snprintf(inside, sizeof(inside), "%s/inside.txt", sub);
    FILE *f = fopen(inside, "w");
    assert(f != NULL);
    fputs("inside\n", f);
    fclose(f);
    char file_a[320];
    snprintf(file_a, sizeof(file_a), "%s/alpha.txt", dir);
    f = fopen(file_a, "w");
    assert(f != NULL);
    fputs("alpha\n", f);
    fclose(f);

    explorer_t ex;
    explorer_init(&ex, dir);
    assert(ex.count == 2);
    const explorer_node_t *sel = explorer_selected(&ex);
    assert(sel != NULL);
    assert(sel->is_dir);
    assert(strcmp(sel->name, "adir") == 0);
    assert(explorer_toggle(&ex));
    assert(ex.count == 3);
    assert(ex.nodes[1].depth == 1);
    assert(strcmp(ex.nodes[1].name, "inside.txt") == 0);
    assert(strcmp(ex.nodes[1].path, inside) == 0);
    assert(explorer_toggle(&ex));
    assert(ex.count == 2);
    explorer_move(&ex, 1);
    assert(strcmp(explorer_selected(&ex)->name, "alpha.txt") == 0);
    assert(ex.view == EXPLORER_VIEW_FILES);
    explorer_cycle_view(&ex, 1);
    assert(ex.view == EXPLORER_VIEW_GIT);
    assert(strcmp(explorer_view_name(ex.view), "Git") == 0);
    explorer_cycle_view(&ex, 1);
    assert(ex.view == EXPLORER_VIEW_OUTLINE);
    explorer_cycle_view(&ex, 1);
    assert(ex.view == EXPLORER_VIEW_FILES);
    explorer_free(&ex);

    char cfg_path[256];
    snprintf(cfg_path, sizeof(cfg_path), "%s/yalte.ini", dir);
    f = fopen(cfg_path, "w");
    assert(f != NULL);
    fputs("explorer = on\nexplorer_position = right\nexplorer_view = git\n"
          "explorer_width = 30\nbottom_panel = on\nbottom_height = 10\n", f);
    fclose(f);
    setenv("YALTE_CONFIG", cfg_path, 1);
    config_t cfg;
    config_init(&cfg);
    config_load(&cfg);
    unsetenv("YALTE_CONFIG");
    assert(cfg.show_explorer);
    assert(cfg.explorer_position == SIDEBAR_RIGHT);
    assert(cfg.explorer_view == EXPLORER_VIEW_GIT);
    assert(cfg.explorer_width == 30);
    assert(cfg.show_bottom_panel);
    assert(cfg.bottom_panel_height == 10);

    config_t c;
    config_init(&c);
    assert(!c.lsp_enabled);
    assert(config_set_option(&c, "number", "off"));
    assert(c.line_numbers == LINE_NUMBERS_OFF);
    assert(config_set_option(&c, "relativenumber", "on"));
    assert(c.line_numbers == LINE_NUMBERS_RELATIVE);
    assert(config_set_option(&c, "tabwidth", "4"));
    assert(c.tab_width == 4);
    assert(!config_set_option(&c, "tabwidth", "99"));
    assert(config_set_option(&c, "sidebar", "on"));
    assert(c.show_explorer);
    assert(config_set_option(&c, "sidebar_position", "left"));
    assert(c.explorer_position == SIDEBAR_LEFT);
    assert(config_set_option(&c, "sidebar_view", "outline"));
    assert(c.explorer_view == EXPLORER_VIEW_OUTLINE);
    assert(config_set_option(&c, "explorer_width", "42"));
    assert(c.explorer_width == 42);
    assert(!config_set_option(&c, "explorer_width", "5"));
    assert(config_set_option(&c, "bottom_panel", "on"));
    assert(c.show_bottom_panel);
    assert(config_set_option(&c, "bottom_height", "4"));
    assert(c.bottom_panel_height == 4);
    assert(!config_set_option(&c, "bottom_height", "3"));
    assert(config_set_option(&c, "key.save", "Ctrl+X"));
    assert(c.bind_count == 1);
    assert(strcmp(c.binds[0].action, "save") == 0);
    assert(strcmp(c.binds[0].key, "Ctrl+X") == 0);
    assert(config_set_option(&c, "lsp", "on"));
    assert(c.lsp_enabled);
    assert(config_set_option(&c, "lsp_autostart", "off"));
    assert(!c.lsp_autostart);
    assert(config_set_option(&c, "lsp_autocomplete", "on"));
    assert(c.lsp_autocomplete);
    assert(config_set_option(&c, "restore_session", "off"));
    assert(!c.restore_session);
    assert(config_set_option(&c, "auto_pairs", "on"));
    assert(c.auto_pairs);
    assert(config_set_option(&c, "scrolloff", "5"));
    assert(c.scrolloff == 5);
    assert(config_set_option(&c, "task.build", "make all"));
    assert(c.task_count == 1);
    assert(strcmp(c.tasks[0].name, "build") == 0);
    assert(strcmp(c.tasks[0].command, "make all") == 0);
    assert(config_set_option(&c, "lsp.python", "pyright-langserver --stdio"));
    assert(c.lsp_override_count == 1);
    assert(strcmp(c.lsp_overrides[0].language, "python") == 0);
    assert(strcmp(c.lsp_overrides[0].command,
                  "pyright-langserver --stdio") == 0);
    assert(config_set_option(&c, "lsp.python", "pylsp"));
    assert(c.lsp_override_count == 1);
    assert(strcmp(c.lsp_overrides[0].command, "pylsp") == 0);
    char saved_cfg[1024];
    assert(paths_join(saved_cfg, sizeof(saved_cfg), dir, "saved_config.ini"));
    assert(config_save(&c, saved_cfg));
    setenv("YALTE_CONFIG", saved_cfg, 1);
    config_t reloaded;
    config_init(&reloaded);
    config_load(&reloaded);
    unsetenv("YALTE_CONFIG");
    assert(reloaded.lsp_enabled);
    assert(!reloaded.lsp_autostart);
    assert(reloaded.lsp_autocomplete);
    assert(!reloaded.restore_session);
    assert(reloaded.lsp_override_count == 1);
    assert(strcmp(reloaded.lsp_overrides[0].command, "pylsp") == 0);
    unlink(saved_cfg);

    unlink(cfg_path);
    unlink(file_a);
    unlink(inside);
    rmdir(sub);
    rmdir(dir);
}

static void test_paths_and_layering(void) {
    char base[] = "/tmp/yalte_unit_store_XXXXXX";
    assert(mkdtemp(base) != NULL);
    char cwd[1024];
    assert(getcwd(cwd, sizeof(cwd)) != NULL);
    char *old_home = getenv("HOME") ? strdup(getenv("HOME")) : NULL;
    char *old_xdg = getenv("XDG_CONFIG_HOME") ? strdup(getenv("XDG_CONFIG_HOME")) : NULL;
    char *old_yhome = getenv("YALTE_HOME") ? strdup(getenv("YALTE_HOME")) : NULL;
    char *old_yconfig = getenv("YALTE_CONFIG") ? strdup(getenv("YALTE_CONFIG")) : NULL;

    char proj[1024], proj_yalte[1024], sub[1024];
    char home[1024], home_yalte[1024], yhome[1024], xdg[1024];
    assert(paths_join(proj, sizeof(proj), base, "project"));
    assert(paths_join(proj_yalte, sizeof(proj_yalte), proj, ".yalte"));
    assert(paths_join(sub, sizeof(sub), proj, "sub"));
    assert(paths_join(home, sizeof(home), base, "home"));
    assert(paths_join(home_yalte, sizeof(home_yalte), home, ".yalte"));
    assert(paths_join(yhome, sizeof(yhome), base, "yhome"));
    assert(paths_join(xdg, sizeof(xdg), base, "xdg"));
    assert(mkdir(proj, 0755) == 0);
    assert(mkdir(proj_yalte, 0755) == 0);
    assert(mkdir(sub, 0755) == 0);
    assert(mkdir(home, 0755) == 0);
    assert(mkdir(home_yalte, 0755) == 0);
    assert(mkdir(yhome, 0755) == 0);
    assert(mkdir(xdg, 0755) == 0);

    char path[1024];
    FILE *f;
    assert(paths_join(path, sizeof(path), home_yalte, "config.ini"));
    f = fopen(path, "w");
    assert(f != NULL);
    fputs("theme = amber\ntab_width = 3\nexplorer_width = 22\n", f);
    fclose(f);
    assert(paths_join(path, sizeof(path), yhome, "config.ini"));
    f = fopen(path, "w");
    assert(f != NULL);
    fputs("theme = forest\ntab_width = 2\n", f);
    fclose(f);
    assert(paths_join(path, sizeof(path), sub, "yalte.ini"));
    f = fopen(path, "w");
    assert(f != NULL);
    fputs("colors = 16\n", f);
    fclose(f);
    assert(paths_join(path, sizeof(path), proj_yalte, "config.ini"));
    f = fopen(path, "w");
    assert(f != NULL);
    fputs("theme = midnight\nexplorer_width = 32\n", f);
    fclose(f);

    assert(chdir(sub) == 0);
    setenv("HOME", home, 1);
    setenv("XDG_CONFIG_HOME", xdg, 1);
    setenv("YALTE_HOME", yhome, 1);
    unsetenv("YALTE_CONFIG");

    config_t cfg;
    config_init(&cfg);
    config_load(&cfg);
    assert(cfg.theme == THEME_MIDNIGHT);
    assert(cfg.tab_width == 2);
    assert(cfg.explorer_width == 32);
    assert(cfg.colors == COLOR_16);

    unsetenv("YALTE_HOME");
    config_init(&cfg);
    config_load(&cfg);
    assert(cfg.theme == THEME_MIDNIGHT);
    assert(cfg.tab_width == 3);
    assert(cfg.explorer_width == 32);

    setenv("YALTE_HOME", yhome, 1);
    yalte_paths_t paths;
    paths_init(&paths);
    assert(paths.has_project_dir);
    assert(strcmp(paths.project_dir, proj_yalte) == 0);
    assert(paths.user_from_env);
    assert(strcmp(paths.user_dir, yhome) == 0);

    char locales_y[1024], locales_p[1024], en_y[1024], en_p[1024];
    assert(paths_join(locales_y, sizeof(locales_y), yhome, "locales"));
    assert(paths_join(locales_p, sizeof(locales_p), proj_yalte, "locales"));
    assert(mkdir(locales_y, 0755) == 0);
    assert(mkdir(locales_p, 0755) == 0);
    assert(paths_join(en_y, sizeof(en_y), locales_y, "en.ini"));
    assert(paths_join(en_p, sizeof(en_p), locales_p, "en.ini"));
    f = fopen(en_y, "w");
    assert(f != NULL);
    fputs("hello = Hello\n", f);
    fclose(f);
    f = fopen(en_p, "w");
    assert(f != NULL);
    fputs("hello = Project Hello\n", f);
    fclose(f);
    char found[1024];
    assert(paths_find_resource(&paths, "locales", "en.ini", found, sizeof(found)));
    assert(strcmp(found, en_p) == 0);
    unlink(en_p);
    assert(paths_find_resource(&paths, "locales", "en.ini", found, sizeof(found)));
    assert(strcmp(found, en_y) == 0);

    char state[1024];
    assert(paths_user_state_file(&paths, "history", "command.history", true,
                                 state, sizeof(state)));
    assert(paths_join(path, sizeof(path), yhome, "history/command.history"));
    assert(strcmp(state, path) == 0);
    assert(paths_is_dir(locales_y));

    assert(chdir(cwd) == 0);
    if (old_home != NULL) setenv("HOME", old_home, 1); else unsetenv("HOME");
    if (old_xdg != NULL) setenv("XDG_CONFIG_HOME", old_xdg, 1); else unsetenv("XDG_CONFIG_HOME");
    if (old_yhome != NULL) setenv("YALTE_HOME", old_yhome, 1); else unsetenv("YALTE_HOME");
    if (old_yconfig != NULL) setenv("YALTE_CONFIG", old_yconfig, 1); else unsetenv("YALTE_CONFIG");
    free(old_home);
    free(old_xdg);
    free(old_yhome);
    free(old_yconfig);
    char cleanup[1200];
    snprintf(cleanup, sizeof(cleanup), "rm -rf '%s'", base);
    system(cleanup);
}

static void test_json(void) {
    const char *text = "{\"a\":[1,true,null,\"hi\\n\\u00e9\"],"
                       "\"b\":{\"c\":-2.5},\"d\":\"\\uD83D\\uDE00\"}";
    json_value_t *v = json_parse(text, strlen(text));
    assert(v != NULL);
    assert(json_type(v) == JSON_OBJECT);
    const json_value_t *arr = json_object_get(v, "a");
    assert(json_array_size(arr) == 4);
    assert(json_int_value(json_array_get(arr, 0)) == 1);
    assert(json_bool_value(json_array_get(arr, 1)));
    assert(json_type(json_array_get(arr, 2)) == JSON_NULL);
    assert(strcmp(json_string_value(json_array_get(arr, 3)), "hi\n\xc3\xa9") == 0);
    const json_value_t *b = json_object_get(v, "b");
    assert(json_object_get(b, "c") != NULL);
    assert(json_number_value(json_object_get(b, "c")) == -2.5);
    const char *emoji = json_string_value(json_object_get(v, "d"));
    assert(emoji != NULL && strcmp(emoji, "\xf0\x9f\x98\x80") == 0);
    json_value_t *cloned = json_clone(v);
    assert(cloned != NULL);
    assert(strcmp(json_string_value(json_object_get(cloned, "d")),
                  "\xf0\x9f\x98\x80") == 0);
    json_free(cloned);
    json_free(v);
    assert(json_parse("{bad}", 5) == NULL);

    json_writer_t w;
    json_writer_init(&w);
    json_writer_begin_object(&w);
    json_writer_key(&w, "method");
    json_writer_string(&w, "test");
    json_writer_key(&w, "items");
    json_writer_begin_array(&w);
    json_writer_int(&w, 1);
    json_writer_bool(&w, true);
    json_writer_end_array(&w);
    json_writer_end_object(&w);
    assert(w.data != NULL);
    assert(strcmp(w.data, "{\"method\":\"test\",\"items\":[1,true]}") == 0);
    json_value_t *round = json_parse(w.data, w.len);
    assert(round != NULL);
    assert(strcmp(json_get_string(round, "method", ""), "test") == 0);
    json_free(round);
    json_writer_free(&w);
}

static void test_scale_and_limits(void) {
    config_t cfg;
    config_init(&cfg);
    assert(config_set_option(&cfg, "undo_limit", "12"));
    assert(cfg.undo_limit == 12);
    assert(config_set_option(&cfg, "memory_limit_mb", "32"));
    assert(cfg.memory_limit_mb == 32);
    assert(config_set_option(&cfg, "large_file_mode", "readonly"));
    assert(cfg.large_file_mode == LARGE_FILE_READONLY);
    assert(config_set_option(&cfg, "large_file_lines", "5000"));
    assert(cfg.large_file_lines == 5000);
    assert(config_set_option(&cfg, "syntax_lazy_lines", "1000"));
    assert(cfg.syntax_lazy_lines == 1000);

    undo_set_limits(2, 1024 * 1024);
    buffer_t buf;
    undo_t u;
    assert(buffer_new_blank(&buf));
    undo_init(&u);
    for (int i = 0; i < 3; i++) {
        undo_op_t op = {0};
        op.kind = UNDO_INSERT;
        op.line = 0;
        op.pos = 0;
        op.ch = (char)('a' + i);
        op.before = buf.cursor;
        op.after = buf.cursor;
        assert(undo_push(&u, &op));
        assert(buffer_insert_char(&buf, 0, 0, op.ch));
    }
    assert(u.count == 2);
    assert(undo_undo(&u, &buf));
    assert(undo_undo(&u, &buf));
    assert(!undo_undo(&u, &buf));
    assert(buf.line_count == 1 && buf.head->len == 1 && buf.head->text[0] == 'a');
    undo_free(&u);
    buffer_free(&buf);
    undo_set_limits(500, 64u * 1024u * 1024u);

    document_t doc;
    document_init(&doc);
    buffer_set_text(&doc.buf,
        "int main(void) {\n"
        "  int x = 1;\n"
        "  return x;\n"
        "}\n", 46);
    doc.language = YALTE_LANG_C;
    for (int i = 0; i < 200; i++) {
        buffer_insert_line_at(&doc.buf, (size_t)doc.buf.line_count,
                              "  int value = 42; // comment", 29);
    }
    doc.highlights_dirty = true;
    syntax_highlight_viewport(&doc, 100, 20);
    assert(!doc.highlights_dirty);
    assert(doc.syntax_view_valid);
    assert(doc.syntax_view_start == 100);
    assert(doc.syntax.count > 0);
    for (size_t i = 0; i < doc.syntax.count; i++) {
        assert(doc.syntax.items[i].line >= 60 &&
               doc.syntax.items[i].line <= 160);
    }
    assert(syntax_lazy_threshold() >= 100);
    document_free(&doc);
}

int main(void) {
    test_buffer_and_undo();
    test_scale_and_limits();
    test_actions_and_config();
    test_document_and_quick_open();
    test_highlight_layer();
    test_languages_and_lsp_layer();
    test_syntax_incremental_and_brackets();
    test_explorer_and_pane_config();
    test_paths_and_layering();
    test_json();
    printf("ALL UNIT TESTS PASSED\n");
    return 0;
}
