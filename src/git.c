#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "git.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char *git_dup(const char *s) {
    if (s == NULL) return NULL;
    size_t len = strlen(s);
    char *out = malloc(len + 1);
    if (out != NULL) memcpy(out, s, len + 1);
    return out;
}

static char *git_trim(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    return s;
}

static void git_shell_quote(const char *in, char *out, size_t cap) {
    size_t pos = 0;
    if (pos + 1 < cap) out[pos++] = '\'';
    for (const char *p = in != NULL ? in : ""; *p && pos + 5 < cap; p++) {
        if (*p == '\'') {
            memcpy(out + pos, "'\\''", 4);
            pos += 4;
        } else {
            out[pos++] = *p;
        }
    }
    if (pos + 1 < cap) out[pos++] = '\'';
    out[pos] = '\0';
}

static int git_exec_capture(const char *cwd, const char *args, char *out,
                            size_t out_cap, bool *ok) {
    char quoted[1024];
    git_shell_quote(cwd != NULL ? cwd : ".", quoted, sizeof(quoted));
    char cmd[4096];
    snprintf(cmd, sizeof(cmd), "git -C %s %s 2>&1", quoted,
             args != NULL ? args : "");
    FILE *fp = popen(cmd, "r");
    size_t len = 0;
    if (out != NULL && out_cap > 0) out[0] = '\0';
    if (fp == NULL) {
        if (ok != NULL) *ok = false;
        return -1;
    }
    if (out != NULL && out_cap > 1) {
        size_t got = fread(out, 1, out_cap - 1, fp);
        len = got;
        out[len] = '\0';
    } else {
        char discard[512];
        while (fread(discard, 1, sizeof(discard), fp) > 0) {}
    }
    int status = pclose(fp);
    int code = -1;
    if (status != -1) {
        if (WIFEXITED(status)) code = WEXITSTATUS(status);
        else code = 1;
    }
    if (ok != NULL) *ok = (code == 0);
    return code;
}

void git_init(git_state_t *git) {
    memset(git, 0, sizeof(*git));
}

void git_free(git_state_t *git) {
    if (git == NULL) return;
    for (size_t i = 0; i < git->count; i++) free(git->entries[i].path);
    free(git->entries);
    for (size_t i = 0; i < git->branch_count; i++) free(git->branches[i]);
    free(git->diff_path);
    free(git->marks);
    memset(git, 0, sizeof(*git));
}

static bool find_git_root(const char *start, char *out, size_t cap) {
    char path[1024];
    if (start == NULL || *start == '\0') {
        if (getcwd(path, sizeof(path)) == NULL) return false;
    } else {
        snprintf(path, sizeof(path), "%s", start);
    }
    char resolved[1024];
    if (realpath(path, resolved) != NULL) snprintf(path, sizeof(path), "%s", resolved);
    struct stat st;
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
        char *slash = strrchr(path, '/');
        if (slash != NULL) *slash = '\0';
    }
    for (;;) {
        char marker[1100];
        snprintf(marker, sizeof(marker), "%s/.git", path);
        if (access(marker, F_OK) == 0) {
            snprintf(out, cap, "%s", path);
            return true;
        }
        if (strcmp(path, "/") == 0) break;
        char *slash = strrchr(path, '/');
        if (slash == NULL) break;
        if (slash == path) path[1] = '\0';
        else *slash = '\0';
    }
    return false;
}

static const char *relative_to_root(const git_state_t *git, const char *path,
                                    char *out, size_t cap) {
    if (path == NULL) return NULL;
    char resolved[1024];
    const char *use = path;
    if (realpath(path, resolved) != NULL) use = resolved;
    size_t root_len = strlen(git->root);
    if (strncmp(use, git->root, root_len) != 0) return NULL;
    if (use[root_len] == '/') use += root_len + 1;
    else if (use[root_len] == '\0') use = "";
    else return NULL;
    snprintf(out, cap, "%s", use);
    return out;
}

static void git_add_branch(git_state_t *git, const char *name) {
    if (git->branch_count >= GIT_MAX_BRANCHES || name == NULL || *name == '\0') return;
    for (size_t i = 0; i < git->branch_count; i++) {
        if (strcmp(git->branches[i], name) == 0) return;
    }
    git->branches[git->branch_count++] = git_dup(name);
}

