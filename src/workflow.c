#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "workflow.h"

#include "document.h"
#include "editor.h"
#include "lsp.h"
#include "paths.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define WF_MAX_FILE_SIZE (4u * 1024u * 1024u)
#define WF_MAX_FILES 5000

static char *wf_dup(const char *s) {
    if (s == NULL) return NULL;
    size_t len = strlen(s);
    char *out = malloc(len + 1);
    if (out != NULL) memcpy(out, s, len + 1);
    return out;
}

static bool wf_ignored_dir(const char *name) {
    static const char *const IGNORE[] = {
        ".git", ".yalte", ".hg", ".svn", "node_modules", "build",
        "target", "dist", ".cache", "__pycache__", ".idea", ".vscode",
    };
    for (size_t i = 0; i < sizeof(IGNORE) / sizeof(IGNORE[0]); i++) {
        if (strcmp(name, IGNORE[i]) == 0) return true;
    }
    return false;
}

static bool wf_append_match(wf_results_t *out, const char *path, int line,
                            int column, const char *text, size_t text_len) {
    if (out->count == out->cap) {
        size_t next = out->cap == 0 ? 32 : out->cap * 2;
        wf_match_t *items = realloc(out->items, next * sizeof(*items));
        if (items == NULL) return false;
        out->items = items;
        out->cap = next;
    }
    wf_match_t *m = &out->items[out->count++];
    m->path = wf_dup(path);
    m->line = line;
    m->column = column;
    size_t cap = text_len > 220 ? 220 : text_len;
    m->text = malloc(cap + 1);
    if (m->path == NULL || m->text == NULL) {
        free(m->path);
        free(m->text);
        m->path = NULL;
        m->text = NULL;
        out->count--;
        return false;
    }
    memcpy(m->text, text, cap);
    m->text[cap] = '\0';
    return true;
}

static bool wf_is_binary(const char *data, size_t len) {
    size_t check = len < 4096 ? len : 4096;
    for (size_t i = 0; i < check; i++) {
        if (data[i] == '\0') return true;
    }
    return false;
}

static size_t wf_search_text(const char *path, const char *data, size_t len,
                             const char *pattern, size_t plen,
                             bool ignore_case, wf_results_t *out,
                             size_t max_results) {
    if (plen == 0 || out->count >= max_results) return 0;
    size_t found = 0;
    int line_no = 0;
    size_t pos = 0;
    int col = 0;
    while (pos < len && out->count < max_results) {
        char c = data[pos];
        if (c == '\n') {
            line_no++;
            col = 0;
            pos++;
            continue;
        }
        if (pos + plen <= len) {
            bool match = true;
            if (ignore_case) {
                for (size_t i = 0; i < plen; i++) {
                    if (tolower((unsigned char)data[pos + i]) !=
                        tolower((unsigned char)pattern[i])) {
                        match = false;
                        break;
                    }
                }
            } else {
                match = memcmp(data + pos, pattern, plen) == 0;
            }
            if (match) {
                size_t line_start = pos - (size_t)col;
                size_t line_end = pos;
                while (line_end < len && data[line_end] != '\n' && data[line_end] != '\r') {
                    line_end++;
                }
                wf_append_match(out, path, line_no, col,
                                data + line_start, line_end - line_start);
                found++;
                pos += plen;
                col += (int)plen;
                continue;
            }
        }
        pos++;
        col++;
    }
    return found;
}

static size_t wf_walk(const char *root, const char *pattern, size_t plen,
                      bool ignore_case, wf_results_t *out,
                      size_t max_results, size_t *file_count) {
    DIR *dir = opendir(root);
    if (dir == NULL) return 0;
    size_t total = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && out->count < max_results &&
           *file_count < WF_MAX_FILES) {
        const char *name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char child[2048];
        if (snprintf(child, sizeof(child), "%s/%s", root, name) >=
            (int)sizeof(child)) {
            continue;
        }
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (wf_ignored_dir(name)) continue;
            total += wf_walk(child, pattern, plen, ignore_case, out,
                             max_results, file_count);
        } else if (S_ISREG(st.st_mode)) {
            (*file_count)++;
            if (st.st_size <= 0 || (size_t)st.st_size > WF_MAX_FILE_SIZE) continue;
            FILE *f = fopen(child, "rb");
            if (f == NULL) continue;
            size_t len = (size_t)st.st_size;
            char *data = malloc(len + 1);
            if (data == NULL) {
                fclose(f);
                continue;
            }
            size_t got = fread(data, 1, len, f);
            fclose(f);
            data[got] = '\0';
            if (!wf_is_binary(data, got)) {
                total += wf_search_text(child, data, got, pattern, plen,
                                        ignore_case, out, max_results);
            }
            free(data);
        }
    }
    closedir(dir);
    return total;
}

