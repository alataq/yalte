#define _POSIX_C_SOURCE 200809L

#include "render.h"
#include "highlight.h"
#include "menu.h"
#include "settings.h"
#include "syntax.h"
#include "terminal.h"
#include "wrap.h"
#include "locale.h"

#include <ctype.h>
#include <string.h>

static const char *L(const char *key, const char *fallback) {
    return locale_tr(key, fallback);
}

static int utf8_display_width(const char *s) {
    int w = 0;
    for (const unsigned char *p = (const unsigned char *)(s ? s : "");
         *p != '\0'; p++) {
        if ((*p & 0xc0) != 0x80) w++;
    }
    return w;
}

static bool name_ends_ci(const char *name, const char *ext) {
    if (name == NULL || ext == NULL) return false;
    size_t nl = strlen(name), el = strlen(ext);
    if (nl < el) return false;
    for (size_t i = 0; i < el; i++) {
        if (tolower((unsigned char)name[nl - el + i]) !=
            tolower((unsigned char)ext[i])) return false;
    }
    return true;
}

static const char *nerd_file_icon(const char *name) {
    if (name == NULL) return "\uf15b";
    if (name_ends_ci(name, ".c") || name_ends_ci(name, ".h")) return "\ue61e";
    if (name_ends_ci(name, ".cpp") || name_ends_ci(name, ".cc") ||
        name_ends_ci(name, ".cxx") || name_ends_ci(name, ".hpp")) return "\ue61d";
    if (name_ends_ci(name, ".py")) return "\ue73c";
    if (name_ends_ci(name, ".js") || name_ends_ci(name, ".mjs") ||
        name_ends_ci(name, ".cjs") || name_ends_ci(name, ".jsx")) return "\ue74e";
    if (name_ends_ci(name, ".ts") || name_ends_ci(name, ".tsx")) return "\ue628";
    if (name_ends_ci(name, ".rs")) return "\ue7a8";
    if (name_ends_ci(name, ".go")) return "\ue626";
    if (name_ends_ci(name, ".java")) return "\ue738";
    if (name_ends_ci(name, ".rb")) return "\ue739";
    if (name_ends_ci(name, ".php")) return "\ue73d";
    if (name_ends_ci(name, ".lua")) return "\ue620";
    if (name_ends_ci(name, ".html") || name_ends_ci(name, ".htm")) return "\ue736";
    if (name_ends_ci(name, ".css") || name_ends_ci(name, ".scss")) return "\ue749";
    if (name_ends_ci(name, ".json")) return "\ue60b";
    if (name_ends_ci(name, ".md") || name_ends_ci(name, ".markdown")) return "\ue73e";
    if (name_ends_ci(name, ".sh") || name_ends_ci(name, ".bash") ||
        name_ends_ci(name, ".zsh") || name_ends_ci(name, ".fish")) return "\uf489";
    if (name_ends_ci(name, ".yml") || name_ends_ci(name, ".yaml") ||
        name_ends_ci(name, ".toml") || name_ends_ci(name, ".ini")) return "\ue615";
    if (name_ends_ci(name, ".txt")) return "\uf15c";
    if (name_ends_ci(name, ".pdf")) return "\uf1c1";
    if (name_ends_ci(name, ".png") || name_ends_ci(name, ".jpg") ||
        name_ends_ci(name, ".jpeg") || name_ends_ci(name, ".svg") ||
        name_ends_ci(name, ".gif")) return "\uf1c5";
    if (strcmp(name, "Makefile") == 0 || strcmp(name, "makefile") == 0 ||
        name_ends_ci(name, ".mk")) return "\ue673";
    if (strcmp(name, ".gitignore") == 0 || strcmp(name, ".gitattributes") == 0)
        return "\ue702";
    return "\uf15b";
}

static const char *nerd_doc_icon(const document_t *doc) {
    if (doc == NULL) return "\uf15b";
    if (doc->path == NULL) return "\uf15b";
    return nerd_file_icon(doc->path);
}
#include <stdint.h>

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------- theme ---------- */

typedef enum {
    TC_BAR_BG,
    TC_STATUS_BG,
    TC_BAR_FG,
    TC_ACCENT,
    TC_PATH,
    TC_MODIFIED,
    TC_OK,
    TC_ERROR,
    TC_DIM,
    TC_CURRENT_BG,
    TC_GUTTER_CURRENT,
    TC_MATCH_BG,
    TC_MATCH_FG,
    TC_MATCH_OTHER_BG,
    TC_MATCH_OTHER_FG,
    TC_SELECTION_BG,
    TC_SELECTION_FG,
    TC_BRACKET_BG,
    TC_BRACKET_FG,
    TC_SYNTAX_KEYWORD,
    TC_SYNTAX_STRING,
    TC_SYNTAX_COMMENT,
    TC_SYNTAX_NUMBER,
    TC_SYNTAX_TYPE,
    TC_SYNTAX_FUNCTION,
    TC_SYNTAX_VARIABLE,
    TC_SYNTAX_BRACKET_1,
    TC_SYNTAX_BRACKET_2,
    TC_SYNTAX_BRACKET_3,
    TC_PROMPT_FG,
    TC_MODE_INSERT_BG,
    TC_MODE_INSERT_FG,
    TC_MODE_NORMAL_BG,
    TC_MODE_NORMAL_FG,
    TC_MODE_CMD_BG,
    TC_MODE_CMD_FG,
    TC_COUNT,
} theme_color_t;

typedef struct {
    int c256;
    int basic_fg;
    int basic_bg;
} color_def_t;

static const color_def_t DEFAULT_PALETTE[TC_COUNT] = {
    [TC_BAR_BG]         = { 235, -1, 40 },
    [TC_STATUS_BG]      = { 237, -1, 40 },
    [TC_BAR_FG]         = { 252, 37, -1 },
    [TC_ACCENT]         = { 75,  36, -1 },
    [TC_PATH]           = { 252, 37, -1 },
    [TC_MODIFIED]       = { 203, 31, -1 },
    [TC_OK]             = { 114, 32, -1 },
    [TC_ERROR]          = { 203, 31, -1 },
    [TC_DIM]            = { 241, 90, -1 },
    [TC_CURRENT_BG]     = { 236, -1, 40 },
    [TC_GUTTER_CURRENT] = { 250, 37, -1 },
    [TC_MATCH_BG]       = { 58,  -1, 43 },
    [TC_MATCH_FG]       = { 229, 30, -1 },
    [TC_MATCH_OTHER_BG] = { 24,  -1, 44 },
    [TC_MATCH_OTHER_FG] = { 252, 37, -1 },
    [TC_SELECTION_BG]   = { 61,  -1, 44 },
    [TC_SELECTION_FG]   = { 231, 30, -1 },
    [TC_BRACKET_BG]     = { 240, -1, 44 },
    [TC_BRACKET_FG]     = { 231, 97, -1 },
    [TC_SYNTAX_KEYWORD] = { 81,  36, -1 },
    [TC_SYNTAX_STRING]  = { 114, 32, -1 },
    [TC_SYNTAX_COMMENT] = { 241, 90, -1 },
    [TC_SYNTAX_NUMBER]  = { 221, 33, -1 },
    [TC_SYNTAX_TYPE]    = { 73,  36, -1 },
    [TC_SYNTAX_FUNCTION]= { 75,  36, -1 },
    [TC_SYNTAX_VARIABLE]= { 252, 37, -1 },
    [TC_SYNTAX_BRACKET_1]={ 215, 33, -1 },
    [TC_SYNTAX_BRACKET_2]={ 141, 35, -1 },
    [TC_SYNTAX_BRACKET_3]={ 80,  36, -1 },
    [TC_PROMPT_FG]      = { 252, 37, -1 },
    [TC_MODE_INSERT_BG] = { 114, -1, 42 },
    [TC_MODE_INSERT_FG] = { 235, 30, -1 },
    [TC_MODE_NORMAL_BG] = { 75,  -1, 44 },
    [TC_MODE_NORMAL_FG] = { 235, 30, -1 },
    [TC_MODE_CMD_BG]    = { 214, -1, 43 },
    [TC_MODE_CMD_FG]    = { 235, 30, -1 },
};

static color_def_t active_theme[TC_COUNT];
static int applied_theme_id = -1;
static int applied_colors_id = -1;
static bool use_color = false;
static bool use_256 = false;
static bool use_truecolor = false;

static void xterm_rgb(int index, int *r, int *g, int *b) {
    static const int BASE[16][3] = {
        {0,0,0},{205,0,0},{0,205,0},{205,205,0},
        {0,0,238},{205,0,205},{0,205,205},{229,229,229},
        {127,127,127},{255,0,0},{0,255,0},{255,255,0},
        {92,92,255},{255,0,255},{0,255,255},{255,255,255},
    };
    if (index < 0) index = 0;
    if (index < 16) {
        *r = BASE[index][0]; *g = BASE[index][1]; *b = BASE[index][2];
    } else if (index < 232) {
        int n = index - 16;
        int vals[6] = {0, 95, 135, 175, 215, 255};
        *r = vals[n / 36]; *g = vals[(n / 6) % 6]; *b = vals[n % 6];
    } else {
        int v = 8 + (index - 232) * 10;
        *r = v; *g = v; *b = v;
    }
}

static void build_theme(theme_t theme) {
    memcpy(active_theme, DEFAULT_PALETTE, sizeof(active_theme));
#define C(idx, value) active_theme[idx].c256 = (value)
    switch (theme) {
        case THEME_MIDNIGHT:
            C(TC_BAR_BG, 17);
            C(TC_STATUS_BG, 18);
            C(TC_BAR_FG, 153);
            C(TC_ACCENT, 117);
            C(TC_PATH, 189);
            C(TC_MODIFIED, 210);
            C(TC_OK, 114);
            C(TC_ERROR, 203);
            C(TC_DIM, 60);
            C(TC_CURRENT_BG, 24);
            C(TC_GUTTER_CURRENT, 153);
            C(TC_MATCH_BG, 25);
            C(TC_MATCH_FG, 229);
            C(TC_PROMPT_FG, 189);
            C(TC_MODE_INSERT_BG, 81);
            C(TC_MODE_NORMAL_BG, 69);
            C(TC_MODE_CMD_BG, 220);
            break;
        case THEME_FOREST:
            C(TC_BAR_BG, 22);
            C(TC_STATUS_BG, 22);
            C(TC_BAR_FG, 151);
            C(TC_ACCENT, 150);
            C(TC_PATH, 151);
            C(TC_MODIFIED, 216);
            C(TC_OK, 150);
            C(TC_ERROR, 203);
            C(TC_DIM, 65);
            C(TC_CURRENT_BG, 28);
            C(TC_GUTTER_CURRENT, 151);
            C(TC_MATCH_BG, 58);
            C(TC_MATCH_FG, 229);
            C(TC_PROMPT_FG, 151);
            C(TC_MODE_INSERT_BG, 114);
            C(TC_MODE_NORMAL_BG, 108);
            C(TC_MODE_CMD_BG, 214);
            break;
        case THEME_AMBER:
            C(TC_BAR_BG, 235);
            C(TC_STATUS_BG, 236);
            C(TC_BAR_FG, 223);
            C(TC_ACCENT, 214);
            C(TC_PATH, 223);
            C(TC_MODIFIED, 203);
            C(TC_OK, 150);
            C(TC_ERROR, 203);
            C(TC_DIM, 137);
            C(TC_CURRENT_BG, 237);
            C(TC_GUTTER_CURRENT, 223);
            C(TC_MATCH_BG, 94);
            C(TC_MATCH_FG, 230);
            C(TC_PROMPT_FG, 223);
            C(TC_MODE_INSERT_BG, 143);
            C(TC_MODE_NORMAL_BG, 130);
            C(TC_MODE_CMD_BG, 214);
            break;
        case THEME_OCEAN:
            C(TC_BAR_BG, 17); C(TC_STATUS_BG, 18); C(TC_BAR_FG, 153);
            C(TC_ACCENT, 51); C(TC_PATH, 117); C(TC_MODIFIED, 215);
            C(TC_OK, 79); C(TC_ERROR, 203); C(TC_DIM, 67);
            C(TC_CURRENT_BG, 24); C(TC_GUTTER_CURRENT, 153);
            C(TC_MATCH_BG, 25); C(TC_MATCH_FG, 229);
            C(TC_PROMPT_FG, 117); C(TC_MODE_INSERT_BG, 79);
            C(TC_MODE_NORMAL_BG, 33); C(TC_MODE_CMD_BG, 220);
            break;
        case THEME_SUNSET:
            C(TC_BAR_BG, 235); C(TC_STATUS_BG, 236); C(TC_BAR_FG, 223);
            C(TC_ACCENT, 209); C(TC_PATH, 216); C(TC_MODIFIED, 203);
            C(TC_OK, 114); C(TC_ERROR, 196); C(TC_DIM, 131);
            C(TC_CURRENT_BG, 237); C(TC_GUTTER_CURRENT, 223);
            C(TC_MATCH_BG, 95); C(TC_MATCH_FG, 230);
            C(TC_PROMPT_FG, 216); C(TC_MODE_INSERT_BG, 173);
            C(TC_MODE_NORMAL_BG, 131); C(TC_MODE_CMD_BG, 214);
            break;
        case THEME_MONO:
        case THEME_DEFAULT:
        default:
            break;
    }
#undef C
}

static void theme_apply(theme_t theme, color_mode_t mode) {
    int tid = (int)theme;
    int cid = (int)mode;
    if (tid == applied_theme_id && cid == applied_colors_id) {
        return;
    }
    applied_theme_id = tid;
    applied_colors_id = cid;
    build_theme(theme);
    use_truecolor = false;

    if (mode == COLOR_OFF || theme == THEME_MONO) {
        use_color = false;
        return;
    }
    if (mode == COLOR_TRUECOLOR) {
        use_color = true;
        use_truecolor = true;
        use_256 = false;
        return;
    }
    if (mode == COLOR_256) {
        use_color = true;
        use_256 = true;
        return;
    }
    if (mode == COLOR_16) {
        use_color = true;
        use_256 = false;
        return;
    }

    const char *no_color = getenv("NO_COLOR");
    const char *term = getenv("TERM");
    const char *colorterm = getenv("COLORTERM");
    if (no_color != NULL || !isatty(STDOUT_FILENO) ||
        (term != NULL && strcmp(term, "dumb") == 0)) {
        use_color = false;
        return;
    }
    use_color = true;
    use_256 = false;
    if (term != NULL &&
        (strstr(term, "truecolor") != NULL ||
         strstr(term, "direct") != NULL)) {
        use_truecolor = true;
        return;
    }
    if (term != NULL &&
        (strstr(term, "256color") != NULL ||
         strstr(term, "truecolor") != NULL ||
         strstr(term, "direct") != NULL)) {
        use_256 = true;
    }
    if (colorterm != NULL && colorterm[0] != '\0') {
        use_256 = true;
    }
}

/* ---------- string builder ---------- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} sb_t;

static void sb_init(sb_t *sb) {
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static void sb_clear(sb_t *sb) {
    sb->len = 0;
    if (sb->data != NULL) {
        sb->data[0] = '\0';
    }
}

static void sb_free(sb_t *sb) {
    free(sb->data);
    sb_init(sb);
}

static bool sb_reserve(sb_t *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) {
        return true;
    }
    size_t new_cap = sb->cap == 0 ? 1024 : sb->cap;
    while (new_cap < sb->len + extra + 1) {
        new_cap *= 2;
    }
    char *data = realloc(sb->data, new_cap);
    if (data == NULL) {
        return false;
    }
    sb->data = data;
    sb->cap = new_cap;
    return true;
}

static void sb_putc(sb_t *sb, char c) {
    if (sb_reserve(sb, 1)) {
        sb->data[sb->len++] = c;
        sb->data[sb->len] = '\0';
    }
}

static void sb_append(sb_t *sb, const char *s, size_t n) {
    if (n == 0) {
        return;
    }
    if (sb_reserve(sb, n)) {
        memcpy(sb->data + sb->len, s, n);
        sb->len += n;
        sb->data[sb->len] = '\0';
    }
}

static void sb_puts(sb_t *sb, const char *s) {
    sb_append(sb, s, strlen(s));
}

static void sb_spaces(sb_t *sb, int n) {
    for (int i = 0; i < n; i++) {
        sb_putc(sb, ' ');
    }
}

static void sb_printf(sb_t *sb, const char *fmt, ...) {
    char small[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    if ((size_t)n < sizeof(small)) {
        sb_append(sb, small, (size_t)n);
        return;
    }
    char *big = malloc((size_t)n + 1);
    if (big != NULL) {
        va_start(ap, fmt);
        vsnprintf(big, (size_t)n + 1, fmt, ap);
        va_end(ap);
        sb_append(sb, big, (size_t)n);
        free(big);
    }
}

/* ---------- colors ---------- */

static void append_fg(sb_t *sb, theme_color_t color) {
    if (!use_color) {
        return;
    }
    if (use_truecolor) {
        int r, g, b;
        xterm_rgb(active_theme[color].c256, &r, &g, &b);
        sb_printf(sb, "\x1b[38;2;%d;%d;%dm", r, g, b);
    } else if (use_256) {
        sb_printf(sb, "\x1b[38;5;%dm", active_theme[color].c256);
    } else if (active_theme[color].basic_fg >= 0) {
        sb_printf(sb, "\x1b[%dm", active_theme[color].basic_fg);
    }
}

static void append_bg(sb_t *sb, theme_color_t color) {
    if (!use_color) {
        return;
    }
    if (use_truecolor) {
        int r, g, b;
        xterm_rgb(active_theme[color].c256, &r, &g, &b);
        sb_printf(sb, "\x1b[48;2;%d;%d;%dm", r, g, b);
    } else if (use_256) {
        sb_printf(sb, "\x1b[48;5;%dm", active_theme[color].c256);
    } else if (active_theme[color].basic_bg >= 0) {
        sb_printf(sb, "\x1b[%dm", active_theme[color].basic_bg);
    }
}

static void append_fg_default(sb_t *sb) {
    if (use_color) {
        sb_puts(sb, "\x1b[39m");
    }
}

static void append_bg_default(sb_t *sb) {
    if (use_color) {
        sb_puts(sb, "\x1b[49m");
    }
}

static void append_bold(sb_t *sb) {
    if (use_color) {
        sb_puts(sb, "\x1b[1m");
    }
}

static void append_unbold(sb_t *sb) {
    if (use_color) {
        sb_puts(sb, "\x1b[22m");
    }
}

