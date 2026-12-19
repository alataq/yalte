#ifndef YALTE_MENU_H
#define YALTE_MENU_H

#include "actions.h"

#include <stddef.h>

typedef struct {
    action_id_t action; /* ACT_NONE means separator */
    const char *label;  /* NULL uses the action registry label */
} menu_item_t;

typedef struct {
    char hotkey;
    const char *title;
    const menu_item_t *items;
    size_t item_count;
} menu_def_t;

size_t menu_count(void);
const menu_def_t *menu_at(size_t index);
int menu_find_hotkey(int ch);
int menu_first_selectable(const menu_def_t *menu, int from, int step);
bool menu_item_selectable(const menu_def_t *menu, int index);

#endif
