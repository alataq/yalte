#define _POSIX_C_SOURCE 200809L

#include "config.h"
#include "paths.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

void config_init(config_t *cfg) {
    cfg->line_numbers = LINE_NUMBERS_ABSOLUTE;
    cfg->tab_width = 8;
    cfg->colors = COLOR_AUTO;
    cfg->start_mode = START_INSERT;
    cfg->theme = THEME_DEFAULT;
    cfg->show_tabs = true;
    cfg->mouse = true;
    cfg->auto_indent = true;
    cfg->ignore_case = false;
    cfg->hl_search = true;
    cfg->wrap_scan = true;
    cfg->show_explorer = false;
    cfg->explorer_position = SIDEBAR_LEFT;
    cfg->explorer_view = EXPLORER_VIEW_FILES;
    cfg->explorer_width = 24;
    cfg->show_bottom_panel = false;
    cfg->bottom_panel_height = 8;
    cfg->lsp_enabled = false;
    cfg->lsp_autostart = true;
    cfg->lsp_autocomplete = true;
    cfg->restore_session = true;
    cfg->auto_pairs = false;
    cfg->scrolloff = 0;
    cfg->nerd_font = false;
    cfg->osc52_clipboard = false;
    cfg->high_contrast = false;
    cfg->reduced_motion = false;
    cfg->tab_wrap = true;
    cfg->word_wrap = false;
    cfg->gui_font_size = 11;
    cfg->auto_save = AUTO_SAVE_OFF;
    cfg->auto_save_delay = 2;
    snprintf(cfg->locale, sizeof(cfg->locale), "auto");
    cfg->undo_limit = 500;
    cfg->memory_limit_mb = 0;
    cfg->syntax_lazy_lines = 5000;
    cfg->large_file_mode = LARGE_FILE_FAST;
    cfg->large_file_lines = 100000;
    cfg->large_file_mb = 8;
    cfg->lsp_override_count = 0;
    cfg->task_count = 0;
    cfg->bind_count = 0;
    cfg->formatter_count = 0;
    cfg->linter_count = 0;
    cfg->dap_count = 0;
}