static void apply_highlight_style(sb_t *sb, highlight_kind_t kind,
                                  bool is_current) {
    append_unbold(sb);
    append_fg_default(sb);
    if (is_current) {
        append_bg(sb, TC_CURRENT_BG);
    } else {
        append_bg_default(sb);
    }
    switch (kind) {
        case HL_KIND_SEARCH_CURRENT:
            append_fg(sb, TC_MATCH_FG);
            append_bg(sb, TC_MATCH_BG);
            append_bold(sb);
            break;
        case HL_KIND_SEARCH_OTHER:
            append_fg(sb, TC_MATCH_OTHER_FG);
            append_bg(sb, TC_MATCH_OTHER_BG);
            break;
        case HL_KIND_BRACKET:
            append_fg(sb, TC_BRACKET_FG);
            append_bg(sb, TC_BRACKET_BG);
            append_bold(sb);
            break;
        case HL_KIND_SELECTION:
            append_fg(sb, TC_SELECTION_FG);
            append_bg(sb, TC_SELECTION_BG);
            break;
        case HL_KIND_SYNTAX_KEYWORD:
            append_fg(sb, TC_SYNTAX_KEYWORD);
            append_bold(sb);
            break;
        case HL_KIND_SYNTAX_STRING:
            append_fg(sb, TC_SYNTAX_STRING);
            break;
        case HL_KIND_SYNTAX_COMMENT:
            append_fg(sb, TC_SYNTAX_COMMENT);
            break;
        case HL_KIND_SYNTAX_NUMBER:
            append_fg(sb, TC_SYNTAX_NUMBER);
            break;
        case HL_KIND_SYNTAX_TYPE:
            append_fg(sb, TC_SYNTAX_TYPE);
            break;
        case HL_KIND_SYNTAX_FUNCTION:
            append_fg(sb, TC_SYNTAX_FUNCTION);
            break;
        case HL_KIND_SYNTAX_VARIABLE:
            append_fg(sb, TC_SYNTAX_VARIABLE);
            break;
        case HL_KIND_SYNTAX_BRACKET_1:
            append_fg(sb, TC_SYNTAX_BRACKET_1);
            break;
        case HL_KIND_SYNTAX_BRACKET_2:
            append_fg(sb, TC_SYNTAX_BRACKET_2);
            break;
        case HL_KIND_SYNTAX_BRACKET_3:
            append_fg(sb, TC_SYNTAX_BRACKET_3);
            break;
        case HL_KIND_NONE:
        case HL_KIND_COUNT:
        default:
            break;
    }
}

/* ---------- state ---------- */

static sb_t frame = { NULL, 0, 0 };
static sb_t row_buf = { NULL, 0, 0 };
static highlight_layer_t row_overlay = { NULL, 0, 0, true };

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} cached_row_t;

static cached_row_t *row_cache = NULL;
static int row_cache_cap = 0;
static int row_cache_rows = 0;
static int row_cache_cols = 0;

#define SWEEP_INLINE_CAP 8

typedef struct {
    const highlight_span_t *span;
    size_t order;
} active_span_t;

typedef struct {
    const highlight_layer_t *layer;
    size_t begin;
    size_t end;
    size_t next;
    int line;
    active_span_t *active;
    size_t count;
    size_t cap;
    active_span_t inline_active[SWEEP_INLINE_CAP];
} layer_sweep_t;

static layer_sweep_t row_sweeps[3];

static void sweep_init(layer_sweep_t *sw, const highlight_layer_t *layer,
                       const highlight_line_range_t *range, int line) {
    sw->layer = layer;
    sw->begin = range->begin;
    sw->end = range->end;
    sw->next = range->begin;
    sw->line = line;
    if (sw->active == NULL) {
        sw->active = sw->inline_active;
        sw->cap = SWEEP_INLINE_CAP;
    }
    sw->count = 0;
}

static void sweep_push(layer_sweep_t *sw, const highlight_span_t *span,
                       size_t order) {
    if (sw->count == sw->cap) {
        size_t next_cap = sw->cap * 2;
        active_span_t *next;
        if (sw->active == sw->inline_active) {
            next = malloc(next_cap * sizeof(*next));
            if (next != NULL) {
                memcpy(next, sw->inline_active,
                       sw->count * sizeof(*next));
            }
        } else {
            next = realloc(sw->active, next_cap * sizeof(*next));
        }
        if (next == NULL) {
            return;
        }
        sw->active = next;
        sw->cap = next_cap;
    }
    sw->active[sw->count++] =
        (active_span_t){ .span = span, .order = order };
}

static void sweep_advance(layer_sweep_t *sw, size_t pos) {
    size_t i = 0;
    while (i < sw->count) {
        if (sw->active[i].span->end <= pos) {
            sw->active[i] = sw->active[--sw->count];
        } else {
            i++;
        }
    }
    while (sw->next < sw->end) {
        const highlight_span_t *span = &sw->layer->items[sw->next];
        if (span->line != sw->line) {
            if (span->line > sw->line) {
                break;
            }
            sw->next++;
            continue;
        }
        if (span->start > pos) {
            break;
        }
        size_t order = sw->next - sw->begin;
        sw->next++;
        if (span->end > pos) {
            sweep_push(sw, span, order);
        }
    }
}

static highlight_kind_t sweep_best(const layer_sweep_t *sw, int *priority_out) {
    highlight_kind_t best_kind = HL_KIND_NONE;
    int best_priority = INT_MIN;
    size_t best_order = SIZE_MAX;
    for (size_t i = 0; i < sw->count; i++) {
        const active_span_t *a = &sw->active[i];
        int priority = a->span->priority;
        if (priority > best_priority ||
            (priority == best_priority && a->order < best_order)) {
            best_kind = (highlight_kind_t)a->span->kind;
            best_priority = priority;
            best_order = a->order;
        }
    }
    if (priority_out != NULL) {
        *priority_out = best_priority;
    }
    return best_kind;
}

static size_t sweep_next_change(const layer_sweep_t *sw, size_t pos,
                                size_t limit) {
    size_t next = limit;
    if (sw->next < sw->end) {
        const highlight_span_t *span = &sw->layer->items[sw->next];
        if (span->line == sw->line && span->start > pos &&
            span->start < next) {
            next = span->start;
        }
    }
    for (size_t i = 0; i < sw->count; i++) {
        size_t end = sw->active[i].span->end;
        if (end > pos && end < next) {
            next = end;
        }
    }
    return next;
}

static int count_digits(size_t value) {
    int digits = 1;
    while (value >= 10) {
        value /= 10;
        digits++;
    }
    return digits;
}

static int min_int(int a, int b) {
    return a < b ? a : b;
}

static uint32_t render_utf8_decode(const char *s, size_t len, size_t pos,
                                   size_t *nbytes) {
    unsigned char c = (unsigned char)s[pos];
    if (c < 0x80) { *nbytes = 1; return c; }
    if ((c & 0xe0) == 0xc0 && pos + 1 < len) {
        *nbytes = 2;
        return ((uint32_t)(c & 0x1f) << 6) |
               ((unsigned char)s[pos + 1] & 0x3f);
    }
    if ((c & 0xf0) == 0xe0 && pos + 2 < len) {
        *nbytes = 3;
        return ((uint32_t)(c & 0x0f) << 12) |
               (((unsigned char)s[pos + 1] & 0x3f) << 6) |
               ((unsigned char)s[pos + 2] & 0x3f);
    }
    if ((c & 0xf8) == 0xf0 && pos + 3 < len) {
        *nbytes = 4;
        return ((uint32_t)(c & 0x07) << 18) |
               (((unsigned char)s[pos + 1] & 0x3f) << 12) |
               (((unsigned char)s[pos + 2] & 0x3f) << 6) |
               ((unsigned char)s[pos + 3] & 0x3f);
    }
    *nbytes = 1;
    return 0xfffd;
}

static int render_cp_width(uint32_t cp) {
    if (cp >= 0x0300 && cp <= 0x036f) return 0;
    if ((cp >= 0x1100 && cp <= 0x115f) ||
        (cp >= 0x2e80 && cp <= 0xa4cf) ||
        (cp >= 0xac00 && cp <= 0xd7a3) ||
        (cp >= 0xf900 && cp <= 0xfaff) ||
        (cp >= 0xfe10 && cp <= 0xfe6f) ||
        (cp >= 0xff00 && cp <= 0xff60) ||
        (cp >= 0xffe0 && cp <= 0xffe6) ||
        (cp >= 0x1f300 && cp <= 0x1faff) ||
        (cp >= 0x20000 && cp <= 0x3fffd)) return 2;
    return 1;
}

static int visual_col_for_pos(const line_t *line, int pos, int tab_width) {
    if (line == NULL) {
        return 0;
    }
    if ((size_t)pos > line->len) {
        pos = (int)line->len;
    }
    int col = 0;
    for (size_t i = 0; i < (size_t)pos; ) {
        if (line->text[i] == '\t') {
            col = (col / tab_width + 1) * tab_width;
            i++;
            continue;
        }
        size_t nb = 1;
        uint32_t cp = render_utf8_decode(line->text, line->len, i, &nb);
        int w = render_cp_width(cp);
        if (w < 1) w = 1;
        col += w;
        i += nb;
    }
    return col;
}

static void write_all(const char *data, size_t len) {
    size_t written = 0;
    while (written < len) {
        ssize_t n = write(STDOUT_FILENO, data + written, len - written);
        if (n <= 0) {
            break;
        }
        written += (size_t)n;
    }
}

static document_t *render_doc(editor_t *ed) {
    if (ed->docs == NULL || ed->doc_count == 0 || ed->active < 0 ||
        (size_t)ed->active >= ed->doc_count) {
        return NULL;
    }
    return &ed->docs[ed->active];
}

static bool is_prompt_mode_render(editor_mode_t mode) {
    return mode == MODE_COMMAND || mode == MODE_SEARCH ||
           mode == MODE_OPEN || mode == MODE_OPEN_FOLDER || mode == MODE_SAVE_AS ||
           mode == MODE_RENAME || mode == MODE_WORKSPACE_SYMBOL ||
           mode == MODE_PROJECT_FIND || mode == MODE_PROJECT_REPLACE_FIND ||
           mode == MODE_PROJECT_REPLACE_WITH || mode == MODE_SURROUND ||
           mode == MODE_SNIPPET || mode == MODE_TASK ||
           mode == MODE_GIT_COMMIT;
}

/* ---------- help ---------- */

static const char *const HELP_LINES[] = {
    " YALTE Help  -  press any key to close",
    "",
    "MENUS  Alt+F File  Alt+E Edit  Alt+V View  Alt+G Go  Alt+M Mode  Alt+H Help",
    "       F10 or Esc in NORMAL focuses the bar; arrows/Enter run; mouse works",
    "",
    "TABS   Ctrl+N new tab   Ctrl+O open path   Ctrl+P quick open   Alt+1..9 jump",
    "       Alt+Left/Right prev/next tab   :e path  :e! reload  :bn/:bp  :close/:bd  :w [path]  :w!  :q/:q!  :wq/:wq!  :qa/:qa!  :wqa",
    "PANES  Ctrl+B explorer (left/right)   Ctrl+J bottom panel (Problems/Terminal)   Esc leaves pane",
    "       Explorer: arrows or j/k/h/l move/expand  Enter opens file  Tab/1-3 views  +/- resize  r refreshes",
    "       Bottom panel: Tab/h/l switch tabs  +/- resize   Drag pane borders with the mouse to resize",
    "",
    "PROMPT Tab completes commands & paths   Up/Down browses command/search history",
    "       :set [no]number [no]relativenumber tabwidth=N theme=... mouse=on|off",
    "       :set [no]autoindent [no]ignorecase [no]hlsearch [no]wrapscan tabs=on|off",
    "       :config paths|reload   .yalte/config.ini layered over $YALTE_HOME or ~/.yalte",
    "       :s/old/new/[g] current line   :%s/old/new/[g] whole file (literal, respects ignorecase)",
    "",
    "MODES  INSERT: type to edit, Esc -> NORMAL.",
    "       NORMAL: arrows/Home/End/PgUp/PgDn/Ctrl+Arrows; i a I A insert; : cmd; / find",
    "       Ctrl+Up/Down paragraph navigation   Home smart-toggles first non-blank",
    "       Tab/Shift+Tab indent/dedent lines; Shift+nav/Ctrl+Shift select; mouse drag selects",
    "",
    "KEYS   Ctrl+S/W save  Ctrl+Q quit  Ctrl+Z/Y undo/redo  Ctrl+F find  F3 next",
    "       Ctrl+C/X/V/A copy/cut/paste/select all   Ctrl+Backspace/Delete delete word",
    "       Ctrl+D duplicate line  Ctrl+K delete line  Alt+Up/Down move line",
    "       F1 help   F10 menu focus   Alt+menu letter anywhere   Delete delete/join",
    "       Ctrl+T new tab  Ctrl+R redo  Ctrl+PgUp/PgDn tabs  F4 view  F6 pane  F7/F8 resize",
    "       gc comment  S surround  % bracket jump  F9 word complete  :rs/pat/repl/g regex",
    "       gs snippet  F5 add cursor below  Esc clears cursors  Ctrl+P fuzzy file picker",
    "       za fold/unfold  :vsplit split pane  :focus-other  :only close split",
    "       :build :run :test :task <name>  :stop  :output  :errors (parsed compiler errors)",
    "GIT    :git status|stage|unstage|commit|branches|checkout|diff  Git view: s/u stage/unstage",
    "       :conflicts conflict mode: o ours  t theirs  b both  x delete  n/p next/prev  Esc exit",
    "TERM   :terminal [new|next|prev|close|run [cmd]]  embedded shell; Esc leaves terminal focus",
    "UX     F11/:palette command palette  Alt+B bookmark  Alt+K bookmarks  Alt+J jump list",
    "       :set locale=fr  :keys shortcuts  :config ui (t target, s save, c copy to project, p project)",
    "LSP    Ctrl+Space completion  F2 or K hover  F12 or gd definition  gD/gy/gi/gr  Alt+L menu",
    "",
    "CONFIG .yalte/config.ini (project) over $YALTE_HOME/config.ini over ~/.yalte/config.ini",
    "  theme = default|midnight|forest|amber|mono   tab_bar = on|off   mouse = on|off",
    "  line_numbers = absolute|relative|off  tab_width = 1..16  colors = auto|256|16|off",
    "  auto_indent/ignorecase/hlsearch/wrapscan = on|off  start_mode = insert|normal  key.<action>",
    "  explorer/sidebar = on|off  explorer_position = left|right  explorer_width = 12..60",
    "  explorer_view = files|git|outline  bottom_panel = on|off  bottom_height = 4..30",
};

#define HELP_LINE_COUNT ((int)(sizeof(HELP_LINES) / sizeof(HELP_LINES[0])))

/* ---------- rows ---------- */

static void build_menu_row(sb_t *sb, editor_t *ed, int cols) {
    for (int i = 0; i < 16; i++) {
        ed->ui_menu_x0[i] = 0;
        ed->ui_menu_x1[i] = 0;
    }

    sb_puts(sb, "\x1b[0m");
    append_bg(sb, TC_BAR_BG);
    append_fg(sb, TC_BAR_FG);

    const char *tag = "YALTE";
    int tag_len = (int)strlen(tag);
    int x = 1;
    append_fg(sb, TC_ACCENT);
    append_bold(sb);
    if (tag_len <= cols) {
        sb_puts(sb, tag);
        x += tag_len;
    } else {
        sb_append(sb, tag, (size_t)cols);
        x += cols;
    }
    append_unbold(sb);
    append_bg(sb, TC_BAR_BG);
    append_fg(sb, TC_BAR_FG);

    size_t mcount = menu_count();
    char menu_titles[16][64];
    for (size_t i = 0; i < mcount && i < 16; i++) {
        const menu_def_t *menu = menu_at(i);
        char title_key[64];
        snprintf(title_key, sizeof(title_key), "menu.%s", menu->title);
        snprintf(menu_titles[i], sizeof(menu_titles[i]), "%s",
                 locale_tr(title_key, menu->title));
        const char *mtitle = menu_titles[i];
        int tlen = (int)strlen(mtitle);
        int block = tlen + 2;
        if (x + block - 1 > cols) {
            break;
        }
        bool selected = (ed->menu_state != MENU_CLOSED &&
                         ed->menu_index == (int)i);
        if (selected) {
            append_bg(sb, TC_MODE_NORMAL_BG);
            append_fg(sb, TC_MODE_NORMAL_FG);
            append_bold(sb);
            sb_putc(sb, ' ');
            sb_append(sb, mtitle, (size_t)tlen);
            sb_putc(sb, ' ');
            append_unbold(sb);
            append_bg(sb, TC_BAR_BG);
            append_fg(sb, TC_BAR_FG);
        } else {
            sb_putc(sb, ' ');
            append_fg(sb, TC_ACCENT);
            append_bold(sb);
            sb_putc(sb, mtitle[0]);
            append_unbold(sb);
            append_fg(sb, TC_BAR_FG);
            if (tlen > 1) {
                sb_append(sb, mtitle + 1, (size_t)tlen - 1);
            }
            sb_putc(sb, ' ');
        }
        ed->ui_menu_x0[i] = x;
        ed->ui_menu_x1[i] = x + block - 1;
        x += block;
    }

    document_t *doc = render_doc(ed);
    char right[512];
    int right_len = 0;
    if (doc != NULL) {
        int n = snprintf(right, sizeof(right), "%s%s%s",
                         document_path_text(doc),
                         doc->read_only ? " [RO]" : "",
                         document_is_dirty(doc) ? " *" : "");
        if (n > 0) {
            right_len = n < (int)sizeof(right) ? n : (int)sizeof(right) - 1;
        }
    }
    int remaining = cols - (x - 1);
    if (remaining > 0) {
        append_bg(sb, TC_BAR_BG);
        if (right_len > 0 && right_len + 1 <= remaining) {
            int gap = remaining - right_len;
            sb_spaces(sb, gap);
            append_fg(sb, TC_PATH);
            sb_append(sb, right, (size_t)right_len);
        } else if (right_len > 0 && remaining >= 8) {
            int avail = remaining - 1; /* keep 1 space after menus */
            int tail = avail - 3;
            const char *suffix = right + (right_len - tail);
            sb_putc(sb, ' ');
            append_fg(sb, TC_PATH);
            sb_puts(sb, "...");
            sb_append(sb, suffix, (size_t)tail);
        } else {
            sb_spaces(sb, remaining);
        }
    }
    sb_puts(sb, "\x1b[0m");
}

static int tab_width_for(const editor_t *ed, const document_t *doc) {
    int label = utf8_display_width(document_title(doc));
    int dirty = document_is_dirty(doc) ? 2 : 0;
    int icon = ed->config.nerd_font ? 2 : 0;
    return label + dirty + 4 + icon;
}

