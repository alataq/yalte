#ifndef YALTE_GIT_H
#define YALTE_GIT_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char code[3];
    char *path;
} git_entry_t;

#define GIT_MAX_BRANCHES 256

typedef struct {
    bool checked;
    bool in_repo;
    char root[1024];
    char branch[256];
    git_entry_t *entries;
    size_t count;
    size_t cap;
    char *branches[GIT_MAX_BRANCHES];
    size_t branch_count;
    char *diff_path;
    unsigned char *marks;
    size_t mark_len;
    size_t mark_cap;
} git_state_t;

void git_init(git_state_t *git);
void git_free(git_state_t *git);
bool git_refresh(git_state_t *git, const char *start_dir);
const git_entry_t *git_entry_for_path(const git_state_t *git,
                                      const char *path);
char git_path_marker(const git_state_t *git, const char *path, bool is_dir,
                     bool *dirty_out);
char git_line_mark(const git_state_t *git, const char *path, int line);
bool git_load_diff_marks(git_state_t *git, const char *path, int line_count);
const char *git_branch(const git_state_t *git);
int git_run(const git_state_t *git, const char *args, char *out,
            size_t out_cap, bool *ok);

#endif
