#ifndef YALTE_QUICK_OPEN_H
#define YALTE_QUICK_OPEN_H

#include <stddef.h>

typedef struct {
    char **paths;
    size_t count;
    size_t cap;
} quick_list_t;

void quick_list_init(quick_list_t *list);
void quick_list_free(quick_list_t *list);
bool quick_list_add_path(quick_list_t *list, const char *path);

void quick_scan_dir(quick_list_t *out, const char *dir);
void quick_build_view(quick_list_t *view, const quick_list_t *files,
                      const char **open_paths, size_t open_count,
                      const char *filter);

#endif
