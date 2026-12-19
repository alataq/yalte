#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int gui_x11_run(int argc, char **argv, const char *tui_path);
int gui_wayland_run(int argc, char **argv, const char *tui_path);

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
            printf("yalte-gui 1.0 (Wayland/X11 Cairo host)\n");
            return 0;
        }
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: yalte-gui [yalte-tui options/files...]\n"
                   "Minimal Wayland/X11 Cairo window hosting the full YALTE TUI engine.\n");
            return 0;
        }
    }
    char *tui = find_tui();
    const char *wayland = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    int rc = 2;
    if (wayland != NULL && *wayland != '\0') {
        rc = gui_wayland_run(argc, argv, tui);
        if (rc == 0) { free(tui); return 0; }
    }
    if (x11 != NULL && *x11 != '\0') {
        rc = gui_x11_run(argc, argv, tui);
        if (rc == 0) { free(tui); return 0; }
    }
    if (rc == 2) fprintf(stderr, "yalte-gui: cannot open Wayland or X11 display\n");
    free(tui);
    return 1;
}