static void git_load_branches(git_state_t *git) {
    for (size_t i = 0; i < git->branch_count; i++) free(git->branches[i]);
    git->branch_count = 0;
    char out[8192];
    bool ok = false;
    git_exec_capture(git->root,
                     "branch --format='%(refname:short)' --sort=-committerdate",
                     out, sizeof(out), &ok);
    if (!ok) return;
    char *save = NULL;
    for (char *line = strtok_r(out, "\n", &save); line != NULL;
         line = strtok_r(NULL, "\n", &save)) {
        char *t = git_trim(line);
        if (*t != '\0') git_add_branch(git, t);
    }
}

bool git_refresh(git_state_t *git, const char *start_dir) {
    if (git == NULL) return false;
    for (size_t i = 0; i < git->count; i++) free(git->entries[i].path);
    git->count = 0;
    git->branch[0] = '\0';
    git->checked = true;
    git->in_repo = false;
    if (!find_git_root(start_dir, git->root, sizeof(git->root))) {
        return false;
    }
    char args[2048];
    char quoted_root[1200];
    git_shell_quote(git->root, quoted_root, sizeof(quoted_root));
    char out[16384];
    bool ok = false;
    git_exec_capture(git->root, "status --porcelain=v1 -b", out, sizeof(out), &ok);
    if (!ok) return false;
    git->in_repo = true;
    char *save = NULL;
    for (char *line = strtok_r(out, "\n", &save); line != NULL;
         line = strtok_r(NULL, "\n", &save)) {
        if (line[0] == '#' && line[1] == '#') {
            char *b = git_trim(line + 2);
            if (strncmp(b, "No commits yet on ", 18) == 0) {
                snprintf(git->branch, sizeof(git->branch), "%s", b + 18);
            } else if (strncmp(b, "HEAD (no branch)", 16) == 0) {
                snprintf(git->branch, sizeof(git->branch), "detached");
            } else {
                char *dots = strstr(b, "...");
                if (dots != NULL) *dots = '\0';
                snprintf(git->branch, sizeof(git->branch), "%s", git_trim(b));
            }
            continue;
        }
        if (strlen(line) < 4) continue;
        if (git->count == git->cap) {
            size_t next = git->cap == 0 ? 32 : git->cap * 2;
            git_entry_t *items = realloc(git->entries, next * sizeof(*items));
            if (items == NULL) break;
            git->entries = items;
            git->cap = next;
        }
        git_entry_t *entry = &git->entries[git->count++];
        memset(entry, 0, sizeof(*entry));
        entry->code[0] = line[0];
        entry->code[1] = line[1];
        entry->code[2] = '\0';
        char *path = line + 3;
        while (*path == ' ') path++;
        char *arrow = strstr(path, " -> ");
        if (arrow != NULL) path = arrow + 4;
        entry->path = git_dup(git_trim(path));
    }
    (void)args;
    git_load_branches(git);
    return true;
}

const char *git_branch(const git_state_t *git) {
    if (git == NULL || !git->in_repo) return "";
    return git->branch;
}

const git_entry_t *git_entry_for_path(const git_state_t *git,
                                      const char *path) {
    if (git == NULL || !git->in_repo || path == NULL) return NULL;
    char rel[1024];
    const char *r = relative_to_root(git, path, rel, sizeof(rel));
    if (r == NULL) return NULL;
    for (size_t i = 0; i < git->count; i++) {
        if (strcmp(git->entries[i].path, r) == 0) return &git->entries[i];
    }
    return NULL;
}

char git_path_marker(const git_state_t *git, const char *path, bool is_dir,
                     bool *dirty_out) {
    if (dirty_out != NULL) *dirty_out = false;
    if (git == NULL || !git->in_repo || path == NULL) return ' ';
    char rel[1024];
    const char *r = relative_to_root(git, path, rel, sizeof(rel));
    if (r == NULL) return ' ';
    if (!is_dir) {
        for (size_t i = 0; i < git->count; i++) {
            if (strcmp(git->entries[i].path, r) == 0) {
                if (dirty_out != NULL) *dirty_out = true;
                char code = git->entries[i].code[0];
                if (code == ' ' || code == '?') code = git->entries[i].code[1];
                if (code == '?') return '?';
                if (code == 'A') return 'A';
                if (code == 'D') return 'D';
                if (code == 'R') return 'R';
                if (code == 'C') return 'C';
                return 'M';
            }
        }
        return ' ';
    }
    size_t rlen = strlen(r);
    char prefix[1100];
    snprintf(prefix, sizeof(prefix), "%s/", rlen > 0 ? r : "");
    size_t plen = strlen(prefix);
    char best = ' ';
    for (size_t i = 0; i < git->count; i++) {
        const char *ep = git->entries[i].path;
        if (strncmp(ep, prefix, plen) == 0) {
            if (dirty_out != NULL) *dirty_out = true;
            if (best == ' ') {
                char code = git->entries[i].code[0];
                if (code == ' ' || code == '?') code = git->entries[i].code[1];
                best = code == '?' ? '?' : code == 'A' ? 'A' :
                       code == 'D' ? 'D' : 'M';
            }
        }
    }
    return best;
}

