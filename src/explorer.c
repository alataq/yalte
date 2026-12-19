#define _POSIX_C_SOURCE 200809L

#include "explorer.h"
#include "locale.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    char *name;
    bool is_dir;
} scan_entry_t;

static char *dup_text(const char *text) {
    size_t len = strlen(text);
    char *copy = malloc(len + 1);
    if (copy != NULL) {
        memcpy(copy, text, len + 1);
    }
    return copy;
}

static char *join_path(const char *base, const char *name) {
    size_t blen = strlen(base);
    size_t nlen = strlen(name);
    bool slash = blen > 0 && base[blen - 1] != '/';
    char *out = malloc(blen + (slash ? 1 : 0) + nlen + 1);
    if (out == NULL) {
        return NULL;
    }
    memcpy(out, base, blen);
    size_t pos = blen;
    if (slash) {
        out[pos++] = '/';
    }
    memcpy(out + pos, name, nlen + 1);
    return out;
}

static bool path_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int ci_compare(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
        a++;
        b++;
    }
    if (*a == *b) {
        return 0;
    }
    return *a == '\0' ? -1 : 1;
}

static int compare_entries(const void *pa, const void *pb) {
    const scan_entry_t *a = pa;
    const scan_entry_t *b = pb;
    if (a->is_dir != b->is_dir) {
        return a->is_dir ? -1 : 1;
    }
    return ci_compare(a->name, b->name);
}

static void free_entries(scan_entry_t *entries, size_t count) {
    if (entries == NULL) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        free(entries[i].name);
    }
    free(entries);
}

