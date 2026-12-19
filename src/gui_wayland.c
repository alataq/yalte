#define _GNU_SOURCE
#include "config.h"
#include "input.h"
#include "shellterm.h"
#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-client-protocol.h"
#include <wayland-cursor.h>
#include <math.h>

#include <cairo/cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/memfd.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

typedef struct {
    struct wl_buffer *wl;
    unsigned char *data;
    size_t size;
    int width, height;
    bool busy;
} WBuffer;

typedef struct {
    struct wl_display *dpy;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
    struct wl_seat *seat;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct zxdg_toplevel_decoration_v1 *deco;
    bool use_csd;
    bool fullscreen;
    bool maximized;
    uint32_t pointer_serial;
    uint32_t last_click_time;
    double last_click_x, last_click_y;
    struct wl_cursor_theme *cursor_theme;
    struct wl_cursor *cursor;
    struct wl_surface *cursor_surface;
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    WBuffer buffers[2];
    int width, height;
    int rows, cols;
    double cw, ch, ascent;
    double base_cw, base_ch;
    int font_size;
    bool dirty, running, configured;
    bool mouse_down;
    int mouse_button;
    double mouse_x, mouse_y;
    int cfg_tick;
    uint64_t last_seq;
    int last_fd;
    struct xkb_context *xkb;
    struct xkb_keymap *keymap;
    struct xkb_state *xkb_state;
    shellterm_manager_t terms;
} WGui;

static WGui gui;

static void term_rgb(uint32_t color, bool def_fg, double *r, double *g, double *b) {
    if (color == SHELLTERM_COLOR_DEFAULT) {
        if (def_fg) { *r = 0.80; *g = 0.84; *b = 0.96; }
        else { *r = 0.118; *g = 0.118; *b = 0.180; }
        return;
    }
    if (color & 0x40000000u) {
        *r = ((color >> 16) & 255) / 255.0;
        *g = ((color >> 8) & 255) / 255.0;
        *b = (color & 255) / 255.0;
        return;
    }
    int idx = color & 0xff;
    static const double base[16][3] = {
        {0,0,0},{0.80,0,0},{0,0.80,0},{0.80,0.80,0},
        {0,0,0.93},{0.80,0,0.80},{0,0.80,0.80},{0.90,0.90,0.90},
        {0.50,0.50,0.50},{1,0,0},{0,1,0},{1,1,0},
        {0.36,0.36,1},{1,0,1},{0,1,1},{1,1,1},
    };
    if (idx < 16) { *r = base[idx][0]; *g = base[idx][1]; *b = base[idx][2]; }
    else if (idx < 232) {
        static const int vals[6] = { 0, 95, 135, 175, 215, 255 };
        int n = idx - 16;
        *r = vals[n / 36] / 255.0; *g = vals[(n / 6) % 6] / 255.0; *b = vals[n % 6] / 255.0;
    } else {
        double v = (8 + (idx - 232) * 10) / 255.0; *r = *g = *b = v;
    }
}

static int utf8_encode(uint32_t cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xc0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3f)); return 2; }
    if (cp < 0x10000) { out[0] = (char)(0xe0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3f)); out[2] = (char)(0x80 | (cp & 0x3f)); return 3; }
    out[0] = (char)(0xf0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3f)); out[2] = (char)(0x80 | ((cp >> 6) & 0x3f)); out[3] = (char)(0x80 | (cp & 0x3f)); return 4;
}

static void measure_font(cairo_t *cr) {
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, gui.font_size > 0 ? gui.font_size : 11);
    cairo_font_extents_t fe; cairo_font_extents(cr, &fe);
    cairo_text_extents_t te; cairo_text_extents(cr, "MMMMMMMMMM", &te);
    gui.base_cw = te.x_advance > 0 ? te.x_advance / 10.0 : 8.0;
    gui.base_ch = fe.height + 2;
    gui.cw = gui.base_cw;
    gui.ch = gui.base_ch;
    gui.ascent = fe.ascent + 1;
}

static void send_bytes(const char *s, size_t n) {
    shellterm_t *t = shellterm_active(&gui.terms);
    if (t != NULL) shellterm_send(t, s, n);
}

static void send_mouse(int button, double px, double py, bool release) {
    char seq[64];
    int x = (int)(px / gui.cw) + 1;
    int y = (int)(py / gui.ch) + 1;
    if (x < 1) x = 1;
    if (y < 1) y = 1;
    snprintf(seq, sizeof(seq), "\x1b[<%d;%d;%d%c", button, x, y, release ? 'm' : 'M');
    send_bytes(seq, strlen(seq));
}

