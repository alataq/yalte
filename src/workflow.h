#ifndef YALTE_WORKFLOW_H
#define YALTE_WORKFLOW_H

#include "config.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct editor editor_t;

typedef struct {
    char *path;
    int line;
    int column;
    char *text;
} wf_match_t;

typedef struct {
    wf_match_t *items;
    size_t count;
    size_t cap;
} wf_results_t;

#define WF_RECENT_MAX 32

typedef struct {
    char *paths[WF_RECENT_MAX];
    size_t count;
} wf_recent_t;

typedef struct {
    char **paths;
    int *lines;
    int *cols;
    size_t count;
    int active;
    bool split_open;
    int split_focus;
    int split_left;
    int split_right;
    int split_percent;
    bool layout_have;
    bool layout_explorer;
    int layout_explorer_position;
    int layout_explorer_view;
    int layout_explorer_width;
    bool layout_bottom_panel;
    int layout_bottom_height;
} wf_session_data_t;

void wf_results_free(wf_results_t *results);
size_t wf_search_project(const char *root, const char *pattern,
                         bool ignore_case, wf_results_t *out,
                         size_t max_results);
size_t wf_replace_project(editor_t *ed, const char *root,
                          const char *old_text, const char *new_text,
                          bool ignore_case, int *files_changed,
                          int *skipped_dirty, int *errors);

void wf_recent_load(wf_recent_t *recent);
void wf_recent_add(wf_recent_t *recent, const char *path);
void wf_recent_save(const wf_recent_t *recent);
void wf_recent_free(wf_recent_t *recent);

bool wf_session_load(editor_t *ed, wf_session_data_t *data);
void wf_session_data_free(wf_session_data_t *data);
void wf_session_save(const editor_t *ed);

#endif