void wf_results_free(wf_results_t *results) {
    if (results == NULL) return;
    for (size_t i = 0; i < results->count; i++) {
        free(results->items[i].path);
        free(results->items[i].text);
    }
    free(results->items);
    memset(results, 0, sizeof(*results));
}

size_t wf_search_project(const char *root, const char *pattern,
                         bool ignore_case, wf_results_t *out,
                         size_t max_results) {
    wf_results_free(out);
    if (root == NULL || pattern == NULL || *pattern == '\0') return 0;
    size_t files = 0;
    return wf_walk(root, pattern, strlen(pattern), ignore_case, out,
                   max_results, &files);
}

static bool wf_write_file_atomic(const char *path, const char *data, size_t len,
                                 mode_t mode) {
    char tmp[2200];
    if (snprintf(tmp, sizeof(tmp), "%s.yalte_tmp.%ld", path, (long)getpid()) >=
        (int)sizeof(tmp)) {
        return false;
    }
    FILE *f = fopen(tmp, "wb");
    if (f == NULL) return false;
    bool ok = fwrite(data, 1, len, f) == len && fflush(f) == 0;
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        unlink(tmp);
        return false;
    }
    chmod(tmp, mode);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

static bool wf_replace_file(const char *path, const char *old_text,
                            size_t old_len, const char *new_text,
                            size_t new_len, bool ignore_case,
                            size_t *count_out, mode_t *mode_out) {
    *count_out = 0;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || (size_t)st.st_size > WF_MAX_FILE_SIZE) {
        return false;
    }
    *mode_out = st.st_mode;
    FILE *f = fopen(path, "rb");
    if (f == NULL) return false;
    size_t len = (size_t)st.st_size;
    char *data = malloc(len + 1);
    if (data == NULL) {
        fclose(f);
        return false;
    }
    size_t got = fread(data, 1, len, f);
    fclose(f);
    data[got] = '\0';
    if (wf_is_binary(data, got)) {
        free(data);
        return false;
    }
    size_t cap = got + 64;
    char *out = malloc(cap + 1);
    if (out == NULL) {
        free(data);
        return false;
    }
    size_t pos = 0, olen = 0, count = 0;
    while (pos < got) {
        bool match = false;
        if (old_len > 0 && pos + old_len <= got) {
            if (ignore_case) {
                match = true;
                for (size_t i = 0; i < old_len; i++) {
                    if (tolower((unsigned char)data[pos + i]) !=
                        tolower((unsigned char)old_text[i])) {
                        match = false;
                        break;
                    }
                }
            } else {
                match = memcmp(data + pos, old_text, old_len) == 0;
            }
        }
        if (match) {
            if (olen + new_len + 1 > cap) {
                size_t next = cap * 2 + new_len;
                char *grown = realloc(out, next + 1);
                if (grown == NULL) {
                    free(out);
                    free(data);
                    return false;
                }
                out = grown;
                cap = next;
            }
            memcpy(out + olen, new_text, new_len);
            olen += new_len;
            pos += old_len;
            count++;
            continue;
        }
        if (olen + 2 > cap) {
            size_t next = cap * 2;
            char *grown = realloc(out, next + 1);
            if (grown == NULL) {
                free(out);
                free(data);
                return false;
            }
            out = grown;
            cap = next;
        }
        out[olen++] = data[pos++];
    }
    free(data);
    if (count == 0) {
        free(out);
        return true;
    }
    bool ok = wf_write_file_atomic(path, out, olen, st.st_mode);
    free(out);
    if (!ok) return false;
    *count_out = count;
    return true;
}

static bool wf_same_path(const char *a, const char *b) {
    if (a == NULL || b == NULL) return false;
    if (strcmp(a, b) == 0) return true;
    char ra[PATH_MAX], rb[PATH_MAX];
    const char *pa = realpath(a, ra) != NULL ? ra : a;
    const char *pb = realpath(b, rb) != NULL ? rb : b;
    return strcmp(pa, pb) == 0;
}