static char *trim(char *s) {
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

static bool equals_ci(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool parse_bool(const char *value, bool *out) {
    if (equals_ci(value, "on") || equals_ci(value, "true") ||
        equals_ci(value, "yes") || strcmp(value, "1") == 0) {
        *out = true;
        return true;
    }
    if (equals_ci(value, "off") || equals_ci(value, "false") ||
        equals_ci(value, "no") || strcmp(value, "0") == 0) {
        *out = false;
        return true;
    }
    return false;
}

static void add_binding(config_t *cfg, const char *action, const char *value) {
    /* A later binding line for the same action replaces earlier ones. */
    size_t write = 0;
    for (size_t i = 0; i < cfg->bind_count; i++) {
        if (strcmp(cfg->binds[i].action, action) != 0) {
            if (write != i) {
                cfg->binds[write] = cfg->binds[i];
            }
            write++;
        }
    }
    cfg->bind_count = write;

    if (equals_ci(value, "none") || equals_ci(value, "off")) {
        /* Keep a sentinel so keymap_init can remove the action defaults. */
        if (cfg->bind_count < CONFIG_MAX_BINDS &&
            strlen(action) < CONFIG_BIND_ACTION_CAP) {
            config_bind_t *bind = &cfg->binds[cfg->bind_count++];
            snprintf(bind->action, sizeof(bind->action), "%s", action);
            snprintf(bind->key, sizeof(bind->key), "%s", "none");
        }
        return;
    }

    char buf[256];
    snprintf(buf, sizeof(buf), "%s", value);
    char *save = NULL;
    for (char *token = strtok_r(buf, ",", &save); token != NULL;
         token = strtok_r(NULL, ",", &save)) {
        char *key = trim(token);
        if (*key == '\0' || cfg->bind_count >= CONFIG_MAX_BINDS) {
            continue;
        }
        if (strlen(action) >= CONFIG_BIND_ACTION_CAP ||
            strlen(key) >= CONFIG_BIND_KEY_CAP) {
            continue;
        }
        config_bind_t *bind = &cfg->binds[cfg->bind_count++];
        snprintf(bind->action, sizeof(bind->action), "%s", action);
        snprintf(bind->key, sizeof(bind->key), "%s", key);
    }
}

static bool set_bool_option(const char *value, bool *out) {
    bool enabled = true;
    if (!parse_bool(value, &enabled)) {
        return false;
    }
    *out = enabled;
    return true;
}

static bool set_int_option(const char *value, int min_value, int max_value,
                           int *out) {
    char *end = NULL;
    long number = strtol(value, &end, 10);
    if (end == value || *end != '\0' || number < min_value ||
        number > max_value) {
        return false;
    }
    *out = (int)number;
    return true;
}

static void set_tool_override(config_tool_t *arr, size_t *count,
                              const char *lang, const char *value) {
    size_t write = 0;
    for (size_t i = 0; i < *count; i++) {
        if (!equals_ci(arr[i].language, lang)) {
            if (write != i) arr[write] = arr[i];
            write++;
        }
    }
    *count = write;
    if (*count < CONFIG_MAX_TOOL_OVERRIDES &&
        strlen(lang) < CONFIG_TOOL_LANG_CAP) {
        config_tool_t *t = &arr[(*count)++];
        snprintf(t->language, sizeof(t->language), "%s", lang);
        snprintf(t->command, sizeof(t->command), "%s", value);
    }
}

bool config_set_option(config_t *cfg, const char *key, const char *value) {
    if (cfg == NULL || key == NULL || value == NULL) {
        return false;
    }
    if (equals_ci(key, "line_numbers")) {
        if (equals_ci(value, "absolute")) {
            cfg->line_numbers = LINE_NUMBERS_ABSOLUTE;
            return true;
        }
        if (equals_ci(value, "relative")) {
            cfg->line_numbers = LINE_NUMBERS_RELATIVE;
            return true;
        }
        if (equals_ci(value, "off")) {
            cfg->line_numbers = LINE_NUMBERS_OFF;
            return true;
        }
        return false;
    }
    if (equals_ci(key, "number") || equals_ci(key, "nu")) {
        bool enabled = true;
        if (!parse_bool(value, &enabled)) {
            return false;
        }
        cfg->line_numbers = enabled ? LINE_NUMBERS_ABSOLUTE : LINE_NUMBERS_OFF;
        return true;
    }
    if (equals_ci(key, "relativenumber") || equals_ci(key, "rnu")) {
        bool enabled = true;
        if (!parse_bool(value, &enabled)) {
            return false;
        }
        cfg->line_numbers = enabled ? LINE_NUMBERS_RELATIVE : LINE_NUMBERS_ABSOLUTE;
        return true;
    }
    if (equals_ci(key, "tab_width") || equals_ci(key, "tabwidth") ||
        equals_ci(key, "tw")) {
        return set_int_option(value, 1, 16, &cfg->tab_width);
    }
    if (equals_ci(key, "colors")) {
        if (equals_ci(value, "auto")) {
            cfg->colors = COLOR_AUTO;
            return true;
        }
        if (equals_ci(value, "256")) {
            cfg->colors = COLOR_256;
            return true;
        }
        if (equals_ci(value, "16")) {
            cfg->colors = COLOR_16;
            return true;
        }
        if (equals_ci(value, "truecolor") || equals_ci(value, "24bit") ||
            equals_ci(value, "rgb")) {
            cfg->colors = COLOR_TRUECOLOR;
            return true;
        }
        if (equals_ci(value, "off")) {
            cfg->colors = COLOR_OFF;
            return true;
        }
        return false;
    }
    if (equals_ci(key, "start_mode")) {
        if (equals_ci(value, "insert")) {
            cfg->start_mode = START_INSERT;
            return true;
        }
        if (equals_ci(value, "normal")) {
            cfg->start_mode = START_NORMAL;
            return true;
        }
        return false;
    }
    if (equals_ci(key, "theme")) {
        if (equals_ci(value, "default")) {
            cfg->theme = THEME_DEFAULT;
            return true;
        }
        if (equals_ci(value, "midnight")) {
            cfg->theme = THEME_MIDNIGHT;
            return true;
        }
        if (equals_ci(value, "forest")) {
            cfg->theme = THEME_FOREST;
            return true;
        }
        if (equals_ci(value, "amber")) {
            cfg->theme = THEME_AMBER;
            return true;
        }
        if (equals_ci(value, "ocean")) {
            cfg->theme = THEME_OCEAN;
            return true;
        }
        if (equals_ci(value, "sunset")) {
            cfg->theme = THEME_SUNSET;
            return true;
        }
        if (equals_ci(value, "mono")) {
            cfg->theme = THEME_MONO;
            return true;
        }
        return false;
    }
    if (equals_ci(key, "tab_bar") || equals_ci(key, "tabs")) {
        return set_bool_option(value, &cfg->show_tabs);
    }
    if (equals_ci(key, "mouse")) {
        return set_bool_option(value, &cfg->mouse);
    }
    if (equals_ci(key, "auto_indent") || equals_ci(key, "autoindent") ||
        equals_ci(key, "ai")) {
        return set_bool_option(value, &cfg->auto_indent);
    }
    if (equals_ci(key, "ignorecase") || equals_ci(key, "ignore_case") ||
        equals_ci(key, "ic")) {
        return set_bool_option(value, &cfg->ignore_case);
    }
    if (equals_ci(key, "hlsearch") || equals_ci(key, "hl_search") ||
        equals_ci(key, "hls")) {
        return set_bool_option(value, &cfg->hl_search);
    }
    if (equals_ci(key, "wrapscan") || equals_ci(key, "wrap_scan") ||
        equals_ci(key, "ws")) {
        return set_bool_option(value, &cfg->wrap_scan);
    }
    if (equals_ci(key, "explorer") || equals_ci(key, "sidebar")) {
        if (equals_ci(value, "left")) {
            cfg->explorer_position = SIDEBAR_LEFT;
            return true;
        }
        if (equals_ci(value, "right")) {
            cfg->explorer_position = SIDEBAR_RIGHT;
            return true;
        }
        return set_bool_option(value, &cfg->show_explorer);
    }
    if (equals_ci(key, "explorer_position") ||
        equals_ci(key, "sidebar_position")) {
        if (equals_ci(value, "left")) {
            cfg->explorer_position = SIDEBAR_LEFT;
            return true;
        }
        if (equals_ci(value, "right")) {
            cfg->explorer_position = SIDEBAR_RIGHT;
            return true;
        }
        return false;
    }
    if (equals_ci(key, "explorer_view") || equals_ci(key, "sidebar_view")) {
        if (equals_ci(value, "files") || equals_ci(value, "file")) {
            cfg->explorer_view = EXPLORER_VIEW_FILES;
            return true;
        }
        if (equals_ci(value, "git")) {
            cfg->explorer_view = EXPLORER_VIEW_GIT;
            return true;
        }
        if (equals_ci(value, "outline") || equals_ci(value, "other")) {
            cfg->explorer_view = EXPLORER_VIEW_OUTLINE;
            return true;
        }
        return false;
    }
    if (equals_ci(key, "explorer_width") || equals_ci(key, "sidebar_width")) {
        return set_int_option(value, 12, 60, &cfg->explorer_width);
    }
    if (equals_ci(key, "bottom_panel") || equals_ci(key, "bottom")) {
        return set_bool_option(value, &cfg->show_bottom_panel);
    }
    if (equals_ci(key, "bottom_height") ||
        equals_ci(key, "bottom_panel_height")) {
        return set_int_option(value, 4, 30, &cfg->bottom_panel_height);
    }
    if (equals_ci(key, "lsp") || equals_ci(key, "lsp_enabled")) {
        return set_bool_option(value, &cfg->lsp_enabled);
    }
    if (equals_ci(key, "lsp_autostart")) {
        return set_bool_option(value, &cfg->lsp_autostart);
    }
    if (equals_ci(key, "lsp_autocomplete") ||
        equals_ci(key, "lsp_live_completion")) {
        return set_bool_option(value, &cfg->lsp_autocomplete);
    }
    if (equals_ci(key, "restore_session") ||
        equals_ci(key, "session_restore")) {
        return set_bool_option(value, &cfg->restore_session);
    }
    if (equals_ci(key, "auto_pairs") || equals_ci(key, "autopairs")) {
        return set_bool_option(value, &cfg->auto_pairs);
    }
    if (equals_ci(key, "scrolloff") || equals_ci(key, "so")) {
        return set_int_option(value, 0, 20, &cfg->scrolloff);
    }
    if (equals_ci(key, "nerd_font") || equals_ci(key, "nerdfont")) {
        return set_bool_option(value, &cfg->nerd_font);
    }
    if (equals_ci(key, "osc52") || equals_ci(key, "osc52_clipboard")) {
        return set_bool_option(value, &cfg->osc52_clipboard);
    }
    if (equals_ci(key, "high_contrast") || equals_ci(key, "accessibility")) {
        return set_bool_option(value, &cfg->high_contrast);
    }
    if (equals_ci(key, "reduced_motion")) {
        return set_bool_option(value, &cfg->reduced_motion);
    }
    if (equals_ci(key, "tab_wrap") || equals_ci(key, "wrap_tabs")) {
        return set_bool_option(value, &cfg->tab_wrap);
    }
    if (equals_ci(key, "wrap") || equals_ci(key, "word_wrap") ||
        equals_ci(key, "line_wrap")) {
        return set_bool_option(value, &cfg->word_wrap);
    }
    if (equals_ci(key, "gui_font_size") || equals_ci(key, "font_size") ||
        equals_ci(key, "gui_text_size")) {
        return set_int_option(value, 6, 40, &cfg->gui_font_size);
    }
    if (equals_ci(key, "auto_save") || equals_ci(key, "autosave")) {
        if (equals_ci(value, "off") || equals_ci(value, "false")) {
            cfg->auto_save = AUTO_SAVE_OFF; return true;
        }
        if (equals_ci(value, "on_switch") || equals_ci(value, "switch") ||
            equals_ci(value, "on_tab_switch")) {
            cfg->auto_save = AUTO_SAVE_ON_SWITCH; return true;
        }
        if (equals_ci(value, "after_delay") || equals_ci(value, "delay")) {
            cfg->auto_save = AUTO_SAVE_AFTER_DELAY; return true;
        }
        if (equals_ci(value, "before_build") || equals_ci(value, "before_build_run")) {
            cfg->auto_save = AUTO_SAVE_BEFORE_BUILD; return true;
        }
        if (equals_ci(value, "on") || equals_ci(value, "true")) {
            cfg->auto_save = AUTO_SAVE_ON_SWITCH; return true;
        }
        return false;
    }
    if (equals_ci(key, "auto_save_delay")) {
        return set_int_option(value, 1, 60, &cfg->auto_save_delay);
    }
    if (equals_ci(key, "locale") || equals_ci(key, "lang")) {
        if (strlen(value) >= sizeof(cfg->locale)) return false;
        snprintf(cfg->locale, sizeof(cfg->locale), "%s", value);
        return true;
    }
    if (equals_ci(key, "undo_limit") || equals_ci(key, "undo_max")) {
        return set_int_option(value, 0, 100000, &cfg->undo_limit);
    }
    if (equals_ci(key, "memory_limit_mb") || equals_ci(key, "memory_limit")) {
        return set_int_option(value, 0, 4096, &cfg->memory_limit_mb);
    }
    if (equals_ci(key, "syntax_lazy_lines") || equals_ci(key, "syntax_lazy_threshold")) {
        return set_int_option(value, 100, 10000000, &cfg->syntax_lazy_lines);
    }
    if (equals_ci(key, "large_file_mode")) {
        if (equals_ci(value, "off")) { cfg->large_file_mode = LARGE_FILE_OFF; return true; }
        if (equals_ci(value, "fast")) { cfg->large_file_mode = LARGE_FILE_FAST; return true; }
        if (equals_ci(value, "readonly") || equals_ci(value, "read_only") ||
            equals_ci(value, "read-only")) {
            cfg->large_file_mode = LARGE_FILE_READONLY; return true;
        }
        return false;
    }
    if (equals_ci(key, "large_file_lines")) {
        return set_int_option(value, 1, 100000000, &cfg->large_file_lines);
    }
    if (equals_ci(key, "large_file_mb")) {
        return set_int_option(value, 1, 4096, &cfg->large_file_mb);
    }
    if ((key[0] == 'l' || key[0] == 'L') &&
        (key[1] == 's' || key[1] == 'S') &&
        (key[2] == 'p' || key[2] == 'P') && key[3] == '.' &&
        key[4] != '\0') {
        const char *lang = key + 4;
        size_t write = 0;
        for (size_t i = 0; i < cfg->lsp_override_count; i++) {
            if (!equals_ci(cfg->lsp_overrides[i].language, lang)) {
                if (write != i) {
                    cfg->lsp_overrides[write] = cfg->lsp_overrides[i];
                }
                write++;
            }
        }
        cfg->lsp_override_count = write;
        if (cfg->lsp_override_count < CONFIG_MAX_LSP_OVERRIDES &&
            strlen(lang) < CONFIG_LSP_LANG_CAP) {
            config_lsp_override_t *entry =
                &cfg->lsp_overrides[cfg->lsp_override_count++];
            snprintf(entry->language, sizeof(entry->language), "%s", lang);
            snprintf(entry->command, sizeof(entry->command), "%s", value);
        }
        return true;
    }
    if ((key[0] == 't' || key[0] == 'T') &&
        (key[1] == 'a' || key[1] == 'A') &&
        (key[2] == 's' || key[2] == 'S') &&
        (key[3] == 'k' || key[3] == 'K') && key[4] == '.' &&
        key[5] != '\0') {
        const char *name = key + 5;
        size_t write = 0;
        for (size_t i = 0; i < cfg->task_count; i++) {
            if (!equals_ci(cfg->tasks[i].name, name)) {
                if (write != i) cfg->tasks[write] = cfg->tasks[i];
                write++;
            }
        }
        cfg->task_count = write;
        if (cfg->task_count < CONFIG_MAX_TASKS &&
            strlen(name) < CONFIG_TASK_NAME_CAP) {
            config_task_t *task = &cfg->tasks[cfg->task_count++];
            snprintf(task->name, sizeof(task->name), "%s", name);
            snprintf(task->command, sizeof(task->command), "%s", value);
        }
        return true;
    }
    if (strncasecmp(key, "formatter.", 10) == 0 && key[10] != '\0') {
        set_tool_override(cfg->formatters, &cfg->formatter_count,
                          key + 10, value);
        return true;
    }
    if (strncasecmp(key, "linter.", 7) == 0 && key[7] != '\0') {
        set_tool_override(cfg->linters, &cfg->linter_count, key + 7, value);
        return true;
    }
    if (strncasecmp(key, "dap.", 4) == 0 && key[4] != '\0') {
        set_tool_override(cfg->dap_servers, &cfg->dap_count, key + 4, value);
        return true;
    }
    if ((key[0] == 'k' || key[0] == 'K') &&
        (key[1] == 'e' || key[1] == 'E') &&
        (key[2] == 'y' || key[2] == 'Y') &&
        key[3] == '.' && key[4] != '\0') {
        add_binding(cfg, key + 4, value);
        return true;
    }
    return false;
}

static void load_file(config_t *cfg, FILE *file) {
    char line[512];
    while (fgets(line, sizeof(line), file) != NULL) {
        char *comment = strpbrk(line, "#;");
        if (comment != NULL) {
            *comment = '\0';
        }
        char *equals = strchr(line, '=');
        if (equals == NULL) {
            continue;
        }
        *equals = '\0';
        char *key = trim(line);
        char *value = trim(equals + 1);
        if (*key == '\0' || *value == '\0') {
            continue;
        }
        config_set_option(cfg, key, value);
    }
}

static bool try_load(config_t *cfg, const char *path) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return false;
    }
    load_file(cfg, file);
    fclose(file);
    return true;
}