static void build_tab_row(sb_t *sb, editor_t *ed, int cols) {
    for (size_t i = 0; i < ed->doc_count; i++) {
        ed->docs[i].hit_x0 = 0;
        ed->docs[i].hit_x1 = 0;
    }

    sb_puts(sb, "\x1b[0m");
    append_bg(sb, TC_STATUS_BG);
    append_fg(sb, TC_BAR_FG);

    int x = 1;
    if (ed->doc_count > 0) {
        size_t total = 0;
        for (size_t i = 0; i < ed->doc_count; i++) {
            total += (size_t)tab_width_for(ed, &ed->docs[i]);
        }
        size_t start = 0;
        if (total > (size_t)cols) {
            start = (size_t)ed->active;
            size_t used = (size_t)tab_width_for(ed, &ed->docs[start]);
            while (start > 0) {
                size_t w = (size_t)tab_width_for(ed, &ed->docs[start - 1]);
                if (used + w > (size_t)cols) {
                    break;
                }
                used += w;
                start--;
            }
        }
        for (size_t i = start; i < ed->doc_count; i++) {
            document_t *doc = &ed->docs[i];
            int tw = tab_width_for(ed, doc);
            bool active = ((int)i == ed->active);
            const char *label = document_title(doc);
            bool dirty = document_is_dirty(doc);
            char index_ch = (i < 9) ? (char)('1' + i) : ' ';
            if (x + tw - 1 > cols) {
                if (!active || x > cols) {
                    break;
                }
                int avail = cols - x + 1;
                append_bg(sb, TC_MODE_NORMAL_BG);
                append_fg(sb, TC_MODE_NORMAL_FG);
                append_bold(sb);
                sb_putc(sb, ' ');
                if (avail > 1 && index_ch != ' ') {
                    append_fg(sb, TC_ACCENT);
                    sb_putc(sb, index_ch);
                    append_fg(sb, TC_MODE_NORMAL_FG);
                } else if (avail > 1) {
                    sb_putc(sb, ' ');
                }
                if (avail > 2) {
                    sb_putc(sb, ' ');
                }
                int take = avail - 3;
                if (take < 0) {
                    take = 0;
                }
                if (take > (int)strlen(label)) {
                    take = (int)strlen(label);
                }
                if (take > 0) {
                    sb_append(sb, label, (size_t)take);
                }
                append_unbold(sb);
                append_bg(sb, TC_STATUS_BG);
                append_fg(sb, TC_BAR_FG);
                doc->hit_x0 = x;
                doc->hit_x1 = cols;
                x = cols + 1;
                break;
            }
            if (active) {
                append_bg(sb, TC_MODE_NORMAL_BG);
                append_fg(sb, TC_MODE_NORMAL_FG);
                append_bold(sb);
            } else {
                append_bg(sb, TC_STATUS_BG);
                append_fg(sb, TC_BAR_FG);
            }
            sb_putc(sb, ' ');
            if (index_ch != ' ') {
                if (active) {
                    append_fg(sb, TC_MODE_NORMAL_FG);
                } else {
                    append_fg(sb, TC_ACCENT);
                }
                sb_putc(sb, index_ch);
                if (active) {
                    append_fg(sb, TC_MODE_NORMAL_FG);
                } else {
                    append_fg(sb, TC_BAR_FG);
                }
            } else {
                sb_putc(sb, ' ');
            }
            sb_putc(sb, ' ');
            if (ed->config.nerd_font) {
                const char *ic = nerd_doc_icon(doc);
                sb_puts(sb, ic);
                sb_putc(sb, ' ');
            }
            sb_puts(sb, label);
            if (dirty) {
                if (active) {
                    append_fg(sb, TC_MODIFIED);
                } else {
                    append_fg(sb, TC_MODIFIED);
                }
                sb_puts(sb, " *");
                if (active) {
                    append_fg(sb, TC_MODE_NORMAL_FG);
                } else {
                    append_fg(sb, TC_BAR_FG);
                }
            }
            sb_putc(sb, ' ');
            if (active) {
                append_unbold(sb);
                append_bg(sb, TC_STATUS_BG);
                append_fg(sb, TC_BAR_FG);
            }
            doc->hit_x0 = x;
            doc->hit_x1 = x + tw - 1;
            x += tw;
        }
    }
    int remaining = cols - (x - 1);
    if (remaining > 0) {
        sb_spaces(sb, remaining);
    }
    sb_puts(sb, "\x1b[0m");
}

typedef struct {
    bool active;
    int line_a;
    int pos_a;
    int line_b;
    int pos_b;
} bracket_pair_t;

static bool is_open_bracket(char c) {
    return c == '(' || c == '[' || c == '{';
}

static bool is_close_bracket(char c) {
    return c == ')' || c == ']' || c == '}';
}

static char matching_bracket(char c) {
    switch (c) {
        case '(': return ')';
        case '[': return ']';
        case '{': return '}';
        case ')': return '(';
        case ']': return '[';
        case '}': return '{';
        default: return 0;
    }
}

static void find_bracket_pair(const buffer_t *buf, cursor_t cursor,
                              bracket_pair_t *out) {
    out->active = false;
    if (buf == NULL || buf->line_count == 0) {
        return;
    }
    if (cursor.line < 0 || (size_t)cursor.line >= buf->line_count) {
        return;
    }
    line_t *line = buffer_line_at((buffer_t *)buf, cursor.line);
    if (line == NULL) {
        return;
    }
    int pos = -1;
    char bracket = 0;
    if (cursor.pos >= 0 && (size_t)cursor.pos < line->len) {
        char c = line->text[cursor.pos];
        if (is_open_bracket(c) || is_close_bracket(c)) {
            pos = cursor.pos;
            bracket = c;
        }
    }
    if (pos < 0 && cursor.pos > 0 && (size_t)(cursor.pos - 1) < line->len) {
        char c = line->text[cursor.pos - 1];
        if (is_open_bracket(c) || is_close_bracket(c)) {
            pos = cursor.pos - 1;
            bracket = c;
        }
    }
    if (pos < 0) {
        return;
    }

    char target = matching_bracket(bracket);
    bool forward = is_open_bracket(bracket);
    int depth = 0;
    int li = cursor.line;
    int pi = pos;
    line = buffer_line_at((buffer_t *)buf, li);
    for (;;) {
        if (forward) {
            pi++;
            if (line == NULL || (size_t)pi >= line->len) {
                li++;
                if (li < 0 || (size_t)li >= buf->line_count) {
                    return;
                }
                line = buffer_line_at((buffer_t *)buf, li);
                pi = 0;
            }
        } else {
            pi--;
            if (pi < 0) {
                li--;
                if (li < 0) {
                    return;
                }
                line = buffer_line_at((buffer_t *)buf, li);
                if (line == NULL) {
                    return;
                }
                pi = (int)line->len - 1;
                if (pi < 0) {
                    continue;
                }
            }
        }
        if (line == NULL || pi < 0 || (size_t)pi >= line->len) {
            continue;
        }
        char c = line->text[pi];
        if (c == bracket) {
            depth++;
        } else if (c == target) {
            if (depth == 0) {
                out->active = true;
                out->line_a = cursor.line;
                out->pos_a = pos;
                out->line_b = li;
                out->pos_b = pi;
                return;
            }
            depth--;
        }
    }
}

static void find_bracket_pair_cached(document_t *doc, bracket_pair_t *out) {
    out->active = false;
    if (doc == NULL) {
        return;
    }
    cursor_t cursor = doc->buf.cursor;
    if (!doc->bracket_valid || doc->bracket_cursor_line != cursor.line ||
        doc->bracket_cursor_pos != cursor.pos) {
        bracket_pair_t pair = {0};
        find_bracket_pair(&doc->buf, cursor, &pair);
        doc->bracket_valid = true;
        doc->bracket_active = pair.active;
        doc->bracket_cursor_line = cursor.line;
        doc->bracket_cursor_pos = cursor.pos;
        doc->bracket_line_a = pair.line_a;
        doc->bracket_pos_a = pair.pos_a;
        doc->bracket_line_b = pair.line_b;
        doc->bracket_pos_b = pair.pos_b;
    }
    if (doc->bracket_active) {
        out->active = true;
        out->line_a = doc->bracket_line_a;
        out->pos_a = doc->bracket_pos_a;
        out->line_b = doc->bracket_line_b;
        out->pos_b = doc->bracket_pos_b;
    }
}

static bool render_literal_match(const char *haystack, const char *needle,
                                 size_t len, bool ignore_case) {
    for (size_t i = 0; i < len; i++) {
        if (ignore_case) {
            if (tolower((unsigned char)haystack[i]) !=
                tolower((unsigned char)needle[i])) {
                return false;
            }
        } else if (haystack[i] != needle[i]) {
            return false;
        }
    }
    return true;
}

static bool render_line_hidden(const document_t *doc, int line) {
    if (doc == NULL || doc->fold_count == 0) return false;
    for (size_t i = 0; i < doc->fold_count; i++) {
        int start = doc->fold_ranges[i * 2];
        int end = doc->fold_ranges[i * 2 + 1];
        if (line > start && line <= end) return true;
    }
    return false;
}

static int render_line_for_row(document_t *doc, int row, bool wrap,
                              int *seg_start) {
    if (seg_start) *seg_start = -1;
    if (doc == NULL || doc->buf.line_count == 0) return -1;
    if (wrap && doc->wrap_valid) {
        int vr = doc->scroll_top + row;
        int ss = 0;
        int line = wrap_row_line(doc, vr, &ss, NULL);
        if (line < 0) return -1;
        if (seg_start) *seg_start = ss;
        return line;
    }
    int line = doc->scroll_top;
    if (line < 0) line = 0;
    while ((size_t)line < doc->buf.line_count &&
           render_line_hidden(doc, line)) {
        line++;
    }
    for (int r = 0; r < row; r++) {
        line++;
        while ((size_t)line < doc->buf.line_count &&
               render_line_hidden(doc, line)) {
            line++;
        }
    }
    return (size_t)line < doc->buf.line_count ? line : -1;
}

static int render_visible_rank(const document_t *doc, int target_line) {
    int line = doc->scroll_top;
    if (line < 0) line = 0;
    int rank = 0;
    while (line < target_line && (size_t)line < doc->buf.line_count) {
        if (!render_line_hidden(doc, line)) rank++;
        line++;
    }
    return rank;
}

static void prepare_doc_view(document_t *doc, int width, int tab_width,
                             const config_t *cfg, int *cursor_visual_out) {
    if (doc == NULL) return;
    int gutter = 0;
    if (cfg->line_numbers != LINE_NUMBERS_OFF) {
        int digits = count_digits(doc->buf.line_count > 0
                                      ? doc->buf.line_count : 1);
        gutter = digits + 1;
        if (gutter >= width) gutter = 0;
    }
    doc->gutter = gutter;
    int text_width = width - gutter;
    if (text_width < 1) text_width = 1;
    if (cfg->word_wrap) wrap_ensure(doc, text_width, tab_width);
    buffer_clamp_cursor(&doc->buf);
    line_t *cur_line = buffer_line_at(&doc->buf, doc->buf.cursor.line);
    int cursor_visual = cur_line != NULL
        ? visual_col_for_pos(cur_line, doc->buf.cursor.pos, tab_width) : 0;
    int left_col = 0;
    if (!(cfg->word_wrap && doc->wrap_valid) && cursor_visual >= text_width)
        left_col = cursor_visual - text_width + 1;
    doc->left_col = left_col;
    if (cursor_visual_out != NULL) *cursor_visual_out = cursor_visual;
}

static void build_content_row(sb_t *sb, editor_t *ed, document_t *doc,
                              int line_idx, int cols,
                              const bracket_pair_t *brackets, int seg_start) {
    buffer_t *buf = &doc->buf;
    int tab_width = ed->config.tab_width;
    if (tab_width < 1) {
        tab_width = 8;
    }

    sb_puts(sb, "\x1b[0m");

    if (line_idx < 0 || (size_t)line_idx >= buf->line_count) {
        sb_spaces(sb, cols);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    line_t *line = buffer_line_at(buf, line_idx);
    if (line == NULL) {
        sb_spaces(sb, cols);
        sb_puts(sb, "\x1b[0m");
        return;
    }

    int gutter = doc->gutter;
    int text_width = cols - gutter;
    if (text_width < 1) {
        text_width = 1;
    }

    bool is_current = (line_idx == buf->cursor.line);
    if (is_current) {
        append_bg(sb, TC_CURRENT_BG);
    }

    if (gutter > 0 && seg_start > 0) {
        sb_spaces(sb, gutter);
    } else if (gutter > 0) {
        theme_color_t gutter_fg = is_current ? TC_GUTTER_CURRENT : TC_DIM;
        int line_sev = ed->lsp != NULL
            ? lsp_line_severity(ed->lsp, doc, line_idx) : 0;
        if (line_sev == 1) gutter_fg = TC_ERROR;
        else if (line_sev == 2) gutter_fg = TC_MODIFIED;
        else if (line_sev == 3) gutter_fg = TC_ACCENT;
        append_fg(sb, gutter_fg);
        if (is_current) {
            append_bold(sb);
        }
        long number_value = line_idx + 1;
        if (ed->config.line_numbers == LINE_NUMBERS_RELATIVE &&
            line_idx != buf->cursor.line) {
            int diff = line_idx - buf->cursor.line;
            number_value = diff < 0 ? -diff : diff;
        }
        char number[32];
        int width = gutter - 1;
        if (width > 16) {
            width = 16;
        }
        snprintf(number, sizeof(number), "%*ld", width, number_value);
        sb_puts(sb, number);
        char gmark = git_line_mark(&ed->git, doc->path, line_idx);
        if (gmark == ' ') {
            sb_putc(sb, ' ');
        } else {
            append_fg(sb, gmark == '+' ? TC_OK : TC_MODIFIED);
            sb_putc(sb, gmark);
        }
        if (is_current) {
            append_unbold(sb);
        }
    }

    append_fg_default(sb);
    if (is_current) {
        append_bg(sb, TC_CURRENT_BG);
    } else {
        append_bg_default(sb);
    }

    highlight_layer_t *overlay = &row_overlay;
    highlight_layer_clear(overlay);

    document_t *active_sel_doc =
        (ed->docs != NULL && ed->active >= 0 &&
         (size_t)ed->active < ed->doc_count)
            ? &ed->docs[ed->active] : NULL;
    if (ed->sel_active && doc == active_sel_doc) {
        cursor_t a = ed->sel_anchor;
        cursor_t b = buf->cursor;
        int cmp = (a.line != b.line)
            ? (a.line < b.line ? -1 : 1)
            : (a.pos < b.pos ? -1 : (a.pos > b.pos ? 1 : 0));
        if (cmp > 0) {
            cursor_t tmp = a;
            a = b;
            b = tmp;
        }
        if (cmp != 0 && line_idx >= a.line && line_idx <= b.line) {
            int sel_from = (line_idx == a.line) ? a.pos : 0;
            int sel_to = (line_idx == b.line) ? b.pos : (int)line->len;
            if (sel_from < 0) {
                sel_from = 0;
            }
            if (sel_to > (int)line->len) {
                sel_to = (int)line->len;
            }
            if (sel_to > sel_from) {
                highlight_layer_add_kind(overlay, line_idx, (size_t)sel_from,
                                     (size_t)sel_to, HL_KIND_SELECTION);
            }
        }
    }

    for (size_t ec = 0; doc == active_sel_doc && ec < ed->extra_cursor_count; ec++) {
        if (ed->extra_cursors[ec].line == line_idx) {
            int cp = ed->extra_cursors[ec].pos;
            if (cp < 0) cp = 0;
            if ((size_t)cp <= line->len) {
                highlight_layer_add_kind(overlay, line_idx, (size_t)cp,
                                         (size_t)cp + 1,
                                         HL_KIND_SELECTION);
            }
        }
    }

    if (doc == active_sel_doc && ed->config.hl_search && ed->search_len > 0 &&
        ed->search_highlight_visible) {
        size_t qlen = ed->search_len;
        const char *query = ed->search_query;
        bool ignore_case = ed->config.ignore_case;
        size_t scan = 0;
        while (line->len >= qlen && scan <= line->len - qlen) {
            bool found = false;
            size_t found_at = 0;
            for (size_t p = scan; p <= line->len - qlen; p++) {
                if (render_literal_match(line->text + p, query, qlen,
                                         ignore_case)) {
                    found = true;
                    found_at = p;
                    break;
                }
            }
            if (!found) {
                break;
            }
            bool current = ed->match_active &&
                           ed->match_line == line_idx &&
                           (int)found_at == ed->match_start &&
                           (int)qlen == ed->match_len;
            highlight_layer_add_kind(
                overlay, line_idx, found_at, found_at + qlen,
                current ? HL_KIND_SEARCH_CURRENT : HL_KIND_SEARCH_OTHER);
            scan = found_at + qlen;
        }
    }

    if (doc == active_sel_doc && brackets != NULL && brackets->active) {
        if (brackets->line_a == line_idx &&
            brackets->pos_a >= 0 &&
            (size_t)brackets->pos_a < line->len) {
            highlight_layer_add_kind(overlay, line_idx,
                                     (size_t)brackets->pos_a,
                                     (size_t)brackets->pos_a + 1,
                                     HL_KIND_BRACKET);
        }
        if (brackets->line_b == line_idx &&
            brackets->pos_b >= 0 &&
            (size_t)brackets->pos_b < line->len) {
            highlight_layer_add_kind(overlay, line_idx,
                                     (size_t)brackets->pos_b,
                                     (size_t)brackets->pos_b + 1,
                                     HL_KIND_BRACKET);
        }
    }

    highlight_layer_sort(overlay);
    highlight_line_range_t ext_range;
    highlight_line_range_t syntax_range;
    highlight_line_range_t overlay_range;
    highlight_layer_line_range(&doc->highlights, line_idx, &ext_range);
    highlight_layer_line_range(&doc->syntax, line_idx, &syntax_range);
    highlight_layer_line_range(overlay, line_idx, &overlay_range);
    sweep_init(&row_sweeps[0], &doc->highlights, &ext_range, line_idx);
    sweep_init(&row_sweeps[1], &doc->syntax, &syntax_range, line_idx);
    sweep_init(&row_sweeps[2], overlay, &overlay_range, line_idx);

    int bound_left = seg_start >= 0 ? seg_start : doc->left_col;
    int bound_right = bound_left + text_width;
    int vis = 0;
    int printed_vis = 0;
    highlight_kind_t active_style = HL_KIND_NONE;
    size_t pos = 0;
    bool hit_right = false;

    while (pos < line->len) {
        sweep_advance(&row_sweeps[0], pos);
        sweep_advance(&row_sweeps[1], pos);
        sweep_advance(&row_sweeps[2], pos);

        size_t next_pos = line->len;
        size_t change = sweep_next_change(&row_sweeps[0], pos, next_pos);
        if (change < next_pos) {
            next_pos = change;
        }
        change = sweep_next_change(&row_sweeps[1], pos, next_pos);
        if (change < next_pos) {
            next_pos = change;
        }
        change = sweep_next_change(&row_sweeps[2], pos, next_pos);
        if (change < next_pos) {
            next_pos = change;
        }
        if (next_pos <= pos) {
            next_pos = pos + 1;
        }

        int ext_priority = INT_MIN;
        highlight_kind_t ext_kind = sweep_best(&row_sweeps[0], &ext_priority);
        int syntax_priority = INT_MIN;
        highlight_kind_t syntax_kind =
            sweep_best(&row_sweeps[1], &syntax_priority);
        int base_priority = ext_priority;
        highlight_kind_t base_kind = ext_kind;
        if (syntax_priority > base_priority) {
            base_priority = syntax_priority;
            base_kind = syntax_kind;
        }
        int over_priority = INT_MIN;
        highlight_kind_t over_kind =
            sweep_best(&row_sweeps[2], &over_priority);
        highlight_kind_t want =
            over_priority >= base_priority ? over_kind : base_kind;
        bool style_ready = false;

        for (size_t i = pos; i < next_pos; ) {
            unsigned char ch = (unsigned char)line->text[i];
            int char_start = vis;
            bool is_tab = (ch == '\t');
            size_t nbytes = 1;
            uint32_t cp = 0xfffd;
            int width = 1;
            if (is_tab) {
                width = tab_width - (vis % tab_width);
            } else if (ch < 0x80) {
                width = (ch < 32 || ch == 127) ? 1 : 1;
            } else {
                cp = render_utf8_decode(line->text, line->len, i, &nbytes);
                width = render_cp_width(cp);
                if (width < 1) width = 1;
                if (i + nbytes > next_pos) next_pos = i + nbytes;
            }
            int char_end = char_start + width;
            vis = char_end;

            if (char_end <= bound_left) {
                i += nbytes;
                continue;
            }
            if (char_start >= bound_right) {
                hit_right = true;
                break;
            }
            if (!style_ready) {
                if (want != active_style) {
                    active_style = want;
                    apply_highlight_style(sb, want, is_current);
                }
                style_ready = true;
            }

            int from = char_start > bound_left ? char_start : bound_left;
            int to = char_end < bound_right ? char_end : bound_right;
            int count = to - from;
            if (count > 0) {
                if (is_tab) {
                    sb_spaces(sb, count);
                } else if (ch < 0x20 || ch == 127 ||
                           from != char_start || to != char_end) {
                    sb_spaces(sb, count);
                } else if (ch < 0x80) {
                    sb_putc(sb, (char)ch);
                } else {
                    sb_append(sb, line->text + i, nbytes);
                }
                printed_vis += count;
            }
            i += nbytes;
        }
        if (hit_right || vis >= bound_right) {
            break;
        }
        pos = next_pos;
    }

    if (active_style != HL_KIND_NONE) {
        apply_highlight_style(sb, HL_KIND_NONE, is_current);
    }

    int remaining = text_width - printed_vis;
    if (remaining > 0) {
        sb_spaces(sb, remaining);
    }

    sb_puts(sb, "\x1b[0m");
}

static void build_pane_border(sb_t *sb, editor_t *ed) {
    sb_puts(sb, "\x1b[0m");
    append_bg(sb, TC_BAR_BG);
    append_fg(sb, (ed->focus == FOCUS_EXPLORER || ed->resizing_explorer)
                      ? TC_ACCENT : TC_DIM);
    sb_putc(sb, '|');
    sb_puts(sb, "\x1b[0m");
}

static void build_empty_editor_row(sb_t *sb, int width);

static void sb_append_utf8_width(sb_t *sb, const char *text, int max_cols);

static void build_welcome_row(sb_t *sb, editor_t *ed, int row_index,
                              int cols) {
    sb_puts(sb, "\x1b[0m");
    append_bg_default(sb);
    append_fg_default(sb);
    struct { const char *text; int kind; } rows[32];
    int n = 0;
#define W(t, k) do { rows[n].text = (t); rows[n].kind = (k); n++; } while (0)
    W("YALTE", 1);
    W("Lightweight terminal IDE", 2);
    W("", 0);
    W("Open a file: Ctrl+O  •  Quick open: Ctrl+P  •  Open folder: Ctrl+Shift+O / Alt+O  •  :e <path>", 3);
    W("", 0);
    W("EDITING", 4);
    W("  i insert    Esc normal    : commands    / search    :<number> go to line", 0);
    W("  Ctrl+S save    Ctrl+Q quit    Ctrl+Z undo    Ctrl+Y / Ctrl+R redo", 0);
    W("", 0);
    W("FILES & VIEWS", 4);
    W("  Ctrl+O open    Ctrl+N new tab    Ctrl+P quick open    F11 command palette", 0);
    W("  Ctrl+B explorer    Ctrl+J bottom panel    F6 next pane", 0);
    W("  F4 explorer view    F7/F8 resize pane    Alt+1..9 switch tab", 0);
    W("", 0);
    W("TOOLS", 4);
    W("  Alt+C config editor    :terminal [new|next|prev|close|run cmd]", 0);
    W("  :build  :run  :test  :task <name>    :format    :lint", 0);
    W("  F2 hover    F12 / gd definition    Ctrl+Space completion", 0);
    W("  :git diff    :git status    :conflicts    :bookmarks    :jumps    :keys", 0);
    W("", 0);
    W("This welcome screen stays until you open a file.", 3);
    W("", 0);
    W("Recent files", 4);
#undef W
    if (ed->wf_recent.count == 0) {
        rows[n].text = "  No recent files";
        rows[n].kind = 2;
        n++;
    }
    static char recent_buf[6][1024];
    for (size_t i = 0; i < ed->wf_recent.count && i < 6 && n < 32; i++) {
        snprintf(recent_buf[i], sizeof(recent_buf[i]), "  %s",
                 ed->wf_recent.paths[i] != NULL ? ed->wf_recent.paths[i] : "");
        rows[n].text = recent_buf[i];
        rows[n].kind = 2;
        n++;
    }
    int content_w = 88;
    int left = cols > content_w + 4 ? (cols - content_w) / 2 : 2;
    if (left < 0) left = 0;
    int avail = cols - left;
    if (row_index >= 0 && row_index < n) {
        int kind = rows[row_index].kind;
        if (kind == 1) {
            append_fg(sb, TC_ACCENT);
            append_bold(sb);
        } else if (kind == 2) {
            append_fg(sb, TC_DIM);
        } else if (kind == 3) {
            append_fg(sb, TC_OK);
        } else if (kind == 4) {
            append_fg(sb, TC_ACCENT);
            append_bold(sb);
        } else {
            append_fg(sb, TC_BAR_FG);
        }
        sb_spaces(sb, left);
        int len = utf8_display_width(rows[row_index].text);
        sb_append_utf8_width(sb, rows[row_index].text, avail);
        if (kind == 1 || kind == 4) append_unbold(sb);
        int used = len < avail ? len : avail;
        if (used < cols - left) sb_spaces(sb, cols - left - used);
    } else {
        sb_spaces(sb, cols);
    }
    sb_puts(sb, "\x1b[0m");
}

static void build_editor_content_row(sb_t *sb, editor_t *ed, int row_index,
                                     int editor_cols,
                                     const bracket_pair_t *brackets) {
    if (ed->welcome_visible) {
        build_welcome_row(sb, ed, row_index, editor_cols);
        return;
    }
    bool split = ed->split_open && ed->doc_count > 1 && editor_cols >= 10;
    bool wrap = ed->config.word_wrap;
    if (!split) {
        document_t *doc = render_doc(ed);
        int seg = -1;
        int line = doc != NULL
            ? render_line_for_row(doc, row_index, wrap, &seg) : -1;
        if (doc != NULL && line >= 0) {
            build_content_row(sb, ed, doc, line, editor_cols, brackets, seg);
        } else {
            build_empty_editor_row(sb, editor_cols);
        }
        return;
    }
    int left_w = editor_split_left_width(editor_cols, ed->split_percent);
    int right_w = editor_cols - left_w - 1;
    int li = ed->pane_docs[0];
    int ri = ed->pane_docs[1];
    document_t *left_doc = (li >= 0 && (size_t)li < ed->doc_count)
        ? &ed->docs[li] : NULL;
    document_t *right_doc = (ri >= 0 && (size_t)ri < ed->doc_count)
        ? &ed->docs[ri] : NULL;
    int lseg = -1, rseg = -1;
    int lline = left_doc != NULL
        ? render_line_for_row(left_doc, row_index, wrap, &lseg) : -1;
    if (left_doc != NULL && lline >= 0) {
        build_content_row(sb, ed, left_doc, lline, left_w, brackets, lseg);
    } else {
        build_empty_editor_row(sb, left_w);
    }
    build_pane_border(sb, ed);
    int rline = right_doc != NULL
        ? render_line_for_row(right_doc, row_index, wrap, &rseg) : -1;
    if (right_doc != NULL && rline >= 0) {
        build_content_row(sb, ed, right_doc, rline, right_w, brackets, rseg);
    } else {
        build_empty_editor_row(sb, right_w);
    }
}

static void build_empty_editor_row(sb_t *sb, int width) {
    sb_puts(sb, "\x1b[0m");
    append_bg(sb, TC_CURRENT_BG);
    sb_spaces(sb, width);
    sb_puts(sb, "\x1b[0m");
}

static void sb_append_utf8_width(sb_t *sb, const char *text, int max_cols) {
    if (text == NULL || max_cols <= 0) return;
    int cols = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ) {
        if ((*p & 0xc0) != 0x80) {
            if (cols >= max_cols) break;
            cols++;
        }
        sb_putc(sb, (char)*p);
        p++;
    }
}