static size_t wf_replace_walk(editor_t *ed, const char *root,
                              const char *old_text, size_t old_len,
                              const char *new_text, size_t new_len,
                              bool ignore_case, int *files_changed,
                              int *skipped_dirty, int *errors) {
    DIR *dir = opendir(root);
    if (dir == NULL) return 0;
    size_t total = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        const char *name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char child[2048];
        if (snprintf(child, sizeof(child), "%s/%s", root, name) >=
            (int)sizeof(child)) continue;
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (wf_ignored_dir(name)) continue;
            total += wf_replace_walk(ed, child, old_text, old_len, new_text,
                                     new_len, ignore_case, files_changed,
                                     skipped_dirty, errors);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        int open_index = -1;
        for (size_t i = 0; i < ed->doc_count; i++) {
            if (wf_same_path(ed->docs[i].path, child)) {
                open_index = (int)i;
                break;
            }
        }
        if (open_index >= 0 && document_is_dirty(&ed->docs[open_index])) {
            (*skipped_dirty)++;
            continue;
        }
        size_t count = 0;
        mode_t mode = 0;
        if (!wf_replace_file(child, old_text, old_len, new_text, new_len,
                             ignore_case, &count, &mode)) {
            (*errors)++;
            continue;
        }
        if (count == 0) continue;
        total += count;
        (*files_changed)++;
        if (open_index >= 0) {
            document_t *doc = &ed->docs[open_index];
            document_t fresh;
            bool created = false;
            if (ed->lsp != NULL) lsp_notify_close(ed->lsp, doc);
            if (document_open(&fresh, child, &created)) {
                document_free(doc);
                *doc = fresh;
                if (ed->active == open_index) {
                    ed->buf = &doc->buf;
                }
                document_mark_syntax_dirty(doc, 0);
                if (ed->lsp != NULL) lsp_notify_open(ed->lsp, doc);
            } else {
                (*errors)++;
            }
        }
    }
    closedir(dir);
    return total;
}

size_t wf_replace_project(editor_t *ed, const char *root,
                          const char *old_text, const char *new_text,
                          bool ignore_case, int *files_changed,
                          int *skipped_dirty, int *errors) {
    if (files_changed != NULL) *files_changed = 0;
    if (skipped_dirty != NULL) *skipped_dirty = 0;
    if (errors != NULL) *errors = 0;
    if (ed == NULL || root == NULL || old_text == NULL || new_text == NULL ||
        *old_text == '\0') {
        return 0;
    }
    int files = 0, skipped = 0, errs = 0;
    size_t total = wf_replace_walk(ed, root, old_text, strlen(old_text),
                                   new_text, strlen(new_text), ignore_case,
                                   &files, &skipped, &errs);
    if (files_changed != NULL) *files_changed = files;
    if (skipped_dirty != NULL) *skipped_dirty = skipped;
    if (errors != NULL) *errors = errs;
    return total;
}

static bool wf_user_write_allowed(char *out, size_t cap,
                                  const char *subdir, const char *file) {
    yalte_paths_t paths;
    paths_init(&paths);
    if (!paths.user_from_env && !paths_is_dir(paths.user_dir)) {
        return false;
    }
    return paths_user_state_file(&paths, subdir, file, true, out, cap);
}

void wf_recent_load(wf_recent_t *recent) {
    memset(recent, 0, sizeof(*recent));
    yalte_paths_t paths;
    paths_init(&paths);
    char path[1024];
    if (!paths_user_state_file(&paths, "", "recent.ini", false,
                               path, sizeof(path))) {
        return;
    }
    FILE *f = fopen(path, "r");
    if (f == NULL) return;
    char line[1024];
    while (fgets(line, sizeof(line), f) != NULL &&
           recent->count < WF_RECENT_MAX) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len > 0) {
            recent->paths[recent->count++] = wf_dup(line);
        }
    }
    fclose(f);
}

static void wf_absolute_path(const char *path, char *out, size_t cap) {
    char resolved[PATH_MAX];
    if (realpath(path, resolved) != NULL) {
        snprintf(out, cap, "%.*s", (int)cap - 1, resolved);
        return;
    }
    if (path != NULL && path[0] == '/') {
        snprintf(out, cap, "%s", path);
        return;
    }
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) == NULL) cwd[0] = '\0';
    snprintf(out, cap, "%s/%s", cwd, path != NULL ? path : "");
}

void wf_recent_add(wf_recent_t *recent, const char *path) {
    if (recent == NULL || path == NULL || *path == '\0') return;
    char abs_path[1024];
    wf_absolute_path(path, abs_path, sizeof(abs_path));
    size_t write = 0;
    for (size_t i = 0; i < recent->count; i++) {
        if (strcmp(recent->paths[i], abs_path) == 0) {
            free(recent->paths[i]);
            continue;
        }
        recent->paths[write++] = recent->paths[i];
    }
    recent->count = write;
    if (recent->count == WF_RECENT_MAX) {
        free(recent->paths[WF_RECENT_MAX - 1]);
        recent->count--;
    }
    for (size_t i = recent->count; i > 0; i--) {
        recent->paths[i] = recent->paths[i - 1];
    }
    recent->paths[0] = wf_dup(abs_path);
    recent->count++;
}

