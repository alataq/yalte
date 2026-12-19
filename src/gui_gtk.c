#define _GNU_SOURCE
#include "config.h"
#include "input.h"
#include "shellterm.h"

#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifndef GDK_ALT_MASK
#define GDK_ALT_MASK GDK_MOD1_MASK
#endif
#if defined(__GLIBC__)
#include <malloc.h>
#endif

typedef struct {
    GtkApplication *gapp;
    GtkWidget *window;
    GtkWidget *area;
    shellterm_manager_t terms;
    int rows, cols;
    double cw, ch;
    PangoFontDescription *font;
    PangoLayout *layout;
    int font_size;
    guint timer;
    uint64_t last_seq;
    int last_fd;
    double mouse_x, mouse_y;
    GMainLoop *loop;
    bool mouse_down;
    int mouse_button;
    double drag_start_x, drag_start_y;
    bool dragging;
    int cfg_tick;
    bool trimmed;
} GuiTerm;

static GuiTerm gui;
static char *tui_path;
static int orig_argc;
static char **orig_argv;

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

static void measure_font(cairo_t *cr) {
    if (gui.cw > 0 && gui.ch > 0) return;
    if (gui.font == NULL) {
        char desc[32];
        snprintf(desc, sizeof(desc), "Monospace %d",
                 gui.font_size > 0 ? gui.font_size : 11);
        gui.font = pango_font_description_from_string(desc);
    }
    PangoLayout *m = pango_cairo_create_layout(cr);
    pango_layout_set_font_description(m, gui.font);
    pango_layout_set_text(m, "MMMMMMMMMM", -1);
    int w = 0, h = 0;
    pango_layout_get_pixel_size(m, &w, &h);
    gui.cw = w > 0 ? w / 10.0 : 8.0;
    gui.ch = h > 0 ? h + 2 : 16.0;
    g_object_unref(m);
}

