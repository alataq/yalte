#ifndef YALTE_INPUT_H
#define YALTE_INPUT_H

#include <stdbool.h>
#include <stddef.h>

#define KEY_EOF (-1)
#define KEY_NONE 0

#define KEY_ALT_BASE 0x200000
#define KEY_ALT(c) (KEY_ALT_BASE | ((unsigned char)(c) & 0xff))
#define KEY_IS_ALT(k) (((k) & 0xffff0000) == KEY_ALT_BASE)
#define KEY_ALT_CHAR(k) ((k) & 0xff)

enum {
    KEY_SPECIAL = 0x100000,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_PGUP,
    KEY_PGDN,
    KEY_DELETE,
    KEY_CTRL_LEFT,
    KEY_CTRL_RIGHT,
    KEY_CTRL_HOME,
    KEY_CTRL_END,
    KEY_CTRL_UP,
    KEY_CTRL_DOWN,
    KEY_CTRL_PGUP,
    KEY_CTRL_PGDN,
    KEY_CTRL_SHIFT_LEFT,
    KEY_CTRL_SHIFT_RIGHT,
    KEY_CTRL_SHIFT_HOME,
    KEY_CTRL_SHIFT_END,
    KEY_ALT_LEFT,
    KEY_ALT_RIGHT,
    KEY_ALT_UP,
    KEY_ALT_DOWN,
    KEY_SHIFT_UP,
    KEY_SHIFT_DOWN,
    KEY_SHIFT_LEFT,
    KEY_SHIFT_RIGHT,
    KEY_SHIFT_HOME,
    KEY_SHIFT_END,
    KEY_SHIFT_PGUP,
    KEY_SHIFT_PGDN,
    KEY_CTRL_BACKSPACE,
    KEY_CTRL_DELETE,
    KEY_CTRL_SPACE,
    KEY_BACKTAB,
    KEY_F1,
    KEY_F2,
    KEY_F3,
    KEY_F4,
    KEY_F5,
    KEY_F6,
    KEY_F7,
    KEY_F8,
    KEY_F9,
    KEY_F10,
    KEY_F11,
    KEY_F12,
    KEY_MOUSE,
    KEY_RESIZE,
    KEY_PASTE,
    KEY_CTRL_SHIFT_Z,
    KEY_CTRL_SHIFT_O,
};

typedef struct {
    int key;
    int mouse_button;
    int mouse_col;
    int mouse_row;
    bool mouse_release;
    char *paste_text;
    size_t paste_len;
} input_event_t;

input_event_t input_read_event(void);

#endif
