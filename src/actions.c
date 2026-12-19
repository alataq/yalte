#define _POSIX_C_SOURCE 200809L

#include "actions.h"
#include "input.h"
#include "locale.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const action_def_t ACTIONS[ACT_COUNT] = {
    [ACT_NONE] = { ACT_NONE, "none", "", "" },
    [ACT_SAVE] = { ACT_SAVE, "save", "Save", "Write the current tab to disk" },
    [ACT_SAVE_AS] = { ACT_SAVE_AS, "save_as", "Save As...", "Save the current tab to a new path" },
    [ACT_QUIT] = { ACT_QUIT, "quit", "Quit", "Save prompt and exit YALTE" },
    [ACT_CLOSE_TAB] = { ACT_CLOSE_TAB, "close_tab", "Close Tab", "Close the current tab" },
    [ACT_NEW_TAB] = { ACT_NEW_TAB, "new_tab", "New Tab", "Open an empty untitled tab" },
    [ACT_OPEN_FILE] = { ACT_OPEN_FILE, "open_file", "Open File...", "Open a file by path" },
    [ACT_OPEN_FOLDER] = { ACT_OPEN_FOLDER, "open_folder", "Open Folder...", "Open a folder in the project explorer" },
    [ACT_QUICK_OPEN] = { ACT_QUICK_OPEN, "quick_open", "Quick Open...", "Open a tab or nearby file" },
    [ACT_COMMAND_PALETTE] = { ACT_COMMAND_PALETTE, "command_palette", "Command Palette...", "Search and run any YALTE action" },
    [ACT_NEXT_TAB] = { ACT_NEXT_TAB, "next_tab", "Next Tab", "Switch to the next tab" },
    [ACT_PREV_TAB] = { ACT_PREV_TAB, "prev_tab", "Previous Tab", "Switch to the previous tab" },
    [ACT_UNDO] = { ACT_UNDO, "undo", "Undo", "Undo the last edit" },
    [ACT_REDO] = { ACT_REDO, "redo", "Redo", "Redo the last undone edit" },
    [ACT_DUPLICATE_LINE] = { ACT_DUPLICATE_LINE, "duplicate_line", "Duplicate Line", "Copy the current line below it" },
    [ACT_DELETE_LINE] = { ACT_DELETE_LINE, "delete_line", "Delete Line", "Delete the current line" },
    [ACT_MOVE_LINE_UP] = { ACT_MOVE_LINE_UP, "move_line_up", "Move Line Up", "Swap the current line upward" },
    [ACT_MOVE_LINE_DOWN] = { ACT_MOVE_LINE_DOWN, "move_line_down", "Move Line Down", "Swap the current line downward" },
    [ACT_INDENT_LINE] = { ACT_INDENT_LINE, "indent_line", "Indent Line", "Indent the current line or selected lines" },
    [ACT_DEDENT_LINE] = { ACT_DEDENT_LINE, "dedent_line", "Dedent Line", "Remove indentation from the current line or selected lines" },
    [ACT_COPY] = { ACT_COPY, "copy", "Copy", "Copy the selection or current line" },
    [ACT_CUT] = { ACT_CUT, "cut", "Cut", "Cut the selection or current line" },
    [ACT_PASTE] = { ACT_PASTE, "paste", "Paste", "Paste the internal clipboard" },
    [ACT_SELECT_ALL] = { ACT_SELECT_ALL, "select_all", "Select All", "Select the whole buffer" },
    [ACT_DELETE_WORD_BACK] = { ACT_DELETE_WORD_BACK, "delete_word_back", "Delete Previous Word", "Delete the word before the cursor" },
    [ACT_DELETE_WORD_FORWARD] = { ACT_DELETE_WORD_FORWARD, "delete_word_forward", "Delete Next Word", "Delete the word after the cursor" },
    [ACT_SEARCH] = { ACT_SEARCH, "search", "Find...", "Search in the current file" },
    [ACT_SEARCH_NEXT] = { ACT_SEARCH_NEXT, "search_next", "Find Next", "Repeat the last search" },
    [ACT_COMMAND_LINE] = { ACT_COMMAND_LINE, "command_line", "Go to Line / Command...", "Open the : command line" },
    [ACT_HELP] = { ACT_HELP, "help", "Help", "Show modes, shortcuts, menus and config" },
    [ACT_INSERT_MODE] = { ACT_INSERT_MODE, "insert_mode", "Insert Mode", "Switch to INSERT mode" },
    [ACT_NORMAL_MODE] = { ACT_NORMAL_MODE, "normal_mode", "Normal Mode", "Switch to NORMAL mode" },
    [ACT_CYCLE_LINE_NUMBERS] = { ACT_CYCLE_LINE_NUMBERS, "cycle_line_numbers", "Cycle Line Numbers", "Absolute, relative, off" },
    [ACT_CYCLE_THEME] = { ACT_CYCLE_THEME, "cycle_theme", "Cycle Theme", "Switch color theme preset" },
    [ACT_CYCLE_COLORS] = { ACT_CYCLE_COLORS, "cycle_colors", "Cycle Colors", "Auto, 256, 16, off" },
    [ACT_TOGGLE_TAB_BAR] = { ACT_TOGGLE_TAB_BAR, "toggle_tab_bar", "Toggle Tab Bar", "Show or hide the tab strip" },
    [ACT_TOGGLE_WORD_WRAP] = { ACT_TOGGLE_WORD_WRAP, "toggle_word_wrap", "Toggle Word Wrap", "Soft-wrap long lines at the editor edge (Alt+Z / Ctrl+Shift+Z)" },
    [ACT_FILE_START] = { ACT_FILE_START, "file_start", "File Start", "Go to the first line" },
    [ACT_FILE_END] = { ACT_FILE_END, "file_end", "File End", "Go to the last line" },
    [ACT_FOCUS_MENU] = { ACT_FOCUS_MENU, "focus_menu", "Focus Menu Bar", "Focus the top bar" },
    [ACT_TOGGLE_EXPLORER] = { ACT_TOGGLE_EXPLORER, "toggle_explorer", "Toggle Explorer", "Show or hide the project explorer" },
    [ACT_CYCLE_EXPLORER_POSITION] = { ACT_CYCLE_EXPLORER_POSITION, "cycle_explorer_position", "Move Explorer Left/Right", "Switch the explorer between left and right" },
    [ACT_CYCLE_EXPLORER_VIEW] = { ACT_CYCLE_EXPLORER_VIEW, "cycle_explorer_view", "Next Explorer View", "Switch between Files, Git, and Outline views" },
    [ACT_EXPLORER_NARROWER] = { ACT_EXPLORER_NARROWER, "explorer_narrower", "Shrink Explorer", "Reduce explorer width by 2 columns" },
    [ACT_EXPLORER_WIDER] = { ACT_EXPLORER_WIDER, "explorer_wider", "Widen Explorer", "Increase explorer width by 2 columns" },
    [ACT_TOGGLE_BOTTOM_PANEL] = { ACT_TOGGLE_BOTTOM_PANEL, "toggle_bottom_panel", "Toggle Bottom Panel", "Show or hide the bottom panel" },
    [ACT_BOTTOM_SHORTER] = { ACT_BOTTOM_SHORTER, "bottom_shorter", "Shrink Bottom Panel", "Reduce bottom panel height by 1 row" },
    [ACT_BOTTOM_TALLER] = { ACT_BOTTOM_TALLER, "bottom_taller", "Grow Bottom Panel", "Increase bottom panel height by 1 row" },
    [ACT_FOCUS_NEXT_PANE] = { ACT_FOCUS_NEXT_PANE, "focus_next_pane", "Next Pane", "Cycle focus between editor, explorer, and bottom panel" },
    [ACT_PANE_SHRINK] = { ACT_PANE_SHRINK, "pane_shrink", "Shrink Focused Pane", "Shrink the focused explorer or bottom panel" },
    [ACT_PANE_GROW] = { ACT_PANE_GROW, "pane_grow", "Grow Focused Pane", "Grow the focused explorer or bottom panel" },
    [ACT_OPEN_CONFIG_EDITOR] = { ACT_OPEN_CONFIG_EDITOR, "config_editor", "UI Config Editor...", "Open the visual UI configuration editor" },
    [ACT_CONFIG_RELOAD] = { ACT_CONFIG_RELOAD, "config_reload", "Reload Config", "Reload configuration layers and rebuild the keymap" },
    [ACT_CONFIG_PATHS] = { ACT_CONFIG_PATHS, "config_paths", "Show Config Paths", "Show resolved project and user .yalte directories" },
    [ACT_CONFIG_OPEN_PROJECT] = { ACT_CONFIG_OPEN_PROJECT, "config_open_project", "Open Project Config", "Open the project .yalte/config.ini in a tab" },
    [ACT_CONFIG_OPEN_USER] = { ACT_CONFIG_OPEN_USER, "config_open_user", "Open User Config", "Open the user config.ini in a tab" },
    [ACT_LSP_COMPLETION] = { ACT_LSP_COMPLETION, "lsp_completion", "Completion", "Request completion from the LSP server" },
    [ACT_LSP_HOVER] = { ACT_LSP_HOVER, "lsp_hover", "Hover", "Show LSP hover information at the cursor" },
    [ACT_LSP_DEFINITION] = { ACT_LSP_DEFINITION, "lsp_definition", "Go to Definition", "Jump to the definition of the symbol" },
    [ACT_LSP_DECLARATION] = { ACT_LSP_DECLARATION, "lsp_declaration", "Go to Declaration", "Jump to the declaration of the symbol" },
    [ACT_LSP_TYPE_DEF] = { ACT_LSP_TYPE_DEF, "lsp_type_definition", "Go to Type Definition", "Jump to the type definition" },
    [ACT_LSP_IMPLEMENTATION] = { ACT_LSP_IMPLEMENTATION, "lsp_implementation", "Go to Implementation", "Jump to an implementation" },
    [ACT_LSP_REFERENCES] = { ACT_LSP_REFERENCES, "lsp_references", "Find References", "List references to the symbol" },
    [ACT_LSP_RENAME] = { ACT_LSP_RENAME, "lsp_rename", "Rename Symbol...", "Rename the symbol at the cursor" },
    [ACT_LSP_FORMAT] = { ACT_LSP_FORMAT, "lsp_format", "Format Document", "Format the current document with LSP" },
    [ACT_LSP_CODE_ACTION] = { ACT_LSP_CODE_ACTION, "lsp_code_action", "Code Actions...", "Show LSP code actions at the cursor" },
    [ACT_LSP_DOC_SYMBOLS] = { ACT_LSP_DOC_SYMBOLS, "lsp_document_symbols", "Document Symbols...", "List symbols in the current document" },
    [ACT_LSP_WS_SYMBOLS] = { ACT_LSP_WS_SYMBOLS, "lsp_workspace_symbols", "Workspace Symbols...", "Search symbols across the workspace" },
    [ACT_LSP_SIGNATURE] = { ACT_LSP_SIGNATURE, "lsp_signature_help", "Signature Help", "Show function signature help" },
    [ACT_LSP_START] = { ACT_LSP_START, "lsp_start", "Start LSP Server", "Start LSP servers for open files" },
    [ACT_LSP_STOP] = { ACT_LSP_STOP, "lsp_stop", "Stop LSP Servers", "Stop all running LSP servers" },
    [ACT_LSP_RESTART] = { ACT_LSP_RESTART, "lsp_restart", "Restart LSP Servers", "Restart all LSP servers" },
    [ACT_LSP_STATUS] = { ACT_LSP_STATUS, "lsp_status", "LSP Server Status", "Show active LSP servers" },
    [ACT_LSP_INCOMING_CALLS] = { ACT_LSP_INCOMING_CALLS, "lsp_incoming_calls", "Incoming Calls", "Show callers of the symbol" },
    [ACT_LSP_OUTGOING_CALLS] = { ACT_LSP_OUTGOING_CALLS, "lsp_outgoing_calls", "Outgoing Calls", "Show functions called by the symbol" },
    [ACT_PROJECT_FIND] = { ACT_PROJECT_FIND, "project_find", "Find in Files...", "Search all project files" },
    [ACT_PROJECT_REPLACE] = { ACT_PROJECT_REPLACE, "project_replace", "Replace in Files...", "Replace text across project files" },
    [ACT_RECENT_FILES] = { ACT_RECENT_FILES, "recent_files", "Recent Files...", "Open a recently used file" },
    [ACT_TOGGLE_COMMENT] = { ACT_TOGGLE_COMMENT, "toggle_comment", "Toggle Comment", "Comment or uncomment selected lines" },
    [ACT_SURROUND] = { ACT_SURROUND, "surround", "Surround...", "Surround selection or word with delimiters" },
    [ACT_WORD_COMPLETE] = { ACT_WORD_COMPLETE, "word_complete", "Complete Word", "Complete identifier from the current buffer" },
    [ACT_TAB_MOVE_LEFT] = { ACT_TAB_MOVE_LEFT, "tab_move_left", "Move Tab Left", "Move current tab left" },
    [ACT_TAB_MOVE_RIGHT] = { ACT_TAB_MOVE_RIGHT, "tab_move_right", "Move Tab Right", "Move current tab right" },
    [ACT_SNIPPET] = { ACT_SNIPPET, "snippet", "Insert Snippet...", "Insert a language snippet" },
    [ACT_ADD_CURSOR_BELOW] = { ACT_ADD_CURSOR_BELOW, "add_cursor_below", "Add Cursor Below", "Add a cursor on the next line" },
    [ACT_ADD_CURSOR_ABOVE] = { ACT_ADD_CURSOR_ABOVE, "add_cursor_above", "Add Cursor Above", "Add a cursor on the previous line" },
    [ACT_CLEAR_CURSORS] = { ACT_CLEAR_CURSORS, "clear_cursors", "Clear Extra Cursors", "Remove all secondary cursors" },
    [ACT_SPLIT_VERTICAL] = { ACT_SPLIT_VERTICAL, "split_vertical", "Split Editor Vertically", "Open a side-by-side editor pane" },
    [ACT_CLOSE_SPLIT] = { ACT_CLOSE_SPLIT, "close_split", "Close Split", "Close the side-by-side editor pane" },
    [ACT_FOCUS_OTHER_PANE] = { ACT_FOCUS_OTHER_PANE, "focus_other_pane", "Focus Other Pane", "Switch focus between split panes" },
    [ACT_TOGGLE_FOLD] = { ACT_TOGGLE_FOLD, "toggle_fold", "Toggle Fold", "Fold or unfold the block at the cursor" },
    [ACT_LSP_TOGGLE] = { ACT_LSP_TOGGLE, "lsp_toggle", "Toggle LSP", "Enable LSP if disabled, or disable LSP if enabled" },
    [ACT_TASK_BUILD] = { ACT_TASK_BUILD, "task_build", "Build", "Run the project build task" },
    [ACT_TASK_RUN] = { ACT_TASK_RUN, "task_run", "Run", "Run the project or current file" },
    [ACT_TASK_TEST] = { ACT_TASK_TEST, "task_test", "Test", "Run the project test task" },
    [ACT_TASK_CUSTOM] = { ACT_TASK_CUSTOM, "task_custom", "Run Task...", "Run a named task from config" },
    [ACT_TASK_STOP] = { ACT_TASK_STOP, "task_stop", "Stop Task", "Stop the running task" },
    [ACT_TASK_OUTPUT] = { ACT_TASK_OUTPUT, "task_output", "Show Output", "Show the task output panel" },
    [ACT_TASK_ERRORS] = { ACT_TASK_ERRORS, "task_errors", "Show Errors", "Open parsed task errors" },
    [ACT_GIT_STATUS] = { ACT_GIT_STATUS, "git_status", "Git Status", "Refresh git status and branch" },
    [ACT_GIT_STAGE] = { ACT_GIT_STAGE, "git_stage", "Git Stage File", "Stage the selected or current file" },
    [ACT_GIT_UNSTAGE] = { ACT_GIT_UNSTAGE, "git_unstage", "Git Unstage File", "Unstage the selected or current file" },
    [ACT_GIT_COMMIT] = { ACT_GIT_COMMIT, "git_commit", "Git Commit...", "Commit staged changes" },
    [ACT_GIT_BRANCHES] = { ACT_GIT_BRANCHES, "git_branches", "Git Branches...", "Switch git branch" },
    [ACT_GIT_DIFF] = { ACT_GIT_DIFF, "git_diff", "Git Diff", "Show working tree diff in Output" },
    [ACT_GIT_REFRESH] = { ACT_GIT_REFRESH, "git_refresh", "Git Refresh", "Refresh git status, branches, and diff markers" },
    [ACT_CONFLICT_RESOLVER] = { ACT_CONFLICT_RESOLVER, "conflict_resolver", "Resolve Conflicts...", "Enter conflict resolution mode for merge conflicts" },
    [ACT_TERMINAL_NEW] = { ACT_TERMINAL_NEW, "terminal_new", "Terminal: New Session", "Start a new embedded terminal session" },
    [ACT_TERMINAL_NEXT] = { ACT_TERMINAL_NEXT, "terminal_next", "Terminal: Next Session", "Switch to the next embedded terminal session" },
    [ACT_TERMINAL_CLOSE] = { ACT_TERMINAL_CLOSE, "terminal_close", "Terminal: Close Session", "Close the active embedded terminal session" },
    [ACT_TERMINAL_RUN_SELECTION] = { ACT_TERMINAL_RUN_SELECTION, "terminal_run_selection", "Terminal: Run Selection", "Run selected text or prompt input in the embedded terminal" },
    [ACT_BOOKMARK_TOGGLE] = { ACT_BOOKMARK_TOGGLE, "bookmark_toggle", "Toggle Bookmark", "Add or remove a bookmark at the current line" },
    [ACT_BOOKMARK_LIST] = { ACT_BOOKMARK_LIST, "bookmark_list", "Bookmarks...", "Show and jump to bookmarks" },
    [ACT_JUMP_LIST] = { ACT_JUMP_LIST, "jump_list", "Jump List...", "Show recent jump locations" },
    [ACT_TOGGLE_NERD_FONT] = { ACT_TOGGLE_NERD_FONT, "toggle_nerd_font", "Toggle Nerd Font Icons", "Toggle Nerd Font icons in explorer" },
    [ACT_TOGGLE_OSC52] = { ACT_TOGGLE_OSC52, "toggle_osc52", "Toggle OSC52 Clipboard", "Enable or disable OSC52 terminal clipboard copy" },
    [ACT_FORMAT_DOCUMENT] = { ACT_FORMAT_DOCUMENT, "format_document", "Format Document", "Run configured formatter or LSP formatting" },
    [ACT_LINT] = { ACT_LINT, "lint", "Lint File", "Run configured linter and parse problems" },
    [ACT_DAP_TOGGLE_BREAKPOINT] = { ACT_DAP_TOGGLE_BREAKPOINT, "dap_toggle_breakpoint", "Debug: Toggle Breakpoint", "Add or remove a breakpoint on current line" },
    [ACT_DAP_START] = { ACT_DAP_START, "dap_start", "Debug: Start", "Start DAP debugger for the current language" },
    [ACT_DAP_STOP] = { ACT_DAP_STOP, "dap_stop", "Debug: Stop", "Stop debugging session" },
    [ACT_DAP_CONTINUE] = { ACT_DAP_CONTINUE, "dap_continue", "Debug: Continue", "Continue execution" },
    [ACT_DAP_NEXT] = { ACT_DAP_NEXT, "dap_next", "Debug: Step Over", "Step over next statement" },
    [ACT_DAP_STEP_IN] = { ACT_DAP_STEP_IN, "dap_step_in", "Debug: Step Into", "Step into function" },
    [ACT_DAP_STEP_OUT] = { ACT_DAP_STEP_OUT, "dap_step_out", "Debug: Step Out", "Step out of function" },
    [ACT_DAP_VARIABLES] = { ACT_DAP_VARIABLES, "dap_variables", "Debug: Variables", "Show variables in scope" },
    [ACT_DAP_CALL_STACK] = { ACT_DAP_CALL_STACK, "dap_call_stack", "Debug: Call Stack", "Show call stack" },
};