#define CSD_TITLE_H 30
#define CSD_BORDER 1
#define CSD_BTN_W 36

static bool csd_active(void) {
    return gui.use_csd && !gui.fullscreen;
}
static int csd_top(void) {
    return csd_active() ? CSD_TITLE_H : 0;
}
static int csd_border(void) {
    return csd_active() ? CSD_BORDER : 0;
}

static void draw_csd(cairo_t *cr, int w, int h) {
    if (!csd_active()) return;
    cairo_set_source_rgb(cr, 0.192, 0.196, 0.267);
    cairo_rectangle(cr, 0, 0, w, CSD_TITLE_H);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.271, 0.278, 0.353);
    cairo_rectangle(cr, 0, CSD_TITLE_H - 1, w, 1);
    cairo_fill(cr);
    cairo_rectangle(cr, 0, 0, CSD_BORDER, h);
    cairo_rectangle(cr, w - CSD_BORDER, 0, CSD_BORDER, h);
    cairo_rectangle(cr, 0, h - CSD_BORDER, w, CSD_BORDER);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.80, 0.84, 0.96);
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 12);
    cairo_move_to(cr, 12, CSD_TITLE_H / 2 + 4);
    cairo_show_text(cr, "YALTE");
    int bx = w - CSD_BTN_W;
    /* close */
    cairo_set_line_width(cr, 1.6);
    cairo_set_source_rgb(cr, 0.96, 0.55, 0.66);
    cairo_move_to(cr, bx + 12, 9); cairo_line_to(cr, bx + 24, 21);
    cairo_move_to(cr, bx + 24, 9); cairo_line_to(cr, bx + 12, 21);
    cairo_stroke(cr);
    /* maximize/restore */
    bx -= CSD_BTN_W;
    cairo_set_source_rgb(cr, 0.80, 0.84, 0.96);
    cairo_rectangle(cr, bx + 12, 9, 12, 12);
    cairo_stroke(cr);
    /* minimize */
    bx -= CSD_BTN_W;
    cairo_move_to(cr, bx + 12, 19); cairo_line_to(cr, bx + 24, 19);
    cairo_stroke(cr);
}