static void terminal_draw_common(cairo_t *cr, int width, int height) {
    cairo_set_source_rgb(cr, 0.118, 0.118, 0.180);
    cairo_paint(cr);
    measure_font(cr);
    int rows = (int)(height / gui.ch);
    int cols = (int)(width / gui.cw);
    if (rows < 3) rows = 3;
    if (cols < 10) cols = 10;
    if (rows != gui.rows || cols != gui.cols) {
        gui.rows = rows;
        gui.cols = cols;
        shellterm_resize_active(&gui.terms, rows, cols);
    }
    shellterm_t *term = shellterm_active(&gui.terms);
    if (term == NULL) return;
    if (gui.layout == NULL) gui.layout = pango_cairo_create_layout(cr);
    PangoLayout *layout = gui.layout;
    pango_layout_set_font_description(layout, gui.font);
    int crow = -1, ccol = -1;
    bool cvis = false;
    shellterm_cursor(term, &crow, &ccol, &cvis);
    for (int row = 0; row < rows; row++) {
        const shellterm_cell_t *cells = NULL;
        int count = 0, cur_col = -1, dispw = 0;
        bool has_cur = false;
        if (!shellterm_row_cells(term, row, rows, &cells, &count,
                                 &cur_col, &has_cur, &dispw) || cells == NULL) {
            continue;
        }
        double y = row * gui.ch;
        int i = 0;
        while (i < count && i < cols) {
            if (cells[i].cp == 0) { i++; continue; }
            uint32_t fg = cells[i].fg, bg = cells[i].bg;
            uint16_t flags = cells[i].flags;
            int start = i;
            GString *run = g_string_new("");
            while (i < count && i < cols && cells[i].cp != 0 &&
                   cells[i].fg == fg && cells[i].bg == bg &&
                   cells[i].flags == flags) {
                g_string_append_unichar(run, cells[i].cp);
                i++;
            }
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
            pango_layout_set_text(layout, run->str, (int)run->len);
            if (flags & (SHELLTERM_BOLD | SHELLTERM_UNDERLINE | SHELLTERM_STRIKE)) {
                PangoAttrList *attrs = pango_attr_list_new();
                if (flags & SHELLTERM_BOLD)
                    pango_attr_list_insert(attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
                if (flags & SHELLTERM_UNDERLINE)
                    pango_attr_list_insert(attrs, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
                if (flags & SHELLTERM_STRIKE)
                    pango_attr_list_insert(attrs, pango_attr_strikethrough_new(TRUE));
                pango_layout_set_attributes(layout, attrs);
                pango_attr_list_unref(attrs);
            } else {
                pango_layout_set_attributes(layout, NULL);
            }
            pango_cairo_update_layout(cr, layout);
            cairo_move_to(cr, start * gui.cw, y);
            pango_cairo_show_layout(cr, layout);
            g_string_free(run, TRUE);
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
}

#if GTK_MAJOR_VERSION >= 4
static void terminal_draw(GtkDrawingArea *area, cairo_t *cr, int width,
                          int height, gpointer data) {
    (void)area; (void)data;
    terminal_draw_common(cr, width, height);
}
#else
static gboolean terminal_draw_gtk3(GtkWidget *widget, cairo_t *cr,
                                   gpointer data) {
    (void)data;
    terminal_draw_common(cr, gtk_widget_get_allocated_width(widget),
                         gtk_widget_get_allocated_height(widget));
    return TRUE;
}
#endif

static void send_bytes(const char *s, size_t n) {
    shellterm_t *t = shellterm_active(&gui.terms);
    if (t != NULL) shellterm_send(t, s, n);
}

static bool send_named_key(guint keyval, guint state) {
    const char *seq = NULL;
    char buf[32];
    bool ctrl = (state & GDK_CONTROL_MASK) != 0;
    bool shift = (state & GDK_SHIFT_MASK) != 0;
    bool alt = (state & GDK_ALT_MASK) != 0;
    int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    switch (keyval) {
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: seq = "\r"; break;
        case GDK_KEY_Escape: seq = "\x1b"; break;
        case GDK_KEY_BackSpace: seq = "\x7f"; break;
        case GDK_KEY_Tab: seq = "\t"; break;
        case GDK_KEY_ISO_Left_Tab: seq = "\x1b[Z"; break;
        case GDK_KEY_Up: case GDK_KEY_KP_Up:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dA", mod); else snprintf(buf, sizeof(buf), "\x1b[A");
            seq = buf; break;
        case GDK_KEY_Down: case GDK_KEY_KP_Down:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dB", mod); else snprintf(buf, sizeof(buf), "\x1b[B");
            seq = buf; break;
        case GDK_KEY_Right: case GDK_KEY_KP_Right:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dC", mod); else snprintf(buf, sizeof(buf), "\x1b[C");
            seq = buf; break;
        case GDK_KEY_Left: case GDK_KEY_KP_Left:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dD", mod); else snprintf(buf, sizeof(buf), "\x1b[D");
            seq = buf; break;
        case GDK_KEY_Home: case GDK_KEY_KP_Home:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dH", mod); else snprintf(buf, sizeof(buf), "\x1b[H");
            seq = buf; break;
        case GDK_KEY_End: case GDK_KEY_KP_End:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[1;%dF", mod); else snprintf(buf, sizeof(buf), "\x1b[F");
            seq = buf; break;
        case GDK_KEY_Delete: case GDK_KEY_KP_Delete:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[3;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[3~");
            seq = buf; break;
        case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[5;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[5~");
            seq = buf; break;
        case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down:
            if (mod > 1) snprintf(buf, sizeof(buf), "\x1b[6;%d~", mod); else snprintf(buf, sizeof(buf), "\x1b[6~");
            seq = buf; break;
        case GDK_KEY_F1: case GDK_KEY_F2: case GDK_KEY_F3: case GDK_KEY_F4: {
            static const char *const fss3[] = { "\x1bOP", "\x1bOQ", "\x1bOR", "\x1bOS" };
            seq = fss3[keyval - GDK_KEY_F1]; break;
        }
        case GDK_KEY_F5: case GDK_KEY_F6: case GDK_KEY_F7: case GDK_KEY_F8:
        case GDK_KEY_F9: case GDK_KEY_F10: case GDK_KEY_F11: case GDK_KEY_F12: {
            static const int codes[] = { 15, 17, 18, 19, 20, 21, 23, 24 };
            snprintf(buf, sizeof(buf), "\x1b[%d~", codes[keyval - GDK_KEY_F5]);
            seq = buf; break;
        }
        default: return false;
    }
    send_bytes(seq, strlen(seq));
    return true;
}

static bool terminal_handle_key(guint keyval, guint state) {
    if (send_named_key(keyval, state)) return true;
    bool ctrl = (state & GDK_CONTROL_MASK) != 0;
    bool alt = (state & GDK_ALT_MASK) != 0;
    gunichar uc = gdk_keyval_to_unicode(keyval);
    if (ctrl && (state & GDK_SHIFT_MASK) &&
        (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) {
        send_bytes("\x1b[122;6u", 9);
        return true;
    }
    if (ctrl && !alt) {
        if ((keyval >= GDK_KEY_a && keyval <= GDK_KEY_z) ||
            (keyval >= GDK_KEY_A && keyval <= GDK_KEY_Z)) {
            char c = (char)(g_ascii_tolower((int)keyval) - 'a' + 1);
            send_bytes(&c, 1);
            return true;
        }
        if (keyval == GDK_KEY_space) { char z = 0; send_bytes(&z, 1); return true; }
        if (keyval == GDK_KEY_BackSpace) { char c = 0x17; send_bytes(&c, 1); return true; }
        if (keyval == GDK_KEY_Delete) { send_bytes("\x1b[3;5~", 6); return true; }
        if (uc == 0) return true;
    }
    if (uc == 0) return false;
    char utf[8];
    int len = g_unichar_to_utf8(uc, utf);
    if (alt) send_bytes("\x1b", 1);
    send_bytes(utf, (size_t)len);
    return true;
}

#if GTK_MAJOR_VERSION >= 4
static gboolean terminal_key(GtkEventControllerKey *ctl, guint keyval,
                             guint keycode, GdkModifierType state,
                             gpointer data) {
    (void)ctl; (void)keycode; (void)data;
    return terminal_handle_key(keyval, state) ? TRUE : FALSE;
}
#else
static gboolean terminal_key_gtk3(GtkWidget *widget, GdkEventKey *event,
                                  gpointer data) {
    (void)widget; (void)data;
    return terminal_handle_key(event->keyval, event->state) ? TRUE : FALSE;
}
#endif

static void send_mouse(int button, int col, int row, bool release) {
    char seq[64];
    int x = (int)(col / gui.cw) + 1;
    int y = (int)(row / gui.ch) + 1;
    if (x < 1) x = 1;
    if (y < 1) y = 1;
    snprintf(seq, sizeof(seq), "\x1b[<%d;%d;%d%c", button, x, y,
             release ? 'm' : 'M');
    send_bytes(seq, strlen(seq));
}

static void terminal_mouse_press(double x, double y, guint button) {
    gui.mouse_x = x;
    gui.mouse_y = y;
    int code = button == 3 ? 2 : button == 2 ? 1 : 0;
    gui.mouse_button = code;
    gui.mouse_down = true;
    send_mouse(code, (int)x, (int)y, false);
    if (gtk_widget_get_realized(gui.area)) gtk_widget_grab_focus(gui.area);
}

static void terminal_mouse_release(double x, double y) {
    gui.mouse_x = x;
    gui.mouse_y = y;
    if (gui.mouse_down) {
        send_mouse(gui.mouse_button, (int)x, (int)y, true);
        gui.mouse_down = false;
    }
}

static void terminal_mouse_motion(double x, double y, GdkModifierType state) {
    gui.mouse_x = x;
    gui.mouse_y = y;
    if (gui.mouse_down &&
        (state & (GDK_BUTTON1_MASK | GDK_BUTTON2_MASK | GDK_BUTTON3_MASK))) {
        send_mouse(gui.mouse_button + 32, (int)x, (int)y, false);
    }
}

static void terminal_do_scroll(double dy) {
    if (dy == 0) return;
    send_mouse(dy < 0 ? 64 : 65, (int)gui.mouse_x, (int)gui.mouse_y, false);
}

#if GTK_MAJOR_VERSION >= 4
static gboolean terminal_legacy_event(GtkEventControllerLegacy *ctl,
                                       GdkEvent *event, gpointer data) {
    (void)ctl; (void)data;
    double x = 0, y = 0;
    gdk_event_get_position(event, &x, &y);
    GdkEventType type = gdk_event_get_event_type(event);
    if (type == GDK_BUTTON_PRESS) {
        terminal_mouse_press(x, y, gdk_button_event_get_button(event));
        return TRUE;
    }
    if (type == GDK_BUTTON_RELEASE) {
        terminal_mouse_release(x, y);
        return TRUE;
    }
    if (type == GDK_MOTION_NOTIFY) {
        terminal_mouse_motion(x, y, gdk_event_get_modifier_state(event));
        return TRUE;
    }
    return FALSE;
}

static void terminal_scroll(GtkEventControllerScroll *ctl, double dx, double dy,
                            gpointer data) {
    (void)ctl; (void)dx; (void)data;
    terminal_do_scroll(dy);
}

static void terminal_motion(GtkEventControllerMotion *ctl, double x, double y,
                            gpointer data) {
    (void)ctl; (void)data;
    gui.mouse_x = x;
    gui.mouse_y = y;
}
#else
static gboolean terminal_button_press_gtk3(GtkWidget *w, GdkEventButton *ev,
                                           gpointer data) {
    (void)w; (void)data;
    terminal_mouse_press(ev->x, ev->y, ev->button);
    return TRUE;
}
static gboolean terminal_button_release_gtk3(GtkWidget *w, GdkEventButton *ev,
                                             gpointer data) {
    (void)w; (void)data;
    terminal_mouse_release(ev->x, ev->y);
    return TRUE;
}
static gboolean terminal_motion_gtk3(GtkWidget *w, GdkEventMotion *ev,
                                     gpointer data) {
    (void)w; (void)data;
    terminal_mouse_motion(ev->x, ev->y, ev->state);
    return TRUE;
}
static gboolean terminal_scroll_gtk3(GtkWidget *w, GdkEventScroll *ev,
                                     gpointer data) {
    (void)w; (void)data;
    if (ev->direction == GDK_SCROLL_UP) terminal_do_scroll(-1);
    else if (ev->direction == GDK_SCROLL_DOWN) terminal_do_scroll(1);
    else if (ev->direction == GDK_SCROLL_SMOOTH)
        terminal_do_scroll(ev->delta_y);
    return TRUE;
}
#endif

static gboolean terminal_tick(gpointer data) {
    (void)data;
    if (!gui.trimmed && gui.cfg_tick >= 120) {
#if defined(__GLIBC__)
        malloc_trim(0);
#endif
        gui.trimmed = true;
    }
    if (++gui.cfg_tick >= 30) {
        gui.cfg_tick = 0;
        config_t ncfg;
        config_init(&ncfg);
        config_load(&ncfg);
        if (ncfg.gui_font_size != gui.font_size && ncfg.gui_font_size >= 6 &&
            ncfg.gui_font_size <= 40) {
            gui.font_size = ncfg.gui_font_size;
            if (gui.font != NULL) {
                pango_font_description_free(gui.font);
                gui.font = NULL;
            }
            gui.cw = 0;
            gui.ch = 0;
            gtk_widget_queue_draw(gui.area);
        }
    }
    shellterm_pump(&gui.terms);
    shellterm_t *term = shellterm_active(&gui.terms);
    if (term == NULL) return G_SOURCE_CONTINUE;
    if (!term->alive) {
        if (gui.window != NULL) {
#if GTK_MAJOR_VERSION >= 4
            gtk_window_destroy(GTK_WINDOW(gui.window));
#else
            gtk_widget_destroy(gui.window);
#endif
        }
        return G_SOURCE_REMOVE;
    }
    if (term->output_seq != gui.last_seq || term->fd != gui.last_fd) {
        gui.last_seq = term->output_seq;
        gui.last_fd = term->fd;
        gtk_widget_queue_draw(gui.area);
    }
    return G_SOURCE_CONTINUE;
}

#if GTK_MAJOR_VERSION >= 4
static void terminal_resize(GtkDrawingArea *area, int width, int height,
                            gpointer data) {
    (void)area; (void)width; (void)height; (void)data;
    gtk_widget_queue_draw(gui.area);
}
#else
static void terminal_resize_gtk3(GtkWidget *widget, GdkRectangle *alloc,
                                 gpointer data) {
    (void)widget; (void)alloc; (void)data;
    gtk_widget_queue_draw(gui.area);
}
#endif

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

static void on_area_realize(GtkWidget *w, gpointer data) {
    (void)data;
    if (gtk_widget_get_realized(w)) gtk_widget_grab_focus(w);
}

static void on_window_destroy(GtkWidget *w, gpointer data) {
    (void)w; (void)data;
    if (gui.loop != NULL) g_main_loop_quit(gui.loop);
}

static void build_gui(void) {
#if GTK_MAJOR_VERSION >= 4
    gui.window = gtk_window_new();
#else
    gui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
#endif
    gtk_window_set_title(GTK_WINDOW(gui.window), "YALTE");
    gtk_window_set_default_size(GTK_WINDOW(gui.window), 1120, 760);
    gui.area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(gui.area, TRUE);
    gtk_widget_set_vexpand(gui.area, TRUE);
    gtk_widget_set_can_focus(gui.area, TRUE);
#if GTK_MAJOR_VERSION >= 4
    gtk_widget_set_focusable(gui.area, TRUE);
    gtk_window_set_child(GTK_WINDOW(gui.window), gui.area);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(gui.area), terminal_draw, NULL, NULL);
    g_signal_connect(gui.area, "resize", G_CALLBACK(terminal_resize), NULL);
    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(terminal_key), NULL);
    gtk_widget_add_controller(gui.area, key);
    GtkEventController *legacy = gtk_event_controller_legacy_new();
    g_signal_connect(legacy, "event", G_CALLBACK(terminal_legacy_event), NULL);
    gtk_widget_add_controller(gui.area, legacy);
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(terminal_scroll), NULL);
    gtk_widget_add_controller(gui.area, scroll);
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(terminal_motion), NULL);
    gtk_widget_add_controller(gui.area, motion);
#else
    gtk_container_add(GTK_CONTAINER(gui.window), gui.area);
    gtk_widget_add_events(gui.area,
        GDK_KEY_PRESS_MASK | GDK_BUTTON_PRESS_MASK |
        GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
        GDK_BUTTON1_MOTION_MASK | GDK_BUTTON2_MOTION_MASK |
        GDK_BUTTON3_MOTION_MASK | GDK_SCROLL_MASK);
    g_signal_connect(gui.area, "draw", G_CALLBACK(terminal_draw_gtk3), NULL);
    g_signal_connect(gui.area, "size-allocate", G_CALLBACK(terminal_resize_gtk3), NULL);
    g_signal_connect(gui.area, "key-press-event", G_CALLBACK(terminal_key_gtk3), NULL);
    g_signal_connect(gui.area, "button-press-event", G_CALLBACK(terminal_button_press_gtk3), NULL);
    g_signal_connect(gui.area, "button-release-event", G_CALLBACK(terminal_button_release_gtk3), NULL);
    g_signal_connect(gui.area, "motion-notify-event", G_CALLBACK(terminal_motion_gtk3), NULL);
    g_signal_connect(gui.area, "scroll-event", G_CALLBACK(terminal_scroll_gtk3), NULL);
#endif

    shellterm_init(&gui.terms);
    gui.rows = 30;
    gui.cols = 100;
    GPtrArray *args = g_ptr_array_new();
    g_ptr_array_add(args, tui_path);
    for (int i = 1; i < orig_argc; i++) g_ptr_array_add(args, orig_argv[i]);
    g_ptr_array_add(args, NULL);
    gui.last_fd = -1;
    if (shellterm_spawn_argv(&gui.terms, gui.rows, gui.cols,
                             (char *const *)args->pdata) < 0) {
        g_ptr_array_free(args, TRUE);
#if GTK_MAJOR_VERSION >= 4
        gtk_window_destroy(GTK_WINDOW(gui.window));
#else
        gtk_widget_destroy(gui.window);
#endif
        return;
    }
    g_ptr_array_free(args, TRUE);
    gui.timer = g_timeout_add(16, terminal_tick, NULL);
    g_signal_connect(gui.window, "destroy", G_CALLBACK(on_window_destroy), NULL);
    g_signal_connect(gui.area, "realize", G_CALLBACK(on_area_realize), NULL);
#if GTK_MAJOR_VERSION < 4
    gtk_widget_show_all(gui.window);
#endif
    gtk_window_present(GTK_WINDOW(gui.window));
    if (gtk_widget_get_realized(gui.area)) gtk_widget_grab_focus(gui.area);
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-v") == 0) {
            printf("yalte-gui 0.5 (GTK %d.%d.%d, TUI host)\n",
                   gtk_get_major_version(), gtk_get_minor_version(),
                   gtk_get_micro_version());
            return 0;
        }
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: yalte-gui [yalte-tui options/files...]\n"
                   "GTK window hosting the full YALTE TUI engine.\n");
            return 0;
        }
    }
#if defined(__GLIBC__)
    mallopt(M_ARENA_MAX, 1);
    mallopt(M_TRIM_THRESHOLD, 128 * 1024);
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
#endif
    g_setenv("MALLOC_ARENA_MAX", "1", FALSE);
    g_setenv("GSK_RENDERER", "cairo", FALSE);
    g_setenv("GTK_A11Y", "none", FALSE);
    g_setenv("NO_AT_BRIDGE", "1", FALSE);
    g_setenv("GSETTINGS_BACKEND", "memory", FALSE);
    g_setenv("GTK_IM_MODULE", "simple", FALSE);
    g_setenv("GTK_CSD", "0", FALSE);
    g_setenv("G_SLICE", "always-malloc", FALSE);
    if (getenv("GDK_BACKEND") == NULL) {
        const char *wayland = getenv("WAYLAND_DISPLAY");
        if (wayland != NULL && *wayland != '\0') g_setenv("GDK_BACKEND", "wayland", FALSE);
        else if (getenv("DISPLAY") != NULL) g_setenv("GDK_BACKEND", "x11", FALSE);
    }
#if GTK_MAJOR_VERSION >= 4
    if (!gtk_init_check()) {
        fprintf(stderr, "yalte-gui: cannot open display; use yalte-tui\n");
        return 1;
    }
#else
    if (!gtk_init_check(&argc, &argv)) {
        fprintf(stderr, "yalte-gui: cannot open display; use yalte-tui\n");
        return 1;
    }
#endif
    if (gtk_settings_get_default() != NULL) {
        g_object_set(gtk_settings_get_default(), "gtk-enable-animations",
                     FALSE, NULL);
    }
    orig_argc = argc;
    orig_argv = argv;
    config_t cfg;
    config_init(&cfg);
    config_load(&cfg);
    gui.font_size = cfg.gui_font_size;
    tui_path = find_tui();
    build_gui();
    if (gui.window != NULL) {
        gui.loop = g_main_loop_new(NULL, FALSE);
        if (gui.loop != NULL) {
            g_main_loop_run(gui.loop);
            g_main_loop_unref(gui.loop);
            gui.loop = NULL;
        }
    }
    if (gui.timer) g_source_remove(gui.timer);
    shellterm_shutdown(&gui.terms);
    if (gui.layout) g_object_unref(gui.layout);
    if (gui.font) pango_font_description_free(gui.font);
    if (tui_path) free(tui_path);
    return 0;
}
