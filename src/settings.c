#include "settings.h"
#include "locale.h"

#include <stdio.h>
#include <string.h>

static const char *const LABELS[SETTING_COUNT] = {
    "Theme",
    "Colors",
    "Line numbers",
    "Tab width",
    "Tab bar",
    "Mouse",
    "Auto-indent",
    "Ignore case",
    "Highlight search",
    "Wrap search",
    "Explorer sidebar",
    "Explorer side",
    "Explorer view",
    "Explorer width",
    "Bottom panel",
    "Bottom height",
    "Start mode",
    "LSP enabled",
    "LSP autostart",
    "Live completion",
    "Restore session",
    "Auto-pairs",
    "Scrolloff",
    "Nerd Font icons",
    "OSC52 clipboard",
    "High contrast",
    "Reduced motion",
    "Tab wrap",
    "Word wrap",
    "GUI font size",
    "Auto-save",
    "Auto-save delay (sec)",
    "Locale",
};

static const char *const KEYS[SETTING_COUNT] = {
    "theme", "colors", "line_numbers", "tab_width", "tab_bar", "mouse",
    "auto_indent", "ignore_case", "hl_search", "wrap_scan", "explorer",
    "explorer_position", "explorer_view", "explorer_width", "bottom_panel",
    "bottom_height", "start_mode", "lsp_enabled", "lsp_autostart",
    "lsp_autocomplete", "restore_session", "auto_pairs", "scrolloff",
    "nerd_font", "osc52", "high_contrast", "reduced_motion", "tab_wrap",
    "auto_save", "auto_save_delay", "locale",
};

static const char *const DESCRIPTIONS[SETTING_COUNT] = {
    "Color theme preset",
    "Terminal color mode",
    "Gutter line numbering style",
    "Visible tab width in columns",
    "Show or hide the tab strip",
    "Mouse clicks, wheel, and pane drag resizing",
    "Copy indentation on newline",
    "Case-insensitive search and substitute",
    "Highlight all search matches",
    "Wrap searches around the file",
    "Show or hide the project explorer",
    "Place explorer on the left or right",
    "Explorer view tab",
    "Explorer width in columns (12-60)",
    "Show or hide the bottom split panel",
    "Bottom panel height in rows (4-30)",
    "Mode used when opening the next file",
    "Enable language server integration",
    "Start matching LSP servers automatically on open",
    "Show LSP completion suggestions live while typing",
    "Restore tabs, cursors, and pane layout on startup",
    "Automatically insert matching closing brackets and quotes",
    "Keep this many rows visible above/below the cursor",
    "Use Nerd Font glyphs for explorer icons",
    "Copy selections to the terminal clipboard via OSC52",
    "High-contrast monochrome accessibility theme",
    "Reduce animations and visual motion",
    "Wrap tab switching around first/last tab",
    "Soft-wrap long lines at the editor edge",
    "GTK GUI monospace text size in points (6-40)",
    "Auto-save mode: off, on_switch, after_delay, before_build",
    "Seconds of idle delay for after_delay auto-save",
    "UI language/locale (auto, en, fr, ...)",
};

static const char *line_numbers_name(line_numbers_t v) {
    switch (v) {
        case LINE_NUMBERS_ABSOLUTE: return "absolute";
        case LINE_NUMBERS_RELATIVE: return "relative";
        case LINE_NUMBERS_OFF: return "off";
    }
    return "absolute";
}

static const char *colors_name(color_mode_t v) {
    switch (v) {
        case COLOR_AUTO: return "auto";
        case COLOR_256: return "256";
        case COLOR_16: return "16";
        case COLOR_TRUECOLOR: return "truecolor";
        case COLOR_OFF: return "off";
    }
    return "auto";
}

