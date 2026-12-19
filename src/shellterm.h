#ifndef YALTE_SHELLTERM_H
#define YALTE_SHELLTERM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define SHELLTERM_MAX 8

struct shellterm_emu;

#define SHELLTERM_COLOR_DEFAULT 0xffffffffu
#define SHELLTERM_COLOR_INDEXED(i) (0x80000000u | ((uint32_t)(i) & 0xffu))
#define SHELLTERM_COLOR_RGB(r, g, b) \
    (0x40000000u | (((uint32_t)(r) & 0xffu) << 16) | \
     (((uint32_t)(g) & 0xffu) << 8) | ((uint32_t)(b) & 0xffu))

#define SHELLTERM_BOLD 0x0001u
#define SHELLTERM_DIM 0x0002u
#define SHELLTERM_ITALIC 0x0004u
#define SHELLTERM_UNDERLINE 0x0008u
#define SHELLTERM_REVERSE 0x0010u
#define SHELLTERM_STRIKE 0x0020u

typedef struct {
    uint32_t cp;
    uint32_t fg;
    uint32_t bg;
    uint16_t flags;
    uint16_t reserved;
} shellterm_cell_t;

typedef struct {
    bool used;
    bool alive;
    int fd;
    pid_t pid;
    uint64_t output_seq;
    int rows;
    int cols;
    struct shellterm_emu *emu;
} shellterm_t;

typedef struct {
    shellterm_t terms[SHELLTERM_MAX];
    int active;
} shellterm_manager_t;

void shellterm_init(shellterm_manager_t *mgr);
void shellterm_shutdown(shellterm_manager_t *mgr);
shellterm_t *shellterm_active(shellterm_manager_t *mgr);
const shellterm_t *shellterm_active_const(const shellterm_manager_t *mgr);
int shellterm_spawn(shellterm_manager_t *mgr, int rows, int cols);
int shellterm_spawn_argv(shellterm_manager_t *mgr, int rows, int cols,
                         char *const argv[]);
void shellterm_close_active(shellterm_manager_t *mgr);
void shellterm_cycle(shellterm_manager_t *mgr, int direction);
void shellterm_pump(shellterm_manager_t *mgr);
bool shellterm_has_alive(const shellterm_manager_t *mgr);
void shellterm_resize_active(shellterm_manager_t *mgr, int rows, int cols);
bool shellterm_send(shellterm_t *term, const char *data, size_t len);
bool shellterm_send_key(shellterm_t *term, int key);
int shellterm_row_cells(const shellterm_t *term, int row, int rows,
                        const shellterm_cell_t **cells, int *cols_out,
                        int *cursor_col, bool *has_cursor,
                        int *display_width);
void shellterm_cursor(const shellterm_t *term, int *row, int *col,
                      bool *visible);
void shellterm_scroll(shellterm_t *term, int lines);
void shellterm_paste(shellterm_t *term, const char *text, size_t len);

#endif
