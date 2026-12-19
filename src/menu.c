#include "menu.h"

#include <ctype.h>

#define ITEM(act) { act, NULL }
#define ITEM_LABEL(act, text) { act, text }
#define SEP { ACT_NONE, NULL }

static const menu_item_t FILE_ITEMS[] = {
    ITEM(ACT_NEW_TAB),
    ITEM(ACT_OPEN_FILE),
    ITEM(ACT_OPEN_FOLDER),
    ITEM(ACT_QUICK_OPEN),
    SEP,
    ITEM(ACT_SAVE),
    ITEM(ACT_SAVE_AS),
    SEP,
    ITEM(ACT_CLOSE_TAB),
    ITEM(ACT_TAB_MOVE_LEFT),
    ITEM(ACT_TAB_MOVE_RIGHT),
    ITEM(ACT_QUIT),
};

static const menu_item_t EDIT_ITEMS[] = {
    ITEM(ACT_UNDO),
    ITEM(ACT_REDO),
    SEP,
    ITEM(ACT_COPY),
    ITEM(ACT_CUT),
    ITEM(ACT_PASTE),
    ITEM(ACT_SELECT_ALL),
    SEP,
    ITEM(ACT_DUPLICATE_LINE),
    ITEM(ACT_DELETE_LINE),
    ITEM(ACT_MOVE_LINE_UP),
    ITEM(ACT_MOVE_LINE_DOWN),
    ITEM(ACT_INDENT_LINE),
    ITEM(ACT_DEDENT_LINE),
    SEP,
    ITEM(ACT_SEARCH),
    ITEM(ACT_SEARCH_NEXT),
    SEP,
    ITEM(ACT_TOGGLE_COMMENT),
    ITEM(ACT_SURROUND),
    ITEM(ACT_WORD_COMPLETE),
    ITEM(ACT_SNIPPET),
    SEP,
    ITEM(ACT_ADD_CURSOR_BELOW),
    ITEM(ACT_ADD_CURSOR_ABOVE),
    ITEM(ACT_CLEAR_CURSORS),
};

static const menu_item_t VIEW_ITEMS[] = {
    ITEM(ACT_CYCLE_LINE_NUMBERS),
    ITEM(ACT_CYCLE_THEME),
    ITEM(ACT_CYCLE_COLORS),
    SEP,
    ITEM(ACT_TOGGLE_EXPLORER),
    ITEM(ACT_CYCLE_EXPLORER_POSITION),
    ITEM(ACT_CYCLE_EXPLORER_VIEW),
    ITEM(ACT_EXPLORER_NARROWER),
    ITEM(ACT_EXPLORER_WIDER),
    ITEM(ACT_TOGGLE_BOTTOM_PANEL),
    ITEM(ACT_BOTTOM_SHORTER),
    ITEM(ACT_BOTTOM_TALLER),
    SEP,
    ITEM(ACT_SPLIT_VERTICAL),
    ITEM(ACT_CLOSE_SPLIT),
    ITEM(ACT_FOCUS_OTHER_PANE),
    SEP,
    ITEM(ACT_FOCUS_NEXT_PANE),
    ITEM(ACT_PANE_SHRINK),
    ITEM(ACT_PANE_GROW),
    SEP,
    ITEM_LABEL(ACT_TOGGLE_FOLD, "Toggle Fold (za)"),
    SEP,
    ITEM(ACT_TOGGLE_TAB_BAR),
    ITEM(ACT_TOGGLE_WORD_WRAP),
    SEP,
    ITEM(ACT_COMMAND_PALETTE),
};

static const menu_item_t GO_ITEMS[] = {
    ITEM(ACT_COMMAND_LINE),
    ITEM(ACT_FILE_START),
    ITEM(ACT_FILE_END),
    SEP,
    ITEM(ACT_NEXT_TAB),
    ITEM(ACT_PREV_TAB),
    SEP,
    ITEM(ACT_BOOKMARK_TOGGLE),
    ITEM(ACT_BOOKMARK_LIST),
    ITEM(ACT_JUMP_LIST),
};

static const menu_item_t MODE_ITEMS[] = {
    ITEM(ACT_INSERT_MODE),
    ITEM(ACT_NORMAL_MODE),
};