static bool load_user_config(config_t *cfg) {
    char path[1024];
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");

    if (xdg != NULL && *xdg != '\0') {
        snprintf(path, sizeof(path), "%s/yalte/yalte.ini", xdg);
        if (try_load(cfg, path)) {
            return true;
        }
    }
    if (home != NULL && *home != '\0') {
        snprintf(path, sizeof(path), "%s/.config/yalte/yalte.ini", home);
        if (try_load(cfg, path)) {
            return true;
        }
        snprintf(path, sizeof(path), "%s/.yalte.ini", home);
        if (try_load(cfg, path)) {
            return true;
        }
    }
    return false;
}

void config_load(config_t *cfg) {
    const char *env_path = getenv("YALTE_CONFIG");
    if (env_path != NULL && *env_path != '\0') {
        try_load(cfg, env_path);
        return;
    }

    yalte_paths_t paths;
    paths_init(&paths);

    /* Legacy user locations remain the lowest-priority compatibility layer. */
    load_user_config(cfg);

    /* New user storage: ~/.yalte/config.ini, then $YALTE_HOME/config.ini. */
    char home_dir[1024];
    char home_config[1024];
    const char *home = getenv("HOME");
    if (home != NULL && *home != '\0' &&
        paths_join(home_dir, sizeof(home_dir), home, ".yalte") &&
        paths_join(home_config, sizeof(home_config), home_dir, "config.ini")) {
        try_load(cfg, home_config);
    }
    if (paths.user_from_env) {
        char env_config[1024];
        if (paths_join(env_config, sizeof(env_config), paths.user_dir,
                       "config.ini")) {
            bool same = false;
            if (home != NULL && *home != '\0') {
                char hpath[1024];
                if (paths_join(hpath, sizeof(hpath), home, ".yalte/config.ini")) {
                    same = strcmp(hpath, env_config) == 0;
                }
            }
            if (!same) {
                try_load(cfg, env_config);
            }
        }
    }

    /* Legacy project file is lower priority than project .yalte/config.ini. */
    try_load(cfg, "yalte.ini");
    if (paths.has_project_dir) {
        char project_config[1024];
        if (paths_join(project_config, sizeof(project_config),
                       paths.project_dir, "config.ini")) {
            try_load(cfg, project_config);
        }
    }
}

