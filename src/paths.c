#define _POSIX_C_SOURCE 200809L

#include "paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool paths_is_dir(const char *path) {
    if (path == NULL || *path == '\0') {
        return false;
    }
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool paths_join(char *out, size_t cap, const char *base, const char *name) {
    if (out == NULL || cap == 0 || base == NULL || name == NULL) {
        return false;
    }
    size_t blen = strlen(base);
    size_t nlen = strlen(name);
    bool slash = nlen > 0 && name[0] != '/' &&
                 blen > 0 && base[blen - 1] != '/';
    if (blen + (slash ? 1 : 0) + nlen + 1 > cap) {
        out[0] = '\0';
        return false;
    }
    memcpy(out, base, blen);
    size_t pos = blen;
    if (slash) {
        out[pos++] = '/';
    }
    memcpy(out + pos, name, nlen + 1);
    return true;
}

static void trim_trailing_slashes(char *path) {
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') {
        path[--len] = '\0';
    }
}

static bool ensure_dir_path(const char *path) {
    if (path == NULL || *path == '\0') {
        return false;
    }
    if (paths_is_dir(path)) {
        return true;
    }
    char tmp[1024];
    if (snprintf(tmp, sizeof(tmp), "%s", path) >= (int)sizeof(tmp)) {
        return false;
    }
    trim_trailing_slashes(tmp);
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (*tmp != '\0' && !paths_is_dir(tmp)) {
                mkdir(tmp, 0755);
            }
            *p = '/';
        }
    }
    if (!paths_is_dir(tmp)) {
        mkdir(tmp, 0755);
    }
    return paths_is_dir(path);
}

static bool find_project_dir(const char *start, char *out, size_t cap) {
    char current[1024];
    if (start == NULL || *start == '\0') {
        if (getcwd(current, sizeof(current)) == NULL) {
            return false;
        }
    } else if (snprintf(current, sizeof(current), "%s", start) >=
               (int)sizeof(current)) {
        return false;
    }
    trim_trailing_slashes(current);
    for (;;) {
        char candidate[1024];
        if (paths_join(candidate, sizeof(candidate), current, ".yalte") &&
            paths_is_dir(candidate)) {
            if (snprintf(out, cap, "%s", candidate) >= (int)cap) {
                return false;
            }
            return true;
        }
        char git_marker[1024];
        if (paths_join(git_marker, sizeof(git_marker), current, ".git") &&
            access(git_marker, F_OK) == 0) {
            break;
        }
        if (strcmp(current, "/") == 0) {
            break;
        }
        char *slash = strrchr(current, '/');
        if (slash == NULL) {
            break;
        }
        if (slash == current) {
            current[1] = '\0';
        } else {
            *slash = '\0';
        }
    }
    return false;
}

void paths_init(yalte_paths_t *paths) {
    memset(paths, 0, sizeof(*paths));
    char cwd[1024];
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        snprintf(cwd, sizeof(cwd), ".");
    }
    if (find_project_dir(cwd, paths->project_dir,
                         sizeof(paths->project_dir))) {
        paths->has_project_dir = true;
    } else {
        if (!paths_join(paths->project_dir, sizeof(paths->project_dir),
                        cwd, ".yalte")) {
            snprintf(paths->project_dir, sizeof(paths->project_dir),
                     ".yalte");
        }
        paths->has_project_dir = false;
    }

    const char *yalte_home = getenv("YALTE_HOME");
    if (yalte_home != NULL && *yalte_home != '\0') {
        snprintf(paths->user_dir, sizeof(paths->user_dir), "%s", yalte_home);
        paths->user_from_env = true;
    } else {
        const char *home = getenv("HOME");
        if (home != NULL && *home != '\0') {
            if (!paths_join(paths->user_dir, sizeof(paths->user_dir),
                            home, ".yalte")) {
                snprintf(paths->user_dir, sizeof(paths->user_dir),
                         ".yalte");
            }
        } else {
            snprintf(paths->user_dir, sizeof(paths->user_dir), ".yalte");
        }
    }
    trim_trailing_slashes(paths->user_dir);
}

bool paths_find_resource(const yalte_paths_t *paths, const char *subdir,
                         const char *name, char *out, size_t cap) {
    if (paths == NULL || subdir == NULL || name == NULL) {
        return false;
    }
    char candidate[1024];
    if (paths->has_project_dir &&
        paths_join(candidate, sizeof(candidate), paths->project_dir,
                   subdir) &&
        paths_join(candidate, sizeof(candidate), candidate, name) &&
        access(candidate, R_OK) == 0) {
        if (snprintf(out, cap, "%s", candidate) < (int)cap) {
            return true;
        }
    }
    if (paths_join(candidate, sizeof(candidate), paths->user_dir,
                   subdir) &&
        paths_join(candidate, sizeof(candidate), candidate, name) &&
        access(candidate, R_OK) == 0) {
        if (snprintf(out, cap, "%s", candidate) < (int)cap) {
            return true;
        }
    }
    return false;
}

bool paths_user_state_file(const yalte_paths_t *paths, const char *subdir,
                           const char *name, bool create_dirs,
                           char *out, size_t cap) {
    if (paths == NULL || subdir == NULL || name == NULL) {
        return false;
    }
    char candidate[1024];
    if (!paths_join(candidate, sizeof(candidate), paths->user_dir,
                    subdir)) {
        return false;
    }
    if (create_dirs) {
        if (!ensure_dir_path(paths->user_dir) ||
            !ensure_dir_path(candidate)) {
            return false;
        }
    }
    if (!paths_join(candidate, sizeof(candidate), candidate, name)) {
        return false;
    }
    if (snprintf(out, cap, "%s", candidate) >= (int)cap) {
        return false;
    }
    return true;
}