static action_def_t LOCALIZED_ACTIONS[ACT_COUNT];

static const action_def_t *localized_action(size_t index) {
    const action_def_t *orig = &ACTIONS[index];
    action_def_t *def = &LOCALIZED_ACTIONS[index];
    def->id = orig->id;
    def->name = orig->name;
    char key[96];
    snprintf(key, sizeof(key), "action.%s.label", orig->name);
    def->label = locale_tr(key, orig->label);
    snprintf(key, sizeof(key), "action.%s.description", orig->name);
    def->description = locale_tr(key, orig->description);
    return def;
}

const action_def_t *action_get(action_id_t id) {
    if (id <= ACT_NONE || id >= ACT_COUNT) {
        return NULL;
    }
    return localized_action((size_t)id);
}

const action_def_t *action_at(size_t index) {
    if (index == 0 || index >= (size_t)ACT_COUNT) {
        return NULL;
    }
    return localized_action(index);
}

size_t action_count(void) {
    return (size_t)ACT_COUNT - 1;
}

action_id_t action_find(const char *name) {
    for (size_t i = 1; i < (size_t)ACT_COUNT; i++) {
        if (strcmp(ACTIONS[i].name, name) == 0) {
            return ACTIONS[i].id;
        }
    }
    return ACT_NONE;
}

