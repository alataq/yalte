#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool executable_path(const char *path) {
    struct stat st;
    return path != NULL && *path != '\0' && stat(path, &st) == 0 &&
           S_ISREG(st.st_mode) && access(path, X_OK) == 0;
}

static bool find_program(const char *name) {
    const char *path = getenv("PATH");
    if (path == NULL) path = "/usr/local/bin:/usr/bin:/bin";
    const char *p = path;
    char buf[2048];
    while (*p != '\0') {
        const char *colon = strchr(p, ':');
        size_t len = colon != NULL ? (size_t)(colon - p) : strlen(p);
        if (len > 0 && len + strlen(name) + 2 < sizeof(buf)) {
            memcpy(buf, p, len);
            buf[len] = '/';
            strcpy(buf + len + 1, name);
            if (access(buf, X_OK) == 0) return true;
        }
        if (colon == NULL) break;
        p = colon + 1;
    }
    return false;
}

int main(int argc, char **argv) {
    char self[1024] = "";
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    char dir[1024] = ".";
    if (n > 0) {
        self[n] = '\0';
        char *slash = strrchr(self, '/');
        if (slash != NULL) {
            *slash = '\0';
            snprintf(dir, sizeof(dir), "%s", self[0] ? self : "/");
        }
    }
    char tui[2048], gui[2048];
    snprintf(tui, sizeof(tui), "%s/yalte-tui", dir);
    snprintf(gui, sizeof(gui), "%s/yalte-gui", dir);
    bool have_tui = executable_path(tui);
    bool have_gui = executable_path(gui);
    if (!have_tui) {
        snprintf(tui, sizeof(tui), "yalte-tui");
        have_tui = find_program("yalte-tui");
    }
    if (!have_gui) {
        snprintf(gui, sizeof(gui), "yalte-gui");
        have_gui = find_program("yalte-gui");
    }

    bool help_or_version = false;
    bool cli_mode = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0 ||
            strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            help_or_version = true;
            cli_mode = true;
        }
        if (argv[i][0] == '-' && argv[i][1] != '\0') cli_mode = true;
        if (argv[i][0] == '+' && argv[i][1] != '\0') {
            bool valid = true;
            for (const char *p = argv[i] + 1; *p; p++)
                if (*p < '0' || *p > '9') valid = false;
            if (!valid) cli_mode = true;
        }
    }
    bool tty = isatty(STDIN_FILENO) || isatty(STDOUT_FILENO);
    bool display = getenv("DISPLAY") != NULL || getenv("WAYLAND_DISPLAY") != NULL;
    bool force_tui = getenv("YALTE_FORCE_TUI") != NULL;
    bool force_gui = getenv("YALTE_FORCE_GUI") != NULL;
    bool choose_gui = false;
    if (help_or_version || cli_mode || force_tui) choose_gui = false;
    else if (force_gui) choose_gui = have_gui && display;
    else choose_gui = have_gui && display && !tty;

    if (choose_gui) {
        execv(gui, argv);
        /* If GTK cannot start, fall back to TUI. */
    }
    if (have_tui) {
        execv(tui, argv);
    }
    fprintf(stderr, "yalte: could not find yalte-tui or yalte-gui\n");
    return 1;
}