bool git_load_diff_marks(git_state_t *git, const char *path, int line_count) {
    if (git == NULL) return false;
    if (git->diff_path == NULL || strcmp(git->diff_path, path != NULL ? path : "") != 0) {
        free(git->diff_path);
        git->diff_path = git_dup(path != NULL ? path : "");
        git->mark_len = 0;
    }
    if (line_count < 0) line_count = 0;
    if ((size_t)line_count > git->mark_cap) {
        size_t next = git->mark_cap == 0 ? 128 : git->mark_cap;
        while (next < (size_t)line_count) next *= 2;
        unsigned char *marks = realloc(git->marks, next);
        if (marks == NULL) return false;
        git->marks = marks;
        git->mark_cap = next;
    }
    if (git->marks != NULL && git->mark_cap > 0) {
        memset(git->marks, 0, git->mark_cap);
    }
    git->mark_len = (size_t)line_count;
    if (!git->in_repo || path == NULL) return false;
    char rel[1024];
    const char *r = relative_to_root(git, path, rel, sizeof(rel));
    if (r == NULL) return false;
    const git_entry_t *entry = git_entry_for_path(git, path);
    if (entry != NULL && entry->code[0] == '?') {
        memset(git->marks, 1, (size_t)line_count);
        return true;
    }
    char quoted[1200];
    git_shell_quote(r, quoted, sizeof(quoted));
    char args[2048];
    snprintf(args, sizeof(args), "diff --unified=0 --no-color -- %s", quoted);
    char out[32768];
    bool ok = false;
    git_exec_capture(git->root, args, out, sizeof(out), &ok);
    if (!ok) return true;
    char *save = NULL;
    bool in_hunk = false;
    int cur_new = 0;
    int pending_del = 0;
    for (char *line = strtok_r(out, "\n", &save); line != NULL;
         line = strtok_r(NULL, "\n", &save)) {
        if (strncmp(line, "@@ ", 3) == 0) {
            char *plus = strstr(line, " +");
            if (plus == NULL) { in_hunk = false; continue; }
            int start_line = 0, count = 1;
            if (sscanf(plus + 2, "%d,%d", &start_line, &count) < 1) {
                if (sscanf(plus + 2, "%d", &start_line) < 1) {
                    in_hunk = false;
                    continue;
                }
                count = 1;
            }
            cur_new = start_line;
            pending_del = 0;
            in_hunk = true;
            continue;
        }
        if (!in_hunk) continue;
        if (strncmp(line, "diff --git", 10) == 0 ||
            strncmp(line, "--- ", 4) == 0 ||
            strncmp(line, "+++ ", 4) == 0) {
            continue;
        }
        if (line[0] == '-') {
            pending_del++;
        } else if (line[0] == '+') {
            if (cur_new > 0 && (size_t)(cur_new - 1) < git->mark_len) {
                git->marks[cur_new - 1] = pending_del > 0 ? 2 : 1;
            }
            if (pending_del > 0) pending_del--;
            cur_new++;
        } else if (line[0] == ' ') {
            cur_new++;
            pending_del = 0;
        } else if (line[0] == '\\') {
            /* no newline marker */
        } else {
            in_hunk = false;
        }
    }
    return true;
}

char git_line_mark(const git_state_t *git, const char *path, int line) {
    if (git == NULL || git->marks == NULL || path == NULL) return ' ';
    if (git->diff_path == NULL || strcmp(git->diff_path, path) != 0) return ' ';
    if (line < 0 || (size_t)line >= git->mark_len) return ' ';
    unsigned char m = git->marks[line];
    return m == 1 ? '+' : m == 2 ? '~' : ' ';
}

int git_run(const git_state_t *git, const char *args, char *out,
            size_t out_cap, bool *ok) {
    if (git == NULL || !git->in_repo) {
        if (out != NULL && out_cap > 0) out[0] = '\0';
        if (ok != NULL) *ok = false;
        return -1;
    }
    return git_exec_capture(git->root, args, out, out_cap, ok);
}