static void build_explorer_row(sb_t *sb, editor_t *ed, int row_index,
                               int width) {
    if (width < 1) {
        return;
    }
    explorer_t *ex = &ed->explorer;
    sb_puts(sb, "\x1b[0m");
    if (row_index == 0) {
        int base = ed->ui_explorer_x0 > 0 ? ed->ui_explorer_x0 : 1;
        const char *TABS[] = {
            ed->config.nerd_font ? " \uf07b Files " : L("explorer.files", " Files "),
            ed->config.nerd_font ? " \ue702 Git " : L("explorer.git", " Git "),
            ed->config.nerd_font ? " \uf0e8 Outline " : L("explorer.outline", " Outline ")
        };
        int used = 0;
        for (int i = 0; i < EXPLORER_VIEW_COUNT; i++) {
            ed->ui_explorer_tab_x0[i] = 0;
            ed->ui_explorer_tab_x1[i] = 0;
            int tlen = utf8_display_width(TABS[i]);
            if (used + tlen > width) {
                break;
            }
            bool selected = ((int)ex->view == i);
            if (selected) {
                if (ed->focus == FOCUS_EXPLORER) {
                    append_bg(sb, TC_MODE_NORMAL_BG);
                    append_fg(sb, TC_MODE_NORMAL_FG);
                    append_bold(sb);
                } else {
                    append_bg(sb, TC_CURRENT_BG);
                    append_fg(sb, TC_BAR_FG);
                }
            } else {
                append_bg(sb, TC_STATUS_BG);
                append_fg(sb, TC_DIM);
            }
            sb_puts(sb, TABS[i]);
            if (selected && ed->focus == FOCUS_EXPLORER) {
                append_unbold(sb);
            }
            ed->ui_explorer_tab_x0[i] = base + used;
            ed->ui_explorer_tab_x1[i] = base + used + tlen - 1;
            used += tlen;
            if (i + 1 < EXPLORER_VIEW_COUNT && used < width) {
                append_bg(sb, TC_STATUS_BG);
                append_fg(sb, TC_DIM);
                sb_putc(sb, '|');
                used++;
            }
        }
        append_bg(sb, TC_STATUS_BG);
        if (used < width) {
            sb_spaces(sb, width - used);
        }
        sb_puts(sb, "\x1b[0m");
        return;
    }
    if (row_index == 1) {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_ACCENT);
        char root[320];
        if (ex->view == EXPLORER_VIEW_OUTLINE) {
            document_t *active_doc = render_doc(ed);
            snprintf(root, sizeof(root),
                     ed->config.nerd_font ? " \uf0e8 %s" : " %s",
                     active_doc != NULL ? document_title(active_doc) : "Outline");
        } else if (ex->view == EXPLORER_VIEW_GIT) {
            snprintf(root, sizeof(root),
                     ed->config.nerd_font ? " \ue702 Git: %s" : " Git: %s",
                     ed->git.in_repo && ed->git.branch[0] ? ed->git.branch
                                                          : "(none)");
        } else {
            snprintf(root, sizeof(root),
                     ed->config.nerd_font ? " \uf07b %s/" : " %s/", ex->root_name);
        }
        int len = utf8_display_width(root);
        if (len > width) {
            len = width;
        }
        sb_append_utf8_width(sb, root, width);
        append_fg(sb, TC_BAR_FG);
        if (len < width) {
            sb_spaces(sb, width - len);
        }
        sb_puts(sb, "\x1b[0m");
        return;
    }

    if (ex->view == EXPLORER_VIEW_GIT) {
        size_t gcount = ed->git.in_repo ? ed->git.count : 0;
        if (gcount == 0) {
            append_bg(sb, TC_STATUS_BG);
            append_fg(sb, TC_DIM);
            const char *msg = "";
            if (row_index == 2) {
                msg = !ed->git.in_repo ? " Not a git repository."
                    : ed->git.checked ? " Working tree clean." : " Loading git status...";
            }
            int len = (int)strlen(msg);
            if (len > width) len = width;
            if (len > 0) sb_append(sb, msg, (size_t)len);
            if (len < width) sb_spaces(sb, width - len);
            sb_puts(sb, "\x1b[0m");
            return;
        }
        int gi = row_index - 2 + ex->git_scroll;
        if (gi < 0 || (size_t)gi >= gcount) {
            append_bg(sb, TC_STATUS_BG);
            sb_spaces(sb, width);
            sb_puts(sb, "\x1b[0m");
            return;
        }
        const git_entry_t *entry = &ed->git.entries[gi];
        bool selected = gi == ex->git_selected;
        if (selected) {
            if (ed->focus == FOCUS_EXPLORER) {
                append_bg(sb, TC_MODE_NORMAL_BG);
                append_fg(sb, TC_MODE_NORMAL_FG);
                append_bold(sb);
            } else {
                append_bg(sb, TC_CURRENT_BG);
                append_fg(sb, TC_BAR_FG);
            }
        } else {
            append_bg(sb, TC_STATUS_BG);
            append_fg(sb, TC_BAR_FG);
        }
        char text[1200];
        snprintf(text, sizeof(text), " %s %s",
                 entry->code[0] == ' ' ? (entry->code[1] == ' ' ? " " : entry->code + 1) : entry->code,
                 entry->path);
        int len = (int)strlen(text);
        if (len > width) len = width;
        if (len > 0) sb_append(sb, text, (size_t)len);
        if (len < width) sb_spaces(sb, width - len);
        if (selected && ed->focus == FOCUS_EXPLORER) append_unbold(sb);
        sb_puts(sb, "\x1b[0m");
        return;
    }

    if (ex->view == EXPLORER_VIEW_OUTLINE) {
        document_t *active_doc = render_doc(ed);
        size_t count = ed->lsp != NULL
            ? lsp_outline_count(ed->lsp, active_doc) : 0;
        if (count == 0) {
            append_bg(sb, TC_STATUS_BG);
            append_fg(sb, TC_DIM);
            const char *msg = "";
            if (row_index == 2) {
                if (ed->lsp == NULL || !ed->config.lsp_enabled) {
                    msg = " Outline unavailable (LSP off).";
                } else {
                    bool loaded = lsp_outline_loaded(ed->lsp, active_doc);
                    msg = loaded ? " No symbols found." : " Loading outline...";
                }
            }
            int len = (int)strlen(msg);
            if (len > width) len = width;
            if (len > 0) sb_append(sb, msg, (size_t)len);
            if (len < width) sb_spaces(sb, width - len);
            sb_puts(sb, "\x1b[0m");
            return;
        }
        int sym_index = row_index - 2 + ex->outline_scroll;
        if (sym_index < 0 || (size_t)sym_index >= count) {
            append_bg(sb, TC_STATUS_BG);
            sb_spaces(sb, width);
            sb_puts(sb, "\x1b[0m");
            return;
        }
        const lsp_outline_symbol_t *sym =
            lsp_outline_at(ed->lsp, active_doc, (size_t)sym_index);
        bool selected = sym_index == ex->outline_selected;
        if (selected) {
            if (ed->focus == FOCUS_EXPLORER) {
                append_bg(sb, TC_MODE_NORMAL_BG);
                append_fg(sb, TC_MODE_NORMAL_FG);
                append_bold(sb);
            } else {
                append_bg(sb, TC_CURRENT_BG);
                append_fg(sb, TC_BAR_FG);
            }
        } else {
            append_bg(sb, TC_STATUS_BG);
            append_fg(sb, TC_BAR_FG);
        }
        int used = 0;
        int indent = sym->depth * 2 + 1;
        if (indent > width - 2) indent = width > 2 ? width - 2 : 0;
        if (indent > 0) {
            sb_spaces(sb, indent);
            used += indent;
        }
        char line[320];
        if (sym->detail != NULL && *sym->detail) {
            snprintf(line, sizeof(line), "%s  (%s)", sym->name, sym->detail);
        } else {
            snprintf(line, sizeof(line), "%s", sym->name);
        }
        int len = (int)strlen(line);
        if (len > width - used) len = width - used;
        if (len > 0) {
            sb_append(sb, line, (size_t)len);
            used += len;
        }
        if (used < width) sb_spaces(sb, width - used);
        if (selected && ed->focus == FOCUS_EXPLORER) append_unbold(sb);
        sb_puts(sb, "\x1b[0m");
        return;
    }

    int node_index = row_index - 2 + ex->scroll_top;
    if (node_index < 0 || (size_t)node_index >= ex->count) {
        append_bg(sb, TC_STATUS_BG);
        sb_spaces(sb, width);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    const explorer_node_t *node = &ex->nodes[node_index];
    bool selected = (node_index == ex->selected);
    if (selected) {
        if (ed->focus == FOCUS_EXPLORER) {
            append_bg(sb, TC_MODE_NORMAL_BG);
            append_fg(sb, TC_MODE_NORMAL_FG);
            append_bold(sb);
        } else {
            append_bg(sb, TC_CURRENT_BG);
            append_fg(sb, TC_BAR_FG);
        }
    } else {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_BAR_FG);
    }

    int used = 0;
    int indent = node->depth * 2;
    if (indent > width - 2) {
        indent = width > 2 ? width - 2 : 0;
    }
    if (indent > 0) {
        sb_spaces(sb, indent);
        used += indent;
    }
    if (used < width) {
        if (ed->config.nerd_font && used + 3 <= width) {
            const char *icon = node->is_dir
                ? (node->expanded ? " \uf07c " : " \uf07b ")
                : NULL;
            if (icon != NULL) {
                sb_append(sb, icon, strlen(icon));
            } else {
                sb_putc(sb, ' ');
                const char *fi = nerd_file_icon(node->name);
                sb_puts(sb, fi);
                sb_putc(sb, ' ');
            }
            used += 3;
        } else {
            char marker[3];
            if (node->is_dir) {
                marker[0] = node->expanded ? 'v' : '>';
                marker[1] = ' ';
                marker[2] = '\0';
            } else {
                marker[0] = ' ';
                marker[1] = ' ';
                marker[2] = '\0';
            }
            int mark_len = 2;
            if (used + mark_len > width) {
                mark_len = width - used;
            }
            if (mark_len > 0) {
                sb_append(sb, marker, (size_t)mark_len);
                used += mark_len;
            }
        }
    }
    if (used < width) {
        int avail = width - used;
        int nlen = (int)strlen(node->name);
        if (nlen > avail) {
            nlen = avail;
        }
        if (nlen > 0) {
            sb_append(sb, node->name, (size_t)nlen);
            used += nlen;
        }
        bool dirty = false;
        char marker = git_path_marker(&ed->git, node->path, node->is_dir, &dirty);
        if (dirty && marker != ' ' && used + 2 <= width) {
            sb_putc(sb, ' ');
            append_fg(sb, TC_MODIFIED);
            sb_putc(sb, marker);
            append_fg(sb, TC_BAR_FG);
            used += 2;
        }
    }
    if (used < width) {
        sb_spaces(sb, width - used);
    }
    if (selected && ed->focus == FOCUS_EXPLORER) {
        append_unbold(sb);
    }
    sb_puts(sb, "\x1b[0m");
}