static bool scan_directory(const char *path, scan_entry_t **out,
                           size_t *out_count) {
    *out = NULL;
    *out_count = 0;
    DIR *dir = opendir(path);
    if (dir == NULL) {
        return false;
    }
    scan_entry_t *entries = NULL;
    size_t count = 0;
    size_t cap = 0;
    struct dirent *ent = NULL;
    while ((ent = readdir(dir)) != NULL) {
        const char *name = ent->d_name;
        if (name[0] == '.' &&
            (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) {
            continue;
        }
        if (name[0] == '.') {
            continue;
        }
        bool is_dir = false;
        char *full = join_path(path, name);
        if (full != NULL) {
            is_dir = path_is_dir(full);
            free(full);
        }
        if (count == cap) {
            size_t next_cap = cap == 0 ? 16 : cap * 2;
            scan_entry_t *next =
                realloc(entries, next_cap * sizeof(*entries));
            if (next == NULL) {
                closedir(dir);
                free_entries(entries, count);
                return false;
            }
            entries = next;
            cap = next_cap;
        }
        char *copy = dup_text(name);
        if (copy == NULL) {
            closedir(dir);
            free_entries(entries, count);
            return false;
        }
        entries[count++] = (scan_entry_t){ .name = copy, .is_dir = is_dir };
    }
    closedir(dir);
    if (count > 1) {
        qsort(entries, count, sizeof(*entries), compare_entries);
    }
    *out = entries;
    *out_count = count;
    return true;
}

static void clear_nodes(explorer_t *ex) {
    for (size_t i = 0; i < ex->count; i++) {
        free(ex->nodes[i].path);
        free(ex->nodes[i].name);
    }
    ex->count = 0;
    ex->selected = 0;
    ex->scroll_top = 0;
}

static bool reserve_nodes(explorer_t *ex, size_t need) {
    if (need <= ex->cap) {
        return true;
    }
    size_t cap = ex->cap == 0 ? 32 : ex->cap;
    while (cap < need) {
        cap *= 2;
    }
    explorer_node_t *nodes = realloc(ex->nodes, cap * sizeof(*nodes));
    if (nodes == NULL) {
        return false;
    }
    ex->nodes = nodes;
    ex->cap = cap;
    return true;
}

static bool append_entries(explorer_t *ex, size_t at, const char *base,
                           int depth, scan_entry_t *entries, size_t count) {
    if (count == 0) {
        return true;
    }
    if (!reserve_nodes(ex, ex->count + count)) {
        return false;
    }
    if (at < ex->count) {
        memmove(ex->nodes + at + count, ex->nodes + at,
                (ex->count - at) * sizeof(*ex->nodes));
    }
    size_t made = 0;
    for (; made < count; made++) {
        explorer_node_t *node = &ex->nodes[at + made];
        node->name = dup_text(entries[made].name);
        node->path = join_path(base, entries[made].name);
        node->depth = depth;
        node->is_dir = entries[made].is_dir;
        node->expanded = false;
        if (node->name == NULL || node->path == NULL) {
            free(node->name);
            free(node->path);
            node->name = NULL;
            node->path = NULL;
            for (size_t i = 0; i < made; i++) {
                free(ex->nodes[at + i].name);
                free(ex->nodes[at + i].path);
            }
            if (at + count < ex->count + count) {
                memmove(ex->nodes + at, ex->nodes + at + count,
                        (ex->count - at) * sizeof(*ex->nodes));
            }
            return false;
        }
    }
    ex->count += count;
    return true;
}

void explorer_init(explorer_t *ex, const char *root) {
    memset(ex, 0, sizeof(*ex));
    char cwd[1024];
    if (root == NULL || *root == '\0') {
        root = getcwd(cwd, sizeof(cwd));
    }
    if (root == NULL || *root == '\0') {
        root = ".";
    }
    snprintf(ex->root, sizeof(ex->root), "%s", root);
    size_t len = strlen(ex->root);
    while (len > 1 && ex->root[len - 1] == '/') {
        ex->root[--len] = '\0';
    }
    const char *base = strrchr(ex->root, '/');
    if (base == NULL) {
        snprintf(ex->root_name, sizeof(ex->root_name), "%s", ex->root);
    } else if (base[1] == '\0') {
        snprintf(ex->root_name, sizeof(ex->root_name), "%s", ex->root);
    } else {
        snprintf(ex->root_name, sizeof(ex->root_name), "%s", base + 1);
    }
    ex->view = EXPLORER_VIEW_FILES;
    explorer_refresh(ex);
}

void explorer_free(explorer_t *ex) {
    if (ex == NULL) {
        return;
    }
    clear_nodes(ex);
    free(ex->nodes);
    ex->nodes = NULL;
    ex->cap = 0;
}

void explorer_refresh(explorer_t *ex) {
    if (ex == NULL) {
        return;
    }
    clear_nodes(ex);
    scan_entry_t *entries = NULL;
    size_t count = 0;
    if (!scan_directory(ex->root, &entries, &count)) {
        return;
    }
    append_entries(ex, 0, ex->root, 0, entries, count);
    free_entries(entries, count);
}

void explorer_move(explorer_t *ex, int delta) {
    if (ex == NULL || ex->count == 0) {
        ex->selected = 0;
        return;
    }
    long sel = (long)ex->selected + delta;
    if (sel < 0) {
        sel = 0;
    }
    if (sel >= (long)ex->count) {
        sel = (long)ex->count - 1;
    }
    ex->selected = (int)sel;
}

bool explorer_expand(explorer_t *ex) {
    if (ex == NULL || ex->selected < 0 ||
        (size_t)ex->selected >= ex->count) {
        return false;
    }
    size_t index = (size_t)ex->selected;
    if (!ex->nodes[index].is_dir || ex->nodes[index].expanded) {
        return false;
    }
    char *path = dup_text(ex->nodes[index].path);
    int depth = ex->nodes[index].depth + 1;
    if (path == NULL) {
        return false;
    }
    scan_entry_t *entries = NULL;
    size_t count = 0;
    if (!scan_directory(path, &entries, &count)) {
        free(path);
        return false;
    }
    bool ok = append_entries(ex, index + 1, path, depth, entries, count);
    free_entries(entries, count);
    free(path);
    if (ok) {
        ex->nodes[index].expanded = true;
    }
    return ok;
}

bool explorer_collapse(explorer_t *ex) {
    if (ex == NULL || ex->selected < 0 ||
        (size_t)ex->selected >= ex->count) {
        return false;
    }
    size_t index = (size_t)ex->selected;
    if (!ex->nodes[index].is_dir || !ex->nodes[index].expanded) {
        return false;
    }
    int depth = ex->nodes[index].depth;
    size_t remove_to = index + 1;
    while (remove_to < ex->count &&
           ex->nodes[remove_to].depth > depth) {
        free(ex->nodes[remove_to].path);
        free(ex->nodes[remove_to].name);
        remove_to++;
    }
    if (remove_to > index + 1) {
        memmove(ex->nodes + index + 1, ex->nodes + remove_to,
                (ex->count - remove_to) * sizeof(*ex->nodes));
    }
    ex->count -= remove_to - (index + 1);
    ex->nodes[index].expanded = false;
    if ((size_t)ex->selected >= ex->count) {
        ex->selected = ex->count > 0 ? (int)ex->count - 1 : 0;
    }
    return true;
}

bool explorer_toggle(explorer_t *ex) {
    const explorer_node_t *node = explorer_selected(ex);
    if (node == NULL || !node->is_dir) {
        return false;
    }
    if (node->expanded) {
        return explorer_collapse(ex);
    }
    return explorer_expand(ex);
}

const explorer_node_t *explorer_selected(const explorer_t *ex) {
    if (ex == NULL || ex->selected < 0 ||
        (size_t)ex->selected >= ex->count) {
        return NULL;
    }
    return &ex->nodes[ex->selected];
}

const char *explorer_view_name(explorer_view_t view) {
    switch (view) {
        case EXPLORER_VIEW_FILES: return "Files";
        case EXPLORER_VIEW_GIT: return "Git";
        case EXPLORER_VIEW_OUTLINE: return "Outline";
        case EXPLORER_VIEW_COUNT:
        default: return "Files";
    }
}

void explorer_cycle_view(explorer_t *ex, int delta) {
    if (ex == NULL) {
        return;
    }
    int v = (int)ex->view + delta;
    while (v < 0) {
        v += EXPLORER_VIEW_COUNT;
    }
    v %= EXPLORER_VIEW_COUNT;
    ex->view = (explorer_view_t)v;
}

void explorer_ensure_visible(explorer_t *ex, int rows) {
    if (ex == NULL) {
        return;
    }
    if (rows < 1) {
        rows = 1;
    }
    if (ex->count == 0) {
        ex->selected = 0;
        ex->scroll_top = 0;
        return;
    }
    if (ex->selected < 0) {
        ex->selected = 0;
    }
    if ((size_t)ex->selected >= ex->count) {
        ex->selected = (int)ex->count - 1;
    }
    if (ex->scroll_top > ex->selected) {
        ex->scroll_top = ex->selected;
    }
    if (ex->selected >= ex->scroll_top + rows) {
        ex->scroll_top = ex->selected - rows + 1;
    }
    int max_top = (int)ex->count - rows;
    if (max_top < 0) {
        max_top = 0;
    }
    if (ex->scroll_top > max_top) {
        ex->scroll_top = max_top;
    }
    if (ex->scroll_top < 0) {
        ex->scroll_top = 0;
    }
}
