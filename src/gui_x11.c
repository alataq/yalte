#define _GNU_SOURCE
#include "config.h"
#include "input.h"
#include "shellterm.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    Display *dpy;
    Window win;
    Atom wm_delete;
    Atom net_wm_name;
    Atom utf8_string;
    Atom net_wm_pid;
    Atom net_wm_window_type;
    Atom net_wm_window_type_normal;
    Atom net_wm_state;
    Atom net_wm_state_fullscreen;
    Atom net_wm_state_max_vert;
    Atom net_wm_state_max_horz;
    bool fullscreen;
    bool maximized;
    bool wm_ready;
    XIM im;
    XIC ic;
    cairo_surface_t *surface;
    int screen;
    int width, height;
    int rows, cols;
    double cw, ch;
    double base_cw, base_ch;
    double ascent;
    int font_size;
    bool dirty;
    bool running;
    bool mouse_down;
    int mouse_button;
    double mouse_x, mouse_y;
    uint64_t last_seq;
    int last_fd;
    int cfg_tick;
    shellterm_manager_t terms;
} X11Gui;

static X11Gui gui;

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
        *r = vals[n / 36] / 255.0;
        *g = vals[(n / 6) % 6] / 255.0;
        *b = vals[n % 6] / 255.0;
    } else {
        double v = (8 + (idx - 232) * 10) / 255.0;
        *r = *g = *b = v;
    }
}

