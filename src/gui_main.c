#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int gui_gtk_run(int argc, char **argv, const char *tui_path);

static char *find_tui(void) {
    char self[1024] = "";
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = '\0';
        char *slash = strrchr(self, '/');
        if (slash != NULL) {
            *slash = '\0';
            char cand[2048];
            snprintf(cand, sizeof(cand), "%s/yalte-tui", self);
            if (access(cand, X_OK) == 0) return strdup(cand);
        }
    }
    const char *path = getenv("PATH");
    if (path != NULL) {
        char *copy = strdup(path), *save = NULL;
        for (char *tok = strtok_r(copy, ":", &save); tok; tok = strtok_r(NULL, ":", &save)) {
            char cand[2048];
            snprintf(cand, sizeof(cand), "%s/yalte-tui", tok);
            if (access(cand, X_OK) == 0) { free(copy); return strdup(cand); }
        }
        free(copy);
    }
    return strdup("yalte-tui");
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-v") == 0) {
            printf("yalte-gui 1.0 (GTK 3 host)\n");
            return 0;
        }
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: yalte-gui [yalte-tui options/files...]\n"
                   "GTK 3 window hosting the full YALTE TUI engine.\n");
            return 0;
        }
    }
    char *tui = find_tui();
    int rc = gui_gtk_run(argc, argv, tui);
    free(tui);
    return rc;
}
