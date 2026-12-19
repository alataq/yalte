#ifndef YALTE_TERMINAL_H
#define YALTE_TERMINAL_H

#include <stdbool.h>

bool terminal_enable_raw_mode(void);
void terminal_disable_raw_mode(void);
bool terminal_get_size(int *rows, int *cols);

void terminal_enter_ui(void);
void terminal_leave_ui(void);
void terminal_set_mouse(bool enabled);
void terminal_install_winch(void);
bool terminal_consume_resize(void);

#endif