static const char *theme_name(theme_t v) {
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

static const char *autosave_name(auto_save_mode_t v) {
    switch (v) {
        case AUTO_SAVE_OFF: return "off";
        case AUTO_SAVE_ON_SWITCH: return "on_switch";
        case AUTO_SAVE_AFTER_DELAY: return "after_delay";
        case AUTO_SAVE_BEFORE_BUILD: return "before_build";
    }
    return "off";
}

static const char *locale_name(const char *v) {
    return (v == NULL || *v == '\0') ? "auto" : v;
}

static const char *view_name(explorer_view_t v) {
    switch (v) {
        case EXPLORER_VIEW_FILES: return "files";
        case EXPLORER_VIEW_GIT: return "git";
        case EXPLORER_VIEW_OUTLINE: return "outline";
        case EXPLORER_VIEW_COUNT: break;
    }
    return "files";
}

int settings_count(void) {
    return SETTING_COUNT;
}

const char *settings_label(int index) {
    if (index < 0 || index >= SETTING_COUNT) {
        return "";
    }
    char key[80];
    snprintf(key, sizeof(key), "setting.%s.label", KEYS[index]);
    return locale_tr(key, LABELS[index]);
}

const char *settings_description(int index) {
    if (index < 0 || index >= SETTING_COUNT) {
        return "";
    }
    char key[80];
    snprintf(key, sizeof(key), "setting.%s.description", KEYS[index]);
    return locale_tr(key, DESCRIPTIONS[index]);
}

void settings_value(const config_t *cfg, int index, char *out, size_t cap) {
    if (out == NULL || cap == 0 || cfg == NULL) {
        return;
    }
    const char *text = "";
    char buf[32];
    switch (index) {
        case SETTING_THEME: text = theme_name(cfg->theme); break;
        case SETTING_COLORS: text = colors_name(cfg->colors); break;
        case SETTING_LINE_NUMBERS: text = line_numbers_name(cfg->line_numbers); break;
        case SETTING_TAB_WIDTH:
            snprintf(buf, sizeof(buf), "%d", cfg->tab_width);
            text = buf;
            break;
        case SETTING_TAB_BAR: text = cfg->show_tabs ? "on" : "off"; break;
        case SETTING_MOUSE: text = cfg->mouse ? "on" : "off"; break;
        case SETTING_AUTO_INDENT: text = cfg->auto_indent ? "on" : "off"; break;
        case SETTING_IGNORE_CASE: text = cfg->ignore_case ? "on" : "off"; break;
        case SETTING_HL_SEARCH: text = cfg->hl_search ? "on" : "off"; break;
        case SETTING_WRAP_SCAN: text = cfg->wrap_scan ? "on" : "off"; break;
        case SETTING_EXPLORER: text = cfg->show_explorer ? "on" : "off"; break;
        case SETTING_EXPLORER_POSITION:
            text = cfg->explorer_position == SIDEBAR_LEFT ? "left" : "right";
            break;
        case SETTING_EXPLORER_VIEW: text = view_name(cfg->explorer_view); break;
        case SETTING_EXPLORER_WIDTH:
            snprintf(buf, sizeof(buf), "%d", cfg->explorer_width);
            text = buf;
            break;
        case SETTING_BOTTOM_PANEL: text = cfg->show_bottom_panel ? "on" : "off"; break;
        case SETTING_BOTTOM_HEIGHT:
            snprintf(buf, sizeof(buf), "%d", cfg->bottom_panel_height);
            text = buf;
            break;
        case SETTING_START_MODE:
            text = cfg->start_mode == START_NORMAL ? "normal" : "insert";
            break;
        case SETTING_LSP_ENABLED:
            text = cfg->lsp_enabled ? "on" : "off";
            break;
        case SETTING_LSP_AUTOSTART:
            text = cfg->lsp_autostart ? "on" : "off";
            break;
        case SETTING_LSP_AUTOCOMPLETE:
            text = cfg->lsp_autocomplete ? "on" : "off";
            break;
        case SETTING_RESTORE_SESSION:
            text = cfg->restore_session ? "on" : "off";
            break;
        case SETTING_AUTO_PAIRS:
            text = cfg->auto_pairs ? "on" : "off";
            break;
        case SETTING_SCROLLOFF:
            snprintf(buf, sizeof(buf), "%d", cfg->scrolloff);
            text = buf;
            break;
        case SETTING_NERD_FONT: text = cfg->nerd_font ? "on" : "off"; break;
        case SETTING_OSC52: text = cfg->osc52_clipboard ? "on" : "off"; break;
        case SETTING_HIGH_CONTRAST: text = cfg->high_contrast ? "on" : "off"; break;
        case SETTING_REDUCED_MOTION: text = cfg->reduced_motion ? "on" : "off"; break;
        case SETTING_TAB_WRAP: text = cfg->tab_wrap ? "on" : "off"; break;
        case SETTING_WORD_WRAP: text = cfg->word_wrap ? "on" : "off"; break;
        case SETTING_GUI_FONT_SIZE:
            snprintf(buf, sizeof(buf), "%d", cfg->gui_font_size);
            text = buf; break;
        case SETTING_AUTO_SAVE: text = autosave_name(cfg->auto_save); break;
        case SETTING_AUTO_SAVE_DELAY:
            snprintf(buf, sizeof(buf), "%d", cfg->auto_save_delay);
            text = buf;
            break;
        case SETTING_LOCALE: text = locale_name(cfg->locale); break;
        default:
            text = "";
            break;
    }
    snprintf(out, cap, "%s", text);
}

static int wrap_index(int value, int count) {
    value %= count;
    if (value < 0) {
        value += count;
    }
    return value;
}

static void bump_bool(bool *value, int delta) {
    if (delta == 0) {
        *value = !*value;
    } else {
        *value = delta > 0;
    }
}

bool settings_adjust(config_t *cfg, int index, int delta) {
    if (cfg == NULL || index < 0 || index >= SETTING_COUNT) {
        return false;
    }
    if (delta == 0) {
        delta = 1;
    }
    switch (index) {
        case SETTING_THEME:
            cfg->theme = (theme_t)wrap_index((int)cfg->theme + delta, 7);
            return true;
        case SETTING_COLORS:
            cfg->colors = (color_mode_t)wrap_index((int)cfg->colors + delta, 5);
            return true;
        case SETTING_LINE_NUMBERS:
            cfg->line_numbers =
                (line_numbers_t)wrap_index((int)cfg->line_numbers + delta, 3);
            return true;
        case SETTING_TAB_WIDTH:
            cfg->tab_width += delta;
            if (cfg->tab_width < 1) cfg->tab_width = 1;
            if (cfg->tab_width > 16) cfg->tab_width = 16;
            return true;
        case SETTING_TAB_BAR:
            bump_bool(&cfg->show_tabs, delta);
            return true;
        case SETTING_MOUSE:
            bump_bool(&cfg->mouse, delta);
            return true;
        case SETTING_AUTO_INDENT:
            bump_bool(&cfg->auto_indent, delta);
            return true;
        case SETTING_IGNORE_CASE:
            bump_bool(&cfg->ignore_case, delta);
            return true;
        case SETTING_HL_SEARCH:
            bump_bool(&cfg->hl_search, delta);
            return true;
        case SETTING_WRAP_SCAN:
            bump_bool(&cfg->wrap_scan, delta);
            return true;
        case SETTING_EXPLORER:
            bump_bool(&cfg->show_explorer, delta);
            return true;
        case SETTING_EXPLORER_POSITION:
            cfg->explorer_position = cfg->explorer_position == SIDEBAR_LEFT
                ? SIDEBAR_RIGHT : SIDEBAR_LEFT;
            return true;
        case SETTING_EXPLORER_VIEW:
            cfg->explorer_view =
                (explorer_view_t)wrap_index((int)cfg->explorer_view + delta,
                                            EXPLORER_VIEW_COUNT);
            return true;
        case SETTING_EXPLORER_WIDTH:
            cfg->explorer_width += (delta > 0 ? 2 : -2);
            if (cfg->explorer_width < 12) cfg->explorer_width = 12;
            if (cfg->explorer_width > 60) cfg->explorer_width = 60;
            return true;
        case SETTING_BOTTOM_PANEL:
            bump_bool(&cfg->show_bottom_panel, delta);
            return true;
        case SETTING_BOTTOM_HEIGHT:
            cfg->bottom_panel_height += delta > 0 ? 1 : -1;
            if (cfg->bottom_panel_height < 4) cfg->bottom_panel_height = 4;
            if (cfg->bottom_panel_height > 30) cfg->bottom_panel_height = 30;
            return true;
        case SETTING_START_MODE:
            cfg->start_mode = cfg->start_mode == START_INSERT
                ? START_NORMAL : START_INSERT;
            return true;
        case SETTING_LSP_ENABLED:
            bump_bool(&cfg->lsp_enabled, delta);
            return true;
        case SETTING_LSP_AUTOSTART:
            bump_bool(&cfg->lsp_autostart, delta);
            return true;
        case SETTING_LSP_AUTOCOMPLETE:
            bump_bool(&cfg->lsp_autocomplete, delta);
            return true;
        case SETTING_RESTORE_SESSION:
            bump_bool(&cfg->restore_session, delta);
            return true;
        case SETTING_AUTO_PAIRS:
            bump_bool(&cfg->auto_pairs, delta);
            return true;
        case SETTING_SCROLLOFF:
            cfg->scrolloff += delta;
            if (cfg->scrolloff < 0) cfg->scrolloff = 0;
            if (cfg->scrolloff > 20) cfg->scrolloff = 20;
            return true;
        case SETTING_NERD_FONT: bump_bool(&cfg->nerd_font, delta); return true;
        case SETTING_OSC52: bump_bool(&cfg->osc52_clipboard, delta); return true;
        case SETTING_HIGH_CONTRAST: bump_bool(&cfg->high_contrast, delta); return true;
        case SETTING_REDUCED_MOTION: bump_bool(&cfg->reduced_motion, delta); return true;
        case SETTING_TAB_WRAP: bump_bool(&cfg->tab_wrap, delta); return true;
        case SETTING_WORD_WRAP: bump_bool(&cfg->word_wrap, delta); return true;
        case SETTING_GUI_FONT_SIZE:
            cfg->gui_font_size += delta > 0 ? 1 : -1;
            if (cfg->gui_font_size < 6) cfg->gui_font_size = 6;
            if (cfg->gui_font_size > 40) cfg->gui_font_size = 40;
            return true;
        case SETTING_AUTO_SAVE:
            cfg->auto_save = (auto_save_mode_t)wrap_index((int)cfg->auto_save + delta, 4);
            return true;
        case SETTING_AUTO_SAVE_DELAY:
            cfg->auto_save_delay += delta > 0 ? 1 : -1;
            if (cfg->auto_save_delay < 1) cfg->auto_save_delay = 1;
            if (cfg->auto_save_delay > 60) cfg->auto_save_delay = 60;
            return true;
        case SETTING_LOCALE: {
            static const char *const LOCALES[] = { "auto", "en", "fr" };
            int cur = 0;
            for (int i = 0; i < 3; i++) {
                if (strcmp(cfg->locale, LOCALES[i]) == 0) { cur = i; break; }
            }
            cur = wrap_index(cur + delta, 3);
            snprintf(cfg->locale, sizeof(cfg->locale), "%s", LOCALES[cur]);
            return true;
        }
        default:
            return false;
    }
}