typedef struct {
    int key;
    action_id_t action;
} key_binding_t;

static key_binding_t bindings[128];
static size_t binding_count = 0;

static void keymap_remove_key(int key) {
    size_t write = 0;
    for (size_t i = 0; i < binding_count; i++) {
        if (bindings[i].key != key) {
            if (write != i) {
                bindings[write] = bindings[i];
            }
            write++;
        }
    }
    binding_count = write;
}

static void keymap_remove_action(action_id_t action) {
    size_t write = 0;
    for (size_t i = 0; i < binding_count; i++) {
        if (bindings[i].action != action) {
            if (write != i) {
                bindings[write] = bindings[i];
            }
            write++;
        }
    }
    binding_count = write;
}

static void keymap_add(int key, action_id_t action) {
    if (key == KEY_NONE || action == ACT_NONE ||
        binding_count >= sizeof(bindings) / sizeof(bindings[0])) {
        return;
    }
    keymap_remove_key(key);
    bindings[binding_count].key = key;
    bindings[binding_count].action = action;
    binding_count++;
}

static bool ci_equals(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int parse_named_key(const char *name, bool ctrl, bool alt) {
    if (strlen(name) == 1 && name[0] >= 33 && name[0] <= 126) {
        char c = name[0];
        if (alt) {
            return KEY_ALT(c);
        }
        if (ctrl) {
            unsigned char uc = (unsigned char)toupper((unsigned char)c);
            if (uc >= 'A' && uc <= 'Z') {
                return (int)uc - 'A' + 1;
            }
            return KEY_NONE;
        }
        return (unsigned char)c;
    }

    int base = KEY_NONE;
    if (ci_equals(name, "up")) {
        base = KEY_UP;
    } else if (ci_equals(name, "down")) {
        base = KEY_DOWN;
    } else if (ci_equals(name, "left")) {
        base = ctrl ? KEY_CTRL_LEFT : KEY_LEFT;
    } else if (ci_equals(name, "right")) {
        base = ctrl ? KEY_CTRL_RIGHT : KEY_RIGHT;
    } else if (ci_equals(name, "home")) {
        base = ctrl ? KEY_CTRL_HOME : KEY_HOME;
    } else if (ci_equals(name, "end")) {
        base = ctrl ? KEY_CTRL_END : KEY_END;
    } else if (ci_equals(name, "pgup") || ci_equals(name, "pageup")) {
        base = ctrl ? KEY_CTRL_PGUP : KEY_PGUP;
    } else if (ci_equals(name, "pgdn") || ci_equals(name, "pagedown")) {
        base = ctrl ? KEY_CTRL_PGDN : KEY_PGDN;
    } else if (ci_equals(name, "delete") || ci_equals(name, "del")) {
        base = ctrl ? KEY_CTRL_DELETE : KEY_DELETE;
    } else if (ci_equals(name, "esc") || ci_equals(name, "escape")) {
        base = '\x1b';
    } else if (ci_equals(name, "enter") || ci_equals(name, "return")) {
        base = '\r';
    } else if (ci_equals(name, "tab")) {
        base = '\t';
    } else if (ci_equals(name, "backspace") || ci_equals(name, "bs")) {
        base = ctrl ? KEY_CTRL_BACKSPACE : 127;
    } else if (ci_equals(name, "space")) {
        base = ctrl ? KEY_CTRL_SPACE : ' ';
    } else if ((name[0] == 'f' || name[0] == 'F') && isdigit((unsigned char)name[1])) {
        char *end = NULL;
        long num = strtol(name + 1, &end, 10);
        if (end != name + 1 && *end == '\0' && num >= 1 && num <= 12) {
            base = KEY_F1 + (int)(num - 1);
        }
    }
    if (base == KEY_NONE) {
        return KEY_NONE;
    }
    if (alt) {
        switch (base) {
            case KEY_UP: return KEY_ALT_UP;
            case KEY_DOWN: return KEY_ALT_DOWN;
            case KEY_LEFT: return KEY_ALT_LEFT;
            case KEY_RIGHT: return KEY_ALT_RIGHT;
            default: break;
        }
        if (base < 32 || base > 126) {
            return KEY_NONE;
        }
        return KEY_ALT(base);
    }
    return base;
}

int key_parse(const char *spec) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s", spec);
    char *parts[4] = { NULL, NULL, NULL, NULL };
    int count = 0;
    char *save = NULL;
    for (char *tok = strtok_r(buf, "+", &save); tok != NULL && count < 4;
         tok = strtok_r(NULL, "+", &save)) {
        while (*tok != '\0' && isspace((unsigned char)*tok)) {
            tok++;
        }
        size_t len = strlen(tok);
        while (len > 0 && isspace((unsigned char)tok[len - 1])) {
            tok[--len] = '\0';
        }
        if (*tok != '\0') {
            parts[count++] = tok;
        }
    }
    if (count == 0) {
        return KEY_NONE;
    }
    if (count > 2) {
        return KEY_NONE;
    }
    bool ctrl = false;
    bool alt = false;
    bool shift = false;
    const char *base = parts[count - 1];
    for (int i = 0; i < count - 1; i++) {
        if (ci_equals(parts[i], "ctrl") || ci_equals(parts[i], "control")) {
            ctrl = true;
        } else if (ci_equals(parts[i], "alt") || ci_equals(parts[i], "meta")) {
            alt = true;
        } else if (ci_equals(parts[i], "shift")) {
            shift = true;
        } else {
            return KEY_NONE;
        }
    }
    if (ctrl && alt) {
        return KEY_NONE;
    }
    if (ctrl && shift && !alt && ci_equals(base, "z")) {
        return KEY_CTRL_SHIFT_Z;
    }
    if (ctrl && shift && !alt && ci_equals(base, "o")) {
        return KEY_CTRL_SHIFT_O;
    }
    if (shift) {
        if (ctrl || alt) {
            return KEY_NONE;
        }
        if (ci_equals(base, "tab") || ci_equals(base, "backtab")) {
            return KEY_BACKTAB;
        }
        return KEY_NONE;
    }
    return parse_named_key(base, ctrl, alt);
}