static const menu_item_t PROJECT_ITEMS[] = {
    ITEM(ACT_PROJECT_FIND),
    ITEM(ACT_PROJECT_REPLACE),
    SEP,
    ITEM(ACT_TASK_BUILD),
    ITEM(ACT_TASK_RUN),
    ITEM(ACT_TASK_TEST),
    ITEM(ACT_TASK_CUSTOM),
    ITEM(ACT_TASK_STOP),
    SEP,
    ITEM(ACT_TASK_OUTPUT),
    ITEM(ACT_TASK_ERRORS),
    ITEM(ACT_FORMAT_DOCUMENT),
    ITEM(ACT_LINT),
    SEP,
    ITEM(ACT_DAP_START),
    ITEM(ACT_DAP_STOP),
    ITEM(ACT_DAP_CONTINUE),
    ITEM(ACT_DAP_NEXT),
    ITEM(ACT_DAP_STEP_IN),
    ITEM(ACT_DAP_STEP_OUT),
    ITEM(ACT_DAP_TOGGLE_BREAKPOINT),
    ITEM(ACT_DAP_VARIABLES),
    ITEM(ACT_DAP_CALL_STACK),
    SEP,
    ITEM(ACT_TERMINAL_NEW),
    ITEM(ACT_TERMINAL_NEXT),
    ITEM(ACT_TERMINAL_CLOSE),
    ITEM(ACT_TERMINAL_RUN_SELECTION),
    SEP,
    ITEM(ACT_GIT_STATUS),
    ITEM(ACT_GIT_STAGE),
    ITEM(ACT_GIT_UNSTAGE),
    ITEM(ACT_GIT_COMMIT),
    ITEM(ACT_GIT_BRANCHES),
    ITEM(ACT_GIT_DIFF),
    ITEM(ACT_GIT_REFRESH),
    ITEM(ACT_CONFLICT_RESOLVER),
    SEP,
    ITEM(ACT_RECENT_FILES),
};

static const menu_item_t LSP_ITEMS[] = {
    ITEM(ACT_LSP_TOGGLE),
    SEP,
    ITEM(ACT_LSP_COMPLETION),
    ITEM(ACT_LSP_HOVER),
    SEP,
    ITEM(ACT_LSP_DEFINITION),
    ITEM(ACT_LSP_DECLARATION),
    ITEM(ACT_LSP_TYPE_DEF),
    ITEM(ACT_LSP_IMPLEMENTATION),
    ITEM(ACT_LSP_REFERENCES),
    SEP,
    ITEM(ACT_LSP_RENAME),
    ITEM(ACT_LSP_CODE_ACTION),
    ITEM(ACT_LSP_FORMAT),
    SEP,
    ITEM(ACT_LSP_DOC_SYMBOLS),
    ITEM(ACT_LSP_WS_SYMBOLS),
    ITEM(ACT_LSP_SIGNATURE),
    SEP,
    ITEM(ACT_LSP_INCOMING_CALLS),
    ITEM(ACT_LSP_OUTGOING_CALLS),
    SEP,
    ITEM(ACT_LSP_START),
    ITEM(ACT_LSP_STOP),
    ITEM(ACT_LSP_RESTART),
    ITEM(ACT_LSP_STATUS),
};

static const menu_item_t CONFIG_ITEMS[] = {
    ITEM(ACT_OPEN_CONFIG_EDITOR),
    SEP,
    ITEM(ACT_CONFIG_RELOAD),
    ITEM(ACT_CONFIG_PATHS),
    SEP,
    ITEM(ACT_CONFIG_OPEN_PROJECT),
    ITEM(ACT_CONFIG_OPEN_USER),
};

static const menu_item_t HELP_ITEMS[] = {
    ITEM(ACT_HELP),
};

#define MENU_DEF(hotkey, title, arr) \
    { hotkey, title, arr, sizeof(arr) / sizeof((arr)[0]) }

static const menu_def_t MENUS[] = {
    MENU_DEF('F', "File", FILE_ITEMS),
    MENU_DEF('E', "Edit", EDIT_ITEMS),
    MENU_DEF('V', "View", VIEW_ITEMS),
    MENU_DEF('G', "Go", GO_ITEMS),
    MENU_DEF('M', "Mode", MODE_ITEMS),
    MENU_DEF('P', "Project", PROJECT_ITEMS),
    MENU_DEF('L', "LSP", LSP_ITEMS),
    MENU_DEF('C', "Config", CONFIG_ITEMS),
    MENU_DEF('H', "Help", HELP_ITEMS),
};

size_t menu_count(void) {
    return sizeof(MENUS) / sizeof(MENUS[0]);
}

const menu_def_t *menu_at(size_t index) {
    if (index >= menu_count()) {
        return NULL;
    }
    return &MENUS[index];
}

int menu_find_hotkey(int ch) {
    if (ch >= 'a' && ch <= 'z') {
        ch = toupper(ch);
    }
    for (size_t i = 0; i < menu_count(); i++) {
        if (MENUS[i].hotkey == ch) {
            return (int)i;
        }
    }
    return -1;
}

bool menu_item_selectable(const menu_def_t *menu, int index) {
    if (menu == NULL || index < 0 || (size_t)index >= menu->item_count) {
        return false;
    }
    return menu->items[index].action != ACT_NONE;
}

int menu_first_selectable(const menu_def_t *menu, int from, int step) {
    if (menu == NULL || menu->item_count == 0) {
        return 0;
    }
    int count = (int)menu->item_count;
    int idx = from;
    for (int tries = 0; tries < count; tries++) {
        if (idx < 0) {
            idx = count - 1;
        } else if (idx >= count) {
            idx = 0;
        }
        if (menu_item_selectable(menu, idx)) {
            return idx;
        }
        idx += step;
    }
    return -1;
}
