#ifndef YALTE_CONFIG_H
#define YALTE_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#define CONFIG_MAX_BINDS 64
#define CONFIG_BIND_ACTION_CAP 32
#define CONFIG_BIND_KEY_CAP 24
#define CONFIG_MAX_LSP_OVERRIDES 64
#define CONFIG_MAX_TASKS 32
#define CONFIG_TASK_NAME_CAP 32
#define CONFIG_TASK_CMD_CAP 256
#define CONFIG_LSP_LANG_CAP 32
#define CONFIG_LSP_CMD_CAP 256
#define CONFIG_MAX_TOOL_OVERRIDES 32
#define CONFIG_TOOL_LANG_CAP 32
#define CONFIG_TOOL_CMD_CAP 256

typedef enum {
    LINE_NUMBERS_ABSOLUTE,
    LINE_NUMBERS_RELATIVE,
    LINE_NUMBERS_OFF,
} line_numbers_t;

typedef enum {
    COLOR_AUTO,
    COLOR_256,
    COLOR_16,
    COLOR_TRUECOLOR,
    COLOR_OFF,
} color_mode_t;

typedef enum {
    START_INSERT,
    START_NORMAL,
} start_mode_t;

typedef enum {
    THEME_DEFAULT,
    THEME_MIDNIGHT,
    THEME_FOREST,
    THEME_AMBER,
    THEME_OCEAN,
    THEME_SUNSET,
    THEME_MONO,
} theme_t;

typedef enum {
    LARGE_FILE_OFF,
    LARGE_FILE_FAST,
    LARGE_FILE_READONLY,
} large_file_mode_t;

typedef enum {
    AUTO_SAVE_OFF,
    AUTO_SAVE_ON_SWITCH,
    AUTO_SAVE_AFTER_DELAY,
    AUTO_SAVE_BEFORE_BUILD,
} auto_save_mode_t;

typedef enum {
    SIDEBAR_LEFT,
    SIDEBAR_RIGHT,
} sidebar_position_t;

typedef enum {
    EXPLORER_VIEW_FILES = 0,
    EXPLORER_VIEW_GIT,
    EXPLORER_VIEW_OUTLINE,
    EXPLORER_VIEW_COUNT,
} explorer_view_t;

typedef struct {
    char action[CONFIG_BIND_ACTION_CAP];
    char key[CONFIG_BIND_KEY_CAP];
} config_bind_t;

typedef struct {
    char language[CONFIG_LSP_LANG_CAP];
    char command[CONFIG_LSP_CMD_CAP];
} config_lsp_override_t;

typedef struct {
    char name[CONFIG_TASK_NAME_CAP];
    char command[CONFIG_TASK_CMD_CAP];
} config_task_t;

typedef struct {
    char language[CONFIG_TOOL_LANG_CAP];
    char command[CONFIG_TOOL_CMD_CAP];
} config_tool_t;

typedef struct {
    line_numbers_t line_numbers;
    int tab_width;
    color_mode_t colors;
    start_mode_t start_mode;
    theme_t theme;
    bool show_tabs;
    bool mouse;
    bool auto_indent;
    bool ignore_case;
    bool hl_search;
    bool wrap_scan;
    bool show_explorer;
    sidebar_position_t explorer_position;
    explorer_view_t explorer_view;
    int explorer_width;
    bool show_bottom_panel;
    int bottom_panel_height;
    bool lsp_enabled;
    bool lsp_autostart;
    bool lsp_autocomplete;
    bool restore_session;
    bool auto_pairs;
    int scrolloff;
    bool nerd_font;
    bool osc52_clipboard;
    bool high_contrast;
    bool reduced_motion;
    bool tab_wrap;
    bool word_wrap;
    int gui_font_size;
    auto_save_mode_t auto_save;
    int auto_save_delay;
    char locale[32];
    int undo_limit;
    int memory_limit_mb;
    int syntax_lazy_lines;
    large_file_mode_t large_file_mode;
    int large_file_lines;
    int large_file_mb;
    config_lsp_override_t lsp_overrides[CONFIG_MAX_LSP_OVERRIDES];
    size_t lsp_override_count;
    config_task_t tasks[CONFIG_MAX_TASKS];
    size_t task_count;
    config_bind_t binds[CONFIG_MAX_BINDS];
    size_t bind_count;
    config_tool_t formatters[CONFIG_MAX_TOOL_OVERRIDES];
    size_t formatter_count;
    config_tool_t linters[CONFIG_MAX_TOOL_OVERRIDES];
    size_t linter_count;
    config_tool_t dap_servers[CONFIG_MAX_TOOL_OVERRIDES];
    size_t dap_count;
} config_t;

void config_init(config_t *cfg);
void config_load(config_t *cfg);
bool config_set_option(config_t *cfg, const char *key, const char *value);
bool config_save(const config_t *cfg, const char *path);

#endif