void wf_recent_save(const wf_recent_t *recent) {
    if (recent == NULL) return;
    char path[1024];
    if (!wf_user_write_allowed(path, sizeof(path), "", "recent.ini")) return;
    FILE *f = fopen(path, "w");
    if (f == NULL) return;
    for (size_t i = 0; i < recent->count; i++) {
        fprintf(f, "%s\n", recent->paths[i]);
    }
    fclose(f);
}

void wf_recent_free(wf_recent_t *recent) {
    if (recent == NULL) return;
    for (size_t i = 0; i < recent->count; i++) free(recent->paths[i]);
    memset(recent, 0, sizeof(*recent));
}

static bool wf_session_path(char *out, size_t cap) {
    yalte_paths_t paths;
    paths_init(&paths);
    char key[1024];
    if (paths.has_project_dir) {
        snprintf(key, sizeof(key), "%s", paths.project_dir);
        size_t len = strlen(key);
        if (len > 6 && strcmp(key + len - 6, "/.yalte") == 0) {
            key[len - 6] = '\0';
        }
    } else if (getcwd(key, sizeof(key)) == NULL) {
        snprintf(key, sizeof(key), ".");
    }
    uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)key; *p; p++) {
        hash ^= *p;
        hash *= 1099511628211ULL;
    }
    char name[64];
    snprintf(name, sizeof(name), "session-%016llx.session",
             (unsigned long long)hash);
    return wf_user_write_allowed(out, cap, "sessions", name);
}

void wf_session_data_free(wf_session_data_t *data) {
    if (data == NULL) return;
    for (size_t i = 0; i < data->count; i++) free(data->paths[i]);
    free(data->paths);
    free(data->lines);
    free(data->cols);
    memset(data, 0, sizeof(*data));
}

