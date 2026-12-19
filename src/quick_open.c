#define _POSIX_C_SOURCE 200809L

#include "quick_open.h"

#include <ctype.h>
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define QUICK_MAX_FILES 2048
#define QUICK_MAX_VIEW 512

void quick_list_init(quick_list_t *list) {
    list->paths = NULL;
    list->count = 0;
    list->cap = 0;
}

void quick_list_free(quick_list_t *list) {
    if (list->paths != NULL) {
        for (size_t i = 0; i < list->count; i++) {
            free(list->paths[i]);
        }
        free(list->paths);
    }
    quick_list_init(list);
}

static bool list_push(quick_list_t *list, const char *path);

bool quick_list_add_path(quick_list_t *list, const char *path) {
    return list_push(list, path);
}

static bool list_push(quick_list_t *list, const char *path) {
    if (list->count == list->cap) {
        size_t new_cap = list->cap == 0 ? 64 : list->cap * 2;
        char **new_paths = realloc(list->paths, new_cap * sizeof(*new_paths));
        if (new_paths == NULL) {
            return false;
        }
        list->paths = new_paths;
        list->cap = new_cap;
    }
    char *copy = strdup(path);
    if (copy == NULL) {
        return false;
    }
    list->paths[list->count++] = copy;
    return true;
}

static int cmp_path(const void *a, const void *b) {
    const char *const *pa = a;
    const char *const *pb = b;
    return strcmp(*pa, *pb);
}

static bool quick_ignored_dir(const char *name) {
    static const char *const IGNORE[] = {
        ".git", ".yalte", ".hg", ".svn", "node_modules", "build",
        "target", "dist", ".cache", "__pycache__", ".idea", ".vscode",
    };
    for (size_t i = 0; i < sizeof(IGNORE) / sizeof(IGNORE[0]); i++) {
        if (strcmp(name, IGNORE[i]) == 0) return true;
    }
    return false;
}

static void quick_scan_recursive(quick_list_t *out, const char *dir,
                                 const char *rel_prefix, int depth) {
    if (depth > 12 || out->count >= QUICK_MAX_FILES) return;
    DIR *handle = opendir(dir);
    if (handle == NULL) return;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL && out->count < QUICK_MAX_FILES) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        if (entry->d_name[0] == '.') continue;
        char full[2048];
        int n = snprintf(full, sizeof(full), "%s/%s", dir, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0) continue;
        char rel[2048];
        if (rel_prefix != NULL && *rel_prefix != '\0') {
            if (snprintf(rel, sizeof(rel), "%s/%s", rel_prefix,
                         entry->d_name) >= (int)sizeof(rel)) continue;
        } else {
            snprintf(rel, sizeof(rel), "%s", entry->d_name);
        }
        if (S_ISDIR(st.st_mode)) {
            if (!quick_ignored_dir(entry->d_name)) {
                quick_scan_recursive(out, full, rel, depth + 1);
            }
        } else if (S_ISREG(st.st_mode)) {
            list_push(out, rel);
        }
    }
    closedir(handle);
}

void quick_scan_dir(quick_list_t *out, const char *dir) {
    quick_list_free(out);
    quick_scan_recursive(out, dir, "", 0);
    if (out->count > 1) {
        qsort(out->paths, out->count, sizeof(*out->paths), cmp_path);
    }
}

static bool contains_ci(const char *haystack, const char *needle) {
    if (*needle == '\0') {
        return true;
    }
    const char *h = haystack;
    for (const char *n = needle; *n != '\0'; n++) {
        unsigned char want = (unsigned char)tolower((unsigned char)*n);
        while (*h != '\0' &&
               tolower((unsigned char)*h) != want) {
            h++;
        }
        if (*h == '\0') {
            return false;
        }
        h++;
    }
    return true;
}

static bool same_path(const char *a, const char *b) {
    if (strcmp(a, b) == 0) {
        return true;
    }
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la > lb && a[la - lb - 1] == '/' && strcmp(a + la - lb, b) == 0) {
        return true;
    }
    if (lb > la && b[lb - la - 1] == '/' && strcmp(b + lb - la, a) == 0) {
        return true;
    }
    return false;
}

static bool list_contains(const quick_list_t *list, const char *path) {
    for (size_t i = 0; i < list->count; i++) {
        if (same_path(list->paths[i], path)) {
            return true;
        }
    }
    return false;
}

void quick_build_view(quick_list_t *view, const quick_list_t *files,
                      const char **open_paths, size_t open_count,
                      const char *filter) {
    quick_list_free(view);
    if (filter == NULL) {
        filter = "";
    }

    for (size_t i = 0; i < open_count && view->count < QUICK_MAX_VIEW; i++) {
        const char *path = open_paths[i];
        if (path != NULL && contains_ci(path, filter) &&
            !list_contains(view, path)) {
            list_push(view, path);
        }
    }
    if (files != NULL) {
        for (size_t i = 0; i < files->count && view->count < QUICK_MAX_VIEW; i++) {
            const char *path = files->paths[i];
            if (contains_ci(path, filter) && !list_contains(view, path)) {
                list_push(view, path);
            }
        }
    }
}