static void add_defaults(void) {
    keymap_add(1 + ('S' - 'A'), ACT_SAVE);
    keymap_add(1 + ('W' - 'A'), ACT_SAVE);
    keymap_add(1 + ('Q' - 'A'), ACT_QUIT);
    keymap_add(1 + ('Z' - 'A'), ACT_UNDO);
    keymap_add(1 + ('Y' - 'A'), ACT_REDO);
    keymap_add(1 + ('D' - 'A'), ACT_DUPLICATE_LINE);
    keymap_add(1 + ('K' - 'A'), ACT_DELETE_LINE);
    keymap_add(KEY_ALT_UP, ACT_MOVE_LINE_UP);
    keymap_add(KEY_ALT_DOWN, ACT_MOVE_LINE_DOWN);
    keymap_add(KEY_ALT_LEFT, ACT_PREV_TAB);
    keymap_add(KEY_ALT_RIGHT, ACT_NEXT_TAB);
    keymap_add(1 + ('C' - 'A'), ACT_COPY);
    keymap_add(1 + ('X' - 'A'), ACT_CUT);
    keymap_add(1 + ('V' - 'A'), ACT_PASTE);
    keymap_add(1 + ('A' - 'A'), ACT_SELECT_ALL);
    keymap_add(KEY_CTRL_BACKSPACE, ACT_DELETE_WORD_BACK);
    keymap_add(KEY_CTRL_DELETE, ACT_DELETE_WORD_FORWARD);
    keymap_add(1 + ('F' - 'A'), ACT_SEARCH);
    keymap_add(1 + ('G' - 'A'), ACT_COMMAND_LINE);
    keymap_add(1 + ('O' - 'A'), ACT_OPEN_FILE);
    keymap_add(1 + ('P' - 'A'), ACT_QUICK_OPEN);
    keymap_add(1 + ('N' - 'A'), ACT_NEW_TAB);
    keymap_add(1 + ('T' - 'A'), ACT_NEW_TAB);
    keymap_add(1 + ('R' - 'A'), ACT_REDO);
    keymap_add(1 + ('B' - 'A'), ACT_TOGGLE_EXPLORER);
    keymap_add(1 + ('J' - 'A'), ACT_TOGGLE_BOTTOM_PANEL);
    keymap_add(KEY_CTRL_PGUP, ACT_PREV_TAB);
    keymap_add(KEY_CTRL_PGDN, ACT_NEXT_TAB);
    keymap_add(KEY_CTRL_SPACE, ACT_LSP_COMPLETION);
    keymap_add(KEY_F1, ACT_HELP);
    keymap_add(KEY_F11, ACT_COMMAND_PALETTE);
    keymap_add(KEY_ALT('Z'), ACT_TOGGLE_WORD_WRAP);
    keymap_add(KEY_CTRL_SHIFT_O, ACT_OPEN_FOLDER);
    keymap_add(KEY_ALT('O'), ACT_OPEN_FOLDER);
    keymap_add(KEY_CTRL_SHIFT_Z, ACT_TOGGLE_WORD_WRAP);
    keymap_add(KEY_ALT('B'), ACT_BOOKMARK_TOGGLE);
    keymap_add(KEY_ALT('K'), ACT_BOOKMARK_LIST);
    keymap_add(KEY_ALT('J'), ACT_JUMP_LIST);
    keymap_add(KEY_F2, ACT_LSP_HOVER);
    keymap_add(KEY_F3, ACT_SEARCH_NEXT);
    keymap_add(KEY_F12, ACT_LSP_DEFINITION);
    keymap_add(KEY_F9, ACT_WORD_COMPLETE);
    keymap_add(KEY_F5, ACT_ADD_CURSOR_BELOW);
    keymap_add(KEY_F4, ACT_CYCLE_EXPLORER_VIEW);
    keymap_add(KEY_F6, ACT_FOCUS_NEXT_PANE);
    keymap_add(KEY_F7, ACT_PANE_SHRINK);
    keymap_add(KEY_F8, ACT_PANE_GROW);
    keymap_add(KEY_F10, ACT_FOCUS_MENU);
}