static int utf8_encode(uint32_t cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3f));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xe0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[2] = (char)(0x80 | (cp & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
    out[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

static void measure_font(cairo_t *cr) {
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, gui.font_size > 0 ? gui.font_size : 11);
    cairo_font_extents_t fe;
    cairo_font_extents(cr, &fe);
    cairo_text_extents_t te;
    cairo_text_extents(cr, "MMMMMMMMMM", &te);
    gui.base_cw = te.x_advance > 0 ? te.x_advance / 10.0 : 8.0;
    gui.base_ch = fe.height + 2;
    gui.cw = gui.base_cw;
    gui.ch = gui.base_ch;
    gui.ascent = fe.ascent + 1;
}

static void draw_terminal(void) {
    if (gui.surface == NULL || gui.width <= 0 || gui.height <= 0) return;
    cairo_t *cr = cairo_create(gui.surface);
    cairo_set_source_rgb(cr, 0.118, 0.118, 0.180);
    cairo_paint(cr);
    if (gui.base_cw <= 0 || gui.base_ch <= 0) measure_font(cr);
    int rows = (int)(gui.height / gui.base_ch + 0.0001);
    int cols = (int)(gui.width / gui.base_cw + 0.0001);
    if (rows < 3) rows = 3;
    if (cols < 10) cols = 10;
    gui.cw = (double)gui.width / cols;
    gui.ch = (double)gui.height / rows;
    if (rows != gui.rows || cols != gui.cols) {
        gui.rows = rows;
        gui.cols = cols;
        shellterm_resize_active(&gui.terms, rows, cols);
    }
    shellterm_t *term = shellterm_active(&gui.terms);
    if (term != NULL) {
        int crow = -1, ccol = -1;
        bool cvis = false;
        shellterm_cursor(term, &crow, &ccol, &cvis);
        char *run = malloc((size_t)(cols + 2) * 4);
        if (run != NULL) {
            for (int row = 0; row < rows; row++) {
                const shellterm_cell_t *cells = NULL;
                int count = 0, cur_col = -1, dispw = 0;
                bool has_cur = false;
                if (!shellterm_row_cells(term, row, rows, &cells, &count,
                                         &cur_col, &has_cur, &dispw) || !cells)
                    continue;
                double y = row * gui.ch;
                int i = 0;
                while (i < count && i < cols) {
                    if (cells[i].cp == 0) { i++; continue; }
                    uint32_t fg = cells[i].fg, bg = cells[i].bg;
                    uint16_t flags = cells[i].flags;
                    int start = i;
                    size_t rlen = 0;
                    while (i < count && i < cols && cells[i].cp != 0 &&
                           cells[i].fg == fg && cells[i].bg == bg &&
                           cells[i].flags == flags) {
                        rlen += (size_t)utf8_encode(cells[i].cp, run + rlen);
                        i++;
                    }
                    run[rlen] = '\0';
                    double br, bgc, bb;
                    if (bg != SHELLTERM_COLOR_DEFAULT || (flags & SHELLTERM_REVERSE)) {
                        if (flags & SHELLTERM_REVERSE) term_rgb(fg, true, &br, &bgc, &bb);
                        else term_rgb(bg, false, &br, &bgc, &bb);
                        cairo_set_source_rgb(cr, br, bgc, bb);
                        cairo_rectangle(cr, start * gui.cw, y,
                                        (i - start) * gui.cw, gui.ch);
                        cairo_fill(cr);
                    }
                    double fr, fgc, fb;
                    if (flags & SHELLTERM_REVERSE) term_rgb(bg, false, &fr, &fgc, &fb);
                    else term_rgb(fg, true, &fr, &fgc, &fb);
                    cairo_set_source_rgb(cr, fr, fgc, fb);
                    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL,
                        (flags & SHELLTERM_BOLD) ? CAIRO_FONT_WEIGHT_BOLD
                                                 : CAIRO_FONT_WEIGHT_NORMAL);
                    cairo_set_font_size(cr, gui.font_size > 0 ? gui.font_size : 11);
                    cairo_move_to(cr, start * gui.cw, y + gui.ascent);
                    cairo_show_text(cr, run);
                    if (flags & SHELLTERM_UNDERLINE) {
                        cairo_rectangle(cr, start * gui.cw, y + gui.ch - 2,
                                        (i - start) * gui.cw, 1);
                        cairo_fill(cr);
                    }
                    if (flags & SHELLTERM_STRIKE) {
                        cairo_rectangle(cr, start * gui.cw, y + gui.ch / 2,
                                        (i - start) * gui.cw, 1);
                        cairo_fill(cr);
                    }
                }
                if (cvis && row == crow && ccol >= 0 && ccol < cols) {
                    double cr_r, cr_g, cr_b;
                    term_rgb(SHELLTERM_COLOR_DEFAULT, true, &cr_r, &cr_g, &cr_b);
                    cairo_set_source_rgb(cr, cr_r, cr_g, cr_b);
                    cairo_set_line_width(cr, 1.5);
                    cairo_rectangle(cr, ccol * gui.cw + 0.75, y + 0.75,
                                    gui.cw - 1.5, gui.ch - 1.5);
                    cairo_stroke(cr);
                }
            }
            free(run);
        }
    }
    cairo_destroy(cr);
    cairo_surface_flush(gui.surface);
    XFlush(gui.dpy);
    gui.dirty = false;
}

static void ensure_surface(void) {
    if (gui.surface != NULL) cairo_surface_destroy(gui.surface);
    Visual *visual = DefaultVisual(gui.dpy, gui.screen);
    gui.surface = cairo_xlib_surface_create(gui.dpy, gui.win, visual,
                                            gui.width > 0 ? gui.width : 1,
                                            gui.height > 0 ? gui.height : 1);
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
    snprintf(seq, sizeof(seq), "\x1b[<%d;%d;%d%c", button, x, y,
             release ? 'm' : 'M');
    send_bytes(seq, strlen(seq));
}

static void x11_set_net_state(Atom state, bool on) {
    if (!gui.wm_ready) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = gui.win;
    ev.xclient.message_type = gui.net_wm_state;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = on ? 1 : 0;
    ev.xclient.data.l[1] = (long)state;
    ev.xclient.data.l[2] = 0;
    ev.xclient.data.l[3] = 1;
    XSendEvent(gui.dpy, DefaultRootWindow(gui.dpy), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(gui.dpy);
}

static bool handle_key(XKeyEvent *ev) {
    KeySym ks = XLookupKeysym(ev, 0);
    bool ctrl = (ev->state & ControlMask) != 0;
    bool alt = (ev->state & Mod1Mask) != 0;
    bool shift = (ev->state & ShiftMask) != 0;
    int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    if (alt && !ctrl && ks == XK_F11) {
        gui.fullscreen = !gui.fullscreen;
        x11_set_net_state(gui.net_wm_state_fullscreen, gui.fullscreen);
        return true;
    }
    if (alt && !ctrl && ks == XK_F10) {
        gui.maximized = !gui.maximized;
        x11_set_net_state(gui.net_wm_state_max_vert, gui.maximized);
        x11_set_net_state(gui.net_wm_state_max_horz, gui.maximized);
        return true;
    }
    if (alt && !ctrl && ks == XK_F9) {
        XIconifyWindow(gui.dpy, gui.win, gui.screen);
        XFlush(gui.dpy);
        return true;
    }
    char buf[32];
    const char *seq = NULL;
    switch (ks) {
        case XK_Return: case XK_KP_Enter: seq = "\r"; break;
        case XK_Escape: seq = "\x1b"; break;
        case XK_BackSpace: seq = "\x7f"; break;
        case XK_Tab: seq = "\t"; break;
        case XK_ISO_Left_Tab: seq = "\x1b[Z"; break;
        case XK_Up: case XK_KP_Up:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dA", mod); else snprintf(buf, sizeof(buf), "\x1b[A");
            seq = buf; break;
        case XK_Down: case XK_KP_Down:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dB", mod); else snprintf(buf, sizeof(buf), "\x1b[B");
            seq = buf; break;
        case XK_Right: case XK_KP_Right:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dC", mod); else snprintf(buf, sizeof(buf), "\x1b[C");
            seq = buf; break;
        case XK_Left: case XK_KP_Left:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dD", mod); else snprintf(buf, sizeof(buf), "\x1b[D");
            seq = buf; break;
        case XK_Home: case XK_KP_Home:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dH", mod); else snprintf(buf, sizeof(buf), "\x1b[H");
            seq = buf; break;
        case XK_End: case XK_KP_End:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dF", mod); else snprintf(buf, sizeof(buf), "\x1b[F");
            seq = buf; break;
        case XK_Delete: case XK_KP_Delete:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[3;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[3~");
            seq = buf; break;
        case XK_Page_Up: case XK_KP_Page_Up:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[5;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[5~");
            seq = buf; break;
        case XK_Page_Down: case XK_KP_Page_Down:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[6;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[6~");
            seq = buf; break;
        case XK_F1: case XK_F2: case XK_F3: case XK_F4: {
            static const char *const f[] = { "\x1bOP", "\x1bOQ", "\x1bOR", "\x1bOS" };
            seq = f[ks - XK_F1]; break;
        }
        case XK_F5: case XK_F6: case XK_F7: case XK_F8:
        case XK_F9: case XK_F10: case XK_F11: case XK_F12: {
            static const int c[] = { 15,17,18,19,20,21,23,24 };
            snprintf(buf, sizeof(buf), "\x1b[%d~", c[ks - XK_F5]);
            seq = buf; break;
        }
        default: break;
    }
    if (seq != NULL) { send_bytes(seq, strlen(seq)); return true; }
    if (ctrl && shift && (ks == XK_z || ks == XK_Z)) {
        send_bytes("\x1b[122;6u", 9); return true;
    }
    if (ctrl && shift && (ks == XK_o || ks == XK_O)) {
        send_bytes("\x1b[111;6u", 9); return true;
    }
    if (ctrl && !alt) {
        if (ks >= XK_a && ks <= XK_z) {
            char c = (char)(ks - XK_a + 1); send_bytes(&c, 1); return true;
        }
        if (ks == XK_space) { char z = 0; send_bytes(&z, 1); return true; }
        if (ks == XK_BackSpace) { char c = 0x17; send_bytes(&c, 1); return true; }
        if (ks == XK_Delete) { send_bytes("\x1b[3;5~", 6); return true; }
    }
    char text[64];
    KeySym sym = 0;
    Status status = 0;
    int len = 0;
    if (gui.ic != NULL) {
        len = Xutf8LookupString(gui.ic, ev, text, sizeof(text) - 1, &sym, &status);
        if (status != XLookupChars && status != XLookupBoth) len = 0;
    }
    if (len <= 0) {
        len = XLookupString(ev, text, sizeof(text) - 1, &sym, NULL);
    }
    if (len > 0) {
        if (alt) send_bytes("\x1b", 1);
        send_bytes(text, (size_t)len);
        return true;
    }
    return false;
}

static void process_event(XEvent *ev) {
    switch (ev->type) {
        case Expose:
            gui.dirty = true;
            break;
        case ConfigureNotify:
            gui.width = ev->xconfigure.width;
            gui.height = ev->xconfigure.height;
            ensure_surface();
            gui.dirty = true;
            break;
        case KeyPress:
            handle_key(&ev->xkey);
            break;
        case FocusIn:
            if (gui.ic != NULL) XSetICFocus(gui.ic);
            break;
        case ButtonPress: {
            gui.mouse_x = ev->xbutton.x;
            gui.mouse_y = ev->xbutton.y;
            if (ev->xbutton.button == 4 || ev->xbutton.button == 5) {
                send_mouse(ev->xbutton.button == 4 ? 64 : 65,
                           ev->xbutton.x, ev->xbutton.y, false);
                break;
            }
            int code = ev->xbutton.button == 3 ? 2 :
                       ev->xbutton.button == 2 ? 1 : 0;
            gui.mouse_button = code;
            gui.mouse_down = true;
            send_mouse(code, ev->xbutton.x, ev->xbutton.y, false);
            break;
        }
        case ButtonRelease:
            gui.mouse_x = ev->xbutton.x;
            gui.mouse_y = ev->xbutton.y;
            if (gui.mouse_down) {
                send_mouse(gui.mouse_button, ev->xbutton.x, ev->xbutton.y, true);
                gui.mouse_down = false;
            }
            break;
        case MotionNotify:
            gui.mouse_x = ev->xmotion.x;
            gui.mouse_y = ev->xmotion.y;
            if (gui.mouse_down &&
                (ev->xmotion.state & (Button1Mask | Button2Mask | Button3Mask))) {
                send_mouse(gui.mouse_button + 32, ev->xmotion.x, ev->xmotion.y, false);
            }
            break;
        case ClientMessage:
            if ((Atom)ev->xclient.data.l[0] == gui.wm_delete) {
                gui.running = false;
            }
            break;
        case DestroyNotify:
            gui.running = false;
            break;
        default:
            break;
    }
}

static void update_title(void) {
    XStoreName(gui.dpy, gui.win, "YALTE");
}

int gui_x11_run(int argc, char **argv, const char *tui_path) {
    memset(&gui, 0, sizeof(gui));
    config_t cfg;
    config_init(&cfg);
    config_load(&cfg);
    gui.font_size = cfg.gui_font_size;
    gui.dpy = XOpenDisplay(NULL);
    if (gui.dpy == NULL) return 2;
    gui.screen = DefaultScreen(gui.dpy);
    gui.width = 1120;
    gui.height = 760;
    gui.win = XCreateSimpleWindow(gui.dpy, RootWindow(gui.dpy, gui.screen),
                                  0, 0, (unsigned)gui.width, (unsigned)gui.height,
                                  0, BlackPixel(gui.dpy, gui.screen),
                                  BlackPixel(gui.dpy, gui.screen));
    update_title();
    gui.wm_delete = XInternAtom(gui.dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(gui.dpy, gui.win, &gui.wm_delete, 1);
    gui.net_wm_name = XInternAtom(gui.dpy, "_NET_WM_NAME", False);
    gui.utf8_string = XInternAtom(gui.dpy, "UTF8_STRING", False);
    gui.net_wm_pid = XInternAtom(gui.dpy, "_NET_WM_PID", False);
    gui.net_wm_window_type = XInternAtom(gui.dpy, "_NET_WM_WINDOW_TYPE", False);
    gui.net_wm_window_type_normal = XInternAtom(gui.dpy, "_NET_WM_WINDOW_TYPE_NORMAL", False);
    gui.net_wm_state = XInternAtom(gui.dpy, "_NET_WM_STATE", False);
    gui.net_wm_state_fullscreen = XInternAtom(gui.dpy, "_NET_WM_STATE_FULLSCREEN", False);
    gui.net_wm_state_max_vert = XInternAtom(gui.dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    gui.net_wm_state_max_horz = XInternAtom(gui.dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    const char *title = "YALTE";
    XChangeProperty(gui.dpy, gui.win, gui.net_wm_name, gui.utf8_string, 8,
                    PropModeReplace, (const unsigned char *)title,
                    (int)strlen(title));
    pid_t pid = getpid();
    XChangeProperty(gui.dpy, gui.win, gui.net_wm_pid, XA_CARDINAL, 32,
                    PropModeReplace, (const unsigned char *)&pid, 1);
    XChangeProperty(gui.dpy, gui.win, gui.net_wm_window_type, XA_ATOM, 32,
                    PropModeReplace,
                    (const unsigned char *)&gui.net_wm_window_type_normal, 1);
    XClassHint class_hint;
    class_hint.res_name = "yalte";
    class_hint.res_class = "YALTE";
    XSetClassHint(gui.dpy, gui.win, &class_hint);
    XSizeHints size_hints;
    memset(&size_hints, 0, sizeof(size_hints));
    size_hints.flags = PSize | PMinSize;
    size_hints.width = gui.width;
    size_hints.height = gui.height;
    size_hints.min_width = 420;
    size_hints.min_height = 240;
    XSetWMNormalHints(gui.dpy, gui.win, &size_hints);
    gui.wm_ready = true;
    XSelectInput(gui.dpy, gui.win,
        ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
        PointerMotionMask | StructureNotifyMask | FocusChangeMask);
    gui.im = XOpenIM(gui.dpy, NULL, NULL, NULL);
    if (gui.im != NULL) {
        gui.ic = XCreateIC(gui.im, XNInputStyle,
                           XIMPreeditNothing | XIMStatusNothing,
                           XNClientWindow, gui.win, XNFocusWindow, gui.win,
                           (char *)NULL);
        if (gui.ic != NULL) XSetICFocus(gui.ic);
    }
    XMapWindow(gui.dpy, gui.win);
    XFlush(gui.dpy);
    ensure_surface();
    gui.running = true;

    shellterm_init(&gui.terms);
    gui.rows = 30;
    gui.cols = 100;
    char **targv = calloc((size_t)argc + 2, sizeof(char *));
    int ta = 0;
    targv[ta++] = (char *)tui_path;
    for (int i = 1; i < argc; i++) targv[ta++] = argv[i];
    targv[ta] = NULL;
    gui.last_fd = -1;
    if (shellterm_spawn_argv(&gui.terms, gui.rows, gui.cols,
                             (char *const *)targv) < 0) {
        fprintf(stderr, "yalte-gui: could not start yalte-tui\n");
        shellterm_shutdown(&gui.terms);
        XCloseDisplay(gui.dpy);
        free(targv);
        return 1;
    }
    gui.rows = 0;
    gui.cols = 0;

    while (gui.running) {
        shellterm_pump(&gui.terms);
        shellterm_t *term = shellterm_active(&gui.terms);
        if (term != NULL) {
            if (!term->alive) { gui.running = false; break; }
            if (term->output_seq != gui.last_seq || term->fd != gui.last_fd) {
                gui.last_seq = term->output_seq;
                gui.last_fd = term->fd;
                gui.dirty = true;
            }
        }
        if (++gui.cfg_tick >= 30) {
            gui.cfg_tick = 0;
            config_t nc;
            config_init(&nc);
            config_load(&nc);
            if (nc.gui_font_size != gui.font_size &&
                nc.gui_font_size >= 6 && nc.gui_font_size <= 40) {
                gui.font_size = nc.gui_font_size;
                gui.cw = gui.ch = gui.base_cw = gui.base_ch = 0;
                gui.dirty = true;
            }
        }
        while (XPending(gui.dpy) > 0) {
            XEvent ev;
            XNextEvent(gui.dpy, &ev);
            XFilterEvent(&ev, gui.win);
            process_event(&ev);
        }
        if (gui.dirty) draw_terminal();
        struct pollfd pfd = { .fd = ConnectionNumber(gui.dpy), .events = POLLIN };
        poll(&pfd, 1, 16);
    }
    cairo_surface_destroy(gui.surface);
    if (gui.ic != NULL) XDestroyIC(gui.ic);
    if (gui.im != NULL) XCloseIM(gui.im);
    XCloseDisplay(gui.dpy);
    shellterm_shutdown(&gui.terms);
    free(targv);
    return 0;
}
