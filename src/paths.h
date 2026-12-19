#ifndef YALTE_PATHS_H
#define YALTE_PATHS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char project_dir[1024]; /* nearest .yalte directory, or cwd/.yalte */
    bool has_project_dir;
    char user_dir[1024];    /* $YALTE_HOME or ~/.yalte */
    bool user_from_env;
} yalte_paths_t;

void paths_init(yalte_paths_t *paths);
bool paths_is_dir(const char *path);
bool paths_join(char *out, size_t cap, const char *base, const char *name);
bool paths_find_resource(const yalte_paths_t *paths, const char *subdir,
                         const char *name, char *out, size_t cap);
bool paths_user_state_file(const yalte_paths_t *paths, const char *subdir,
                           const char *name, bool create_dirs,
                           char *out, size_t cap);

#endif
