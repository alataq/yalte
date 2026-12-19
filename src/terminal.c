#define _POSIX_C_SOURCE 200809L

#include "terminal.h"

#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <string.h>
#include <unistd.h>

static struct termios orig_termios;
static bool raw_mode_enabled = false;
static volatile sig_atomic_t winch_pending = 0;

static void handle_sigwinch(int sig) {
    (void)sig;
    winch_pending = 1;
}

bool terminal_enable_raw_mode(void) {
    if (tcgetattr(STDIN_FILENO, &orig_termios) == -1) {
        return false;
    }

    struct termios raw = orig_termios;
    raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= ~(OPOST);
    raw.c_cflag |= (CS8);
    raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == -1) {
        return false;
    }
    raw_mode_enabled = true;
    return true;
}

void terminal_disable_raw_mode(void) {
    if (raw_mode_enabled) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
        raw_mode_enabled = false;
    }
}

bool terminal_get_size(int *rows, int *cols) {
    struct winsize ws;

    if (ioctl(STDIN_FILENO, TIOCGWINSZ, &ws) == -1 || ws.ws_col == 0) {
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == -1 || ws.ws_col == 0) {
            *rows = 24;
            *cols = 80;
            return false;
        }
    }

    *cols = (int)ws.ws_col;
    *rows = (int)ws.ws_row;
    return true;
}

void terminal_enter_ui(void) {
    /* Disable autowrap, enable bracketed paste, show cursor, clear, home. */
    static const char seq[] = "\x1b[?7l\x1b[?2004h\x1b[?25h\x1b[2J\x1b[H";
    ssize_t ignored = write(STDOUT_FILENO, seq, sizeof(seq) - 1);
    (void)ignored;
}

void terminal_set_mouse(bool enabled) {
    const char *seq = enabled
        ? "\x1b[?1000h\x1b[?1002h\x1b[?1006h"
        : "\x1b[?1000l\x1b[?1002l\x1b[?1006l";
    ssize_t ignored = write(STDOUT_FILENO, seq, strlen(seq));
    (void)ignored;
}

void terminal_leave_ui(void) {
    /* Reset style, restore autowrap, disable paste/mouse, show cursor, clear. */
    static const char seq[] =
        "\x1b[0m\x1b[?1000l\x1b[?1002l\x1b[?1006l\x1b[?2004l"
        "\x1b[?7h\x1b[?25h\x1b[2J\x1b[H";
    ssize_t ignored = write(STDOUT_FILENO, seq, sizeof(seq) - 1);
    (void)ignored;
}

void terminal_install_winch(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigwinch;
    sigemptyset(&sa.sa_mask);
    /* Omit SA_RESTART so blocking reads wake up immediately on resize. */
    sigaction(SIGWINCH, &sa, NULL);
}

bool terminal_consume_resize(void) {
    if (winch_pending) {
        winch_pending = 0;
        return true;
    }
    return false;
}