static void term_emit_color(sb_t *sb, uint32_t color, bool is_bg) {
    if (color == SHELLTERM_COLOR_DEFAULT) {
        if (is_bg) append_bg(sb, TC_STATUS_BG);
        else append_fg(sb, TC_BAR_FG);
        return;
    }
    char seq[48];
    if (color & 0x80000000u) {
        snprintf(seq, sizeof(seq), "\x1b[%d;5;%um", is_bg ? 48 : 38,
                 color & 0xffu);
        sb_puts(sb, seq);
    } else if (color & 0x40000000u) {
        snprintf(seq, sizeof(seq), "\x1b[%d;2;%u;%u;%um", is_bg ? 48 : 38,
                 (color >> 16) & 0xffu, (color >> 8) & 0xffu, color & 0xffu);
        sb_puts(sb, seq);
    }
}

static void term_emit_style(sb_t *sb, uint32_t fg, uint32_t bg,
                            uint16_t flags, bool cursor) {
    sb_puts(sb, "\x1b[0m");
    term_emit_color(sb, bg, true);
    term_emit_color(sb, fg, false);
    if (flags & SHELLTERM_BOLD) sb_puts(sb, "\x1b[1m");
    if (flags & SHELLTERM_DIM) sb_puts(sb, "\x1b[2m");
    if (flags & SHELLTERM_ITALIC) sb_puts(sb, "\x1b[3m");
    if (flags & SHELLTERM_UNDERLINE) sb_puts(sb, "\x1b[4m");
    if (flags & SHELLTERM_REVERSE) sb_puts(sb, "\x1b[7m");
    if (flags & SHELLTERM_STRIKE) sb_puts(sb, "\x1b[9m");
    if (cursor) sb_puts(sb, "\x1b[7m");
}

static int term_encode_utf8_cell(uint32_t cp, char *out) {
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

static void build_bottom_row(sb_t *sb, editor_t *ed, int row_index,
                             int cols) {
    sb_puts(sb, "\x1b[0m");
    if (row_index == 0) {
        append_bg(sb, TC_BAR_BG);
        append_fg(sb, (ed->focus == FOCUS_BOTTOM || ed->resizing_bottom)
                          ? TC_ACCENT : TC_DIM);
        for (int i = 0; i < cols; i++) {
            sb_putc(sb, '-');
        }
        sb_puts(sb, "\x1b[0m");
        return;
    }
    if (row_index == 1) {
        int used = 0;
        const char *TABS[] = {
            ed->config.nerd_font ? " \uf071 Problems " : L("tab.problems", " Problems "),
            ed->config.nerd_font ? " \uf120 Terminal " : L("tab.terminal", " Terminal "),
            ed->config.nerd_font ? " \uf0f6 Output " : L("tab.output", " Output "),
        };
        for (int i = 0; i < 3; i++) {
            ed->ui_bottom_tab_x0[i] = 0;
            ed->ui_bottom_tab_x1[i] = 0;
            int tlen = utf8_display_width(TABS[i]);
            if (used + tlen > cols) {
                break;
            }
            bool selected = (ed->bottom_tab == i);
            if (selected) {
                if (ed->focus == FOCUS_BOTTOM) {
                    append_bg(sb, TC_MODE_NORMAL_BG);
                    append_fg(sb, TC_MODE_NORMAL_FG);
                    append_bold(sb);
                } else {
                    append_bg(sb, TC_CURRENT_BG);
                    append_fg(sb, TC_BAR_FG);
                }
            } else {
                append_bg(sb, TC_BAR_BG);
                append_fg(sb, TC_BAR_FG);
            }
            sb_puts(sb, TABS[i]);
            if (selected && ed->focus == FOCUS_BOTTOM) {
                append_unbold(sb);
            }
            ed->ui_bottom_tab_x0[i] = used + 1;
            ed->ui_bottom_tab_x1[i] = used + tlen;
            used += tlen;
        }
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_BAR_FG);
        if (used < cols) {
            sb_spaces(sb, cols - used);
        }
        sb_puts(sb, "\x1b[0m");
        return;
    }

    append_bg(sb, TC_STATUS_BG);
    append_fg(sb, TC_BAR_FG);
    char text[1024];
    text[0] = '\0';
    int term_cursor_byte = -1;
    int term_display_cols = -1;
    if (ed->bottom_tab == 0) {
        size_t prob_count = ed->lsp != NULL ? lsp_problem_count(ed->lsp) : 0;
        int content_row = row_index - 2;
        if (prob_count == 0 && ed->task_errors.count > 0) {
            if (content_row >= 0 &&
                (size_t)content_row < ed->task_errors.count) {
                wf_match_t *m = &ed->task_errors.items[content_row];
                const char *base = strrchr(m->path, '/');
                base = base != NULL ? base + 1 : m->path;
                snprintf(text, sizeof(text), "  E %s:%d:%d  %s", base,
                         m->line + 1, m->column + 1,
                         m->text != NULL ? m->text : "");
                append_fg(sb, TC_ERROR);
            }
        } else if (prob_count == 0) {
            if (content_row == 0) {
                snprintf(text, sizeof(text), "  No problems detected.");
            }
        } else if (content_row >= 0 && (size_t)content_row < prob_count) {
            const lsp_problem_t *prob =
                lsp_problem_at(ed->lsp, (size_t)content_row);
            if (prob != NULL) {
                const char *base = prob->path != NULL
                    ? strrchr(prob->path, '/') : NULL;
                base = base != NULL ? base + 1 : (prob->path != NULL ? prob->path : "");
                const char *sev = prob->severity == 1 ? "E" :
                                  prob->severity == 2 ? "W" :
                                  prob->severity == 3 ? "I" : "H";
                snprintf(text, sizeof(text), "  %s %s:%d:%d  %s", sev,
                         base, prob->line + 1, prob->column + 1,
                         prob->message != NULL ? prob->message : "");
                if (prob->severity == 1) append_fg(sb, TC_ERROR);
                else if (prob->severity == 2) append_fg(sb, TC_MODIFIED);
                else append_fg(sb, TC_ACCENT);
            }
        }
    } else if (ed->bottom_tab == 1) {
        int total_rows = ed->ui_bottom_rows - 2;
        if (total_rows < 1) total_rows = 1;
        int want = row_index - 2;
        shellterm_resize_active(&ed->terms, total_rows, cols);
        const shellterm_t *term = shellterm_active_const(&ed->terms);
        const shellterm_cell_t *cells = NULL;
        int cell_count = 0, cursor_col = -1, dispw = 0;
        bool has_cursor = false;
        bool have_row = term != NULL &&
            shellterm_row_cells(term, want, total_rows, &cells, &cell_count,
                                &cursor_col, &has_cursor, &dispw);
        if (!have_row) {
            term_emit_style(sb, SHELLTERM_COLOR_DEFAULT,
                            SHELLTERM_COLOR_DEFAULT, 0, false);
            const char *msg = NULL;
            if (term == NULL && want == 0) {
                msg = "  No terminal session. Run :terminal to start one.";
            } else if (term != NULL && !term->alive && want == 0) {
                msg = "  [terminal session ended. :terminal new to start another]";
            }
            if (msg != NULL) {
                int mlen = (int)strlen(msg);
                if (mlen > cols) mlen = cols;
                sb_append(sb, msg, (size_t)mlen);
                if (mlen < cols) sb_spaces(sb, cols - mlen);
            } else {
                sb_spaces(sb, cols);
            }
            sb_puts(sb, "\x1b[0m");
            return;
        }
        bool cursor_active = has_cursor && ed->focus == FOCUS_BOTTOM;
        bool have_style = false;
        uint32_t last_fg = 0, last_bg = 0;
        uint16_t last_flags = 0;
        bool last_cursor = false;
        int drawn_cols = 0;
        int limit = cell_count < cols ? cell_count : cols;
        for (int i = 0; i < limit; i++) {
            uint32_t cp = cells[i].cp;
            if (cp == 0) continue;
            bool cur = cursor_active && i == cursor_col;
            if (!have_style || cells[i].fg != last_fg ||
                cells[i].bg != last_bg || cells[i].flags != last_flags ||
                cur != last_cursor) {
                term_emit_style(sb, cells[i].fg, cells[i].bg, cells[i].flags,
                                cur);
                last_fg = cells[i].fg;
                last_bg = cells[i].bg;
                last_flags = cells[i].flags;
                last_cursor = cur;
                have_style = true;
            }
            char utf8[4];
            int n = term_encode_utf8_cell(cp, utf8);
            sb_append(sb, utf8, (size_t)n);
            int w = 1;
            if (cp >= 0x1100 &&
                ((cp >= 0x1100 && cp <= 0x115f) ||
                 (cp >= 0x2e80 && cp <= 0xa4cf) ||
                 (cp >= 0xac00 && cp <= 0xd7a3) ||
                 (cp >= 0xf900 && cp <= 0xfaff) ||
                 (cp >= 0xfe10 && cp <= 0xfe6f) ||
                 (cp >= 0xff00 && cp <= 0xff60) ||
                 (cp >= 0xffe0 && cp <= 0xffe6) ||
                 (cp >= 0x1f300 && cp <= 0x1faff) ||
                 (cp >= 0x20000 && cp <= 0x3fffd))) {
                w = 2;
            }
            drawn_cols += w;
        }
        int pad = cols - (drawn_cols < dispw ? drawn_cols : dispw);
        if (pad > 0) {
            term_emit_style(sb, SHELLTERM_COLOR_DEFAULT,
                            SHELLTERM_COLOR_DEFAULT, 0, false);
            sb_spaces(sb, pad);
        }
        sb_puts(sb, "\x1b[0m");
        return;
    }
    if (ed->bottom_tab == 2) {
        text[0] = '\0';
        int total_rows = ed->ui_bottom_rows - 2;
        int want = row_index - 2;
        if (total_rows < 1) total_rows = 1;
        const char *out = ed->task_output != NULL ? ed->task_output : "";
        int line_count = 0;
        for (const char *q = out; *q; q++) if (*q == '\n') line_count++;
        if (out[0] != '\0' && out[strlen(out) - 1] != '\n') line_count++;
        int start_line = line_count > total_rows ? line_count - total_rows : 0;
        int target = start_line + want;
        if (line_count == 0) {
            if (want == 0) {
                snprintf(text, sizeof(text),
                         "  No task output. Run :build, :run, :test, or :task <name>.");
            }
        } else {
            const char *q = out;
            int ln = 0;
            while (*q && ln < target) {
                if (*q == '\n') ln++;
                q++;
            }
            if (*q != '\0' || target < line_count) {
                const char *e = q;
                while (*e && *e != '\n' && *e != '\r') e++;
                int n = (int)(e - q);
                snprintf(text, sizeof(text), "  %.*s", n, q);
            }
        }
        if (ed->task_running && want == total_rows - 1 && text[0] == '\0') {
            snprintf(text, sizeof(text), "  [running %s...]", ed->task_name);
        }
    }
    int byte_len = (int)strlen(text);
    int pad_width = term_display_cols >= 0 ? term_display_cols : byte_len;
    if (term_display_cols < 0 && byte_len > cols) {
        byte_len = cols;
        pad_width = cols;
    }
    if (pad_width > cols) pad_width = cols;
    if (term_cursor_byte >= 0 && term_cursor_byte < byte_len) {
        int cur = term_cursor_byte;
        if (cur > 0) sb_append(sb, text, (size_t)cur);
        int c_len = 1;
        while (cur + c_len < byte_len &&
               ((unsigned char)text[cur + c_len] & 0xc0) == 0x80) {
            c_len++;
        }
        sb_puts(sb, "\x1b[7m");
        sb_append(sb, text + cur, (size_t)c_len);
        sb_puts(sb, "\x1b[27m");
        int after_start = cur + c_len;
        if (after_start < byte_len) {
            sb_append(sb, text + after_start, (size_t)(byte_len - after_start));
        }
        if (pad_width < cols) sb_spaces(sb, cols - pad_width);
    } else {
        if (byte_len > 0) sb_append(sb, text, (size_t)byte_len);
        if (pad_width < cols) sb_spaces(sb, cols - pad_width);
    }
    sb_puts(sb, "\x1b[0m");
}