static bool handle_key(xkb_keysym_t ks, const char *utf8, size_t utf8_len,
                       bool ctrl, bool alt, bool shift) {
    int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    char buf[32];
    const char *seq = NULL;
    if (alt && !ctrl && ks == XKB_KEY_F11) {
        gui.fullscreen = !gui.fullscreen;
        if (gui.fullscreen) xdg_toplevel_set_fullscreen(gui.toplevel, NULL);
        else xdg_toplevel_unset_fullscreen(gui.toplevel);
        gui.dirty = true;
        return true;
    }
    if (alt && !ctrl && ks == XKB_KEY_F10) {
        gui.maximized = !gui.maximized;
        if (gui.maximized) xdg_toplevel_set_maximized(gui.toplevel);
        else xdg_toplevel_unset_maximized(gui.toplevel);
        return true;
    }
    if (alt && !ctrl && ks == XKB_KEY_F9) {
        xdg_toplevel_set_minimized(gui.toplevel);
        return true;
    }
    switch (ks) {
        case XKB_KEY_Return: case XKB_KEY_KP_Enter: seq = "\r"; break;
        case XKB_KEY_Escape: seq = "\x1b"; break;
        case XKB_KEY_BackSpace: seq = "\x7f"; break;
        case XKB_KEY_Tab: seq = "\t"; break;
        case XKB_KEY_ISO_Left_Tab: seq = "\x1b[Z"; break;
        case XKB_KEY_Up: case XKB_KEY_KP_Up:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dA", mod); else snprintf(buf, sizeof(buf), "\x1b[A"); seq = buf; break;
        case XKB_KEY_Down: case XKB_KEY_KP_Down:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dB", mod); else snprintf(buf, sizeof(buf), "\x1b[B"); seq = buf; break;
        case XKB_KEY_Right: case XKB_KEY_KP_Right:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dC", mod); else snprintf(buf, sizeof(buf), "\x1b[C"); seq = buf; break;
        case XKB_KEY_Left: case XKB_KEY_KP_Left:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dD", mod); else snprintf(buf, sizeof(buf), "\x1b[D"); seq = buf; break;
        case XKB_KEY_Home: case XKB_KEY_KP_Home:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dH", mod); else snprintf(buf, sizeof(buf), "\x1b[H"); seq = buf; break;
        case XKB_KEY_End: case XKB_KEY_KP_End:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dF", mod); else snprintf(buf, sizeof(buf), "\x1b[F"); seq = buf; break;
        case XKB_KEY_Delete: case XKB_KEY_KP_Delete:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[3;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[3~"); seq = buf; break;
        case XKB_KEY_Page_Up: case XKB_KEY_KP_Page_Up:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[5;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[5~"); seq = buf; break;
        case XKB_KEY_Page_Down: case XKB_KEY_KP_Page_Down:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[6;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[6~"); seq = buf; break;
        case XKB_KEY_F1: case XKB_KEY_F2: case XKB_KEY_F3: case XKB_KEY_F4: {
            static const char *const f[] = { "\x1bOP", "\x1bOQ", "\x1bOR", "\x1bOS" };
            seq = f[ks - XKB_KEY_F1]; break;
        }
        case XKB_KEY_F5: case XKB_KEY_F6: case XKB_KEY_F7: case XKB_KEY_F8:
        case XKB_KEY_F9: case XKB_KEY_F10: case XKB_KEY_F11: case XKB_KEY_F12: {
            static const int c[] = { 15,17,18,19,20,21,23,24 };
            snprintf(buf, sizeof(buf), "\x1b[%d~", c[ks - XKB_KEY_F5]); seq = buf; break;
        }
        default: break;
    }
    if (seq) { send_bytes(seq, strlen(seq)); return true; }
    if (ctrl && shift && (ks == XKB_KEY_z || ks == XKB_KEY_Z)) { send_bytes("\x1b[122;6u", 9); return true; }
    if (ctrl && shift && (ks == XKB_KEY_o || ks == XKB_KEY_O)) { send_bytes("\x1b[111;6u", 9); return true; }
    if (ctrl && !alt) {
        if (ks >= XKB_KEY_a && ks <= XKB_KEY_z) { char c = (char)(ks - XKB_KEY_a + 1); send_bytes(&c, 1); return true; }
        if (ks == XKB_KEY_space) { char z = 0; send_bytes(&z, 1); return true; }
        if (ks == XKB_KEY_BackSpace) { char c = 0x17; send_bytes(&c, 1); return true; }
        if (ks == XKB_KEY_Delete) { send_bytes("\x1b[3;5~", 6); return true; }
    }
    if (utf8_len > 0) {
        if (alt) send_bytes("\x1b", 1);
        send_bytes(utf8, utf8_len);
        return true;
    }
    return false;
}

/* --- Wayland listeners --- */
static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t serial) { (void)d; xdg_wm_base_pong(b, serial); }
static const struct xdg_wm_base_listener wm_listener = { .ping = wm_ping };

static void buffer_release(void *data, struct wl_buffer *buf) {
    (void)buf;
    WBuffer *wb = data;
    wb->busy = false;
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void toplevel_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) {
    (void)d; (void)t;
    if (w > 0 && h > 0) { gui.width = w; gui.height = h; }
    gui.fullscreen = false;
    gui.maximized = false;
    if (st != NULL) {
        uint32_t *states = (uint32_t *)st->data;
        for (size_t i = 0; i < st->size / sizeof(uint32_t); i++) {
            if (states[i] == XDG_TOPLEVEL_STATE_FULLSCREEN) gui.fullscreen = true;
            else if (states[i] == XDG_TOPLEVEL_STATE_MAXIMIZED) gui.maximized = true;
        }
    }
    gui.dirty = true;
}
static void toplevel_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; gui.running = false; }
static void toplevel_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h) { (void)d;(void)t;(void)w;(void)h; }
static void toplevel_caps(void *d, struct xdg_toplevel *t, struct wl_array *c) { (void)d;(void)t;(void)c; }
static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure, .close = toplevel_close,
    .configure_bounds = toplevel_bounds, .wm_capabilities = toplevel_caps,
};

static void free_buffers(void);
static void create_buffers(void);
static void xdg_surface_configure(void *d, struct xdg_surface *s, uint32_t serial) {
    (void)d;
    xdg_surface_ack_configure(s, serial);
    gui.configured = true;
    if (gui.width <= 0) gui.width = 1120;
    if (gui.height <= 0) gui.height = 760;
    if (gui.buffers[0].wl == NULL || gui.buffers[0].width != gui.width ||
        gui.buffers[0].height != gui.height) {
        free_buffers();
        create_buffers();
    }
    gui.dirty = true;
}
static const struct xdg_surface_listener xdg_surface_listener = { .configure = xdg_surface_configure };

static void deco_configure(void *d, struct zxdg_toplevel_decoration_v1 *dec, uint32_t mode) {
    (void)d; (void)dec;
    gui.use_csd = (mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    gui.dirty = true;
}
static const struct zxdg_toplevel_decoration_v1_listener deco_listener = { .configure = deco_configure };

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size) {
    (void)d; (void)k;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || fd < 0) { close(fd); return; }
    char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return;
    if (gui.keymap) xkb_keymap_unref(gui.keymap);
    if (gui.xkb_state) xkb_state_unref(gui.xkb_state);
    gui.keymap = xkb_keymap_new_from_string(gui.xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(map, size);
    gui.xkb_state = gui.keymap ? xkb_state_new(gui.keymap) : NULL;
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d;(void)k;(void)s;(void)sf;(void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d;(void)k;(void)s;(void)sf; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)d; (void)k; (void)serial; (void)time;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED || gui.xkb_state == NULL) return;
    xkb_keycode_t code = key + 8;
    xkb_keysym_t ks = xkb_state_key_get_one_sym(gui.xkb_state, code);
    bool ctrl = xkb_state_mod_name_is_active(gui.xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
    bool alt = xkb_state_mod_name_is_active(gui.xkb_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
    bool shift = xkb_state_mod_name_is_active(gui.xkb_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
    char buf[32];
    int len = xkb_state_key_get_utf8(gui.xkb_state, code, buf, sizeof(buf));
    handle_key(ks, buf, len > 0 ? (size_t)len : 0, ctrl, alt, shift);
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
    (void)d;(void)k;(void)s;
    if (gui.xkb_state) xkb_state_update_mask(gui.xkb_state, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) { (void)d;(void)k;(void)rate;(void)delay; }
static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
    .modifiers = kb_mods, .repeat_info = kb_repeat,
};

static void set_pointer_cursor(uint32_t serial) {
    if (gui.cursor == NULL || gui.cursor_surface == NULL || gui.pointer == NULL) return;
    struct wl_cursor_image *img = gui.cursor->images[0];
    if (img == NULL) return;
    struct wl_buffer *buf = wl_cursor_image_get_buffer(img);
    if (buf != NULL) {
        wl_surface_attach(gui.cursor_surface, buf, 0, 0);
        wl_surface_damage(gui.cursor_surface, 0, 0,
                          (int32_t)img->width, (int32_t)img->height);
        wl_surface_commit(gui.cursor_surface);
    }
    wl_pointer_set_cursor(gui.pointer, serial, gui.cursor_surface,
                          (int32_t)img->hotspot_x, (int32_t)img->hotspot_y);
}

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
    (void)d;(void)p;(void)sf;
    gui.pointer_serial = s;
    gui.mouse_x = wl_fixed_to_double(x); gui.mouse_y = wl_fixed_to_double(y);
    set_pointer_cursor(s);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d;(void)p;(void)s;(void)sf; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d;(void)p;(void)t;
    gui.mouse_x = wl_fixed_to_double(x); gui.mouse_y = wl_fixed_to_double(y);
    if (gui.mouse_down) {
        int top = csd_top();
        int border = csd_border();
        send_mouse(gui.mouse_button + 32, gui.mouse_x - border,
                   gui.mouse_y - top, false);
    }
}
static void toggle_maximize_wayland(void) {
    gui.maximized = !gui.maximized;
    if (gui.maximized) xdg_toplevel_set_maximized(gui.toplevel);
    else xdg_toplevel_unset_maximized(gui.toplevel);
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
    (void)d;(void)p;
    gui.pointer_serial = serial;
    set_pointer_cursor(serial);
    int code = button == 0x111 ? 2 : button == 0x112 ? 1 : 0;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (csd_active() && button == 0x110 && gui.mouse_x >= 0 &&
            gui.mouse_y >= 0 && gui.mouse_y < CSD_TITLE_H) {
            int w = gui.width;
            if (gui.mouse_x >= w - CSD_BTN_W) {
                gui.running = false;
            } else if (gui.mouse_x >= w - 2 * CSD_BTN_W) {
                toggle_maximize_wayland();
            } else if (gui.mouse_x >= w - 3 * CSD_BTN_W) {
                xdg_toplevel_set_minimized(gui.toplevel);
            } else {
                if (time - gui.last_click_time < 400 &&
                    fabs(gui.mouse_x - gui.last_click_x) < 8 &&
                    fabs(gui.mouse_y - gui.last_click_y) < 8) {
                    toggle_maximize_wayland();
                } else {
                    xdg_toplevel_move(gui.toplevel, gui.seat, serial);
                }
                gui.last_click_time = time;
                gui.last_click_x = gui.mouse_x;
                gui.last_click_y = gui.mouse_y;
            }
            return;
        }
        if (csd_active()) {
            int edge = XDG_TOPLEVEL_RESIZE_EDGE_NONE;
            bool left = gui.mouse_x < 7;
            bool right = gui.mouse_x >= gui.width - 7;
            bool bottom = gui.mouse_y >= gui.height - 7;
            bool top = gui.mouse_y < 7;
            if (top) edge |= XDG_TOPLEVEL_RESIZE_EDGE_TOP;
            if (bottom) edge |= XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
            if (left) edge |= XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
            if (right) edge |= XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
            if (edge != XDG_TOPLEVEL_RESIZE_EDGE_NONE) {
                xdg_toplevel_resize(gui.toplevel, gui.seat, serial, (uint32_t)edge);
                return;
            }
        }
        gui.mouse_button = code; gui.mouse_down = true;
        send_mouse(code, gui.mouse_x - csd_border(), gui.mouse_y - csd_top(), false);
    } else if (gui.mouse_down) {
        send_mouse(gui.mouse_button, gui.mouse_x - csd_border(),
                   gui.mouse_y - csd_top(), true);
        gui.mouse_down = false;
    }
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t value) {
    (void)d;(void)p;(void)t;
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
    double v = wl_fixed_to_double(value);
    if (v != 0) send_mouse(v > 0 ? 65 : 64, gui.mouse_x - csd_border(),
                           gui.mouse_y - csd_top(), false);
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d;(void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d;(void)p;(void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d;(void)p;(void)t;(void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d;(void)p;(void)a;(void)v; }
static void ptr_axis_value120(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d;(void)p;(void)a;(void)v; }
static void ptr_axis_dir(void *d, struct wl_pointer *p, uint32_t a, uint32_t v) { (void)d;(void)p;(void)a;(void)v; }
static void ptr_warp(void *d, struct wl_pointer *p, wl_fixed_t x, wl_fixed_t y) { (void)d;(void)p;(void)x;(void)y; }
static const struct wl_pointer_listener pointer_listener = {
    .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion,
    .button = ptr_button, .axis = ptr_axis, .frame = ptr_frame,
    .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete, .axis_value120 = ptr_axis_value120,
    .axis_relative_direction = ptr_axis_dir, .warp = ptr_warp,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
    (void)d;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && gui.keyboard == NULL) {
        gui.keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(gui.keyboard, &keyboard_listener, NULL);
    }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && gui.pointer == NULL) {
        gui.pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(gui.pointer, &pointer_listener, NULL);
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d;(void)s;(void)n; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

static void shm_format(void *d, struct wl_shm *shm, uint32_t format) { (void)d;(void)shm;(void)format; }
static const struct wl_shm_listener shm_listener = { .format = shm_format };

static void reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version) {
    (void)d;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        gui.compositor = wl_registry_bind(reg, name, &wl_compositor_interface, version < 4 ? version : 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        gui.shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
        wl_shm_add_listener(gui.shm, &shm_listener, NULL);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        gui.wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(gui.wm_base, &wm_listener, NULL);
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        gui.seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
        wl_seat_add_listener(gui.seat, &seat_listener, NULL);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        gui.deco_mgr = wl_registry_bind(reg, name,
            &zxdg_decoration_manager_v1_interface, 1);
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d;(void)r;(void)name; }
static const struct wl_registry_listener registry_listener = { .global = reg_global, .global_remove = reg_remove };

static int create_memfd(void) {
    int fd = (int)syscall(SYS_memfd_create, "yalte-shm", MFD_CLOEXEC);
    if (fd >= 0) return fd;
    char name[64];
    snprintf(name, sizeof(name), "/yalte-%d-%u", (int)getpid(), (unsigned)rand());
    return shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
}

static bool create_buffer(WBuffer *wb, int w, int h) {
    memset(wb, 0, sizeof(*wb));
    wb->width = w; wb->height = h;
    wb->size = (size_t)w * (size_t)h * 4;
    int fd = create_memfd();
    if (fd < 0) return false;
    if (ftruncate(fd, (off_t)wb->size) < 0) { close(fd); return false; }
    wb->data = mmap(NULL, wb->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (wb->data == MAP_FAILED) { close(fd); return false; }
    struct wl_shm_pool *pool = wl_shm_create_pool(gui.shm, fd, (int32_t)wb->size);
    wb->wl = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_buffer_add_listener(wb->wl, &buffer_listener, wb);
    return true;
}

static void free_buffers(void) {
    for (int i = 0; i < 2; i++) {
        if (gui.buffers[i].wl) wl_buffer_destroy(gui.buffers[i].wl);
        if (gui.buffers[i].data && gui.buffers[i].data != MAP_FAILED)
            munmap(gui.buffers[i].data, gui.buffers[i].size);
        memset(&gui.buffers[i], 0, sizeof(gui.buffers[i]));
    }
}

static void create_buffers(void) {
    for (int i = 0; i < 2; i++)
        create_buffer(&gui.buffers[i], gui.width, gui.height);
}

static int acquire_buffer(void) {
    for (int i = 0; i < 2; i++) {
        if (gui.buffers[i].wl != NULL && !gui.buffers[i].busy) return i;
    }
    return -1;
}

static void draw_wayland(void) {
    if (!gui.configured) return;
    int bi = acquire_buffer();
    if (bi < 0) return;
    WBuffer *wb = &gui.buffers[bi];
    cairo_surface_t *surf = cairo_image_surface_create_for_data(wb->data, CAIRO_FORMAT_ARGB32,
                                                               wb->width, wb->height, wb->width * 4);
    cairo_t *cr = cairo_create(surf);
    cairo_set_source_rgb(cr, 0.118, 0.118, 0.180);
    cairo_paint(cr);
    int top = csd_top();
    int border = csd_border();
    int content_w = wb->width - 2 * border;
    int content_h = wb->height - top - border;
    if (content_w < 1) content_w = 1;
    if (content_h < 1) content_h = 1;
    if (gui.base_cw <= 0 || gui.base_ch <= 0) measure_font(cr);
    int rows = (int)(content_h / gui.base_ch + 0.0001);
    int cols = (int)(content_w / gui.base_cw + 0.0001);
    if (rows < 3) rows = 3;
    if (cols < 10) cols = 10;
    gui.cw = (double)content_w / cols;
    gui.ch = (double)content_h / rows;
    if (rows != gui.rows || cols != gui.cols) {
        gui.rows = rows; gui.cols = cols;
        shellterm_resize_active(&gui.terms, rows, cols);
    }
    shellterm_t *term = shellterm_active(&gui.terms);
    if (term) {
        int crow = -1, ccol = -1; bool cvis = false;
        shellterm_cursor(term, &crow, &ccol, &cvis);
        char *run = malloc((size_t)(cols + 2) * 4);
        if (run) {
            for (int row = 0; row < rows; row++) {
                const shellterm_cell_t *cells = NULL;
                int count = 0, cur_col = -1, dispw = 0; bool has_cur = false;
                if (!shellterm_row_cells(term, row, rows, &cells, &count,
                                         &cur_col, &has_cur, &dispw) || !cells) continue;
                double y = top + row * gui.ch;
                int i = 0;
                while (i < count && i < cols) {
                    if (cells[i].cp == 0) { i++; continue; }
                    uint32_t fg = cells[i].fg, bg = cells[i].bg;
                    uint16_t flags = cells[i].flags;
                    int start_i = i; size_t rlen = 0;
                    while (i < count && i < cols && cells[i].cp != 0 &&
                           cells[i].fg == fg && cells[i].bg == bg && cells[i].flags == flags) {
                        rlen += (size_t)utf8_encode(cells[i].cp, run + rlen);
                        i++;
                    }
                    run[rlen] = '\0';
                    double br, bgc, bb;
                    if (bg != SHELLTERM_COLOR_DEFAULT || (flags & SHELLTERM_REVERSE)) {
                        if (flags & SHELLTERM_REVERSE) term_rgb(fg, true, &br, &bgc, &bb);
                        else term_rgb(bg, false, &br, &bgc, &bb);
                        cairo_set_source_rgb(cr, br, bgc, bb);
                        cairo_rectangle(cr, border + start_i * gui.cw, y,
                                        (i - start_i) * gui.cw, gui.ch);
                        cairo_fill(cr);
                    }
                    double fr, fgc, fb;
                    if (flags & SHELLTERM_REVERSE) term_rgb(bg, false, &fr, &fgc, &fb);
                    else term_rgb(fg, true, &fr, &fgc, &fb);
                    cairo_set_source_rgb(cr, fr, fgc, fb);
                    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL,
                        (flags & SHELLTERM_BOLD) ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
                    cairo_set_font_size(cr, gui.font_size > 0 ? gui.font_size : 11);
                    cairo_move_to(cr, border + start_i * gui.cw, y + gui.ascent);
                    cairo_show_text(cr, run);
                    if (flags & SHELLTERM_UNDERLINE) {
                        cairo_rectangle(cr, border + start_i * gui.cw, y + gui.ch - 2,
                                        (i - start_i) * gui.cw, 1);
                        cairo_fill(cr);
                    }
                    if (flags & SHELLTERM_STRIKE) {
                        cairo_rectangle(cr, border + start_i * gui.cw, y + gui.ch / 2,
                                        (i - start_i) * gui.cw, 1);
                        cairo_fill(cr);
                    }
                }
                if (cvis && row == crow && ccol >= 0 && ccol < cols) {
                    double crr, crg, crb;
                    term_rgb(SHELLTERM_COLOR_DEFAULT, true, &crr, &crg, &crb);
                    cairo_set_source_rgb(cr, crr, crg, crb);
                    cairo_set_line_width(cr, 1.5);
                    cairo_rectangle(cr, border + ccol * gui.cw + 0.75, y + 0.75,
                                    gui.cw - 1.5, gui.ch - 1.5);
                    cairo_stroke(cr);
                }
            }
            free(run);
        }
    }
    draw_csd(cr, wb->width, wb->height);
    cairo_destroy(cr);
    cairo_surface_flush(surf);
    cairo_surface_destroy(surf);
    wl_surface_attach(gui.surface, wb->wl, 0, 0);
    wl_surface_damage(gui.surface, 0, 0, wb->width, wb->height);
    wl_surface_commit(gui.surface);
    wb->busy = true;
    gui.dirty = false;
}

int gui_wayland_run(int argc, char **argv, const char *tui_path) {
    memset(&gui, 0, sizeof(gui));
    gui.dpy = wl_display_connect(NULL);
    if (gui.dpy == NULL) return 2;
    config_t cfg;
    config_init(&cfg);
    config_load(&cfg);
    gui.font_size = cfg.gui_font_size;
    gui.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    gui.registry = wl_display_get_registry(gui.dpy);
    wl_registry_add_listener(gui.registry, &registry_listener, NULL);
    wl_display_roundtrip(gui.dpy);
    if (gui.compositor == NULL || gui.shm == NULL || gui.wm_base == NULL) {
        wl_display_disconnect(gui.dpy);
        return 2;
    }
    gui.surface = wl_compositor_create_surface(gui.compositor);
    gui.xdg_surface = xdg_wm_base_get_xdg_surface(gui.wm_base, gui.surface);
    xdg_surface_add_listener(gui.xdg_surface, &xdg_surface_listener, NULL);
    gui.toplevel = xdg_surface_get_toplevel(gui.xdg_surface);
    xdg_toplevel_add_listener(gui.toplevel, &toplevel_listener, NULL);
    xdg_toplevel_set_title(gui.toplevel, "YALTE");
    xdg_toplevel_set_app_id(gui.toplevel, "yalte");
    gui.use_csd = true;
    if (gui.deco_mgr != NULL) {
        gui.deco = zxdg_decoration_manager_v1_get_toplevel_decoration(
            gui.deco_mgr, gui.toplevel);
        zxdg_toplevel_decoration_v1_add_listener(gui.deco, &deco_listener, NULL);
        zxdg_toplevel_decoration_v1_set_mode(gui.deco,
            ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    if (gui.shm != NULL) {
        const char *env_theme = getenv("XCURSOR_THEME");
        const char *names[7];
        int nn = 0;
        if (env_theme != NULL && *env_theme != '\0') names[nn++] = env_theme;
        names[nn++] = "default";
        names[nn++] = "Adwaita";
        names[nn++] = "breeze_cursors";
        names[nn++] = "breeze";
        names[nn++] = "hicolor";
        names[nn] = NULL;
        const char *cursor_names[] = { "left_ptr", "default", "arrow", "xterm", NULL };
        int sizes[] = { 24, 32, 16 };
        for (int i = 0; i < nn && gui.cursor == NULL; i++) {
            for (size_t sz = 0; sz < sizeof(sizes) / sizeof(sizes[0]) &&
                               gui.cursor == NULL; sz++) {
                struct wl_cursor_theme *theme =
                    wl_cursor_theme_load(names[i], sizes[sz], gui.shm);
                if (theme == NULL) continue;
                for (int cn = 0; cursor_names[cn] != NULL; cn++) {
                    gui.cursor = wl_cursor_theme_get_cursor(theme, cursor_names[cn]);
                    if (gui.cursor != NULL) break;
                }
                if (gui.cursor != NULL) {
                    gui.cursor_theme = theme;
                } else {
                    wl_cursor_theme_destroy(theme);
                }
            }
        }
        if (gui.cursor != NULL) {
            gui.cursor_surface = wl_compositor_create_surface(gui.compositor);
        }
    }
    wl_surface_commit(gui.surface);
    wl_display_roundtrip(gui.dpy);
    gui.width = 1120; gui.height = 760;
    gui.running = true;

    shellterm_init(&gui.terms);
    gui.rows = 30; gui.cols = 100;
    char **targv = calloc((size_t)argc + 2, sizeof(char *));
    int ta = 0;
    targv[ta++] = (char *)tui_path;
    for (int i = 1; i < argc; i++) targv[ta++] = argv[i];
    targv[ta] = NULL;
    gui.last_fd = -1;
    if (shellterm_spawn_argv(&gui.terms, gui.rows, gui.cols, (char *const *)targv) < 0) {
        free(targv);
        wl_display_disconnect(gui.dpy);
        return 1;
    }

    while (gui.running) {
        shellterm_pump(&gui.terms);
        shellterm_t *term = shellterm_active(&gui.terms);
        if (term) {
            if (!term->alive) { gui.running = false; break; }
            if (term->output_seq != gui.last_seq || term->fd != gui.last_fd) {
                gui.last_seq = term->output_seq;
                gui.last_fd = term->fd;
                gui.dirty = true;
            }
        }
        if (++gui.cfg_tick >= 30) {
            gui.cfg_tick = 0;
            config_t nc; config_init(&nc); config_load(&nc);
            if (nc.gui_font_size != gui.font_size && nc.gui_font_size >= 6 &&
                nc.gui_font_size <= 40) {
                gui.font_size = nc.gui_font_size;
                gui.cw = gui.ch = gui.base_cw = gui.base_ch = 0;
                gui.dirty = true;
            }
        }
        wl_display_dispatch_pending(gui.dpy);
        if (gui.dirty) draw_wayland();
        wl_display_flush(gui.dpy);
        struct pollfd pfd = { .fd = wl_display_get_fd(gui.dpy), .events = POLLIN };
        int pr = poll(&pfd, 1, 16);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            if (wl_display_dispatch(gui.dpy) < 0) break;
        }
    }

    free_buffers();
    if (gui.cursor_surface) wl_surface_destroy(gui.cursor_surface);
    if (gui.cursor_theme) wl_cursor_theme_destroy(gui.cursor_theme);
    if (gui.deco) zxdg_toplevel_decoration_v1_destroy(gui.deco);
    if (gui.deco_mgr) zxdg_decoration_manager_v1_destroy(gui.deco_mgr);
    if (gui.pointer) wl_pointer_destroy(gui.pointer);
    if (gui.keyboard) wl_keyboard_destroy(gui.keyboard);
    if (gui.seat) wl_seat_destroy(gui.seat);
    if (gui.toplevel) xdg_toplevel_destroy(gui.toplevel);
    if (gui.xdg_surface) xdg_surface_destroy(gui.xdg_surface);
    if (gui.surface) wl_surface_destroy(gui.surface);
    if (gui.wm_base) xdg_wm_base_destroy(gui.wm_base);
    if (gui.shm) wl_shm_destroy(gui.shm);
    if (gui.compositor) wl_compositor_destroy(gui.compositor);
    if (gui.registry) wl_registry_destroy(gui.registry);
    if (gui.xkb_state) xkb_state_unref(gui.xkb_state);
    if (gui.keymap) xkb_keymap_unref(gui.keymap);
    if (gui.xkb) xkb_context_unref(gui.xkb);
    wl_display_disconnect(gui.dpy);
    shellterm_shutdown(&gui.terms);
    free(targv);
    return 0;
}