void keymap_init(const config_t *cfg) {
    binding_count = 0;
    add_defaults();

    bool overridden[ACT_COUNT] = { false };
    for (size_t i = 0; i < cfg->bind_count; i++) {
        action_id_t action = action_find(cfg->binds[i].action);
        if (action != ACT_NONE && !overridden[action]) {
            overridden[action] = true;
            keymap_remove_action(action);
        }
    }
    for (size_t i = 0; i < cfg->bind_count; i++) {
        action_id_t action = action_find(cfg->binds[i].action);
        if (action == ACT_NONE) {
            continue;
        }
        int key = key_parse(cfg->binds[i].key);
        if (key != KEY_NONE) {
            keymap_add(key, action);
        }
    }
}

static bool keymap_same_key(int a, int b) {
    if (a == b) return true;
    if (KEY_IS_ALT(a) && KEY_IS_ALT(b)) {
        int ca = KEY_ALT_CHAR(a);
        int cb = KEY_ALT_CHAR(b);
        if (ca >= 'A' && ca <= 'Z') ca = ca - 'A' + 'a';
        if (cb >= 'A' && cb <= 'Z') cb = cb - 'A' + 'a';
        return ca == cb;
    }
    return false;
}

action_id_t keymap_lookup(int key) {
    for (size_t i = 0; i < binding_count; i++) {
        if (keymap_same_key(bindings[i].key, key)) {
            return bindings[i].action;
        }
    }
    return ACT_NONE;
}

