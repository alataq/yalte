#define _POSIX_C_SOURCE 200809L

#include "config.h"
#include "editor.h"
#include "terminal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static void print_usage(const char *prog) {
    printf("Usage: %s [+line] [--] [file ...]\n"
           "\n"
           "Options:\n"
           "  +line         Jump to line number on startup\n"
           "  -h, --help    Show this help and exit\n"
           "  -v, --version Show version and exit\n",
           prog);
}

int main(int argc, char **argv) {
    char **files = NULL;
    int file_count = 0;
    int start_line = 0;
    bool end_opts = false;

    if (argc > 1) {
        files = calloc((size_t)argc, sizeof(*files));
        if (files == NULL) {
            fprintf(stderr, "Out of memory\n");
            return 1;
        }
    }

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = true;
            continue;
        }
        if (!end_opts && (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0)) {
            print_usage(argv[0]);
            free(files);
            return 0;
        }
        if (!end_opts && (strcmp(arg, "-v") == 0 || strcmp(arg, "--version") == 0)) {
            printf("yalte 1.0\n");
            free(files);
            return 0;
        }
        if (!end_opts && arg[0] == '+' && arg[1] != '\0') {
            char *end = NULL;
            long line = strtol(arg + 1, &end, 10);
            if (!isdigit((unsigned char)arg[1]) || end == arg + 1 ||
                *end != '\0' || line < 1) {
                fprintf(stderr, "Invalid line number: %s\n", arg);
                free(files);
                return 1;
            }
            start_line = (int)line;
            continue;
        }
        if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "Unknown option: %s\n", arg);
            print_usage(argv[0]);
            free(files);
            return 1;
        }
        files[file_count++] = argv[i];
    }

    config_t config;
    config_init(&config);
    config_load(&config);

    editor_t ed;
    bool ok = editor_init_files(&ed, file_count, files, start_line, &config);
    free(files);
    if (!ok) {
        fprintf(stderr, "Impossible to open file\n");
        return 1;
    }

    if (!terminal_enable_raw_mode()) {
        perror("Impossible to enable raw terminal mode");
        editor_free(&ed);
        return 1;
    }

    editor_run(&ed);
    terminal_disable_raw_mode();
    editor_free(&ed);
    return 0;
}