bool wf_session_load(editor_t *ed, wf_session_data_t *data) {
    memset(data, 0, sizeof(*data));
    char path[1024];
    if (!wf_session_path(path, sizeof(path))) return false;
    FILE *f = fopen(path, "r");
    if (f == NULL) return false;
    char line[2048];
    char **paths = NULL;
    int *lines = NULL;
    int *cols = NULL;
    size_t count = 0, cap = 0;
    int active = 0;
    bool have_layout = false;
    bool layout_explorer = false;
    int layout_explorer_position = 0;
    int layout_explorer_view = 0;
    int layout_explorer_width = 24;
    bool layout_bottom_panel = false;
    int layout_bottom_height = 8;
    bool split_open = false;
    int split_focus = 0, split_left = 0, split_right = 0, split_percent = 50;
    while (fgets(line, sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        char *eq = strchr(line, '=');
        if (eq == NULL) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        while (*key == ' ' || *key == '\t') key++;
        char *kend = key + strlen(key);
        while (kend > key && (kend[-1] == ' ' || kend[-1] == '\t')) {
            *--kend = '\0';
        }
        while (*val == ' ' || *val == '\t') val++;
        char *vend = val + strlen(val);
        while (vend > val && (vend[-1] == ' ' || vend[-1] == '\t')) {
            *--vend = '\0';
        }
        if (strcmp(key, "file") == 0) {
            if (count == cap) {
                size_t next = cap == 0 ? 8 : cap * 2;
                char **np = realloc(paths, next * sizeof(*np));
                int *nl = realloc(lines, next * sizeof(*nl));
                int *nc = realloc(cols, next * sizeof(*nc));
                if (np == NULL || nl == NULL || nc == NULL) {
                    free(np); free(nl); free(nc);
                    break;
                }
                paths = np; lines = nl; cols = nc; cap = next;
            }
            paths[count] = wf_dup(val);
            lines[count] = 0;
            cols[count] = 0;
            count++;
        } else if (strcmp(key, "cursor") == 0 && count > 0) {
            int l = 0, c = 0;
            if (sscanf(val, "%d,%d", &l, &c) == 2) {
                lines[count - 1] = l;
                cols[count - 1] = c;
            }
        } else if (strcmp(key, "active") == 0) {
            active = atoi(val);
        } else if (strcmp(key, "split") == 0) {
            split_open = strcmp(val, "on") == 0;
        } else if (strcmp(key, "split_focus") == 0) {
            split_focus = atoi(val) != 0 ? 1 : 0;
        } else if (strcmp(key, "split_left") == 0) {
            split_left = atoi(val);
        } else if (strcmp(key, "split_right") == 0) {
            split_right = atoi(val);
        } else if (strcmp(key, "split_percent") == 0) {
            split_percent = atoi(val);
            if (split_percent < 15) split_percent = 15;
            if (split_percent > 85) split_percent = 85;
        } else if (strcmp(key, "explorer") == 0) {
            layout_explorer = strcmp(val, "on") == 0;
            have_layout = true;
        } else if (strcmp(key, "explorer_position") == 0) {
            layout_explorer_position = strcmp(val, "right") == 0 ? 1 : 0;
            have_layout = true;
        } else if (strcmp(key, "explorer_view") == 0) {
            if (strcmp(val, "git") == 0) layout_explorer_view = 1;
            else if (strcmp(val, "outline") == 0) layout_explorer_view = 2;
            else layout_explorer_view = 0;
            have_layout = true;
        } else if (strcmp(key, "explorer_width") == 0) {
            int w = atoi(val);
            if (w >= 12 && w <= 60) layout_explorer_width = w;
            have_layout = true;
        } else if (strcmp(key, "bottom_panel") == 0) {
            layout_bottom_panel = strcmp(val, "on") == 0;
            have_layout = true;
        } else if (strcmp(key, "bottom_height") == 0) {
            int h = atoi(val);
            if (h >= 4 && h <= 30) layout_bottom_height = h;
            have_layout = true;
        }
    }
    fclose(f);
    (void)ed;
    data->layout_have = have_layout;
    data->layout_explorer = layout_explorer;
    data->layout_explorer_position = layout_explorer_position;
    data->layout_explorer_view = layout_explorer_view;
    data->layout_explorer_width = layout_explorer_width;
    data->layout_bottom_panel = layout_bottom_panel;
    data->layout_bottom_height = layout_bottom_height;
    data->paths = paths;
    data->lines = lines;
    data->cols = cols;
    data->count = count;
    data->active = active;
    data->split_open = split_open;
    data->split_focus = split_focus;
    data->split_left = split_left;
    data->split_right = split_right;
    data->split_percent = split_percent;
    return true;
}

void wf_session_save(const editor_t *ed) {
    if (ed == NULL || !ed->config.restore_session) return;
    char path[1024];
    if (!wf_session_path(path, sizeof(path))) return;
    FILE *f = fopen(path, "w");
    if (f == NULL) return;
    fprintf(f, "explorer = %s\n", ed->config.show_explorer ? "on" : "off");
    fprintf(f, "explorer_position = %s\n",
            ed->config.explorer_position == SIDEBAR_RIGHT ? "right" : "left");
    fprintf(f, "explorer_view = %s\n",
            ed->config.explorer_view == EXPLORER_VIEW_GIT ? "git" :
            ed->config.explorer_view == EXPLORER_VIEW_OUTLINE ? "outline" : "files");
    fprintf(f, "explorer_width = %d\n", ed->config.explorer_width);
    fprintf(f, "bottom_panel = %s\n", ed->config.show_bottom_panel ? "on" : "off");
    fprintf(f, "bottom_height = %d\n", ed->config.bottom_panel_height);
    int active = 0;
    int saved_index = 0;
    int split_left = 0, split_right = 0;
    for (size_t i = 0; i < ed->doc_count; i++) {
        document_t *doc = &ed->docs[i];
        if (doc->path == NULL) continue;
        char abs_path[1024];
        wf_absolute_path(doc->path, abs_path, sizeof(abs_path));
        if ((int)i == ed->active) active = saved_index;
        if ((int)i == ed->pane_docs[0]) split_left = saved_index;
        if ((int)i == ed->pane_docs[1]) split_right = saved_index;
        fprintf(f, "file = %s\n", abs_path);
        fprintf(f, "cursor = %d,%d\n", doc->buf.cursor.line,
                doc->buf.cursor.pos);
        saved_index++;
    }
    fprintf(f, "active = %d\n", active);
    if (ed->split_open && ed->doc_count > 1) {
        fprintf(f, "split = on\n");
        fprintf(f, "split_focus = %d\n", ed->split_focus);
        fprintf(f, "split_left = %d\n", split_left);
        fprintf(f, "split_right = %d\n", split_right);
        fprintf(f, "split_percent = %d\n", ed->split_percent);
    } else {
        fprintf(f, "split = off\n");
    }
    fclose(f);
}