static const char *save_line_numbers_name(line_numbers_t v) {
    switch (v) {
        case LINE_NUMBERS_ABSOLUTE: return "absolute";
        case LINE_NUMBERS_RELATIVE: return "relative";
        case LINE_NUMBERS_OFF: return "off";
    }
    return "absolute";
}

static const char *save_color_mode_name(color_mode_t v) {
    switch (v) {
        case COLOR_AUTO: return "auto";
        case COLOR_256: return "256";
        case COLOR_16: return "16";
        case COLOR_TRUECOLOR: return "truecolor";
        case COLOR_OFF: return "off";
    }
    return "auto";
}

static const char *save_start_mode_name(start_mode_t v) {
    return v == START_NORMAL ? "normal" : "insert";
}

static const char *save_theme_name(theme_t v) {
    switch (v) {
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

static const char *save_sidebar_side(sidebar_position_t v) {
    return v == SIDEBAR_RIGHT ? "right" : "left";
}

static const char *save_explorer_view(explorer_view_t v) {
    switch (v) {
        case EXPLORER_VIEW_FILES: return "files";
        case EXPLORER_VIEW_GIT: return "git";
        case EXPLORER_VIEW_OUTLINE: return "outline";
        case EXPLORER_VIEW_COUNT: break;
    }
    return "files";
}

bool config_save(const config_t *cfg, const char *path) {
    if (cfg == NULL || path == NULL || *path == '\0') {
        return false;
    }
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        return false;
    }
    fprintf(file, "# YALTE configuration (saved by the UI config editor)\n");
    fprintf(file, "line_numbers = %s\n",
            save_line_numbers_name(cfg->line_numbers));
    fprintf(file, "tab_width = %d\n", cfg->tab_width);
    fprintf(file, "colors = %s\n", save_color_mode_name(cfg->colors));
    fprintf(file, "start_mode = %s\n", save_start_mode_name(cfg->start_mode));
    fprintf(file, "theme = %s\n", save_theme_name(cfg->theme));
    fprintf(file, "tab_bar = %s\n", cfg->show_tabs ? "on" : "off");
    fprintf(file, "mouse = %s\n", cfg->mouse ? "on" : "off");
    fprintf(file, "auto_indent = %s\n", cfg->auto_indent ? "on" : "off");
    fprintf(file, "ignorecase = %s\n", cfg->ignore_case ? "on" : "off");
    fprintf(file, "hlsearch = %s\n", cfg->hl_search ? "on" : "off");
    fprintf(file, "wrapscan = %s\n", cfg->wrap_scan ? "on" : "off");
    fprintf(file, "explorer = %s\n", cfg->show_explorer ? "on" : "off");
    fprintf(file, "explorer_position = %s\n",
            save_sidebar_side(cfg->explorer_position));
    fprintf(file, "explorer_view = %s\n",
            save_explorer_view(cfg->explorer_view));
    fprintf(file, "explorer_width = %d\n", cfg->explorer_width);
    fprintf(file, "bottom_panel = %s\n", cfg->show_bottom_panel ? "on" : "off");
    fprintf(file, "bottom_height = %d\n", cfg->bottom_panel_height);
    fprintf(file, "lsp = %s\n", cfg->lsp_enabled ? "on" : "off");
    fprintf(file, "lsp_autostart = %s\n", cfg->lsp_autostart ? "on" : "off");
    fprintf(file, "lsp_autocomplete = %s\n",
            cfg->lsp_autocomplete ? "on" : "off");
    fprintf(file, "restore_session = %s\n",
            cfg->restore_session ? "on" : "off");
    fprintf(file, "auto_pairs = %s\n", cfg->auto_pairs ? "on" : "off");
    fprintf(file, "scrolloff = %d\n", cfg->scrolloff);
    fprintf(file, "nerd_font = %s\n", cfg->nerd_font ? "on" : "off");
    fprintf(file, "osc52 = %s\n", cfg->osc52_clipboard ? "on" : "off");
    fprintf(file, "high_contrast = %s\n", cfg->high_contrast ? "on" : "off");
    fprintf(file, "reduced_motion = %s\n", cfg->reduced_motion ? "on" : "off");
    fprintf(file, "tab_wrap = %s\n", cfg->tab_wrap ? "on" : "off");
    fprintf(file, "wrap = %s\n", cfg->word_wrap ? "on" : "off");
    fprintf(file, "gui_font_size = %d\n", cfg->gui_font_size);
    fprintf(file, "auto_save = %s\n",
            cfg->auto_save == AUTO_SAVE_ON_SWITCH ? "on_switch" :
            cfg->auto_save == AUTO_SAVE_AFTER_DELAY ? "after_delay" :
            cfg->auto_save == AUTO_SAVE_BEFORE_BUILD ? "before_build" : "off");
    fprintf(file, "auto_save_delay = %d\n", cfg->auto_save_delay);
    fprintf(file, "locale = %s\n", cfg->locale);
    fprintf(file, "undo_limit = %d\n", cfg->undo_limit);
    fprintf(file, "memory_limit_mb = %d\n", cfg->memory_limit_mb);
    fprintf(file, "syntax_lazy_lines = %d\n", cfg->syntax_lazy_lines);
    fprintf(file, "large_file_mode = %s\n",
            cfg->large_file_mode == LARGE_FILE_READONLY ? "readonly" :
            cfg->large_file_mode == LARGE_FILE_FAST ? "fast" : "off");
    fprintf(file, "large_file_lines = %d\n", cfg->large_file_lines);
    fprintf(file, "large_file_mb = %d\n", cfg->large_file_mb);
    for (size_t i = 0; i < cfg->lsp_override_count; i++) {
        fprintf(file, "lsp.%s = %s\n", cfg->lsp_overrides[i].language,
                cfg->lsp_overrides[i].command);
    }
    for (size_t i = 0; i < cfg->task_count; i++) {
        fprintf(file, "task.%s = %s\n", cfg->tasks[i].name,
                cfg->tasks[i].command);
    }

    for (size_t i = 0; i < cfg->formatter_count; i++) {
        fprintf(file, "formatter.%s = %s\n", cfg->formatters[i].language,
                cfg->formatters[i].command);
    }
    for (size_t i = 0; i < cfg->linter_count; i++) {
        fprintf(file, "linter.%s = %s\n", cfg->linters[i].language,
                cfg->linters[i].command);
    }
    for (size_t i = 0; i < cfg->dap_count; i++) {
        fprintf(file, "dap.%s = %s\n", cfg->dap_servers[i].language,
                cfg->dap_servers[i].command);
    }
    for (size_t i = 0; i < cfg->bind_count; i++) {
        const char *action = cfg->binds[i].action;
        bool seen = false;
        for (size_t j = 0; j < i; j++) {
            if (strcmp(cfg->binds[j].action, action) == 0) {
                seen = true;
                break;
            }
        }
        if (seen) {
            continue;
        }
        fprintf(file, "key.%s = ", action);
        if (strcmp(cfg->binds[i].key, "none") == 0) {
            fprintf(file, "none\n");
            continue;
        }
        bool first = true;
        for (size_t j = i; j < cfg->bind_count; j++) {
            if (strcmp(cfg->binds[j].action, action) == 0 &&
                strcmp(cfg->binds[j].key, "none") != 0) {
                fprintf(file, "%s%s", first ? "" : ", ", cfg->binds[j].key);
                first = false;
            }
        }
        fprintf(file, "\n");
    }
    int failed = ferror(file);
    if (fclose(file) != 0) {
        failed = 1;
    }
    return failed == 0;
}