static void build_config_editor_row(sb_t *sb, editor_t *ed, int row_index,
                                    int page_rows, int cols) {
    sb_puts(sb, "\x1b[0m");
    if (row_index == 0) {
        append_bg(sb, TC_BAR_BG);
        append_fg(sb, TC_ACCENT);
        append_bold(sb);
        char title_buf[96];
        snprintf(title_buf, sizeof(title_buf), " UI Config Editor [%s]",
                 ed->config_editor_project ? "Project" : "User");
        const char *title = title_buf;
        int used = (int)strlen(title);
        if (used > cols) used = cols;
        sb_append(sb, title, (size_t)used);
        append_unbold(sb);
        append_fg(sb, TC_PATH);
        char right[64];
        snprintf(right, sizeof(right), "YALTE  %d/%d",
                 ed->config_editor_sel + 1, settings_count());
        int rlen = (int)strlen(right);
        if (cols - used - 2 >= rlen) {
            int gap = cols - used - rlen - 1;
            sb_spaces(sb, gap);
            sb_append(sb, right, (size_t)rlen);
            used = cols;
        }
        append_bg(sb, TC_BAR_BG);
        if (used < cols) sb_spaces(sb, cols - used);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    if (row_index == page_rows - 2) {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_BAR_FG);
        int sel = ed->config_editor_sel;
        char text[256];
        snprintf(text, sizeof(text), " %s: %s", settings_label(sel),
                 settings_description(sel));
        int len = (int)strlen(text);
        if (len > cols) len = cols;
        sb_append(sb, text, (size_t)len);
        if (len < cols) sb_spaces(sb, cols - len);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    if (row_index >= page_rows - 1) {
        append_bg(sb, TC_BAR_BG);
        append_fg(sb, TC_PATH);
        const char *hint =
            " Up/Down Move  Left/Right Change  s Save  p Project  r Reload  Esc Close";
        int len = (int)strlen(hint);
        if (len > cols) len = cols;
        sb_append(sb, hint, (size_t)len);
        if (len < cols) sb_spaces(sb, cols - len);
        sb_puts(sb, "\x1b[0m");
        return;
    }

    int list_row = row_index - 1;
    int index = ed->config_editor_scroll + list_row;
    if (index < 0 || index >= settings_count()) {
        append_bg(sb, TC_STATUS_BG);
        sb_spaces(sb, cols);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    bool selected = (index == ed->config_editor_sel);
    if (selected) {
        append_bg(sb, TC_MODE_NORMAL_BG);
        append_fg(sb, TC_MODE_NORMAL_FG);
        append_bold(sb);
    } else {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_BAR_FG);
    }
    int used = 0;
    const char *marker = selected ? "> " : "  ";
    sb_puts(sb, marker);
    used += 2;
    char label[40];
    snprintf(label, sizeof(label), "%s", settings_label(index));
    int label_len = (int)strlen(label);
    int label_width = 22;
    if (label_width > cols - used - 1) {
        label_width = cols - used - 1;
    }
    if (label_width < 0) label_width = 0;
    if (label_len > label_width) label_len = label_width;
    if (label_len > 0) {
        sb_append(sb, label, (size_t)label_len);
        used += label_len;
    }
    while (used < 2 + label_width) {
        sb_putc(sb, ' ');
        used++;
    }
    if (used + 5 <= cols) {
        sb_puts(sb, " : [");
        used += 4;
        char value[64];
        settings_value(&ed->config, index, value, sizeof(value));
        int val_width = 12;
        int avail = cols - used - 1;
        if (val_width > avail) val_width = avail;
        if (val_width < 0) val_width = 0;
        int vlen = (int)strlen(value);
        if (vlen > val_width) vlen = val_width;
        if (selected) {
            append_fg(sb, TC_MODE_NORMAL_FG);
        } else {
            append_fg(sb, TC_ACCENT);
        }
        sb_append(sb, value, (size_t)vlen);
        used += vlen;
        if (selected) {
            append_fg(sb, TC_MODE_NORMAL_FG);
        } else {
            append_fg(sb, TC_BAR_FG);
        }
        while (vlen < val_width) {
            sb_putc(sb, ' ');
            used++;
            vlen++;
        }
        sb_putc(sb, ']');
        used++;
    }
    if (selected) {
        append_unbold(sb);
    }
    if (used < cols) sb_spaces(sb, cols - used);
    sb_puts(sb, "\x1b[0m");
}

static size_t popup_text_line_at(const char *text, int width, int target,
                                 char *out, size_t cap) {
    if (out != NULL && cap > 0) out[0] = '\0';
    if (text == NULL) return target == 0 ? 1 : 0;
    if (width < 4) width = 4;
    size_t line_index = 0;
    int col = 0;
    size_t out_pos = 0;
    const char *p = text;
    while (*p != '\0') {
        if (*p == '\n') {
            if (line_index == (size_t)target) return line_index + 1;
            line_index++;
            col = 0;
            p++;
            continue;
        }
        if (col >= width) {
            if (line_index == (size_t)target) return line_index + 1;
            line_index++;
            col = 0;
        }
        if (line_index == (size_t)target && out != NULL &&
            out_pos + 1 < cap) {
            out[out_pos++] = *p;
            out[out_pos] = '\0';
        }
        col++;
        p++;
    }
    return line_index + 1;
}

static int popup_text_line_count(const char *text, int width) {
    if (width < 4) width = 4;
    int lines = 1;
    int col = 0;
    for (const char *p = text != NULL ? text : ""; *p; p++) {
        if (*p == '\n') {
            lines++;
            col = 0;
        } else {
            if (col >= width) {
                lines++;
                col = 0;
            }
            col++;
        }
    }
    return lines;
}

static void build_lsp_popup_row(sb_t *sb, editor_t *ed,
                                const lsp_popup_t *popup, int row_index,
                                int popup_rows, int cols) {
    (void)ed;
    sb_puts(sb, "\x1b[0m");
    if (row_index == 0) {
        append_bg(sb, TC_BAR_BG);
        append_fg(sb, TC_ACCENT);
        append_bold(sb);
        const char *title = popup->title != NULL ? popup->title : "LSP";
        char buf[256];
        snprintf(buf, sizeof(buf), " %s", title);
        int len = (int)strlen(buf);
        if (len > cols) len = cols;
        sb_append(sb, buf, (size_t)len);
        append_unbold(sb);
        append_fg(sb, TC_PATH);
        const char *right = popup->kind == LSP_POPUP_HOVER ||
                            popup->kind == LSP_POPUP_SIGNATURE
            ? "Esc Close" : "Enter Accept  Esc Close";
        int rlen = (int)strlen(right);
        if (cols - len - 1 >= rlen) {
            int gap = cols - len - rlen - 1;
            sb_spaces(sb, gap);
            sb_append(sb, right, (size_t)rlen);
            len = cols;
        }
        append_bg(sb, TC_BAR_BG);
        if (len < cols) sb_spaces(sb, cols - len);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    if (row_index >= popup_rows - 1) {
        append_bg(sb, TC_BAR_BG);
        append_fg(sb, TC_PATH);
        const char *hint;
        if (popup->kind == LSP_POPUP_COMPLETION) {
            hint = " Up/Down Select  Enter/Tab Insert  Esc Close";
        } else if (popup->kind == LSP_POPUP_HOVER ||
                   popup->kind == LSP_POPUP_SIGNATURE) {
            hint = " Esc Close";
        } else {
            hint = " Up/Down Select  Enter Open  Esc Close";
        }
        int len = (int)strlen(hint);
        if (len > cols) len = cols;
        sb_append(sb, hint, (size_t)len);
        if (len < cols) sb_spaces(sb, cols - len);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    if (popup->kind == LSP_POPUP_HOVER || popup->kind == LSP_POPUP_SIGNATURE) {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_BAR_FG);
        char line[512];
        popup_text_line_at(popup->message != NULL ? popup->message : "",
                           cols - 4, row_index - 1, line, sizeof(line));
        sb_putc(sb, ' ');
        int len = (int)strlen(line);
        if (len > cols - 2) len = cols - 2;
        if (len > 0) sb_append(sb, line, (size_t)len);
        int used = 1 + len;
        if (used < cols) sb_spaces(sb, cols - used);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    int index = popup->scroll + (row_index - 1);
    if (index < 0 || (size_t)index >= popup->count) {
        append_bg(sb, TC_STATUS_BG);
        sb_spaces(sb, cols);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    const lsp_popup_item_t *item = &popup->items[index];
    bool selected = (index == popup->selected);
    if (selected) {
        append_bg(sb, TC_MODE_NORMAL_BG);
        append_fg(sb, TC_MODE_NORMAL_FG);
        append_bold(sb);
    } else {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_BAR_FG);
    }
    const char *marker = selected ? "> " : "  ";
    sb_puts(sb, marker);
    int used = 2;
    const char *label = item->label != NULL ? item->label : "";
    int llen = (int)strlen(label);
    if (llen > cols - used) llen = cols - used;
    if (llen > 0) {
        sb_append(sb, label, (size_t)llen);
        used += llen;
    }
    if (item->detail != NULL && *item->detail && used + 4 < cols) {
        const char *sep = "  ";
        sb_puts(sb, sep);
        used += 2;
        if (!selected) append_fg(sb, TC_PATH);
        const char *detail = item->detail;
        int dlen = (int)strlen(detail);
        if (dlen > cols - used) dlen = cols - used;
        if (dlen > 0) {
            sb_append(sb, detail, (size_t)dlen);
            used += dlen;
        }
        if (!selected) append_fg(sb, TC_BAR_FG);
    }
    if (selected) append_unbold(sb);
    if (used < cols) sb_spaces(sb, cols - used);
    sb_puts(sb, "\x1b[0m");
}

static void build_workflow_overlay_row(sb_t *sb, editor_t *ed,
                                       int row_index, int page_rows, int cols) {
    sb_puts(sb, "\x1b[0m");
    size_t count = ed->wf_overlay_kind == 0 ? ed->wf_results.count :
                   ed->wf_overlay_kind == 2 ? ed->task_errors.count :
                   ed->wf_overlay_kind == 3 ? ed->git.branch_count :
                   ed->wf_overlay_kind == 4 ? (size_t)ed->palette_count :
                   ed->wf_overlay_kind == 5 ? ed->bookmark_count :
                   ed->wf_overlay_kind == 6 ? ed->jump_count :
                   ed->wf_overlay_kind == 7 ? action_count()
                                             : ed->wf_recent.count;
    if (row_index == 0) {
        append_bg(sb, TC_BAR_BG);
        append_fg(sb, TC_ACCENT);
        append_bold(sb);
        char title[512];
        if (ed->wf_overlay_kind == 0) {
            snprintf(title, sizeof(title),
                     L("overlay.find_title", " Find in Files: %s (%zu matches)"),
                     ed->wf_find_pattern, count);
        } else if (ed->wf_overlay_kind == 2) {
            snprintf(title, sizeof(title), L("overlay.task_errors", " Task Errors (%zu)"), count);
        } else if (ed->wf_overlay_kind == 3) {
            snprintf(title, sizeof(title), L("overlay.git_branches", " Git Branches (%zu)"), count);
        } else if (ed->wf_overlay_kind == 4) {
            snprintf(title, sizeof(title), L("overlay.commands", " Commands: %s (%zu)"),
                     ed->palette_query, count);
        } else if (ed->wf_overlay_kind == 5) {
            snprintf(title, sizeof(title), L("overlay.bookmarks", " Bookmarks (%zu)"), count);
        } else if (ed->wf_overlay_kind == 6) {
            snprintf(title, sizeof(title), L("overlay.jump_list", " Jump List (%zu)"), count);
        } else if (ed->wf_overlay_kind == 7) {
            snprintf(title, sizeof(title), L("overlay.shortcuts", " Shortcuts (%zu)"), count);
        } else {
            snprintf(title, sizeof(title), L("overlay.recent_files", " Recent Files (%zu)"), count);
        }
        int len = (int)strlen(title);
        if (len > cols) len = cols;
        sb_append(sb, title, (size_t)len);
        append_unbold(sb);
        append_bg(sb, TC_BAR_BG);
        if (len < cols) sb_spaces(sb, cols - len);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    if (row_index >= page_rows - 1) {
        append_bg(sb, TC_BAR_BG);
        append_fg(sb, TC_PATH);
        const char *hint = ed->wf_overlay_kind == 4
            ? L("hint.overlay_commands", " Type to filter  Up/Down Select  Enter Run  Esc Close")
            : ed->wf_overlay_kind == 5
            ? L("hint.overlay_bookmarks", " Up/Down Select  Enter Open  d Delete  Esc Close")
            : L("hint.overlay_open", " Up/Down Select  Enter Open  Esc Close");
        int len = (int)strlen(hint);
        if (len > cols) len = cols;
        sb_append(sb, hint, (size_t)len);
        if (len < cols) sb_spaces(sb, cols - len);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    int index = ed->wf_overlay_scroll + (row_index - 1);
    if (index < 0 || (size_t)index >= count) {
        append_bg(sb, TC_STATUS_BG);
        sb_spaces(sb, cols);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    bool selected = index == ed->wf_overlay_sel;
    if (selected) {
        append_bg(sb, TC_MODE_NORMAL_BG);
        append_fg(sb, TC_MODE_NORMAL_FG);
        append_bold(sb);
    } else {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_BAR_FG);
    }
    char text[1024];
    if (ed->wf_overlay_kind == 4) {
        action_id_t aid = ed->palette_items[index];
        const action_def_t *def = action_get(aid);
        snprintf(text, sizeof(text), " %-28s  %s",
                 def != NULL ? def->label : "",
                 def != NULL ? def->description : "");
    } else if (ed->wf_overlay_kind == 5 || ed->wf_overlay_kind == 6) {
        jump_pos_t *jp = ed->wf_overlay_kind == 5
            ? &ed->bookmarks[index] : &ed->jumplist[index];
        const char *base = strrchr(jp->path, '/');
        base = base != NULL ? base + 1 : jp->path;
        snprintf(text, sizeof(text), " %s:%d:%d", base, jp->line + 1,
                 jp->col + 1);
    } else if (ed->wf_overlay_kind == 7) {
        const action_def_t *def = action_at((size_t)index + 1);
        char hint[32] = "";
        if (def != NULL) keymap_hint(def->id, hint, sizeof(hint));
        snprintf(text, sizeof(text), " %-28s  %s",
                 def != NULL ? def->label : "", hint);
    } else if (ed->wf_overlay_kind == 3) {
        const char *branch = ed->git.branches[index];
        snprintf(text, sizeof(text), " %s%s", branch,
                 strcmp(branch, ed->git.branch) == 0 ? "  (current)" : "");
    } else if (ed->wf_overlay_kind == 0 || ed->wf_overlay_kind == 2) {
        wf_match_t *m = ed->wf_overlay_kind == 0
            ? &ed->wf_results.items[index]
            : &ed->task_errors.items[index];
        const char *base = m->path != NULL ? strrchr(m->path, '/') : NULL;
        base = base != NULL ? base + 1 : (m->path != NULL ? m->path : "");
        char snippet[256];
        snprintf(snippet, sizeof(snippet), "%s",
                 m->text != NULL ? m->text : "");
        for (char *q = snippet; *q; q++) {
            if (*q == '\t' || *q == '\r' || *q == '\n') *q = ' ';
        }
        snprintf(text, sizeof(text), " %s:%d:%d  %s", base,
                 m->line + 1, m->column + 1, snippet);
    } else {
        const char *path = ed->wf_recent.paths[index];
        snprintf(text, sizeof(text), " %s", path != NULL ? path : "");
    }
    int len = (int)strlen(text);
    if (len > cols) len = cols;
    if (len > 0) sb_append(sb, text, (size_t)len);
    if (selected) append_unbold(sb);
    if (len < cols) sb_spaces(sb, cols - len);
    sb_puts(sb, "\x1b[0m");
}

static void build_help_row(sb_t *sb, int row_index, int cols) {
    sb_puts(sb, "\x1b[0m");
    if (row_index >= HELP_LINE_COUNT) {
        return;
    }
    char hkey[32];
    snprintf(hkey, sizeof(hkey), "help.%d", row_index);
    const char *line = locale_tr(hkey, HELP_LINES[row_index]);
    int len = (int)strlen(line);
    if (len > cols) {
        len = cols;
    }
    bool accent = (row_index == 0) ||
                  (line[0] != '\0' && line[0] != ' ');
    if (accent) {
        append_fg(sb, TC_ACCENT);
        append_bold(sb);
    } else {
        append_fg(sb, TC_BAR_FG);
    }
    sb_append(sb, line, (size_t)len);
    if (accent) {
        append_unbold(sb);
    }
    sb_puts(sb, "\x1b[0m");
}

static void build_quick_prompt_row(sb_t *sb, editor_t *ed, int cols) {
    sb_puts(sb, "\x1b[0m");
    append_bg(sb, TC_CURRENT_BG);
    append_fg(sb, TC_ACCENT);
    append_bold(sb);
    sb_puts(sb, " > ");
    append_unbold(sb);
    append_fg(sb, TC_BAR_FG);
    int used = 3;
    int avail = cols - used;
    if (avail < 0) {
        avail = 0;
    }
    int flen = (int)ed->quick_len;
    if (flen > avail) {
        flen = avail;
    }
    sb_append(sb, ed->quick_filter, (size_t)flen);
    used += flen;
    if (used < cols) {
        sb_spaces(sb, cols - used);
    }
    sb_puts(sb, "\x1b[0m");
}

static void build_quick_preview_row(sb_t *sb, editor_t *ed, int row_index,
                                    int cols) {
    sb_puts(sb, "\x1b[0m");
    if (ed->quick_view.count == 0 || ed->quick_sel < 0 ||
        (size_t)ed->quick_sel >= ed->quick_view.count) {
        append_bg(sb, TC_STATUS_BG);
        sb_spaces(sb, cols);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    const char *path = ed->quick_view.paths[ed->quick_sel];
    if (row_index == 0) {
        append_bg(sb, TC_BAR_BG);
        append_fg(sb, TC_ACCENT);
        append_bold(sb);
        char title[1024];
        snprintf(title, sizeof(title), " Preview: %s", path);
        int len = (int)strlen(title);
        if (len > cols) len = cols;
        sb_append(sb, title, (size_t)len);
        append_unbold(sb);
        append_bg(sb, TC_BAR_BG);
        if (len < cols) sb_spaces(sb, cols - len);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_DIM);
        const char *msg = " (cannot preview file)";
        int len = (int)strlen(msg);
        if (len > cols) len = cols;
        sb_append(sb, msg, (size_t)len);
        if (len < cols) sb_spaces(sb, cols - len);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    char line[1024];
    int want = row_index - 1;
    int got = 0;
    bool have = false;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (got == want) { have = true; break; }
        got++;
    }
    fclose(file);
    append_bg(sb, TC_STATUS_BG);
    append_fg(sb, TC_BAR_FG);
    if (!have) {
        sb_spaces(sb, cols);
        sb_puts(sb, "\x1b[0m");
        return;
    }
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        line[--len] = '\0';
    }
    char text[1200];
    snprintf(text, sizeof(text), " %4d | %s", want + 1, line);
    int tlen = (int)strlen(text);
    if (tlen > cols) tlen = cols;
    sb_append(sb, text, (size_t)tlen);
    if (tlen < cols) sb_spaces(sb, cols - tlen);
    sb_puts(sb, "\x1b[0m");
}

static void build_quick_list_row(sb_t *sb, editor_t *ed, int list_row,
                                 int list_rows, int cols) {
    sb_puts(sb, "\x1b[0m");
    append_bg(sb, TC_STATUS_BG);
    append_fg(sb, TC_BAR_FG);

    if (ed->quick_view.count == 0) {
        if (list_row == 0) {
            append_fg(sb, TC_DIM);
            const char *msg = "  (no matching files)";
            int len = min_int((int)strlen(msg), cols);
            sb_append(sb, msg, (size_t)len);
            int used = len;
            if (used < cols) {
                sb_spaces(sb, cols - used);
            }
        } else {
            sb_spaces(sb, cols);
        }
        sb_puts(sb, "\x1b[0m");
        return;
    }

    int sel = ed->quick_sel;
    if (sel < 0) {
        sel = 0;
    }
    if (sel >= (int)ed->quick_view.count) {
        sel = (int)ed->quick_view.count - 1;
    }
    int start = 0;
    if (list_rows > 0 && sel >= list_rows) {
        start = sel - list_rows + 1;
    }
    int index = start + list_row;
    if (index < 0 || (size_t)index >= ed->quick_view.count) {
        sb_spaces(sb, cols);
        sb_puts(sb, "\x1b[0m");
        return;
    }

    bool selected = index == sel;
    if (selected) {
        append_bg(sb, TC_MODE_NORMAL_BG);
        append_fg(sb, TC_MODE_NORMAL_FG);
        append_bold(sb);
    }

    int used = 0;
    int lead = 2;
    if (lead > cols) {
        lead = cols;
    }
    sb_spaces(sb, lead);
    used += lead;
    const char *path = ed->quick_view.paths[index];
    int plen = (int)strlen(path);
    int avail = cols - used;
    if (plen > avail) {
        plen = avail;
    }
    sb_append(sb, path, (size_t)plen);
    used += plen;
    if (selected) {
        append_unbold(sb);
    }
    if (used < cols) {
        sb_spaces(sb, cols - used);
    }
    sb_puts(sb, "\x1b[0m");
}

static void dropdown_geometry(const editor_t *ed, int cols,
                              int *out_indent, int *out_width) {
    int indent = 1;
    if (ed->menu_index >= 0 && ed->menu_index < 16 &&
        ed->ui_menu_x0[ed->menu_index] > 0) {
        indent = ed->ui_menu_x0[ed->menu_index];
    }
    if (indent < 1) {
        indent = 1;
    }
    if (indent > cols) {
        indent = cols;
    }
    int width = 42;
    int max_width = cols - indent + 1;
    if (width > max_width) {
        width = max_width;
    }
    if (width < 12) {
        width = max_width;
    }
    if (width < 1) {
        width = 1;
    }
    *out_indent = indent;
    *out_width = width;
}

static void build_dropdown_overlay(sb_t *sb, editor_t *ed, int item_index,
                                   int screen_row, int cols) {
    const menu_def_t *menu = NULL;
    if (ed->menu_index >= 0 && (size_t)ed->menu_index < menu_count()) {
        menu = menu_at((size_t)ed->menu_index);
    }
    if (menu == NULL || item_index < 0 ||
        (size_t)item_index >= menu->item_count) {
        return;
    }
    int indent = 1;
    int box_w = 1;
    dropdown_geometry(ed, cols, &indent, &box_w);
    int inner = box_w - 2;
    if (inner < 0) {
        inner = 0;
    }
    const menu_item_t *item = &menu->items[item_index];
    bool separator = (item->action == ACT_NONE);
    bool selected = !separator && item_index == ed->menu_sel;

    sb_printf(sb, "\x1b[%d;%dH", screen_row, indent);

    if (separator) {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_DIM);
        if (box_w > 0) {
            sb_putc(sb, '|');
        }
        for (int i = 0; i < inner; i++) sb_putc(sb, '-');
        if (box_w > 1) {
            sb_putc(sb, '|');
        }
        sb_puts(sb, "\x1b[0m");
        return;
    }

    if (selected) {
        append_bg(sb, TC_MODE_NORMAL_BG);
        append_fg(sb, TC_MODE_NORMAL_FG);
        sb_putc(sb, '|');
        append_fg(sb, TC_MODE_NORMAL_FG);
    } else {
        append_bg(sb, TC_STATUS_BG);
        append_fg(sb, TC_DIM);
        sb_putc(sb, '|');
        append_fg(sb, TC_BAR_FG);
    }

    int used = 0;
    if (inner > 0) {
        sb_putc(sb, ' ');
        used++;
    }
    const action_def_t *ad = action_get(item->action);
    const char *label = item->label != NULL
        ? item->label
        : (ad != NULL ? ad->label : "");
    char hint[32];
    hint[0] = '\0';
    bool has_hint = keymap_hint(item->action, hint, sizeof(hint));
    int hint_len = has_hint ? (int)strlen(hint) : 0;
    int label_avail = inner - used;
    if (has_hint && label_avail > hint_len + 2) {
        label_avail -= hint_len + 2;
    }
    int label_len = (int)strlen(label);
    if (label_len > label_avail) {
        label_len = label_avail;
    }
    if (label_len < 0) {
        label_len = 0;
    }
    if (selected) {
        append_bold(sb);
    }
    sb_append(sb, label, (size_t)label_len);
    if (selected) {
        append_unbold(sb);
    }
    used += label_len;

    if (has_hint) {
        int gap = inner - used - hint_len - 1;
        if (gap >= 2) {
            sb_spaces(sb, gap);
            used += gap;
            append_fg(sb, selected ? TC_MODE_NORMAL_FG : TC_PATH);
            sb_append(sb, hint, (size_t)hint_len);
            used += hint_len;
        }
    }
    if (used < inner) {
        sb_spaces(sb, inner - used);
    }

    if (box_w > 1) {
        if (selected) {
            append_fg(sb, TC_MODE_NORMAL_FG);
        } else {
            append_fg(sb, TC_DIM);
        }
        sb_putc(sb, '|');
    }
    sb_puts(sb, "\x1b[0m");
}

static void build_status_row(sb_t *sb, editor_t *ed, int cols,
                             int *out_prompt_col) {
    document_t *doc = render_doc(ed);
    *out_prompt_col = 2;

    const char *badge = "";
    theme_color_t badge_bg = TC_MODE_CMD_BG;
    theme_color_t badge_fg = TC_MODE_CMD_FG;
    const char *left = "";
    const char *right = "";
    char left_buf[MESSAGE_CAP + 64];
    left_buf[0] = '\0';
    bool is_prompt = false;
    const char *prefix = "";
    bool left_is_message = false;

    if (ed->help_visible) {
        badge = L("badge.help", " HELP ");
        left = L("status.help", " Help - press any key to close");
        right = " ";
    } else if (ed->quick_open) {
        badge = L("badge.quick_open", " QUICK OPEN ");
        snprintf(left_buf, sizeof(left_buf), L("status.matches", " %zu match%s"),
                 ed->quick_view.count, ed->quick_view.count == 1 ? "" : "es");
        left = left_buf;
        right = L("hint.open_cancel", " Enter Open  Esc Cancel ");
    } else if (ed->menu_state != MENU_CLOSED) {
        badge = ed->menu_state == MENU_DROPDOWN ? L("badge.menu", " MENU ")
                                                : L("badge.top_bar", " TOP BAR ");
        const menu_def_t *menu = NULL;
        if (ed->menu_index >= 0 && (size_t)ed->menu_index < menu_count()) {
            menu = menu_at((size_t)ed->menu_index);
        }
        snprintf(left_buf, sizeof(left_buf), " %s",
                 menu != NULL ? menu->title : "Menu");
        left = left_buf;
        right = ed->menu_state == MENU_DROPDOWN
            ? L("hint.select_run_close", " Up/Down Select  Enter Run  Esc Close ")
            : L("hint.menu_open_close", " Left/Right Menu  Enter Open  Esc Close ");
    } else if (ed->config_editor_open) {
        badge = L("badge.config", " CONFIG ");
        badge_bg = TC_MODE_CMD_BG;
        badge_fg = TC_MODE_CMD_FG;
        right = L("hint.config", " Enter Change  t Target  s Save  c Copy Project  p Project  Esc Close ");
    } else if (is_prompt_mode_render(ed->mode)) {
        is_prompt = true;
        switch (ed->mode) {
            case MODE_COMMAND:
                badge = L("badge.command", " COMMAND ");
                prefix = ":";
                right = L("hint.run_cancel", " Enter Run  Esc Cancel ");
                break;
            case MODE_SEARCH:
                badge = L("badge.search", " SEARCH ");
                prefix = "/";
                right = L("hint.find_cancel", " Enter Find  Esc Cancel ");
                break;
            case MODE_OPEN:
                badge = L("badge.open", " OPEN ");
                prefix = L("prefix.open", "open: ");
                right = L("hint.open_cancel", " Enter Open  Esc Cancel ");
                break;
            case MODE_OPEN_FOLDER:
                badge = L("badge.open_folder", " FOLDER ");
                prefix = L("prefix.open_folder", "folder: ");
                right = L("hint.open_cancel", " Enter Open  Esc Cancel ");
                break;
            case MODE_RENAME:
                badge = L("badge.rename", " RENAME ");
                prefix = L("prefix.rename", "rename: ");
                right = L("hint.rename_cancel", " Enter Rename  Esc Cancel ");
                break;
            case MODE_WORKSPACE_SYMBOL:
                badge = L("badge.symbols", " SYMBOLS ");
                prefix = L("prefix.symbols", "symbols: ");
                right = L("hint.search_cancel", " Enter Search  Esc Cancel ");
                break;
            case MODE_PROJECT_FIND:
                badge = L("badge.find", " FIND ");
                prefix = L("prefix.find", "find: ");
                right = L("hint.search_cancel", " Enter Search  Esc Cancel ");
                break;
            case MODE_PROJECT_REPLACE_FIND:
                badge = L("badge.replace", " REPLACE ");
                prefix = L("prefix.replace", "replace: ");
                right = L("hint.next_cancel", " Enter Next  Esc Cancel ");
                break;
            case MODE_PROJECT_REPLACE_WITH:
                badge = L("badge.replace", " REPLACE ");
                prefix = L("prefix.with", "with: ");
                right = L("hint.replace_cancel", " Enter Replace  Esc Cancel ");
                break;
            case MODE_SURROUND:
                badge = L("badge.surround", " SURROUND ");
                prefix = L("prefix.pair", "pair: ");
                right = L("hint.wrap_cancel", " Enter Wrap  Esc Cancel ");
                break;
            case MODE_SNIPPET:
                badge = L("badge.snippet", " SNIPPET ");
                prefix = L("prefix.snippet", "snippet: ");
                right = L("hint.insert_cancel", " Enter Insert  Esc Cancel ");
                break;
            case MODE_TASK:
                badge = L("badge.task", " TASK ");
                prefix = L("prefix.task", "task: ");
                right = L("hint.run_cancel", " Enter Run  Esc Cancel ");
                break;
            case MODE_GIT_COMMIT:
                badge = L("badge.commit", " COMMIT ");
                prefix = L("prefix.commit", "commit: ");
                right = L("hint.commit_cancel", " Enter Commit  Esc Cancel ");
                break;
            case MODE_SAVE_AS:
            default:
                badge = L("badge.save_as", " SAVE AS ");
                prefix = L("prefix.save", "save: ");
                right = L("hint.save_cancel", " Enter Save  Esc Cancel ");
                break;
        }
    } else if (ed->focus == FOCUS_EXPLORER) {
        badge = L("badge.explorer", " EXPLORER ");
        badge_bg = TC_MODE_NORMAL_BG;
        badge_fg = TC_MODE_NORMAL_FG;
        right = L("hint.explorer", " Enter Open  Tab Views  +/- Resize  Esc Editor ");
    } else if (ed->focus == FOCUS_BOTTOM) {
        badge = L("badge.panel", " PANEL ");
        badge_bg = TC_MODE_NORMAL_BG;
        badge_fg = TC_MODE_NORMAL_FG;
        right = L("hint.panel", " Tab Switch  +/- Resize  Esc Editor ");
    } else if (ed->mode == MODE_CONFLICT) {
        badge = L("badge.conflict", " CONFLICT ");
        badge_bg = TC_MODE_CMD_BG;
        badge_fg = TC_MODE_CMD_FG;
        right = L("hint.conflict", " o Ours  t Theirs  b Both  x Delete  n/p Next/Prev  Esc Exit ");
    } else if (ed->mode == MODE_INSERT) {
        badge = L("badge.insert", " INSERT ");
        badge_bg = TC_MODE_INSERT_BG;
        badge_fg = TC_MODE_INSERT_FG;
        right = L("hint.insert", " Esc Normal  Ctrl+S Save  Ctrl+Q Quit ");
    } else {
        badge = L("badge.normal", " NORMAL ");
        badge_bg = TC_MODE_NORMAL_BG;
        badge_fg = TC_MODE_NORMAL_FG;
        right = L("hint.normal", " i Insert  : Command  / Search  Alt Menu ");
    }

    sb_puts(sb, "\x1b[0m");

    int badge_len = (int)strlen(badge);
    int take_badge = min_int(badge_len, cols);
    int remaining = cols - take_badge;

    if (!is_prompt) {
        if (left_buf[0] == '\0') {
            if (ed->mode == MODE_CONFLICT) {
                snprintf(left_buf, sizeof(left_buf), L("status.conflict_count", " Conflict %d/%d"),
                         ed->conflict_total > 0 ? ed->conflict_index + 1 : 0,
                         ed->conflict_total);
                left = left_buf;
            } else if (ed->message[0] != '\0') {
                snprintf(left_buf, sizeof(left_buf), " %s", ed->message);
                left = left_buf;
                left_is_message = true;
            } else if (ed->config_editor_open) {
                left = L("title.config_editor", " UI Config Editor");
            } else if (ed->focus == FOCUS_EXPLORER) {
                snprintf(left_buf, sizeof(left_buf), L("status.explorer_view", " Explorer: %s"),
                         explorer_view_name(ed->explorer.view));
                left = left_buf;
            } else if (ed->focus == FOCUS_BOTTOM) {
                if (ed->bottom_tab == 1) {
                    int used = 0, active_no = 0;
                    for (int i = 0; i < SHELLTERM_MAX; i++) {
                        if (ed->terms.terms[i].used) {
                            used++;
                            if (i == ed->terms.active) active_no = used;
                        }
                    }
                    if (used > 0) {
                        snprintf(left_buf, sizeof(left_buf),
                                 L("status.panel_terminal_n", " Panel: Terminal %d/%d"),
                                 active_no, used);
                    } else {
                        snprintf(left_buf, sizeof(left_buf),
                                 L("status.panel_terminal", " Panel: Terminal"));
                    }
                } else {
                    snprintf(left_buf, sizeof(left_buf), L("status.panel", " Panel: %s"),
                             ed->bottom_tab == 0
                                 ? L("tab.problems_plain", "Problems")
                                 : L("tab.output_plain", "Output"));
                }
                left = left_buf;
            } else if (doc != NULL) {
                const char *branch = git_branch(&ed->git);
                if (branch != NULL && *branch != '\0') {
                    if (ed->config.nerd_font) {
                        snprintf(left_buf, sizeof(left_buf),
                                 L("status.position_branch_icon",
                                   " Ln %d, Col %d  \ue702 %s"),
                                 doc->buf.cursor.line + 1,
                                 doc->buf.cursor.pos + 1, branch);
                    } else {
                        snprintf(left_buf, sizeof(left_buf),
                                 L("status.position_branch", " Ln %d, Col %d  [%s]"),
                                 doc->buf.cursor.line + 1,
                                 doc->buf.cursor.pos + 1, branch);
                    }
                } else {
                    snprintf(left_buf, sizeof(left_buf),
                             L("status.position", " Ln %d, Col %d"),
                             doc->buf.cursor.line + 1,
                             doc->buf.cursor.pos + 1);
                }
                left = left_buf;
            } else {
                left = "";
            }
        }
        int left_len = (int)strlen(left);
        int right_len = (int)strlen(right);
        int take_left = min_int(left_len, remaining);
        remaining -= take_left;
        int take_right = min_int(right_len, remaining);
        remaining -= take_right;
        int gap = remaining;

        append_bg(sb, badge_bg);
        append_fg(sb, badge_fg);
        append_bold(sb);
        sb_append(sb, badge, (size_t)take_badge);
        append_unbold(sb);

        append_bg(sb, TC_STATUS_BG);
        if (left_is_message) {
            append_fg(sb, ed->message_error ? TC_ERROR : TC_OK);
        } else {
            append_fg(sb, TC_BAR_FG);
        }
        sb_append(sb, left, (size_t)take_left);
        sb_spaces(sb, gap);
        append_fg(sb, TC_DIM);
        sb_append(sb, right, (size_t)take_right);
        sb_puts(sb, "\x1b[0m");
        return;
    }

    int prefix_len = (int)strlen(prefix);
    int prompt_len = (int)ed->prompt_len;
    int right_len = (int)strlen(right);

    int take_prefix = min_int(prefix_len, remaining);
    remaining -= take_prefix;
    int take_prompt = min_int(prompt_len, remaining);
    remaining -= take_prompt;
    int take_right = min_int(right_len, remaining);
    remaining -= take_right;
    int gap = remaining;

    append_bg(sb, badge_bg);
    append_fg(sb, badge_fg);
    append_bold(sb);
    sb_append(sb, badge, (size_t)take_badge);
    append_unbold(sb);

    append_bg(sb, TC_STATUS_BG);
    append_fg(sb, TC_PROMPT_FG);
    sb_append(sb, prefix, (size_t)take_prefix);
    sb_append(sb, ed->prompt, (size_t)take_prompt);
    sb_spaces(sb, gap);
    append_fg(sb, TC_DIM);
    sb_append(sb, right, (size_t)take_right);
    sb_puts(sb, "\x1b[0m");

    int col = take_badge + take_prefix + take_prompt + 1;
    if (col > cols) {
        col = cols;
    }
    if (col < 1) {
        col = 1;
    }
    *out_prompt_col = col;
}

/* ---------- frame ---------- */

typedef struct {
    int rows;
    int cols;
    int menu_row;
    int tab_row;
    int content_top;
    int page_rows;
    int content_rows;
    int status_row;
    int editor_left;
    int editor_width;
    bool show_explorer;
    bool explorer_left;
    int explorer_x0;
    int explorer_width;
    bool show_bottom;
    int bottom_top;
    int bottom_rows;
} layout_t;

static void compute_layout(editor_t *ed, layout_t *lo) {
    int rows = 24;
    int cols = 80;
    terminal_get_size(&rows, &cols);
    if (rows < 3) {
        rows = 3;
    }
    if (cols < 1) {
        cols = 1;
    }
    lo->rows = rows;
    lo->cols = cols;
    lo->menu_row = 1;
    bool show_tabs = ed->config.show_tabs && rows >= 4;
    lo->tab_row = show_tabs ? 2 : 0;
    lo->content_top = show_tabs ? 3 : 2;
    lo->status_row = rows;
    lo->page_rows = lo->status_row - lo->content_top;
    if (lo->page_rows < 1) {
        lo->page_rows = 1;
    }

    lo->show_bottom = ed->config.show_bottom_panel && !ed->welcome_visible &&
                      lo->page_rows >= 9;
    lo->bottom_rows = 0;
    lo->bottom_top = lo->status_row;
    if (lo->show_bottom) {
        int height = ed->config.bottom_panel_height;
        if (height < 4) {
            height = 4;
        }
        int max_height = lo->page_rows - 3;
        if (height > max_height) {
            height = max_height;
        }
        lo->bottom_rows = height;
        lo->bottom_top = lo->status_row - height;
    }
    lo->content_rows = lo->show_bottom
        ? (lo->bottom_top - lo->content_top)
        : lo->page_rows;
    if (lo->content_rows < 1) {
        lo->content_rows = 1;
    }

    lo->editor_left = 1;
    lo->editor_width = cols;
    lo->show_explorer = false;
    lo->explorer_left = ed->config.explorer_position == SIDEBAR_LEFT;
    lo->explorer_x0 = 0;
    lo->explorer_width = 0;
    if (ed->config.show_explorer && !ed->welcome_visible &&
        cols >= 40 && lo->content_rows >= 2) {
        int width = ed->config.explorer_width;
        if (width < 12) {
            width = 12;
        }
        if (width > 60) {
            width = 60;
        }
        int max_width = cols - 21;
        if (width > max_width) {
            width = max_width;
        }
        if (width >= 12) {
            lo->show_explorer = true;
            lo->explorer_width = width;
            int block = width + 1;
            if (lo->explorer_left) {
                lo->explorer_x0 = 1;
                lo->editor_left = block + 1;
                lo->editor_width = cols - block;
            } else {
                lo->editor_left = 1;
                lo->editor_width = cols - block;
                lo->explorer_x0 = cols - width + 1;
            }
        }
    }

    ed->ui_rows = rows;
    ed->ui_cols = cols;
    ed->ui_content_top = lo->content_top;
    ed->ui_tab_row = lo->tab_row;
    ed->ui_editor_left = lo->editor_left;
    ed->ui_editor_width = lo->editor_width;
    ed->ui_editor_top = lo->content_top;
    ed->ui_editor_rows = lo->content_rows;
    ed->ui_explorer_x0 = lo->show_explorer ? lo->explorer_x0 : 0;
    ed->ui_explorer_x1 = lo->show_explorer
        ? lo->explorer_x0 + lo->explorer_width - 1
        : 0;
    ed->ui_explorer_top = lo->content_top;
    ed->ui_explorer_rows = lo->content_rows;
    ed->ui_explorer_border_x = 0;
    if (lo->show_explorer) {
        ed->ui_explorer_border_x = lo->explorer_left
            ? lo->explorer_width + 1
            : lo->editor_width + 1;
    }
    for (int i = 0; i < EXPLORER_VIEW_COUNT; i++) {
        ed->ui_explorer_tab_x0[i] = 0;
        ed->ui_explorer_tab_x1[i] = 0;
    }
    ed->ui_bottom_top = lo->show_bottom ? lo->bottom_top : 0;
    ed->ui_bottom_border_row = lo->show_bottom ? lo->bottom_top : 0;
    ed->ui_bottom_rows = lo->show_bottom ? lo->bottom_rows : 0;
    if (!lo->show_explorer && ed->focus == FOCUS_EXPLORER) {
        ed->focus = FOCUS_EDITOR;
    }
    if (!lo->show_bottom && ed->focus == FOCUS_BOTTOM) {
        ed->focus = FOCUS_EDITOR;
    }
    if (lo->show_bottom && lo->bottom_rows > 0) {
        shellterm_resize_active(&ed->terms, lo->bottom_rows - 2, cols);
    }
    for (int i = 0; i < 2; i++) {
        ed->ui_bottom_tab_x0[i] = 0;
        ed->ui_bottom_tab_x1[i] = 0;
    }
}

void render_editor(editor_t *ed) {
    theme_apply(ed->config.high_contrast ? THEME_MONO : ed->config.theme,
                ed->config.colors);

    layout_t lo;
    compute_layout(ed, &lo);
    int rows = lo.rows;
    int cols = lo.cols;
    int content_rows = lo.content_rows;
    document_t *doc = render_doc(ed);

    int tab_width = ed->config.tab_width;
    if (tab_width < 1) tab_width = 8;
    int editor_cols = lo.editor_width;
    int cursor_visual = 0;

    if (doc != NULL && doc->buf.line_count > 0) {
        buffer_t *buf = &doc->buf;
        int scrolloff = ed->config.scrolloff;
        if (scrolloff < 0) scrolloff = 0;
        int max_so = (content_rows - 1) / 2;
        if (scrolloff > max_so) scrolloff = max_so;
        bool wrap = ed->config.word_wrap;
        int active_w = editor_cols;
        if (ed->split_open && ed->doc_count > 1 && editor_cols >= 10) {
            int left_w = editor_split_left_width(editor_cols, ed->split_percent);
            active_w = ed->split_focus == 0 ? left_w : editor_cols - left_w - 1;
        }
        int digits = count_digits(buf->line_count > 0 ? buf->line_count : 1);
        int gutter = ed->config.line_numbers != LINE_NUMBERS_OFF ? digits + 1 : 0;
        if (gutter >= active_w) gutter = 0;
        int text_width = active_w - gutter;
        if (text_width < 1) text_width = 1;
        if (wrap) wrap_ensure(doc, text_width, tab_width);
        if (wrap && doc->wrap_valid) {
            int cursor_vrow = wrap_row_for_pos(doc, buf->cursor.line,
                                               buf->cursor.pos, tab_width);
            if (cursor_vrow < doc->scroll_top + scrolloff)
                doc->scroll_top = cursor_vrow - scrolloff;
            if (cursor_vrow >= doc->scroll_top + content_rows - scrolloff)
                doc->scroll_top = cursor_vrow - content_rows + scrolloff + 1;
            if (doc->scroll_top < 0) doc->scroll_top = 0;
            int max_top = (int)wrap_total_rows(doc) - content_rows;
            if (max_top < 0) max_top = 0;
            if (doc->scroll_top > max_top) doc->scroll_top = max_top;
        } else {
            if (buf->cursor.line < doc->scroll_top + scrolloff) {
                doc->scroll_top = buf->cursor.line - scrolloff;
            }
            if (buf->cursor.line >= doc->scroll_top + content_rows - scrolloff) {
                doc->scroll_top = buf->cursor.line - content_rows + scrolloff + 1;
            }
            if (doc->scroll_top < 0) doc->scroll_top = 0;
            int max_top = (int)buf->line_count - content_rows;
            if (max_top < 0) max_top = 0;
            if (doc->scroll_top > max_top) doc->scroll_top = max_top;
            while ((size_t)doc->scroll_top < buf->line_count &&
                   render_line_hidden(doc, doc->scroll_top)) {
                doc->scroll_top++;
            }
        }
    } else if (doc != NULL) {
        doc->scroll_top = 0;
    }
    if (doc != NULL) {
        bool lazy = doc->buf.line_count > syntax_lazy_threshold();
        int syntax_line = doc->scroll_top;
        if (ed->config.word_wrap && doc->wrap_valid) {
            int ss = 0;
            int l = wrap_row_line(doc, doc->scroll_top, &ss, NULL);
            if (l >= 0) syntax_line = l;
        }
        if (lazy) {
            if (doc->highlights_dirty || !doc->syntax_view_valid ||
                doc->syntax_view_start != syntax_line ||
                doc->syntax_view_rows != content_rows) {
                syntax_highlight_viewport(doc, syntax_line, content_rows);
            }
        } else if (doc->highlights_dirty) {
            syntax_highlight_document(doc);
        }
    }

    if (doc != NULL) {
        if (ed->split_open && ed->doc_count > 1 && editor_cols >= 10) {
            int left_w = editor_split_left_width(editor_cols, ed->split_percent);
            int right_w = editor_cols - left_w - 1;
            for (int pi = 0; pi < 2; pi++) {
                int di = ed->pane_docs[pi];
                if (di >= 0 && (size_t)di < ed->doc_count) {
                    int w = pi == 0 ? left_w : right_w;
                    prepare_doc_view(&ed->docs[di], w, tab_width,
                                     &ed->config,
                                     &ed->docs[di] == doc ? &cursor_visual
                                                          : NULL);
                }
            }
            prepare_doc_view(doc, ed->split_focus == 0 ? left_w : right_w,
                             tab_width, &ed->config, &cursor_visual);
        } else {
            prepare_doc_view(doc, editor_cols, tab_width, &ed->config,
                             &cursor_visual);
        }
    }

    bracket_pair_t brackets = {0};
    if (doc != NULL && !ed->help_visible) {
        find_bracket_pair_cached(doc, &brackets);
    }
    if (doc != NULL) {
        highlight_layer_sort(&doc->highlights);
        highlight_layer_sort(&doc->syntax);
    }

    bool full_redraw = (rows != row_cache_rows || cols != row_cache_cols);
    if (rows > row_cache_cap) {
        int next_cap = row_cache_cap == 0 ? 24 : row_cache_cap;
        while (next_cap < rows) {
            next_cap *= 2;
        }
        cached_row_t *next =
            realloc(row_cache, (size_t)next_cap * sizeof(*next));
        if (next != NULL) {
            for (int i = row_cache_cap; i < next_cap; i++) {
                next[i].data = NULL;
                next[i].len = 0;
                next[i].cap = 0;
            }
            row_cache = next;
            row_cache_cap = next_cap;
        } else {
            full_redraw = true;
        }
    }
    if (row_cache == NULL || rows > row_cache_cap) {
        full_redraw = true;
    }

    sb_clear(&frame);
    sb_puts(&frame, "\x1b[?25l");

    int prompt_col = 2;
    const menu_def_t *dropdown = NULL;
    if (ed->menu_state == MENU_DROPDOWN && ed->menu_index >= 0 &&
        (size_t)ed->menu_index < menu_count()) {
        dropdown = menu_at((size_t)ed->menu_index);
    }
    if (lo.show_explorer) {
        if (ed->explorer.view == EXPLORER_VIEW_OUTLINE) {
            int list_rows = lo.content_rows - 2;
            if (list_rows < 1) list_rows = 1;
            document_t *active_doc = render_doc(ed);
            size_t count = ed->lsp != NULL
                ? lsp_outline_count(ed->lsp, active_doc) : 0;
            explorer_t *ex = &ed->explorer;
            if (count == 0) {
                ex->outline_selected = 0;
                ex->outline_scroll = 0;
            } else {
                if (ex->outline_selected < 0) ex->outline_selected = 0;
                if ((size_t)ex->outline_selected >= count) {
                    ex->outline_selected = (int)count - 1;
                }
                if (ex->outline_scroll > ex->outline_selected) {
                    ex->outline_scroll = ex->outline_selected;
                }
                if (ex->outline_selected >= ex->outline_scroll + list_rows) {
                    ex->outline_scroll = ex->outline_selected - list_rows + 1;
                }
                int max_scroll = (int)count - list_rows;
                if (max_scroll < 0) max_scroll = 0;
                if (ex->outline_scroll > max_scroll) ex->outline_scroll = max_scroll;
                if (ex->outline_scroll < 0) ex->outline_scroll = 0;
            }
        } else if (ed->explorer.view == EXPLORER_VIEW_GIT) {
            int list_rows = lo.content_rows - 2;
            if (list_rows < 1) list_rows = 1;
            explorer_t *ex = &ed->explorer;
            size_t count = ed->git.in_repo ? ed->git.count : 0;
            if (count == 0) {
                ex->git_selected = 0;
                ex->git_scroll = 0;
            } else {
                if (ex->git_selected < 0) ex->git_selected = 0;
                if ((size_t)ex->git_selected >= count) {
                    ex->git_selected = (int)count - 1;
                }
                if (ex->git_scroll > ex->git_selected) {
                    ex->git_scroll = ex->git_selected;
                }
                if (ex->git_selected >= ex->git_scroll + list_rows) {
                    ex->git_scroll = ex->git_selected - list_rows + 1;
                }
                int max_scroll = (int)count - list_rows;
                if (max_scroll < 0) max_scroll = 0;
                if (ex->git_scroll > max_scroll) ex->git_scroll = max_scroll;
                if (ex->git_scroll < 0) ex->git_scroll = 0;
            }
        } else {
            explorer_ensure_visible(&ed->explorer, lo.content_rows - 2);
        }
    }
    const lsp_popup_t *lsp_popup =
        ed->lsp != NULL ? lsp_popup_get(ed->lsp) : NULL;
    bool has_lsp_popup = lsp_popup != NULL && lsp_popup->active &&
        !ed->help_visible && !ed->quick_open && !ed->config_editor_open &&
        dropdown == NULL && ed->menu_state == MENU_CLOSED;
    int lsp_popup_top = 0;
    int lsp_popup_rows = 0;
    if (has_lsp_popup) {
        int max_rows = lo.page_rows;
        if (max_rows > 14) max_rows = 14;
        int content_rows_popup = 0;
        if (lsp_popup->kind == LSP_POPUP_HOVER ||
            lsp_popup->kind == LSP_POPUP_SIGNATURE) {
            content_rows_popup = popup_text_line_count(
                lsp_popup->message, cols - 4);
        } else {
            content_rows_popup = (int)lsp_popup->count;
        }
        lsp_popup_rows = content_rows_popup + 2;
        if (lsp_popup_rows > max_rows) lsp_popup_rows = max_rows;
        if (lsp_popup_rows < 3) lsp_popup_rows = 3;
        if (lsp_popup_rows > lo.page_rows) lsp_popup_rows = lo.page_rows;
        int list_rows = lsp_popup_rows - 2;
        if (list_rows < 1) list_rows = 1;
        if (lsp_popup->kind != LSP_POPUP_HOVER &&
            lsp_popup->kind != LSP_POPUP_SIGNATURE &&
            lsp_popup->count > 0) {
            lsp_popup_t *mp = (lsp_popup_t *)lsp_popup;
            if (mp->selected < 0) mp->selected = 0;
            if ((size_t)mp->selected >= mp->count) {
                mp->selected = (int)mp->count - 1;
            }
            if (mp->scroll > mp->selected) mp->scroll = mp->selected;
            if (mp->selected >= mp->scroll + list_rows) {
                mp->scroll = mp->selected - list_rows + 1;
            }
            int max_scroll = (int)mp->count - list_rows;
            if (max_scroll < 0) max_scroll = 0;
            if (mp->scroll > max_scroll) mp->scroll = max_scroll;
            if (mp->scroll < 0) mp->scroll = 0;
        }
        lsp_popup_top = lo.content_top + lo.page_rows - lsp_popup_rows;
        if (lsp_popup_top < lo.content_top) lsp_popup_top = lo.content_top;
        ed->ui_lsp_popup_top = lsp_popup_top;
        ed->ui_lsp_popup_rows = lsp_popup_rows;
    } else {
        ed->ui_lsp_popup_top = 0;
        ed->ui_lsp_popup_rows = 0;
    }

    bool wf_overlay = ed->wf_overlay_open && !ed->help_visible &&
        !ed->quick_open && !ed->config_editor_open && dropdown == NULL &&
        ed->menu_state == MENU_CLOSED;
    if (wf_overlay) {
        int list_rows = lo.page_rows - 2;
        if (list_rows < 1) list_rows = 1;
        size_t count = ed->wf_overlay_kind == 0 ? ed->wf_results.count :
                       ed->wf_overlay_kind == 2 ? ed->task_errors.count :
                       ed->wf_overlay_kind == 3 ? ed->git.branch_count :
                       ed->wf_overlay_kind == 4 ? (size_t)ed->palette_count :
                       ed->wf_overlay_kind == 5 ? ed->bookmark_count :
                       ed->wf_overlay_kind == 6 ? ed->jump_count :
                       ed->wf_overlay_kind == 7 ? action_count()
                                                 : ed->wf_recent.count;
        if (ed->wf_overlay_sel < 0) ed->wf_overlay_sel = 0;
        if (count == 0) {
            ed->wf_overlay_sel = 0;
        } else if ((size_t)ed->wf_overlay_sel >= count) {
            ed->wf_overlay_sel = (int)count - 1;
        }
        if (ed->wf_overlay_scroll > ed->wf_overlay_sel) {
            ed->wf_overlay_scroll = ed->wf_overlay_sel;
        }
        if (ed->wf_overlay_sel >= ed->wf_overlay_scroll + list_rows) {
            ed->wf_overlay_scroll = ed->wf_overlay_sel - list_rows + 1;
        }
        int max_scroll = (int)count - list_rows;
        if (max_scroll < 0) max_scroll = 0;
        if (ed->wf_overlay_scroll > max_scroll) {
            ed->wf_overlay_scroll = max_scroll;
        }
        if (ed->wf_overlay_scroll < 0) ed->wf_overlay_scroll = 0;
    }

    ed->ui_config_list_top = 0;
    ed->ui_config_list_rows = 0;
    if (ed->config_editor_open) {
        int list_rows = lo.page_rows - 3;
        if (list_rows < 1) list_rows = 1;
        int count = settings_count();
        if (ed->config_editor_sel < 0) ed->config_editor_sel = 0;
        if (ed->config_editor_sel >= count) {
            ed->config_editor_sel = count > 0 ? count - 1 : 0;
        }
        if (ed->config_editor_scroll > ed->config_editor_sel) {
            ed->config_editor_scroll = ed->config_editor_sel;
        }
        if (ed->config_editor_sel >=
            ed->config_editor_scroll + list_rows) {
            ed->config_editor_scroll =
                ed->config_editor_sel - list_rows + 1;
        }
        int max_scroll = count - list_rows;
        if (max_scroll < 0) max_scroll = 0;
        if (ed->config_editor_scroll > max_scroll) {
            ed->config_editor_scroll = max_scroll;
        }
        if (ed->config_editor_scroll < 0) ed->config_editor_scroll = 0;
        ed->ui_config_list_top = lo.content_top + 1;
        ed->ui_config_list_rows = list_rows;
    }

    for (int r = 1; r <= rows; r++) {
        sb_clear(&row_buf);
        if (r == lo.menu_row) {
            build_menu_row(&row_buf, ed, cols);
        } else if (lo.tab_row > 0 && r == lo.tab_row) {
            build_tab_row(&row_buf, ed, cols);
        } else if (r == lo.status_row) {
            build_status_row(&row_buf, ed, cols, &prompt_col);
        } else {
            bool overlay = ed->help_visible || ed->quick_open ||
                           ed->config_editor_open;
            int ci = r - lo.content_top;
            if (wf_overlay && r >= lo.content_top &&
                r < lo.content_top + lo.page_rows) {
                build_workflow_overlay_row(&row_buf, ed,
                                           r - lo.content_top,
                                           lo.page_rows, cols);
            } else if (has_lsp_popup && r >= lsp_popup_top &&
                r < lsp_popup_top + lsp_popup_rows) {
                build_lsp_popup_row(&row_buf, ed, lsp_popup,
                                    r - lsp_popup_top, lsp_popup_rows, cols);
            } else if (overlay) {
                if (ed->help_visible) {
                    build_help_row(&row_buf, ci, cols);
                } else if (ed->quick_open) {
                    int preview_rows = lo.page_rows > 9 ? 3 : 0;
                    int list_rows = lo.page_rows - 1 - preview_rows;
                    if (list_rows < 2) list_rows = 2;
                    if (ci == 0) {
                        build_quick_prompt_row(&row_buf, ed, cols);
                    } else if (ci - 1 < list_rows) {
                        build_quick_list_row(&row_buf, ed, ci - 1,
                                             list_rows, cols);
                    } else if (preview_rows > 0) {
                        build_quick_preview_row(&row_buf, ed,
                                                ci - 1 - list_rows, cols);
                    }
                } else if (ed->config_editor_open) {
                    build_config_editor_row(&row_buf, ed, ci,
                                            lo.page_rows, cols);
                    if (dropdown != NULL && ci >= 0 &&
                        (size_t)ci < dropdown->item_count) {
                        build_dropdown_overlay(&row_buf, ed, ci, r, cols);
                    }
                }
            } else {
                if (lo.show_bottom && r >= lo.bottom_top) {
                    build_bottom_row(&row_buf, ed, r - lo.bottom_top, cols);
                } else if (lo.show_explorer) {
                    if (lo.explorer_left) {
                        build_explorer_row(&row_buf, ed, ci,
                                           lo.explorer_width);
                        build_pane_border(&row_buf, ed);
                        build_editor_content_row(&row_buf, ed, ci,
                                                 lo.editor_width, &brackets);
                    } else {
                        build_editor_content_row(&row_buf, ed, ci,
                                                 lo.editor_width, &brackets);
                        build_pane_border(&row_buf, ed);
                        build_explorer_row(&row_buf, ed, ci,
                                           lo.explorer_width);
                    }
                } else {
                    build_editor_content_row(&row_buf, ed, ci, cols, &brackets);
                }
                if (dropdown != NULL && ci >= 0 &&
                    (size_t)ci < dropdown->item_count) {
                    build_dropdown_overlay(&row_buf, ed, ci, r, cols);
                }
            }
        }
        cached_row_t *cached = NULL;
        bool row_changed = full_redraw;
        if (row_cache_cap >= rows) {
            cached = &row_cache[r - 1];
            if (cached->len != row_buf.len ||
                (row_buf.len > 0 &&
                 (cached->data == NULL ||
                  memcmp(cached->data, row_buf.data, row_buf.len) != 0))) {
                row_changed = true;
            }
        }
        if (row_changed) {
            if (cached != NULL) {
                if (cached->cap < row_buf.len) {
                    size_t next_cap = cached->cap == 0 ? 256 : cached->cap;
                    while (next_cap < row_buf.len) {
                        next_cap *= 2;
                    }
                    char *data = realloc(cached->data, next_cap);
                    if (data != NULL) {
                        cached->data = data;
                        cached->cap = next_cap;
                    }
                }
                if (cached->cap >= row_buf.len) {
                    if (row_buf.len > 0) {
                        memcpy(cached->data, row_buf.data, row_buf.len);
                    }
                    cached->len = row_buf.len;
                }
            }
            sb_printf(&frame, "\x1b[%d;1H\x1b[2K", r);
            if (row_buf.data != NULL) {
                sb_append(&frame, row_buf.data, row_buf.len);
            }
            sb_puts(&frame, "\x1b[0m");
        }
    }
    if (row_cache_cap >= rows) {
        row_cache_rows = rows;
        row_cache_cols = cols;
    } else {
        row_cache_rows = -1;
        row_cache_cols = -1;
    }

    bool cursor_visible = true;
    int cursor_row = 1;
    int cursor_col = 1;
    if (ed->help_visible || ed->config_editor_open || wf_overlay ||
        ed->menu_state != MENU_CLOSED) {
        cursor_visible = false;
    } else if (ed->quick_open) {
        cursor_row = lo.content_top;
        cursor_col = 4 + (int)ed->quick_len;
    } else if (is_prompt_mode_render(ed->mode)) {
        cursor_row = lo.status_row;
        cursor_col = prompt_col;
    } else if (doc != NULL && ed->focus == FOCUS_EDITOR) {
        int pane_left = lo.editor_left;
        int pane_w = lo.editor_width;
        if (ed->split_open && ed->doc_count > 1 && lo.editor_width >= 10) {
            int left_w = editor_split_left_width(lo.editor_width, ed->split_percent);
            if (ed->split_focus == 1) pane_left = lo.editor_left + left_w + 1;
            pane_w = ed->split_focus == 0 ? left_w
                                          : lo.editor_width - left_w - 1;
        }
        if (ed->config.word_wrap && doc->wrap_valid) {
            int vrow = wrap_row_for_pos(doc, doc->buf.cursor.line,
                                        doc->buf.cursor.pos, tab_width);
            int seg_start = 0;
            wrap_row_line(doc, vrow, &seg_start, NULL);
            cursor_row = lo.content_top + (vrow - doc->scroll_top);
            cursor_col = pane_left + doc->gutter + (cursor_visual - seg_start);
        } else {
            cursor_row = lo.content_top +
                         render_visible_rank(doc, doc->buf.cursor.line);
            cursor_col = pane_left + doc->gutter +
                         (cursor_visual - doc->left_col);
        }
        if (cursor_row < lo.content_top) {
            cursor_row = lo.content_top;
        }
        if (cursor_row > lo.content_top + content_rows - 1) {
            cursor_row = lo.content_top + content_rows - 1;
        }
        if (cursor_col < pane_left) {
            cursor_col = pane_left;
        }
        if (cursor_col > pane_left + pane_w - 1) {
            cursor_col = pane_left + pane_w - 1;
        }
    } else {
        cursor_visible = false;
    }
    if (cursor_col < 1) {
        cursor_col = 1;
    }
    if (cursor_col > cols) {
        cursor_col = cols;
    }
    if (cursor_row < 1) {
        cursor_row = 1;
    }
    if (cursor_row > rows) {
        cursor_row = rows;
    }

    sb_printf(&frame, "\x1b[%d;%dH", cursor_row, cursor_col);
    sb_puts(&frame, cursor_visible ? "\x1b[?25h" : "\x1b[?25l");
    write_all(frame.data, frame.len);
}

void render_trim_caches(void) {
    for (int i = 0; i < row_cache_cap; i++) {
        free(row_cache[i].data);
        row_cache[i].data = NULL;
        row_cache[i].len = 0;
        row_cache[i].cap = 0;
    }
    row_cache_rows = -1;
    row_cache_cols = -1;
    highlight_layer_free(&row_overlay);
    for (int i = 0; i < 3; i++) {
        if (row_sweeps[i].active != NULL &&
            row_sweeps[i].active != row_sweeps[i].inline_active) {
            free(row_sweeps[i].active);
        }
        row_sweeps[i].active = NULL;
        row_sweeps[i].count = 0;
        row_sweeps[i].cap = 0;
    }
    sb_free(&frame);
    sb_free(&row_buf);
}

void render_shutdown(void) {
    sb_free(&frame);
    sb_free(&row_buf);
    highlight_layer_free(&row_overlay);
    for (int i = 0; i < 3; i++) {
        if (row_sweeps[i].active != NULL &&
            row_sweeps[i].active != row_sweeps[i].inline_active) {
            free(row_sweeps[i].active);
        }
        row_sweeps[i].active = NULL;
        row_sweeps[i].count = 0;
        row_sweeps[i].cap = 0;
    }
    for (int i = 0; i < row_cache_cap; i++) {
        free(row_cache[i].data);
    }
    free(row_cache);
    row_cache = NULL;
    row_cache_cap = 0;
    row_cache_rows = 0;
    row_cache_cols = 0;
    applied_theme_id = -1;
    applied_colors_id = -1;
}
