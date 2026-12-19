#ifndef YALTE_EXPLORER_H
#define YALTE_EXPLORER_H

#include "config.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *path;
    char *name;
    int depth;
    bool is_dir;
    bool expanded;
} explorer_node_t;

typedef struct {
    char root[1024];
    char root_name[256];
    explorer_node_t *nodes;
    size_t count;
    size_t cap;
    int selected;
    int scroll_top;
    int outline_selected;
    int outline_scroll;
    int git_selected;
    int git_scroll;
    explorer_view_t view;
} explorer_t;

void explorer_init(explorer_t *ex, const char *root);
void explorer_free(explorer_t *ex);
void explorer_refresh(explorer_t *ex);
void explorer_move(explorer_t *ex, int delta);
bool explorer_expand(explorer_t *ex);
bool explorer_collapse(explorer_t *ex);
bool explorer_toggle(explorer_t *ex);
const explorer_node_t *explorer_selected(const explorer_t *ex);
void explorer_ensure_visible(explorer_t *ex, int rows);
const char *explorer_view_name(explorer_view_t view);
void explorer_cycle_view(explorer_t *ex, int delta);

#endif
