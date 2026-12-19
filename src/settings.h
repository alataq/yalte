#ifndef YALTE_SETTINGS_H
#define YALTE_SETTINGS_H

#include "config.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    SETTING_THEME = 0,
    SETTING_COLORS,
    SETTING_LINE_NUMBERS,
    SETTING_TAB_WIDTH,
    SETTING_TAB_BAR,
    SETTING_MOUSE,
    SETTING_AUTO_INDENT,
    SETTING_IGNORE_CASE,
    SETTING_HL_SEARCH,
    SETTING_WRAP_SCAN,
    SETTING_EXPLORER,
    SETTING_EXPLORER_POSITION,
    SETTING_EXPLORER_VIEW,
    SETTING_EXPLORER_WIDTH,
    SETTING_BOTTOM_PANEL,
    SETTING_BOTTOM_HEIGHT,
    SETTING_START_MODE,
    SETTING_LSP_ENABLED,
    SETTING_LSP_AUTOSTART,
    SETTING_LSP_AUTOCOMPLETE,
    SETTING_RESTORE_SESSION,
    SETTING_AUTO_PAIRS,
    SETTING_SCROLLOFF,
    SETTING_NERD_FONT,
    SETTING_OSC52,
    SETTING_HIGH_CONTRAST,
    SETTING_REDUCED_MOTION,
    SETTING_TAB_WRAP,
    SETTING_WORD_WRAP,
    SETTING_GUI_FONT_SIZE,
    SETTING_AUTO_SAVE,
    SETTING_AUTO_SAVE_DELAY,
    SETTING_LOCALE,
    SETTING_COUNT,
} setting_id_t;

int settings_count(void);
const char *settings_label(int index);
const char *settings_description(int index);
void settings_value(const config_t *cfg, int index, char *out, size_t cap);
bool settings_adjust(config_t *cfg, int index, int delta);

#endif