void keymap_key_name(int key, char *buf, size_t cap) {
    if (cap == 0) {
        return;
    }
    if (KEY_IS_ALT(key)) {
        int ch = KEY_ALT_CHAR(key);
        if (ch >= 32 && ch <= 126) {
            snprintf(buf, cap, "Alt+%c", ch);
        } else {
            snprintf(buf, cap, "Alt");
        }
        return;
    }
    if (key >= 1 && key <= 26) {
        snprintf(buf, cap, "Ctrl+%c", 'A' + key - 1);
        return;
    }
    switch (key) {
        case KEY_UP: snprintf(buf, cap, "Up"); return;
        case KEY_DOWN: snprintf(buf, cap, "Down"); return;
        case KEY_LEFT: snprintf(buf, cap, "Left"); return;
        case KEY_RIGHT: snprintf(buf, cap, "Right"); return;
        case KEY_HOME: snprintf(buf, cap, "Home"); return;
        case KEY_END: snprintf(buf, cap, "End"); return;
        case KEY_PGUP: snprintf(buf, cap, "PgUp"); return;
        case KEY_PGDN: snprintf(buf, cap, "PgDn"); return;
        case KEY_DELETE: snprintf(buf, cap, "Delete"); return;
        case KEY_CTRL_LEFT: snprintf(buf, cap, "Ctrl+Left"); return;
        case KEY_CTRL_RIGHT: snprintf(buf, cap, "Ctrl+Right"); return;
        case KEY_CTRL_HOME: snprintf(buf, cap, "Ctrl+Home"); return;
        case KEY_CTRL_END: snprintf(buf, cap, "Ctrl+End"); return;
        case KEY_CTRL_UP: snprintf(buf, cap, "Ctrl+Up"); return;
        case KEY_CTRL_DOWN: snprintf(buf, cap, "Ctrl+Down"); return;
        case KEY_CTRL_PGUP: snprintf(buf, cap, "Ctrl+PgUp"); return;
        case KEY_CTRL_PGDN: snprintf(buf, cap, "Ctrl+PgDn"); return;
        case KEY_CTRL_SHIFT_LEFT: snprintf(buf, cap, "Ctrl+Shift+Left"); return;
        case KEY_CTRL_SHIFT_RIGHT: snprintf(buf, cap, "Ctrl+Shift+Right"); return;
        case KEY_CTRL_SHIFT_HOME: snprintf(buf, cap, "Ctrl+Shift+Home"); return;
        case KEY_CTRL_SHIFT_END: snprintf(buf, cap, "Ctrl+Shift+End"); return;
        case KEY_ALT_LEFT: snprintf(buf, cap, "Alt+Left"); return;
        case KEY_ALT_RIGHT: snprintf(buf, cap, "Alt+Right"); return;
        case KEY_ALT_UP: snprintf(buf, cap, "Alt+Up"); return;
        case KEY_ALT_DOWN: snprintf(buf, cap, "Alt+Down"); return;
        case KEY_SHIFT_UP: snprintf(buf, cap, "Shift+Up"); return;
        case KEY_SHIFT_DOWN: snprintf(buf, cap, "Shift+Down"); return;
        case KEY_SHIFT_LEFT: snprintf(buf, cap, "Shift+Left"); return;
        case KEY_SHIFT_RIGHT: snprintf(buf, cap, "Shift+Right"); return;
        case KEY_SHIFT_HOME: snprintf(buf, cap, "Shift+Home"); return;
        case KEY_SHIFT_END: snprintf(buf, cap, "Shift+End"); return;
        case KEY_SHIFT_PGUP: snprintf(buf, cap, "Shift+PgUp"); return;
        case KEY_SHIFT_PGDN: snprintf(buf, cap, "Shift+PgDn"); return;
        case KEY_CTRL_BACKSPACE: snprintf(buf, cap, "Ctrl+Backspace"); return;
        case KEY_CTRL_DELETE: snprintf(buf, cap, "Ctrl+Delete"); return;
        case KEY_CTRL_SPACE: snprintf(buf, cap, "Ctrl+Space"); return;
        case KEY_BACKTAB: snprintf(buf, cap, "Shift+Tab"); return;
        case KEY_F1: snprintf(buf, cap, "F1"); return;
        case KEY_F2: snprintf(buf, cap, "F2"); return;
        case KEY_F3: snprintf(buf, cap, "F3"); return;
        case KEY_F4: snprintf(buf, cap, "F4"); return;
        case KEY_F5: snprintf(buf, cap, "F5"); return;
        case KEY_F6: snprintf(buf, cap, "F6"); return;
        case KEY_F7: snprintf(buf, cap, "F7"); return;
        case KEY_F8: snprintf(buf, cap, "F8"); return;
        case KEY_F9: snprintf(buf, cap, "F9"); return;
        case KEY_F10: snprintf(buf, cap, "F10"); return;
        case KEY_F11: snprintf(buf, cap, "F11"); return;
        case KEY_F12: snprintf(buf, cap, "F12"); return;
        case KEY_CTRL_SHIFT_Z: snprintf(buf, cap, "Ctrl+Shift+Z"); return;
        case KEY_CTRL_SHIFT_O: snprintf(buf, cap, "Ctrl+Shift+O"); return;
        case '\r': snprintf(buf, cap, "Enter"); return;
        case '\t': snprintf(buf, cap, "Tab"); return;
        case 127: snprintf(buf, cap, "Backspace"); return;
        case 27: snprintf(buf, cap, "Esc"); return;
        case ' ': snprintf(buf, cap, "Space"); return;
        default: break;
    }
    if (key >= 32 && key <= 126) {
        snprintf(buf, cap, "%c", key);
    } else {
        snprintf(buf, cap, "?");
    }
}

bool keymap_hint(action_id_t action, char *buf, size_t cap) {
    for (size_t i = 0; i < binding_count; i++) {
        if (bindings[i].action == action) {
            keymap_key_name(bindings[i].key, buf, cap);
            return true;
        }
    }
    if (cap > 0) {
        buf[0] = '\0';
    }
    return false;
}
