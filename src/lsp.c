#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L

#include "lsp.h"

#include "editor.h"
#include "json.h"
#include "paths.h"
#include "syntax.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LSP_MAX_CLIENTS 16
#define LSP_MAX_DOCS 128
#define LSP_MAX_PENDING 64
#define LSP_MAX_POPUP_ITEMS 128
#define LSP_MAX_MESSAGE (16u * 1024u * 1024u)

typedef enum {
    LSP_REQ_INIT = 0,
    LSP_REQ_COMPLETION,
    LSP_REQ_HOVER,
    LSP_REQ_DEFINITION,
    LSP_REQ_DECLARATION,
    LSP_REQ_TYPE_DEF,
    LSP_REQ_IMPL,
    LSP_REQ_REFERENCES,
    LSP_REQ_RENAME,
    LSP_REQ_FORMAT,
    LSP_REQ_CODE_ACTION,
    LSP_REQ_DOC_SYMBOLS,
    LSP_REQ_WS_SYMBOLS,
    LSP_REQ_SIGNATURE,
    LSP_REQ_SEMANTIC,
    LSP_REQ_EXECUTE,
    LSP_REQ_PREPARE_CALL,
    LSP_REQ_INCOMING_CALLS,
    LSP_REQ_OUTGOING_CALLS,
    LSP_REQ_OUTLINE,
} lsp_req_kind_t;

typedef struct {
    char language[32];
    char command[512];
    pid_t pid;
    int read_fd;
    int write_fd;
    char *read_buf;
    size_t read_len;
    size_t read_cap;
    char *write_buf;
    size_t write_len;
    size_t write_off;
    size_t write_cap;
    int next_id;
    bool initializing;
    bool initialized;
    bool dead;
    int sync_kind;
    bool completion;
    bool hover;
    bool definition;
    bool declaration;
    bool type_definition;
    bool implementation;
    bool references;
    bool rename_provider;
    bool formatting;
    bool code_action;
    bool document_symbols;
    bool workspace_symbols;
    bool signature_help;
    bool semantic_tokens;
    char **semantic_types;
    size_t semantic_type_count;
} lsp_client_t;

typedef struct {
    bool used;
    int client;
    int id;
    lsp_req_kind_t kind;
    document_t *doc;
    int line;
    int byte_col;
    char *new_name;
    int version;
} lsp_pending_t;

typedef struct {
    document_t *doc;
    char *uri;
    char *path;
    char *language_id;
    int version;
    bool opened;
    int client;
    lsp_diagnostic_t *diagnostics;
    size_t diag_count;
    bool change_pending;
    uint64_t change_due_ms;
    bool semantic_pending;
    bool auto_complete;
    size_t synced_line_count;
    lsp_outline_symbol_t *outline;
    size_t outline_count;
    size_t outline_cap;
    bool outline_pending;
    bool outline_loaded;
    int outline_version;
    bool outline_supported;
} lsp_doc_t;

struct lsp_manager {
    editor_t *ed;
    lsp_client_t clients[LSP_MAX_CLIENTS];
    int client_count;
    lsp_doc_t docs[LSP_MAX_DOCS];
    int doc_count;
    lsp_pending_t pending[LSP_MAX_PENDING];
    lsp_popup_t popup;
    json_value_t *popup_payload;
    lsp_problem_t *problems;
    size_t problem_count;
    char root_path[1024];
    char root_uri[1200];
    bool env_disabled;
    bool env_force_enabled;
    json_value_t *call_item;
    int call_direction;
};

typedef struct {
    const char *language;
    const char *command;
} default_server_t;

static const default_server_t DEFAULT_SERVERS[] = {
    { "c", "clangd" },
    { "cpp", "clangd" },
    { "csharp", "omnisharp -lsp" },
    { "java", "jdtls" },
    { "javascript", "typescript-language-server --stdio" },
    { "typescript", "typescript-language-server --stdio" },
    { "python", "pyright-langserver --stdio" },
    { "python", "pylsp" },
    { "go", "gopls" },
    { "rust", "rust-analyzer" },
    { "zig", "zls" },
    { "dart", "dart language-server --protocol=lsp" },
    { "swift", "sourcekit-lsp" },
    { "kotlin", "kotlin-language-server" },
    { "scala", "metals" },
    { "ruby", "solargraph stdio" },
    { "perl", "perl-language-server" },
    { "lua", "lua-language-server" },
    { "php", "intelephense --stdio" },
    { "shellscript", "bash-language-server start" },
    { "powershell", "pwsh -NoLogo -NoProfile -Command Microsoft.PowerShell.EditorServices" },
    { "sql", "sqls" },
    { "json", "vscode-json-language-server --stdio" },
    { "yaml", "yaml-language-server --stdio" },
    { "toml", "taplo lsp stdio" },
    { "html", "vscode-html-language-server --stdio" },
    { "xml", "lemminx" },
    { "css", "vscode-css-language-server --stdio" },
    { "markdown", "marksman server" },
};

static void lsp_send_notification(lsp_manager_t *mgr, int ci,
                                  const char *method, const char *params_json);
static void send_position_params(lsp_manager_t *mgr, int ci,
                                 const char *method, document_t *doc,
                                 lsp_req_kind_t kind, const char *extra_key,
                                 const char *extra_value);

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

static char *dup_str(const char *s) {
    if (s == NULL) {
        return NULL;
    }
    size_t len = strlen(s);
    char *out = malloc(len + 1);
    if (out != NULL) {
        memcpy(out, s, len + 1);
    }
    return out;
}

static bool ci_equals(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static char *buffer_append(char **buf, size_t *len, size_t *cap,
                           const char *data, size_t n) {
    if (*len + n + 1 > *cap) {
        size_t next = *cap == 0 ? 256 : *cap;
        while (next < *len + n + 1) {
            next *= 2;
        }
        char *grown = realloc(*buf, next);
        if (grown == NULL) {
            return NULL;
        }
        *buf = grown;
        *cap = next;
    }
    memcpy(*buf + *len, data, n);
    *len += n;
    (*buf)[*len] = '\0';
    return *buf;
}

static bool percent_unreserved(unsigned char c) {
    return isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' ||
           c == '/';
}

static void path_to_uri(const char *path, char *out, size_t cap) {
    char abs_path[1024];
    if (path == NULL || *path == '\0') {
        snprintf(out, cap, "file:///");
        return;
    }
    if (path[0] == '/') {
        snprintf(abs_path, sizeof(abs_path), "%s", path);
    } else {
        char cwd[1024];
        if (getcwd(cwd, sizeof(cwd)) == NULL) {
            snprintf(cwd, sizeof(cwd), ".");
        }
        if (snprintf(abs_path, sizeof(abs_path), "%s/%s", cwd, path) >=
            (int)sizeof(abs_path)) {
            snprintf(abs_path, sizeof(abs_path), "%.*s", (int)sizeof(abs_path) - 1,
                     path);
        }
    }
    char resolved[1024];
    const char *use = abs_path;
    if (realpath(abs_path, resolved) != NULL) {
        use = resolved;
    }
    size_t pos = 0;
    const char *prefix = "file://";
    while (*prefix && pos + 1 < cap) {
        out[pos++] = *prefix++;
    }
    for (const unsigned char *p = (const unsigned char *)use;
         *p && pos + 4 < cap; p++) {
        if (percent_unreserved(*p)) {
            out[pos++] = (char)*p;
        } else {
            out[pos++] = '%';
            out[pos++] = "0123456789ABCDEF"[(*p >> 4) & 0xF];
            out[pos++] = "0123456789ABCDEF"[*p & 0xF];
        }
    }
    out[pos] = '\0';
}

static bool uri_to_path(const char *uri, char *out, size_t cap) {
    if (uri == NULL || strncmp(uri, "file://", 7) != 0) {
        return false;
    }
    const char *p = uri + 7;
    if (*p == '/') {
        /* local file */
    } else {
        const char *slash = strchr(p, '/');
        if (slash == NULL) {
            return false;
        }
        p = slash;
    }
    size_t pos = 0;
    while (*p && pos + 1 < cap) {
        if (*p == '%' && isxdigit((unsigned char)p[1]) &&
            isxdigit((unsigned char)p[2])) {
            char hex[3] = { p[1], p[2], '\0' };
            out[pos++] = (char)strtol(hex, NULL, 16);
            p += 3;
        } else {
            out[pos++] = *p++;
        }
    }
    out[pos] = '\0';
    return out[0] != '\0';
}

static int utf16_width(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static int byte_to_utf16_col(const char *text, size_t len, size_t byte_col) {
    if (byte_col > len) {
        byte_col = len;
    }
    size_t i = 0;
    int units = 0;
    while (i < byte_col) {
        unsigned char c = (unsigned char)text[i];
        int width = utf16_width(c);
        if (i + (size_t)width > len) {
            width = 1;
        }
        unsigned int cp = c;
        if (width == 2) {
            cp = ((c & 0x1F) << 6) | ((unsigned char)text[i + 1] & 0x3F);
        } else if (width == 3) {
            cp = ((c & 0x0F) << 12) |
                 (((unsigned char)text[i + 1] & 0x3F) << 6) |
                 ((unsigned char)text[i + 2] & 0x3F);
        } else if (width == 4) {
            cp = ((c & 0x07) << 18) |
                 (((unsigned char)text[i + 1] & 0x3F) << 12) |
                 (((unsigned char)text[i + 2] & 0x3F) << 6) |
                 ((unsigned char)text[i + 3] & 0x3F);
        }
        units += cp >= 0x10000 ? 2 : 1;
        i += (size_t)width;
    }
    return units;
}

static size_t utf16_col_to_byte(const char *text, size_t len, int col) {
    if (col <= 0) {
        return 0;
    }
    size_t i = 0;
    int units = 0;
    while (i < len && units < col) {
        unsigned char c = (unsigned char)text[i];
        int width = utf16_width(c);
        if (i + (size_t)width > len) {
            width = 1;
        }
        unsigned int cp = c;
        if (width == 2) {
            cp = ((c & 0x1F) << 6) | ((unsigned char)text[i + 1] & 0x3F);
        } else if (width == 3) {
            cp = ((c & 0x0F) << 12) |
                 (((unsigned char)text[i + 1] & 0x3F) << 6) |
                 ((unsigned char)text[i + 2] & 0x3F);
        } else if (width == 4) {
            cp = ((c & 0x07) << 18) |
                 (((unsigned char)text[i + 1] & 0x3F) << 12) |
                 (((unsigned char)text[i + 2] & 0x3F) << 6) |
                 ((unsigned char)text[i + 3] & 0x3F);
        }
        int w = cp >= 0x10000 ? 2 : 1;
        if (units + w > col) {
            break;
        }
        units += w;
        i += (size_t)width;
    }
    return i;
}

static void popup_item_clear(lsp_popup_item_t *item) {
    free(item->label);
    free(item->detail);
    free(item->insert_text);
    free(item->path);
    memset(item, 0, sizeof(*item));
}

static void popup_clear(lsp_manager_t *mgr) {
    lsp_popup_t *popup = &mgr->popup;
    free(popup->title);
    free(popup->message);
    for (size_t i = 0; i < popup->count; i++) {
        popup_item_clear(&popup->items[i]);
    }
    free(popup->items);
    popup->items = NULL;
    popup->title = NULL;
    popup->message = NULL;
    popup->count = 0;
    popup->selected = 0;
    popup->scroll = 0;
    popup->kind = LSP_POPUP_NONE;
    popup->active = false;
    if (mgr->popup_payload != NULL) {
        json_free(mgr->popup_payload);
        mgr->popup_payload = NULL;
    }
}

static void popup_init(lsp_manager_t *mgr, lsp_popup_kind_t kind,
                       const char *title) {
    popup_clear(mgr);
    mgr->popup.active = true;
    mgr->popup.kind = kind;
    mgr->popup.title = dup_str(title);
}

static lsp_popup_item_t *popup_add_item(lsp_manager_t *mgr) {
    lsp_popup_t *popup = &mgr->popup;
    if (popup->count >= LSP_MAX_POPUP_ITEMS) {
        return NULL;
    }
    lsp_popup_item_t *items =
        realloc(popup->items, (popup->count + 1) * sizeof(*items));
    if (items == NULL) {
        return NULL;
    }
    popup->items = items;
    lsp_popup_item_t *item = &popup->items[popup->count++];
    memset(item, 0, sizeof(*item));
    return item;
}

static void doc_state_clear(lsp_doc_t *state) {
    free(state->uri);
    free(state->path);
    free(state->language_id);
    for (size_t i = 0; i < state->diag_count; i++) {
        free(state->diagnostics[i].message);
        free(state->diagnostics[i].source);
    }
    free(state->diagnostics);
    for (size_t i = 0; i < state->outline_count; i++) {
        free(state->outline[i].name);
        free(state->outline[i].detail);
    }
    free(state->outline);
    memset(state, 0, sizeof(*state));
}

static void rebuild_problems(lsp_manager_t *mgr) {
    for (size_t i = 0; i < mgr->problem_count; i++) {
        free(mgr->problems[i].path);
        free(mgr->problems[i].message);
        free(mgr->problems[i].source);
    }
    free(mgr->problems);
    mgr->problems = NULL;
    mgr->problem_count = 0;
    size_t total = 0;
    for (int d = 0; d < mgr->doc_count; d++) {
        total += mgr->docs[d].diag_count;
    }
    if (total == 0) {
        return;
    }
    mgr->problems = calloc(total, sizeof(*mgr->problems));
    if (mgr->problems == NULL) {
        return;
    }
    for (int d = 0; d < mgr->doc_count; d++) {
        lsp_doc_t *state = &mgr->docs[d];
        for (size_t i = 0; i < state->diag_count; i++) {
            lsp_problem_t *prob = &mgr->problems[mgr->problem_count++];
            lsp_diagnostic_t *diag = &state->diagnostics[i];
            prob->path = dup_str(state->path != NULL ? state->path :
                                 (state->doc != NULL
                                      ? document_title(state->doc) : ""));
            prob->line = diag->line;
            prob->column = diag->start_col;
            prob->severity = diag->severity;
            prob->message = dup_str(diag->message != NULL ? diag->message : "");
            prob->source = dup_str(diag->source);
        }
    }
}

static lsp_doc_t *find_doc_state(lsp_manager_t *mgr, document_t *doc) {
    for (int i = 0; i < mgr->doc_count; i++) {
        if (mgr->docs[i].doc == doc) {
            return &mgr->docs[i];
        }
    }
    return NULL;
}

static lsp_doc_t *find_doc_state_uri(lsp_manager_t *mgr, const char *uri) {
    for (int i = 0; i < mgr->doc_count; i++) {
        if (mgr->docs[i].uri != NULL &&
            strcmp(mgr->docs[i].uri, uri) == 0) {
            return &mgr->docs[i];
        }
    }
    return NULL;
}

static lsp_doc_t *ensure_doc_state(lsp_manager_t *mgr, document_t *doc) {
    lsp_doc_t *state = find_doc_state(mgr, doc);
    if (state != NULL) {
        return state;
    }
    if (mgr->doc_count >= LSP_MAX_DOCS || doc == NULL || doc->path == NULL) {
        return NULL;
    }
    state = &mgr->docs[mgr->doc_count++];
    memset(state, 0, sizeof(*state));
    state->doc = doc;
    state->path = dup_str(doc->path);
    char uri[1200];
    path_to_uri(doc->path, uri, sizeof(uri));
    state->uri = dup_str(uri);
    state->language_id = dup_str(language_lsp_id(doc->language));
    state->version = 1;
    state->client = -1;
    return state;
}

static int command_path_exists(const char *command) {
    char first[256];
    size_t pos = 0;
    bool quote = false;
    while (*command == ' ' || *command == '\t') {
        command++;
    }
    while (*command && *command != ' ' && *command != '\t') {
        if (*command == '\'' || *command == '"') {
            quote = !quote;
        } else if (pos + 1 < sizeof(first)) {
            first[pos++] = *command;
        }
        command++;
    }
    first[pos] = '\0';
    if (first[0] == '\0') {
        return 0;
    }
    if (strchr(first, '/') != NULL) {
        return access(first, X_OK) == 0;
    }
    const char *path = getenv("PATH");
    if (path == NULL) {
        return 0;
    }
    char copy[4096];
    snprintf(copy, sizeof(copy), "%s", path);
    char *save = NULL;
    for (char *dir = strtok_r(copy, ":", &save); dir != NULL;
         dir = strtok_r(NULL, ":", &save)) {
        char candidate[1024];
        snprintf(candidate, sizeof(candidate), "%s/%s",
                 *dir ? dir : ".", first);
        if (access(candidate, X_OK) == 0) {
            return 1;
        }
    }
    return 0;
}

static const char *config_lsp_override(const config_t *cfg,
                                       const char *language) {
    for (size_t i = 0; i < cfg->lsp_override_count; i++) {
        if (ci_equals(cfg->lsp_overrides[i].language, language)) {
            return cfg->lsp_overrides[i].command;
        }
    }
    return NULL;
}

static bool manager_lsp_disabled(lsp_manager_t *mgr) {
    if (mgr->env_disabled) {
        return true;
    }
    if (mgr->env_force_enabled) {
        return false;
    }
    return !mgr->ed->config.lsp_enabled;
}

static bool find_server_command(lsp_manager_t *mgr, const char *language,
                                char *out, size_t cap) {
    if (manager_lsp_disabled(mgr)) {
        return false;
    }
    const char *override = config_lsp_override(&mgr->ed->config, language);
    if (override != NULL) {
        if (ci_equals(override, "none") || ci_equals(override, "off") ||
            override[0] == '\0') {
            return false;
        }
        snprintf(out, cap, "%s", override);
        return true;
    }
    for (size_t i = 0; i < sizeof(DEFAULT_SERVERS) / sizeof(DEFAULT_SERVERS[0]); i++) {
        if (ci_equals(DEFAULT_SERVERS[i].language, language) &&
            command_path_exists(DEFAULT_SERVERS[i].command)) {
            snprintf(out, cap, "%s", DEFAULT_SERVERS[i].command);
            return true;
        }
    }
    return false;
}

static int find_client_by_command(lsp_manager_t *mgr, const char *command) {
    for (int i = 0; i < mgr->client_count; i++) {
        if (!mgr->clients[i].dead &&
            strcmp(mgr->clients[i].command, command) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_or_alloc_client(lsp_manager_t *mgr, const char *command) {
    int idx = find_client_by_command(mgr, command);
    if (idx >= 0) {
        return idx;
    }
    for (int i = 0; i < mgr->client_count; i++) {
        if (mgr->clients[i].dead || mgr->clients[i].pid <= 0) {
            return i;
        }
    }
    if (mgr->client_count >= LSP_MAX_CLIENTS) {
        return -1;
    }
    idx = mgr->client_count++;
    lsp_client_t *client = &mgr->clients[idx];
    memset(client, 0, sizeof(*client));
    snprintf(client->command, sizeof(client->command), "%s", command);
    client->read_fd = -1;
    client->write_fd = -1;
    client->sync_kind = 1;
    return idx;
}

static void client_mark_dead(lsp_manager_t *mgr, int ci) {
    lsp_client_t *client = &mgr->clients[ci];
    if (mgr->ed != NULL && !mgr->env_disabled &&
        (mgr->env_force_enabled || mgr->ed->config.lsp_enabled) &&
        !client->dead) {
        editor_set_message(mgr->ed, true, "LSP server exited: %.80s",
                           client->command);
    }
    if (client->read_fd >= 0) {
        close(client->read_fd);
    }
    if (client->write_fd >= 0) {
        close(client->write_fd);
    }
    if (client->pid > 0) {
        waitpid(client->pid, NULL, WNOHANG);
    }
    client->read_fd = -1;
    client->write_fd = -1;
    client->pid = -1;
    client->dead = true;
    client->initializing = false;
    client->initialized = false;
    for (int d = 0; d < mgr->doc_count; d++) {
        if (mgr->docs[d].client == ci) {
            mgr->docs[d].opened = false;
        }
    }
}

static void lsp_send_bytes(lsp_manager_t *mgr, int ci, const char *data,
                           size_t len) {
    (void)mgr;
    lsp_client_t *client = &mgr->clients[ci];
    if (client->dead || client->write_fd < 0) {
        return;
    }
    if (buffer_append(&client->write_buf, &client->write_len,
                      &client->write_cap, data, len) == NULL) {
        return;
    }
    while (client->write_off < client->write_len) {
        ssize_t n = write(client->write_fd,
                          client->write_buf + client->write_off,
                          client->write_len - client->write_off);
        if (n > 0) {
            client->write_off += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else {
            client_mark_dead(mgr, ci);
            return;
        }
    }
    if (client->write_off >= client->write_len) {
        client->write_len = 0;
        client->write_off = 0;
        if (client->write_cap > 32768) {
            free(client->write_buf);
            client->write_buf = NULL;
            client->write_cap = 0;
        } else if (client->write_buf != NULL) {
            client->write_buf[0] = '\0';
        }
    }
}

static void lsp_send_message(lsp_manager_t *mgr, int ci, const char *json,
                             size_t len) {
    char header[64];
    int hlen = snprintf(header, sizeof(header),
                        "Content-Length: %zu\r\n\r\n", len);
    if (hlen <= 0) {
        return;
    }
    lsp_send_bytes(mgr, ci, header, (size_t)hlen);
    lsp_send_bytes(mgr, ci, json, len);
}

static lsp_pending_t *pending_alloc(lsp_manager_t *mgr, int ci,
                                    lsp_req_kind_t kind, document_t *doc,
                                    int line, int byte_col,
                                    const char *new_name, int version) {
    for (int i = 0; i < LSP_MAX_PENDING; i++) {
        if (!mgr->pending[i].used) {
            lsp_pending_t *p = &mgr->pending[i];
            memset(p, 0, sizeof(*p));
            p->used = true;
            p->client = ci;
            p->kind = kind;
            p->doc = doc;
            p->line = line;
            p->byte_col = byte_col;
            p->new_name = dup_str(new_name);
            p->version = version;
            p->id = ++mgr->clients[ci].next_id;
            return p;
        }
    }
    return NULL;
}

static void pending_free(lsp_pending_t *p) {
    free(p->new_name);
    memset(p, 0, sizeof(*p));
}

static void lsp_cancel_pending(lsp_manager_t *mgr, int ci,
                               lsp_req_kind_t kind) {
    for (int i = 0; i < LSP_MAX_PENDING; i++) {
        lsp_pending_t *p = &mgr->pending[i];
        if (!p->used || p->client != ci || p->kind != kind) {
            continue;
        }
        json_writer_t cancel;
        json_writer_init(&cancel);
        json_writer_begin_object(&cancel);
        json_writer_key(&cancel, "id");
        json_writer_int(&cancel, p->id);
        json_writer_end_object(&cancel);
        lsp_send_notification(mgr, ci, "$/cancelRequest", cancel.data);
        json_writer_free(&cancel);
        pending_free(p);
    }
}

static void lsp_send_request(lsp_manager_t *mgr, int ci, const char *method,
                             const char *params_json, lsp_req_kind_t kind,
                             document_t *doc, const char *new_name,
                             int version) {
    lsp_client_t *client = &mgr->clients[ci];
    if (kind == LSP_REQ_COMPLETION || kind == LSP_REQ_HOVER ||
        kind == LSP_REQ_SIGNATURE || kind == LSP_REQ_CODE_ACTION) {
        lsp_cancel_pending(mgr, ci, kind);
    }
    int line = 0;
    int byte_col = 0;
    if (doc != NULL) {
        line = doc->buf.cursor.line;
        byte_col = doc->buf.cursor.pos;
    }
    lsp_pending_t *p = pending_alloc(mgr, ci, kind, doc, line, byte_col,
                                     new_name, version);
    if (p == NULL) {
        return;
    }
    json_writer_t w;
    json_writer_init(&w);
    json_writer_begin_object(&w);
    json_writer_key(&w, "jsonrpc");
    json_writer_string(&w, "2.0");
    json_writer_key(&w, "id");
    json_writer_int(&w, p->id);
    json_writer_key(&w, "method");
    json_writer_string(&w, method);
    json_writer_key(&w, "params");
    json_writer_raw(&w, params_json != NULL ? params_json : "{}");
    json_writer_end_object(&w);
    if (w.data != NULL) {
        lsp_send_message(mgr, ci, w.data, w.len);
    }
    json_writer_free(&w);
    (void)client;
}

static void lsp_send_notification(lsp_manager_t *mgr, int ci,
                                  const char *method, const char *params_json) {
    json_writer_t w;
    json_writer_init(&w);
    json_writer_begin_object(&w);
    json_writer_key(&w, "jsonrpc");
    json_writer_string(&w, "2.0");
    json_writer_key(&w, "method");
    json_writer_string(&w, method);
    if (params_json != NULL) {
        json_writer_key(&w, "params");
        json_writer_raw(&w, params_json);
    }
    json_writer_end_object(&w);
    if (w.data != NULL) {
        lsp_send_message(mgr, ci, w.data, w.len);
    }
    json_writer_free(&w);
}

static char *doc_text(document_t *doc, size_t *len_out) {
    if (doc == NULL) {
        if (len_out != NULL) *len_out = 0;
        return NULL;
    }
    return buffer_to_string(&doc->buf, len_out);
}

static void send_initialize(lsp_manager_t *mgr, int ci) {
    lsp_client_t *client = &mgr->clients[ci];
    client->initializing = true;
    client->initialized = false;

    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "processId");
    json_writer_int(&params, (long long)getpid());
    json_writer_key(&params, "clientInfo");
    json_writer_begin_object(&params);
    json_writer_key(&params, "name");
    json_writer_string(&params, "yalte");
    json_writer_key(&params, "version");
    json_writer_string(&params, "0.5");
    json_writer_end_object(&params);
    json_writer_key(&params, "rootPath");
    json_writer_string(&params, mgr->root_path);
    json_writer_key(&params, "rootUri");
    json_writer_string(&params, mgr->root_uri);
    json_writer_key(&params, "workspaceFolders");
    json_writer_begin_array(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, mgr->root_uri);
    json_writer_key(&params, "name");
    json_writer_string(&params, "workspace");
    json_writer_end_object(&params);
    json_writer_end_array(&params);
    json_writer_key(&params, "capabilities");
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "synchronization");
    json_writer_begin_object(&params);
    json_writer_key(&params, "dynamicRegistration");
    json_writer_bool(&params, false);
    json_writer_key(&params, "willSave");
    json_writer_bool(&params, false);
    json_writer_key(&params, "willSaveWaitUntil");
    json_writer_bool(&params, false);
    json_writer_key(&params, "didSave");
    json_writer_bool(&params, true);
    json_writer_end_object(&params);

    json_writer_key(&params, "completion");
    json_writer_begin_object(&params);
    json_writer_key(&params, "dynamicRegistration");
    json_writer_bool(&params, false);
    json_writer_key(&params, "completionItem");
    json_writer_begin_object(&params);
    json_writer_key(&params, "snippetSupport");
    json_writer_bool(&params, false);
    json_writer_key(&params, "documentationFormat");
    json_writer_begin_array(&params);
    json_writer_string(&params, "plaintext");
    json_writer_string(&params, "markdown");
    json_writer_end_array(&params);
    json_writer_end_object(&params);
    json_writer_end_object(&params);

    const char *caps[] = { "hover", "definition", "declaration",
                           "typeDefinition", "implementation", "references",
                           "rename", "formatting", "codeAction",
                           "documentSymbol", "signatureHelp",
                           "semanticTokens" };
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
        if (strcmp(caps[i], "rename") == 0) {
            json_writer_key(&params, "rename");
            json_writer_begin_object(&params);
            json_writer_key(&params, "dynamicRegistration");
            json_writer_bool(&params, false);
            json_writer_key(&params, "prepareSupport");
            json_writer_bool(&params, false);
            json_writer_end_object(&params);
        } else if (strcmp(caps[i], "formatting") == 0) {
            json_writer_key(&params, "formatting");
            json_writer_begin_object(&params);
            json_writer_key(&params, "dynamicRegistration");
            json_writer_bool(&params, false);
            json_writer_end_object(&params);
        } else if (strcmp(caps[i], "codeAction") == 0) {
            json_writer_key(&params, "codeAction");
            json_writer_begin_object(&params);
            json_writer_key(&params, "dynamicRegistration");
            json_writer_bool(&params, false);
            json_writer_key(&params, "codeActionLiteralSupport");
            json_writer_begin_object(&params);
            json_writer_key(&params, "codeActionKind");
            json_writer_begin_object(&params);
            json_writer_key(&params, "valueSet");
            json_writer_begin_array(&params);
            json_writer_string(&params, "quickfix");
            json_writer_string(&params, "refactor");
            json_writer_string(&params, "source");
            json_writer_end_array(&params);
            json_writer_end_object(&params);
            json_writer_end_object(&params);
            json_writer_end_object(&params);
        } else if (strcmp(caps[i], "documentSymbol") == 0) {
            json_writer_key(&params, "documentSymbol");
            json_writer_begin_object(&params);
            json_writer_key(&params, "hierarchicalDocumentSymbolSupport");
            json_writer_bool(&params, true);
            json_writer_end_object(&params);
        } else if (strcmp(caps[i], "signatureHelp") == 0) {
            json_writer_key(&params, "signatureHelp");
            json_writer_begin_object(&params);
            json_writer_key(&params, "signatureInformation");
            json_writer_begin_object(&params);
            json_writer_key(&params, "documentationFormat");
            json_writer_begin_array(&params);
            json_writer_string(&params, "plaintext");
            json_writer_string(&params, "markdown");
            json_writer_end_array(&params);
            json_writer_end_object(&params);
            json_writer_end_object(&params);
        } else if (strcmp(caps[i], "semanticTokens") == 0) {
            json_writer_key(&params, "semanticTokens");
            json_writer_begin_object(&params);
            json_writer_key(&params, "requests");
            json_writer_begin_object(&params);
            json_writer_key(&params, "full");
            json_writer_bool(&params, true);
            json_writer_end_object(&params);
            json_writer_key(&params, "tokenTypes");
            json_writer_begin_array(&params);
            json_writer_end_array(&params);
            json_writer_key(&params, "tokenModifiers");
            json_writer_begin_array(&params);
            json_writer_end_array(&params);
            json_writer_key(&params, "formats");
            json_writer_begin_array(&params);
            json_writer_string(&params, "relative");
            json_writer_end_array(&params);
            json_writer_end_object(&params);
        } else {
            json_writer_key(&params, caps[i]);
            json_writer_begin_object(&params);
            json_writer_key(&params, "dynamicRegistration");
            json_writer_bool(&params, false);
            json_writer_end_object(&params);
        }
    }
    json_writer_end_object(&params);

    json_writer_key(&params, "workspace");
    json_writer_begin_object(&params);
    json_writer_key(&params, "workspaceFolders");
    json_writer_bool(&params, true);
    json_writer_key(&params, "configuration");
    json_writer_bool(&params, true);
    json_writer_key(&params, "applyEdit");
    json_writer_bool(&params, true);
    json_writer_key(&params, "symbol");
    json_writer_begin_object(&params);
    json_writer_end_object(&params);
    json_writer_end_object(&params);

    json_writer_key(&params, "window");
    json_writer_begin_object(&params);
    json_writer_key(&params, "workDoneProgress");
    json_writer_bool(&params, false);
    json_writer_end_object(&params);
    json_writer_end_object(&params);

    json_writer_key(&params, "trace");
    json_writer_string(&params, "off");
    json_writer_end_object(&params);

    lsp_send_request(mgr, ci, "initialize", params.data, LSP_REQ_INIT,
                     NULL, NULL, 0);
    json_writer_free(&params);
}

static bool spawn_client(lsp_manager_t *mgr, int ci, const char *command) {
    lsp_client_t *client = &mgr->clients[ci];
    int to_child[2];
    int from_child[2];
    if (pipe(to_child) != 0) {
        return false;
    }
    if (pipe(from_child) != 0) {
        close(to_child[0]);
        close(to_child[1]);
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        return false;
    }
    if (pid == 0) {
        dup2(to_child[0], STDIN_FILENO);
        dup2(from_child[1], STDOUT_FILENO);
        const char *log_path = getenv("YALTE_LSP_LOG");
        if (log_path != NULL && *log_path != '\0') {
            int log_fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0600);
            if (log_fd >= 0) {
                dup2(log_fd, STDERR_FILENO);
                close(log_fd);
            }
        } else {
            int devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) {
                dup2(devnull, STDERR_FILENO);
                close(devnull);
            }
        }
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);

        char cmd[512];
        snprintf(cmd, sizeof(cmd), "%s", command);
        char *argv[64];
        int argc = 0;
        char *p = cmd;
        while (*p && argc < 63) {
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0') break;
            char *arg = p;
            char *out = p;
            bool single = false;
            bool dbl = false;
            while (*p) {
                if (!single && !dbl && (*p == ' ' || *p == '\t')) {
                    break;
                }
                if (*p == '\'' && !dbl) {
                    single = !single;
                    p++;
                    continue;
                }
                if (*p == '"' && !single) {
                    dbl = !dbl;
                    p++;
                    continue;
                }
                *out++ = *p++;
            }
            if (*p) {
                p++;
            }
            *out = '\0';
            argv[argc++] = arg;
        }
        argv[argc] = NULL;
        if (argc == 0) {
            _exit(127);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    client->pid = pid;
    client->write_fd = to_child[1];
    client->read_fd = from_child[0];
    int flags = fcntl(client->read_fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(client->read_fd, F_SETFL, flags | O_NONBLOCK);
    }
    flags = fcntl(client->write_fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(client->write_fd, F_SETFL, flags | O_NONBLOCK);
    }
    client->dead = false;
    client->initialized = false;
    client->initializing = true;
    client->read_len = 0;
    client->write_len = 0;
    client->write_off = 0;
    client->sync_kind = 1;
    send_initialize(mgr, ci);
    return true;
}

static void send_did_open(lsp_manager_t *mgr, int ci, lsp_doc_t *state) {
    if (state->doc == NULL || state->uri == NULL || state->language_id == NULL) {
        return;
    }
    size_t text_len = 0;
    char *text = doc_text(state->doc, &text_len);
    if (text == NULL) {
        return;
    }
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_key(&params, "languageId");
    json_writer_string(&params, state->language_id);
    json_writer_key(&params, "version");
    json_writer_int(&params, state->version);
    json_writer_key(&params, "text");
    json_writer_string(&params, text);
    json_writer_end_object(&params);
    json_writer_end_object(&params);
    lsp_send_notification(mgr, ci, "textDocument/didOpen", params.data);
    json_writer_free(&params);
    free(text);
    state->opened = true;
    state->client = ci;
    state->synced_line_count = state->doc->buf.line_count;
}

static void send_did_change(lsp_manager_t *mgr, int ci, lsp_doc_t *state) {
    lsp_client_t *client = &mgr->clients[ci];
    if (!state->opened || client->sync_kind == 0) {
        return;
    }
    size_t text_len = 0;
    char *text = doc_text(state->doc, &text_len);
    if (text == NULL) {
        return;
    }
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_key(&params, "version");
    json_writer_int(&params, state->version);
    json_writer_end_object(&params);
    json_writer_key(&params, "contentChanges");
    json_writer_begin_array(&params);
    json_writer_begin_object(&params);
    if (client->sync_kind == 2) {
        json_writer_key(&params, "range");
        json_writer_begin_object(&params);
        json_writer_key(&params, "start");
        json_writer_begin_object(&params);
        json_writer_key(&params, "line");
        json_writer_int(&params, 0);
        json_writer_key(&params, "character");
        json_writer_int(&params, 0);
        json_writer_end_object(&params);
        json_writer_key(&params, "end");
        json_writer_begin_object(&params);
        json_writer_key(&params, "line");
        json_writer_int(&params, (long long)state->synced_line_count);
        json_writer_key(&params, "character");
        json_writer_int(&params, 0);
        json_writer_end_object(&params);
        json_writer_end_object(&params);
    }
    json_writer_key(&params, "text");
    json_writer_string(&params, text);
    json_writer_end_object(&params);
    json_writer_end_array(&params);
    json_writer_end_object(&params);
    lsp_send_notification(mgr, ci, "textDocument/didChange", params.data);
    json_writer_free(&params);
    free(text);
    state->synced_line_count = state->doc->buf.line_count;
}

static void send_position_params(lsp_manager_t *mgr, int ci,
                                 const char *method, document_t *doc,
                                 lsp_req_kind_t kind, const char *extra_key,
                                 const char *extra_value) {
    lsp_doc_t *state = ensure_doc_state(mgr, doc);
    if (state == NULL || state->uri == NULL) {
        return;
    }
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_end_object(&params);
    json_writer_key(&params, "position");
    json_writer_begin_object(&params);
    int line_idx = doc->buf.cursor.line;
    if (line_idx < 0) line_idx = 0;
    if ((size_t)line_idx >= doc->buf.line_count && doc->buf.line_count > 0) {
        line_idx = (int)doc->buf.line_count - 1;
    }
    line_t *ln = buffer_line_at(&doc->buf, line_idx);
    int col = doc->buf.cursor.pos;
    if (col < 0) col = 0;
    if (ln != NULL && (size_t)col > ln->len) col = (int)ln->len;
    json_writer_key(&params, "line");
    json_writer_int(&params, line_idx);
    json_writer_key(&params, "character");
    json_writer_int(&params, ln != NULL
        ? byte_to_utf16_col(ln->text, ln->len, (size_t)col) : 0);
    json_writer_end_object(&params);
    if (extra_key != NULL && extra_value != NULL) {
        json_writer_key(&params, extra_key);
        json_writer_string(&params, extra_value);
    }
    if (kind == LSP_REQ_REFERENCES) {
        json_writer_key(&params, "context");
        json_writer_begin_object(&params);
        json_writer_key(&params, "includeDeclaration");
        json_writer_bool(&params, true);
        json_writer_end_object(&params);
    }
    if (kind == LSP_REQ_RENAME && extra_key != NULL) {
        json_writer_key(&params, "newName");
        json_writer_string(&params, extra_value);
    }
    json_writer_end_object(&params);
    lsp_send_request(mgr, ci, method, params.data, kind, doc,
                     kind == LSP_REQ_RENAME ? extra_value : NULL, 0);
    json_writer_free(&params);
}

static int ensure_doc_client(lsp_manager_t *mgr, document_t *doc,
                             bool allow_start) {
    lsp_doc_t *state = ensure_doc_state(mgr, doc);
    if (state == NULL) {
        return -1;
    }
    if (state->client >= 0) {
        int existing = state->client;
        if (existing < mgr->client_count && !mgr->clients[existing].dead) {
            return existing;
        }
    }
    if (manager_lsp_disabled(mgr)) {
        return -1;
    }
    const char *lang = language_lsp_id(doc->language);
    if (lang == NULL || strcmp(lang, "plaintext") == 0) {
        return -1;
    }
    char command[512];
    if (!find_server_command(mgr, lang, command, sizeof(command))) {
        return -1;
    }
    int ci = find_or_alloc_client(mgr, command);
    if (ci < 0) {
        return -1;
    }
    lsp_client_t *client = &mgr->clients[ci];
    if (client->pid <= 0) {
        if (!allow_start) {
            return -1;
        }
        if (!spawn_client(mgr, ci, command)) {
            return -1;
        }
        snprintf(client->language, sizeof(client->language), "%s", lang);
    }
    state->client = ci;
    return ci;
}

static bool client_ready(lsp_manager_t *mgr, int ci) {
    return ci >= 0 && ci < mgr->client_count &&
           mgr->clients[ci].initialized && !mgr->clients[ci].dead;
}

static void start_semantic_tokens(lsp_manager_t *mgr, lsp_doc_t *state) {
    if (state == NULL || state->doc == NULL || state->client < 0) {
        return;
    }
    lsp_client_t *client = &mgr->clients[state->client];
    if (!client_ready(mgr, state->client) || !client->semantic_tokens ||
        state->semantic_pending) {
        return;
    }
    state->semantic_pending = true;
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_end_object(&params);
    json_writer_end_object(&params);
    lsp_send_request(mgr, state->client, "textDocument/semanticTokens/full",
                     params.data, LSP_REQ_SEMANTIC, state->doc, NULL, 0);
    json_writer_free(&params);
}

static char *json_dup_string_value(const json_value_t *v) {
    const char *s = json_string_value(v);
    return s != NULL ? dup_str(s) : NULL;
}

static bool parse_location(const json_value_t *loc, char *path, size_t path_cap,
                           int *line, int *character) {
    if (loc == NULL || json_type(loc) != JSON_OBJECT) {
        return false;
    }
    const char *uri = json_get_string(loc, "uri", NULL);
    const json_value_t *range = json_object_get(loc, "range");
    if (uri == NULL) {
        uri = json_get_string(loc, "targetUri", NULL);
        range = json_object_get(loc, "targetSelectionRange");
        if (range == NULL) {
            range = json_object_get(loc, "targetRange");
        }
    }
    if (uri == NULL || !uri_to_path(uri, path, path_cap)) {
        return false;
    }
    const json_value_t *start = json_object_get(range, "start");
    if (start == NULL) {
        return false;
    }
    *line = json_get_int(start, "line", 0);
    *character = json_get_int(start, "character", 0);
    return true;
}

static void show_locations(lsp_manager_t *mgr, const json_value_t *result,
                           lsp_req_kind_t kind) {
    int count = 0;
    const json_value_t *single = NULL;
    if (result == NULL || json_type(result) == JSON_NULL) {
        editor_set_message(mgr->ed, false, "No locations found");
        return;
    }
    if (json_type(result) == JSON_OBJECT) {
        single = result;
        count = 1;
    } else if (json_type(result) == JSON_ARRAY) {
        count = (int)json_array_size(result);
    }
    if (count == 0) {
        editor_set_message(mgr->ed, false, "No locations found");
        return;
    }
    if (count == 1 && kind != LSP_REQ_REFERENCES) {
        char path[1024];
        int line = 0, ch = 0;
        const json_value_t *loc = single != NULL ? single : json_array_get(result, 0);
        if (parse_location(loc, path, sizeof(path), &line, &ch)) {
            editor_lsp_goto_location(mgr->ed, path, line, ch);
        }
        return;
    }
    popup_init(mgr, LSP_POPUP_LOCATIONS,
               kind == LSP_REQ_REFERENCES ? "References" : "Locations");
    for (int i = 0; i < count; i++) {
        const json_value_t *loc = single != NULL ? single
                                                 : json_array_get(result, (size_t)i);
        char path[1024];
        int line = 0, ch = 0;
        if (!parse_location(loc, path, sizeof(path), &line, &ch)) {
            continue;
        }
        lsp_popup_item_t *item = popup_add_item(mgr);
        if (item == NULL) {
            break;
        }
        char label[1200];
        snprintf(label, sizeof(label), "%s:%d:%d", path, line + 1, ch + 1);
        item->label = dup_str(label);
        item->path = dup_str(path);
        item->line = line;
        item->character = ch;
    }
    if (mgr->popup.count == 0) {
        popup_clear(mgr);
        editor_set_message(mgr->ed, false, "No locations found");
    }
}

static void handle_initialize(lsp_manager_t *mgr, int ci,
                              const json_value_t *result) {
    lsp_client_t *client = &mgr->clients[ci];
    client->initializing = false;
    client->initialized = true;
    const json_value_t *caps = json_object_get(result, "capabilities");
    const json_value_t *sync = json_object_get(caps, "textDocumentSync");
    if (sync != NULL) {
        if (json_type(sync) == JSON_NUMBER) {
            client->sync_kind = json_int_value(sync);
        } else if (json_type(sync) == JSON_OBJECT) {
            client->sync_kind = json_get_int(sync, "change", 1);
        }
    }
    client->completion = json_object_get(caps, "completionProvider") != NULL;
    client->hover = json_object_get(caps, "hoverProvider") != NULL;
    client->definition = json_object_get(caps, "definitionProvider") != NULL;
    client->declaration = json_object_get(caps, "declarationProvider") != NULL;
    client->type_definition = json_object_get(caps, "typeDefinitionProvider") != NULL;
    client->implementation = json_object_get(caps, "implementationProvider") != NULL;
    client->references = json_object_get(caps, "referencesProvider") != NULL;
    client->rename_provider = json_object_get(caps, "renameProvider") != NULL;
    client->formatting = json_object_get(caps, "documentFormattingProvider") != NULL;
    client->code_action = json_object_get(caps, "codeActionProvider") != NULL;
    client->document_symbols = json_object_get(caps, "documentSymbolProvider") != NULL;
    client->workspace_symbols = json_object_get(caps, "workspaceSymbolProvider") != NULL;
    client->signature_help = json_object_get(caps, "signatureHelpProvider") != NULL;
    const json_value_t *semantic = json_object_get(caps, "semanticTokensProvider");
    if (semantic != NULL && json_type(semantic) == JSON_OBJECT) {
        client->semantic_tokens = true;
        const json_value_t *legend = json_object_get(semantic, "legend");
        const json_value_t *types = json_object_get(legend, "tokenTypes");
        size_t n = json_array_size(types);
        if (client->semantic_types != NULL) {
            for (size_t i = 0; i < client->semantic_type_count; i++) {
                if (client->semantic_types[i] != NULL) {
                    free(client->semantic_types[i]);
                }
            }
            free(client->semantic_types);
            client->semantic_types = NULL;
        }
        client->semantic_type_count = 0;
        if (n > 0) {
            client->semantic_types = calloc(n, sizeof(char *));
            if (client->semantic_types != NULL) {
                for (size_t i = 0; i < n; i++) {
                    const json_value_t *v = json_array_get(types, i);
                    client->semantic_types[i] = json_dup_string_value(v);
                    if (client->semantic_types[i] != NULL) {
                        client->semantic_type_count++;
                    }
                }
            }
        }
    }
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_end_object(&params);
    lsp_send_notification(mgr, ci, "initialized", params.data);
    json_writer_free(&params);

    for (int d = 0; d < mgr->doc_count; d++) {
        lsp_doc_t *state = &mgr->docs[d];
        if (state->client == ci && !state->opened) {
            send_did_open(mgr, ci, state);
            if (client->semantic_tokens) {
                start_semantic_tokens(mgr, state);
            }
        }
    }
    editor_set_message(mgr->ed, false, "LSP ready: %s",
                       client->language[0] ? client->language : "server");
}

static char *append_hover_text(char *out, const char *text) {
    if (text == NULL || *text == '\0') {
        return out;
    }
    size_t cur = out != NULL ? strlen(out) : 0;
    size_t add = strlen(text);
    char *grown = realloc(out, cur + (cur > 0 ? 2 : 0) + add + 1);
    if (grown == NULL) {
        return out;
    }
    out = grown;
    if (cur > 0) {
        out[cur++] = '\n';
        out[cur++] = '\n';
    }
    memcpy(out + cur, text, add + 1);
    return out;
}

static char *extract_markup_text(const json_value_t *value) {
    if (value == NULL) {
        return NULL;
    }
    if (json_type(value) == JSON_STRING) {
        return dup_str(json_string_value(value));
    }
    if (json_type(value) == JSON_OBJECT) {
        const char *v = json_get_string(value, "value", NULL);
        if (v != NULL) {
            return dup_str(v);
        }
        const char *s = json_get_string(value, "language", NULL);
        (void)s;
        return NULL;
    }
    if (json_type(value) == JSON_ARRAY) {
        char *out = NULL;
        size_t n = json_array_size(value);
        for (size_t i = 0; i < n; i++) {
            char *part = extract_markup_text(json_array_get(value, i));
            out = append_hover_text(out, part);
            free(part);
        }
        return out;
    }
    return NULL;
}

static void handle_hover(lsp_manager_t *mgr, const json_value_t *result) {
    const json_value_t *contents = json_object_get(result, "contents");
    char *text = extract_markup_text(contents);
    if (text == NULL || *text == '\0') {
        free(text);
        editor_set_message(mgr->ed, false, "No hover information");
        return;
    }
    popup_init(mgr, LSP_POPUP_HOVER, "Hover");
    mgr->popup.message = text;
}

static bool completion_starts_with(const char *text, const char *prefix,
                                   size_t prefix_len) {
    if (text == NULL) return false;
    if (prefix_len == 0) return true;
    for (size_t i = 0; i < prefix_len; i++) {
        if (text[i] == '\0' ||
            tolower((unsigned char)text[i]) !=
                tolower((unsigned char)prefix[i])) {
            return false;
        }
    }
    return true;
}

static void handle_completion(lsp_manager_t *mgr, lsp_pending_t *pending,
                              const json_value_t *result) {
    const json_value_t *items = result;
    if (items != NULL && json_type(items) == JSON_OBJECT) {
        items = json_object_get(items, "items");
    }
    if (items == NULL || json_type(items) != JSON_ARRAY ||
        json_array_size(items) == 0) {
        editor_set_message(mgr->ed, false, "No completions");
        return;
    }
    document_t *doc = pending->doc;
    int def_start_line = 0, def_start_ch = 0, def_end_ch = 0;
    char prefix[128];
    prefix[0] = '\0';
    size_t prefix_len = 0;
    if (doc != NULL) {
        int line_idx = pending->line;
        if (line_idx < 0) line_idx = 0;
        if ((size_t)line_idx >= doc->buf.line_count && doc->buf.line_count > 0) {
            line_idx = (int)doc->buf.line_count - 1;
        }
        line_t *ln = buffer_line_at(&doc->buf, line_idx);
        size_t cursor = (size_t)pending->byte_col;
        if (ln != NULL) {
            if (cursor > ln->len) cursor = ln->len;
            size_t start = cursor;
            while (start > 0 &&
                   (isalnum((unsigned char)ln->text[start - 1]) ||
                    ln->text[start - 1] == '_')) {
                start--;
            }
            prefix_len = cursor - start;
            if (prefix_len >= sizeof(prefix)) prefix_len = sizeof(prefix) - 1;
            memcpy(prefix, ln->text + start, prefix_len);
            prefix[prefix_len] = '\0';
            def_start_line = line_idx;
            def_start_ch = byte_to_utf16_col(ln->text, ln->len, start);
            def_end_ch = byte_to_utf16_col(ln->text, ln->len, cursor);
        }
    }
    size_t total = json_array_size(items);
    size_t matching = 0;
    for (size_t i = 0; i < total; i++) {
        const json_value_t *entry = json_array_get(items, i);
        const char *label = json_get_string(entry, "label", "");
        const char *filter = json_get_string(entry, "filterText", label);
        const char *insert = json_get_string(entry, "insertText", label);
        if (completion_starts_with(filter, prefix, prefix_len) ||
            completion_starts_with(label, prefix, prefix_len) ||
            completion_starts_with(insert, prefix, prefix_len)) {
            matching++;
        }
    }
    bool filter_items = matching > 0 && prefix_len > 0;
    popup_init(mgr, LSP_POPUP_COMPLETION, "Completion");
    for (size_t i = 0; i < total && mgr->popup.count < LSP_MAX_POPUP_ITEMS; i++) {
        const json_value_t *entry = json_array_get(items, i);
        const char *label = json_get_string(entry, "label", NULL);
        const char *filter = json_get_string(entry, "filterText", label);
        const char *insert = json_get_string(entry, "insertText", NULL);
        if (filter_items &&
            !(completion_starts_with(filter, prefix, prefix_len) ||
              completion_starts_with(label, prefix, prefix_len) ||
              completion_starts_with(insert, prefix, prefix_len))) {
            continue;
        }
        const char *detail = json_get_string(entry, "detail", NULL);
        lsp_popup_item_t *item = popup_add_item(mgr);
        if (item == NULL) break;
        item->label = dup_str(label != NULL ? label : "");
        item->insert_text = dup_str(insert != NULL ? insert : item->label);
        item->detail = dup_str(detail);
        item->has_replace_range = true;
        item->replace_start_line = def_start_line;
        item->replace_start_character = def_start_ch;
        item->replace_end_line = def_start_line;
        item->replace_end_character = def_end_ch;
        const json_value_t *text_edit = json_object_get(entry, "textEdit");
        if (text_edit != NULL && json_type(text_edit) == JSON_OBJECT) {
            const json_value_t *range = json_object_get(text_edit, "range");
            if (range == NULL) {
                range = json_object_get(text_edit, "replace");
            }
            const json_value_t *new_text =
                json_object_get(text_edit, "newText");
            if (range != NULL && json_type(range) == JSON_OBJECT) {
                const json_value_t *start = json_object_get(range, "start");
                const json_value_t *end = json_object_get(range, "end");
                item->replace_start_line = json_get_int(start, "line", def_start_line);
                item->replace_start_character = json_get_int(start, "character", def_start_ch);
                item->replace_end_line = json_get_int(end, "line", def_start_line);
                item->replace_end_character = json_get_int(end, "character", def_end_ch);
            }
            const char *new_text_s = json_string_value(new_text);
            if (new_text_s != NULL) {
                free(item->insert_text);
                item->insert_text = dup_str(new_text_s);
            }
        }
    }
    if (mgr->popup.count == 0) {
        popup_clear(mgr);
        editor_set_message(mgr->ed, false, "No completions");
    }
}

static int semantic_kind_for_type(lsp_client_t *client, int type_index) {
    if (client == NULL || type_index < 0 ||
        (size_t)type_index >= client->semantic_type_count) {
        return -1;
    }
    const char *type = client->semantic_types[type_index];
    if (type == NULL) {
        return -1;
    }
    if (strstr(type, "keyword") != NULL) return HL_KIND_SYNTAX_KEYWORD;
    if (strstr(type, "type") != NULL || strstr(type, "class") != NULL ||
        strstr(type, "struct") != NULL || strstr(type, "enum") != NULL ||
        strstr(type, "interface") != NULL) return HL_KIND_SYNTAX_TYPE;
    if (strstr(type, "function") != NULL || strstr(type, "method") != NULL)
        return HL_KIND_SYNTAX_FUNCTION;
    if (strstr(type, "string") != NULL || strstr(type, "regexp") != NULL)
        return HL_KIND_SYNTAX_STRING;
    if (strstr(type, "comment") != NULL) return HL_KIND_SYNTAX_COMMENT;
    if (strstr(type, "number") != NULL) return HL_KIND_SYNTAX_NUMBER;
    if (strstr(type, "variable") != NULL || strstr(type, "parameter") != NULL ||
        strstr(type, "property") != NULL) return HL_KIND_SYNTAX_VARIABLE;
    return HL_KIND_SYNTAX_VARIABLE;
}

static void handle_semantic_tokens(lsp_manager_t *mgr, lsp_pending_t *pending,
                                   const json_value_t *result) {
    lsp_doc_t *state = find_doc_state(mgr, pending->doc);
    if (state == NULL || state->doc == NULL) {
        return;
    }
    state->semantic_pending = false;
    if (pending->client < 0 || pending->client >= mgr->client_count) {
        return;
    }
    lsp_client_t *client = &mgr->clients[pending->client];
    const json_value_t *data = json_object_get(result, "data");
    if (data == NULL || json_type(data) != JSON_ARRAY) {
        return;
    }
    highlight_layer_clear(&state->doc->highlights);
    size_t n = json_array_size(data);
    size_t i = 0;
    int line = 0;
    int start_char = 0;
    while (i + 4 < n) {
        int delta_line = json_int_value(json_array_get(data, i++));
        int delta_start = json_int_value(json_array_get(data, i++));
        int length = json_int_value(json_array_get(data, i++));
        int type_index = json_int_value(json_array_get(data, i++));
        i++; /* modifiers */
        if (delta_line > 0) {
            line += delta_line;
            start_char = delta_start;
        } else {
            start_char += delta_start;
        }
        if (line < 0 || (size_t)line >= state->doc->buf.line_count) {
            continue;
        }
        line_t *ln = buffer_line_at(&state->doc->buf, line);
        if (ln == NULL) {
            continue;
        }
        size_t start = utf16_col_to_byte(ln->text, ln->len, start_char);
        size_t end = utf16_col_to_byte(ln->text, ln->len, start_char + length);
        if (end <= start) {
            continue;
        }
        int kind = semantic_kind_for_type(client, type_index);
        if (kind > HL_KIND_NONE && kind < HL_KIND_COUNT) {
            highlight_layer_add(&state->doc->highlights, line, start, end,
                                 (highlight_kind_t)kind, HL_PRIORITY_LSP);
        }
    }
    highlight_layer_sort(&state->doc->highlights);
}

static void handle_document_symbols(lsp_manager_t *mgr,
                                    const json_value_t *result,
                                    document_t *doc) {
    if (result == NULL || json_type(result) != JSON_ARRAY ||
        json_array_size(result) == 0) {
        editor_set_message(mgr->ed, false, "No document symbols");
        return;
    }
    popup_init(mgr, LSP_POPUP_SYMBOLS, "Document Symbols");
    char path[1024];
    if (doc != NULL && doc->path != NULL) {
        char abs[1024];
        snprintf(abs, sizeof(abs), "%s", doc->path);
        char resolved[1024];
        if (realpath(abs, resolved) != NULL) {
            snprintf(path, sizeof(path), "%s", resolved);
        } else {
            char cwd[1024];
            if (getcwd(cwd, sizeof(cwd)) == NULL) cwd[0] = '\0';
            if (abs[0] == '/') snprintf(path, sizeof(path), "%s", abs);
            else if (snprintf(path, sizeof(path), "%s/%s", cwd, abs) >=
                     (int)sizeof(path)) {
                snprintf(path, sizeof(path), "%.*s", (int)sizeof(path) - 1, abs);
            }
        }
    } else {
        path[0] = '\0';
    }

    size_t n = json_array_size(result);
    for (size_t i = 0; i < n && mgr->popup.count < LSP_MAX_POPUP_ITEMS; i++) {
        const json_value_t *sym = json_array_get(result, i);
        const char *name = json_get_string(sym, "name", "");
        const json_value_t *loc = json_object_get(sym, "location");
        const json_value_t *range = json_object_get(sym, "selectionRange");
        int line = 0, ch = 0;
        char sym_path[1024];
        snprintf(sym_path, sizeof(sym_path), "%s", path);
        if (loc != NULL && !parse_location(loc, sym_path, sizeof(sym_path),
                                           &line, &ch)) {
            continue;
        } else if (range == NULL) {
            range = json_object_get(sym, "range");
        }
        if (range != NULL) {
            const json_value_t *start = json_object_get(range, "start");
            line = json_get_int(start, "line", 0);
            ch = json_get_int(start, "character", 0);
        }
        lsp_popup_item_t *item = popup_add_item(mgr);
        if (item == NULL) break;
        item->label = dup_str(name);
        item->path = dup_str(sym_path);
        item->line = line;
        item->character = ch;
    }
    if (mgr->popup.count == 0) {
        popup_clear(mgr);
        editor_set_message(mgr->ed, false, "No document symbols");
    }
}

static void handle_workspace_symbols(lsp_manager_t *mgr,
                                     const json_value_t *result) {
    if (result == NULL || json_type(result) != JSON_ARRAY ||
        json_array_size(result) == 0) {
        editor_set_message(mgr->ed, false, "No workspace symbols");
        return;
    }
    popup_init(mgr, LSP_POPUP_SYMBOLS, "Workspace Symbols");
    size_t n = json_array_size(result);
    for (size_t i = 0; i < n && mgr->popup.count < LSP_MAX_POPUP_ITEMS; i++) {
        const json_value_t *sym = json_array_get(result, i);
        const char *name = json_get_string(sym, "name", "");
        const json_value_t *loc = json_object_get(sym, "location");
        char path[1024];
        int line = 0, ch = 0;
        if (!parse_location(loc, path, sizeof(path), &line, &ch)) {
            continue;
        }
        lsp_popup_item_t *item = popup_add_item(mgr);
        if (item == NULL) break;
        const char *container = json_get_string(sym, "containerName", NULL);
        char label[1024];
        if (container != NULL && *container) {
            snprintf(label, sizeof(label), "%s (%s)", name, container);
        } else {
            snprintf(label, sizeof(label), "%s", name);
        }
        item->label = dup_str(label);
        item->path = dup_str(path);
        item->line = line;
        item->character = ch;
    }
    if (mgr->popup.count == 0) {
        popup_clear(mgr);
        editor_set_message(mgr->ed, false, "No workspace symbols");
    }
}

static void handle_signature(lsp_manager_t *mgr, const json_value_t *result) {
    const json_value_t *sigs = json_object_get(result, "signatures");
    if (sigs == NULL || json_type(sigs) != JSON_ARRAY ||
        json_array_size(sigs) == 0) {
        editor_set_message(mgr->ed, false, "No signature help");
        return;
    }
    int active = json_get_int(result, "activeSignature", 0);
    const json_value_t *sig = json_array_get(sigs, (size_t)active);
    const char *label = json_get_string(sig, "label", "");
    char *text = dup_str(label);
    const json_value_t *params = json_object_get(sig, "parameters");
    if (params != NULL && json_type(params) == JSON_ARRAY) {
        size_t n = json_array_size(params);
        for (size_t i = 0; i < n; i++) {
            const json_value_t *p = json_array_get(params, i);
            const char *plabel = json_get_string(p, "label", NULL);
            if (plabel == NULL) continue;
            char *doc_text = extract_markup_text(json_object_get(p, "documentation"));
            if (doc_text != NULL && *doc_text) {
                char *line = NULL;
                size_t len = strlen(plabel) + strlen(doc_text) + 8;
                line = malloc(len);
                if (line != NULL) {
                    snprintf(line, len, "  - %s: %s", plabel, doc_text);
                    text = append_hover_text(text, line);
                    free(line);
                }
            }
            free(doc_text);
        }
    }
    popup_init(mgr, LSP_POPUP_SIGNATURE, "Signature Help");
    mgr->popup.message = text != NULL ? text : dup_str("");
}

static void handle_code_actions(lsp_manager_t *mgr,
                                const json_value_t *result) {
    if (result == NULL || json_type(result) != JSON_ARRAY ||
        json_array_size(result) == 0) {
        editor_set_message(mgr->ed, false, "No code actions");
        return;
    }
    popup_init(mgr, LSP_POPUP_CODE_ACTIONS, "Code Actions");
    mgr->popup_payload = json_clone(result);
    if (mgr->popup_payload == NULL) {
        popup_clear(mgr);
        editor_set_message(mgr->ed, true, "Out of memory");
        return;
    }
    size_t n = json_array_size(result);
    for (size_t i = 0; i < n && mgr->popup.count < LSP_MAX_POPUP_ITEMS; i++) {
        const json_value_t *entry = json_array_get(result, i);
        const char *title = json_get_string(entry, "title", NULL);
        if (title == NULL) title = json_get_string(entry, "label", "");
        lsp_popup_item_t *item = popup_add_item(mgr);
        if (item == NULL) break;
        item->label = dup_str(title);
        item->source_index = (int)i;
    }
    if (mgr->popup.count == 0) {
        popup_clear(mgr);
        editor_set_message(mgr->ed, false, "No code actions");
    }
}

static bool apply_workspace_edit(lsp_manager_t *mgr, const json_value_t *edit);
static void lsp_json_emit(json_writer_t *w, const json_value_t *v) {
    if (v == NULL) {
        json_writer_null(w);
        return;
    }
    switch (json_type(v)) {
        case JSON_NULL: json_writer_null(w); break;
        case JSON_BOOL: json_writer_bool(w, json_bool_value(v)); break;
        case JSON_NUMBER:
            json_writer_int(w, (long long)json_number_value(v));
            break;
        case JSON_STRING: json_writer_string(w, json_string_value(v)); break;
        case JSON_ARRAY: {
            json_writer_begin_array(w);
            for (size_t i = 0; i < json_array_size(v); i++) {
                lsp_json_emit(w, json_array_get(v, i));
            }
            json_writer_end_array(w);
            break;
        }
        case JSON_OBJECT: {
            json_writer_begin_object(w);
            for (size_t i = 0; i < json_object_size(v); i++) {
                json_writer_key(w, json_object_key(v, i));
                lsp_json_emit(w, json_object_value(v, i));
            }
            json_writer_end_object(w);
            break;
        }
    }
}

static bool parse_text_edits(const json_value_t *arr, lsp_text_edit_t **out,
                             size_t *count) {
    *out = NULL;
    *count = 0;
    if (arr == NULL || json_type(arr) != JSON_ARRAY) {
        return true;
    }
    size_t n = json_array_size(arr);
    if (n == 0) {
        return true;
    }
    lsp_text_edit_t *edits = calloc(n, sizeof(*edits));
    if (edits == NULL) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const json_value_t *item = json_array_get(arr, i);
        const json_value_t *range = json_object_get(item, "range");
        const json_value_t *start = json_object_get(range, "start");
        const json_value_t *end = json_object_get(range, "end");
        const char *new_text = json_get_string(item, "newText", "");
        edits[i].start.line = json_get_int(start, "line", 0);
        edits[i].start.character = json_get_int(start, "character", 0);
        edits[i].end.line = json_get_int(end, "line", 0);
        edits[i].end.character = json_get_int(end, "character", 0);
        edits[i].new_text = dup_str(new_text);
    }
    *out = edits;
    *count = n;
    return true;
}

static void free_text_edits(lsp_text_edit_t *edits, size_t count) {
    for (size_t i = 0; i < count; i++) {
        free(edits[i].new_text);
    }
    free(edits);
}

static bool apply_workspace_edit(lsp_manager_t *mgr, const json_value_t *edit) {
    if (edit == NULL || json_type(edit) != JSON_OBJECT) {
        return false;
    }
    bool ok = true;
    const json_value_t *changes = json_object_get(edit, "changes");
    if (changes != NULL && json_type(changes) == JSON_OBJECT) {
        for (size_t i = 0; i < json_object_size(changes); i++) {
            const char *uri = json_object_key(changes, i);
            const json_value_t *arr = json_object_value(changes, i);
            char path[1024];
            if (!uri_to_path(uri, path, sizeof(path))) {
                continue;
            }
            lsp_text_edit_t *edits = NULL;
            size_t count = 0;
            if (!parse_text_edits(arr, &edits, &count)) {
                ok = false;
                continue;
            }
            if (!editor_lsp_apply_text_edits(mgr->ed, path, edits, count)) {
                ok = false;
            }
            free_text_edits(edits, count);
        }
        return ok;
    }
    const json_value_t *doc_changes = json_object_get(edit, "documentChanges");
    if (doc_changes != NULL && json_type(doc_changes) == JSON_ARRAY) {
        for (size_t i = 0; i < json_array_size(doc_changes); i++) {
            const json_value_t *change = json_array_get(doc_changes, i);
            const json_value_t *td = json_object_get(change, "textDocument");
            const char *uri = json_get_string(td, "uri", NULL);
            const json_value_t *arr = json_object_get(change, "edits");
            if (uri == NULL || arr == NULL) {
                continue;
            }
            char path[1024];
            if (!uri_to_path(uri, path, sizeof(path))) {
                continue;
            }
            lsp_text_edit_t *edits = NULL;
            size_t count = 0;
            if (!parse_text_edits(arr, &edits, &count)) {
                ok = false;
                continue;
            }
            if (!editor_lsp_apply_text_edits(mgr->ed, path, edits, count)) {
                ok = false;
            }
            free_text_edits(edits, count);
        }
    }
    return ok;
}

static void populate_diagnostics(lsp_manager_t *mgr, lsp_doc_t *state,
                                 const json_value_t *arr) {
    for (size_t i = 0; i < state->diag_count; i++) {
        free(state->diagnostics[i].message);
        free(state->diagnostics[i].source);
    }
    free(state->diagnostics);
    state->diagnostics = NULL;
    state->diag_count = 0;
    if (arr == NULL || json_type(arr) != JSON_ARRAY) {
        rebuild_problems(mgr);
        return;
    }
    size_t n = json_array_size(arr);
    if (n == 0) {
        rebuild_problems(mgr);
        return;
    }
    state->diagnostics = calloc(n, sizeof(*state->diagnostics));
    if (state->diagnostics == NULL) {
        rebuild_problems(mgr);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        const json_value_t *diag = json_array_get(arr, i);
        const json_value_t *range = json_object_get(diag, "range");
        const json_value_t *start = json_object_get(range, "start");
        const json_value_t *end = json_object_get(range, "end");
        lsp_diagnostic_t *d = &state->diagnostics[state->diag_count++];
        d->line = json_get_int(start, "line", 0);
        int start_ch = json_get_int(start, "character", 0);
        int end_ch = json_get_int(end, "character", start_ch);
        if (state->doc != NULL && d->line >= 0 &&
            (size_t)d->line < state->doc->buf.line_count) {
            line_t *ln = buffer_line_at(&state->doc->buf, d->line);
            if (ln != NULL) {
                d->start_col = (int)utf16_col_to_byte(ln->text, ln->len, start_ch);
                d->end_col = (int)utf16_col_to_byte(ln->text, ln->len, end_ch);
            } else {
                d->start_col = start_ch;
                d->end_col = end_ch;
            }
        } else {
            d->start_col = start_ch;
            d->end_col = end_ch;
        }
        d->severity = json_get_int(diag, "severity", 1);
        d->message = dup_str(json_get_string(diag, "message", ""));
        const char *source = json_get_string(diag, "source", NULL);
        d->source = dup_str(source);
    }
    rebuild_problems(mgr);
}

static void handle_call_hierarchy(lsp_manager_t *mgr,
                                   const json_value_t *result,
                                   int outgoing) {
    if (result == NULL || json_type(result) != JSON_ARRAY ||
        json_array_size(result) == 0) {
        editor_set_message(mgr->ed, false, "No %s calls",
                           outgoing ? "outgoing" : "incoming");
        return;
    }
    popup_init(mgr, LSP_POPUP_LOCATIONS,
               outgoing ? "Outgoing Calls" : "Incoming Calls");
    size_t n = json_array_size(result);
    for (size_t i = 0; i < n && mgr->popup.count < LSP_MAX_POPUP_ITEMS; i++) {
        const json_value_t *entry = json_array_get(result, i);
        const json_value_t *item_obj = json_object_get(
            entry, outgoing ? "to" : "from");
        if (item_obj == NULL) continue;
        const char *name = json_get_string(item_obj, "name", "");
        const char *uri = json_get_string(item_obj, "uri", NULL);
        const json_value_t *range = json_object_get(item_obj, "selectionRange");
        if (range == NULL) range = json_object_get(item_obj, "range");
        const json_value_t *start = json_object_get(range, "start");
        char path[1024];
        if (uri == NULL || !uri_to_path(uri, path, sizeof(path))) continue;
        lsp_popup_item_t *item = popup_add_item(mgr);
        if (item == NULL) break;
        item->label = dup_str(name);
        item->path = dup_str(path);
        item->line = json_get_int(start, "line", 0);
        item->character = json_get_int(start, "character", 0);
    }
    if (mgr->popup.count == 0) {
        popup_clear(mgr);
        editor_set_message(mgr->ed, false, "No %s calls",
                           outgoing ? "outgoing" : "incoming");
    }
}

static void outline_add(lsp_doc_t *state, const char *name, const char *detail,
                        int depth, int line, int character, int kind) {
    if (state->outline_count >= 512) return;
    if (state->outline_count == state->outline_cap) {
        size_t next = state->outline_cap == 0 ? 32 : state->outline_cap * 2;
        lsp_outline_symbol_t *items =
            realloc(state->outline, next * sizeof(*items));
        if (items == NULL) return;
        state->outline = items;
        state->outline_cap = next;
    }
    lsp_outline_symbol_t *item = &state->outline[state->outline_count++];
    memset(item, 0, sizeof(*item));
    item->name = dup_str(name != NULL ? name : "");
    item->detail = dup_str(detail);
    item->depth = depth;
    item->line = line;
    item->character = character;
    item->kind = kind;
}

static void outline_flatten(lsp_doc_t *state, const json_value_t *sym, int depth) {
    if (sym == NULL || json_type(sym) != JSON_OBJECT) return;
    const char *name = json_get_string(sym, "name", "");
    const char *detail = json_get_string(sym, "detail", NULL);
    const json_value_t *loc = json_object_get(sym, "location");
    const json_value_t *range = json_object_get(sym, "selectionRange");
    int line = 0, ch = 0;
    if (loc != NULL) {
        const json_value_t *r = json_object_get(loc, "range");
        if (r == NULL) r = loc;
        const json_value_t *start = json_object_get(r, "start");
        line = json_get_int(start, "line", 0);
        ch = json_get_int(start, "character", 0);
    } else if (range != NULL) {
        const json_value_t *start = json_object_get(range, "start");
        line = json_get_int(start, "line", 0);
        ch = json_get_int(start, "character", 0);
    }
    outline_add(state, name, detail, depth, line, ch,
                json_get_int(sym, "kind", 0));
    const json_value_t *children = json_object_get(sym, "children");
    if (children != NULL && json_type(children) == JSON_ARRAY) {
        for (size_t i = 0; i < json_array_size(children); i++) {
            outline_flatten(state, json_array_get(children, i), depth + 1);
        }
    }
}

static void handle_outline_response(lsp_manager_t *mgr, lsp_pending_t *pending,
                                    const json_value_t *result) {
    lsp_doc_t *state = find_doc_state(mgr, pending->doc);
    if (state == NULL) return;
    state->outline_pending = false;
    for (size_t i = 0; i < state->outline_count; i++) {
        free(state->outline[i].name);
        free(state->outline[i].detail);
    }
    state->outline_count = 0;
    if (result != NULL && json_type(result) == JSON_ARRAY) {
        for (size_t i = 0; i < json_array_size(result); i++) {
            outline_flatten(state, json_array_get(result, i), 0);
        }
    }
    state->outline_loaded = true;
    state->outline_version = pending->version;
}

static void handle_response(lsp_manager_t *mgr, int ci, int id,
                            const json_value_t *result,
                            const json_value_t *error) {
    lsp_pending_t *pending = NULL;
    for (int i = 0; i < LSP_MAX_PENDING; i++) {
        if (mgr->pending[i].used && mgr->pending[i].client == ci &&
            mgr->pending[i].id == id) {
            pending = &mgr->pending[i];
            break;
        }
    }
    if (pending == NULL) {
        return;
    }
    if (error != NULL && json_type(error) == JSON_OBJECT) {
        const char *message = json_get_string(error, "message", "LSP error");
        if (pending->kind != LSP_REQ_INIT && pending->kind != LSP_REQ_SEMANTIC) {
            editor_set_message(mgr->ed, true, "LSP: %s", message);
        }
        if (pending->kind == LSP_REQ_SEMANTIC) {
            lsp_doc_t *state = find_doc_state(mgr, pending->doc);
            if (state != NULL) state->semantic_pending = false;
        }
        if (pending->kind == LSP_REQ_INIT) {
            client_mark_dead(mgr, ci);
        }
        pending_free(pending);
        return;
    }
    switch (pending->kind) {
        case LSP_REQ_INIT:
            handle_initialize(mgr, ci, result);
            break;
        case LSP_REQ_COMPLETION:
            handle_completion(mgr, pending, result);
            break;
        case LSP_REQ_HOVER:
            handle_hover(mgr, result);
            break;
        case LSP_REQ_DEFINITION:
        case LSP_REQ_DECLARATION:
        case LSP_REQ_TYPE_DEF:
        case LSP_REQ_IMPL:
        case LSP_REQ_REFERENCES:
            show_locations(mgr, result, pending->kind);
            break;
        case LSP_REQ_RENAME:
            if (!apply_workspace_edit(mgr, result)) {
                editor_set_message(mgr->ed, false, "Rename completed");
            } else {
                editor_set_message(mgr->ed, false, "Renamed symbol");
            }
            break;
        case LSP_REQ_FORMAT: {
            lsp_doc_t *state = find_doc_state(mgr, pending->doc);
            if (state == NULL || state->path == NULL) {
                break;
            }
            lsp_text_edit_t *edits = NULL;
            size_t count = 0;
            if (parse_text_edits(result, &edits, &count) && count > 0) {
                if (editor_lsp_apply_text_edits(mgr->ed, state->path, edits, count)) {
                    editor_set_message(mgr->ed, false, "Document formatted");
                } else {
                    editor_set_message(mgr->ed, true, "Formatting failed");
                }
            } else {
                editor_set_message(mgr->ed, false, "No formatting changes");
            }
            free_text_edits(edits, count);
            break;
        }
        case LSP_REQ_CODE_ACTION:
            handle_code_actions(mgr, result);
            break;
        case LSP_REQ_DOC_SYMBOLS:
            handle_document_symbols(mgr, result, pending->doc);
            break;
        case LSP_REQ_WS_SYMBOLS:
            handle_workspace_symbols(mgr, result);
            break;
        case LSP_REQ_SIGNATURE:
            handle_signature(mgr, result);
            break;
        case LSP_REQ_SEMANTIC:
            handle_semantic_tokens(mgr, pending, result);
            break;
        case LSP_REQ_EXECUTE:
            break;
        case LSP_REQ_PREPARE_CALL: {
            const json_value_t *item = NULL;
            if (json_type(result) == JSON_ARRAY) {
                item = json_array_get(result, 0);
            } else if (json_type(result) == JSON_OBJECT) {
                item = result;
            }
            if (item == NULL) {
                editor_set_message(mgr->ed, false, "No call hierarchy item");
                break;
            }
            json_free(mgr->call_item);
            mgr->call_item = json_clone(item);
            if (mgr->call_item == NULL) break;
            json_writer_t params;
            json_writer_init(&params);
            json_writer_begin_object(&params);
            json_writer_key(&params, "item");
            lsp_json_emit(&params, mgr->call_item);
            json_writer_end_object(&params);
            lsp_send_request(mgr, ci,
                             mgr->call_direction ? "callHierarchy/outgoingCalls"
                                                 : "callHierarchy/incomingCalls",
                             params.data,
                             mgr->call_direction ? LSP_REQ_OUTGOING_CALLS
                                                 : LSP_REQ_INCOMING_CALLS,
                             NULL, NULL, 0);
            json_writer_free(&params);
            break;
        }
        case LSP_REQ_INCOMING_CALLS:
            handle_call_hierarchy(mgr, result, 0);
            break;
        case LSP_REQ_OUTGOING_CALLS:
            handle_call_hierarchy(mgr, result, 1);
            break;
        case LSP_REQ_OUTLINE:
            handle_outline_response(mgr, pending, result);
            break;
    }
    pending_free(pending);
}

static void handle_server_request(lsp_manager_t *mgr, int ci,
                                  const json_value_t *id,
                                  const char *method,
                                  const json_value_t *params) {
    json_writer_t response;
    json_writer_init(&response);
    json_writer_begin_object(&response);
    json_writer_key(&response, "jsonrpc");
    json_writer_string(&response, "2.0");
    json_writer_key(&response, "id");
    if (json_type(id) == JSON_NUMBER) {
        json_writer_int(&response, json_int_value(id));
    } else {
        lsp_json_emit(&response, id);
    }
    if (method != NULL && strcmp(method, "workspace/configuration") == 0) {
        json_writer_key(&response, "result");
        json_writer_begin_array(&response);
        const json_value_t *items = json_object_get(params, "items");
        size_t n = json_array_size(items);
        for (size_t i = 0; i < n; i++) {
            json_writer_null(&response);
        }
        json_writer_end_array(&response);
    } else if (method != NULL && strcmp(method, "workspace/applyEdit") == 0) {
        json_writer_key(&response, "result");
        json_writer_begin_object(&response);
        json_writer_key(&response, "applied");
        json_writer_bool(&response, false);
        json_writer_end_object(&response);
    } else {
        json_writer_key(&response, "result");
        json_writer_null(&response);
    }
    json_writer_end_object(&response);
    if (response.data != NULL) {
        lsp_send_message(mgr, ci, response.data, response.len);
    }
    json_writer_free(&response);
}

static void process_message(lsp_manager_t *mgr, int ci,
                            const char *json, size_t len) {
    json_value_t *msg = json_parse(json, len);
    if (msg == NULL || json_type(msg) != JSON_OBJECT) {
        json_free(msg);
        return;
    }
    const json_value_t *id = json_object_get(msg, "id");
    const char *method = json_get_string(msg, "method", NULL);
    const json_value_t *params = json_object_get(msg, "params");
    if (method != NULL && id != NULL) {
        handle_server_request(mgr, ci, id, method, params);
    } else if (method != NULL) {
        if (strcmp(method, "textDocument/publishDiagnostics") == 0) {
            const char *uri = json_get_string(params, "uri", NULL);
            lsp_doc_t *state = uri != NULL ? find_doc_state_uri(mgr, uri) : NULL;
            if (state != NULL) {
                populate_diagnostics(mgr, state,
                                     json_object_get(params, "diagnostics"));
            }
        } else if (strcmp(method, "window/showMessage") == 0) {
            const char *text = json_get_string(params, "message", NULL);
            int type = json_get_int(params, "type", 3);
            if (text != NULL) {
                editor_set_message(mgr->ed, type == 1, "%s", text);
            }
        }
    } else if (id != NULL) {
        handle_response(mgr, ci, json_int_value(id),
                        json_object_get(msg, "result"),
                        json_object_get(msg, "error"));
    }
    json_free(msg);
}

static void parse_client_messages(lsp_manager_t *mgr, int ci) {
    lsp_client_t *client = &mgr->clients[ci];
    if (client->read_len == 0 && client->read_cap > 32768) {
        free(client->read_buf);
        client->read_buf = NULL;
        client->read_cap = 0;
    }
    for (;;) {
        if (client->read_len < 4) {
            return;
        }
        char *header_end = NULL;
        for (size_t i = 0; i + 3 < client->read_len; i++) {
            if (memcmp(client->read_buf + i, "\r\n\r\n", 4) == 0) {
                header_end = client->read_buf + i;
                break;
            }
        }
        if (header_end == NULL) {
            return;
        }
        size_t header_len = (size_t)(header_end - client->read_buf) + 4;
        long long content_len = -1;
        for (size_t i = 0; i + 15 < header_len; i++) {
            if (strncasecmp(client->read_buf + i, "Content-Length:", 15) == 0) {
                content_len = strtoll(client->read_buf + i + 15, NULL, 10);
                break;
            }
        }
        if (content_len < 0 || content_len > (long long)LSP_MAX_MESSAGE) {
            client->read_len = 0;
            return;
        }
        size_t total = header_len + (size_t)content_len;
        if (client->read_len < total) {
            return;
        }
        process_message(mgr, ci, client->read_buf + header_len,
                        (size_t)content_len);
        size_t remain = client->read_len - total;
        if (remain > 0) {
            memmove(client->read_buf, client->read_buf + total, remain);
        }
        client->read_len = remain;
        if (client->read_buf != NULL) {
            client->read_buf[client->read_len] = '\0';
        }
        if (client->read_len < 4 && client->read_cap > 32768) {
            free(client->read_buf);
            client->read_buf = NULL;
            client->read_len = 0;
            client->read_cap = 0;
            return;
        }
    }
}

static bool read_client(lsp_manager_t *mgr, int ci) {
    lsp_client_t *client = &mgr->clients[ci];
    char buf[16384];
    for (;;) {
        ssize_t n = read(client->read_fd, buf, sizeof(buf));
        if (n > 0) {
            if (client->read_len + (size_t)n > LSP_MAX_MESSAGE) {
                client_mark_dead(mgr, ci);
                return true;
            }
            if (buffer_append(&client->read_buf, &client->read_len,
                              &client->read_cap, buf, (size_t)n) == NULL) {
                client_mark_dead(mgr, ci);
                return true;
            }
        } else if (n == 0) {
            client_mark_dead(mgr, ci);
            return true;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else {
            client_mark_dead(mgr, ci);
            return true;
        }
    }
    parse_client_messages(mgr, ci);
    return true;
}

void lsp_manager_init(lsp_manager_t **out, editor_t *ed, const config_t *cfg) {
    (void)cfg;
    *out = NULL;
    lsp_manager_t *mgr = calloc(1, sizeof(*mgr));
    if (mgr == NULL) {
        return;
    }
    mgr->ed = ed;
    const char *env = getenv("YALTE_LSP");
    if (env != NULL && (ci_equals(env, "off") || strcmp(env, "0") == 0)) {
        mgr->env_disabled = true;
    } else if (env != NULL && (ci_equals(env, "on") || strcmp(env, "1") == 0)) {
        mgr->env_force_enabled = true;
    }
    yalte_paths_t paths;
    paths_init(&paths);
    if (paths.has_project_dir) {
        snprintf(mgr->root_path, sizeof(mgr->root_path), "%s", paths.project_dir);
        size_t len = strlen(mgr->root_path);
        if (len > 6 && strcmp(mgr->root_path + len - 6, "/.yalte") == 0) {
            mgr->root_path[len - 6] = '\0';
        }
    } else if (getcwd(mgr->root_path, sizeof(mgr->root_path)) == NULL) {
        snprintf(mgr->root_path, sizeof(mgr->root_path), ".");
    }
    path_to_uri(mgr->root_path, mgr->root_uri, sizeof(mgr->root_uri));
    *out = mgr;
}

void lsp_manager_free(lsp_manager_t *mgr) {
    if (mgr == NULL) {
        return;
    }
    lsp_stop(mgr);
    popup_clear(mgr);
    for (int i = 0; i < mgr->doc_count; i++) {
        doc_state_clear(&mgr->docs[i]);
    }
    for (int i = 0; i < mgr->client_count; i++) {
        lsp_client_t *c = &mgr->clients[i];
        free(c->read_buf);
        free(c->write_buf);
        if (c->semantic_types != NULL) {
            for (size_t j = 0; j < c->semantic_type_count; j++) {
                free(c->semantic_types[j]);
            }
            free(c->semantic_types);
        }
    }
    for (size_t i = 0; i < mgr->problem_count; i++) {
        free(mgr->problems[i].path);
        free(mgr->problems[i].message);
        free(mgr->problems[i].source);
    }
    free(mgr->problems);
    json_free(mgr->call_item);
    free(mgr);
}

void lsp_notify_open(lsp_manager_t *mgr, document_t *doc) {
    if (mgr == NULL || doc == NULL || doc->path == NULL) {
        return;
    }
    lsp_doc_t *state = ensure_doc_state(mgr, doc);
    if (state == NULL) {
        return;
    }
    state->doc = doc;
    if (state->uri == NULL) {
        char uri[1200];
        path_to_uri(doc->path, uri, sizeof(uri));
        state->uri = dup_str(uri);
    }
    if (state->path == NULL) state->path = dup_str(doc->path);
    if (state->language_id == NULL) {
        state->language_id = dup_str(language_lsp_id(doc->language));
    }
    if (manager_lsp_disabled(mgr) || !mgr->ed->config.lsp_autostart) {
        if (manager_lsp_disabled(mgr)) {
            state->outline_loaded = true;
            state->outline_supported = false;
        }
        return;
    }
    state->outline_loaded = false;
    state->outline_pending = false;
    state->outline_version = -1;
    int ci = ensure_doc_client(mgr, doc, true);
    if (ci < 0) {
        state->outline_loaded = true;
        state->outline_supported = false;
        return;
    }
    state->client = ci;
    if (client_ready(mgr, ci) && !state->opened) {
        send_did_open(mgr, ci, state);
        start_semantic_tokens(mgr, state);
    }
}

void lsp_notify_change(lsp_manager_t *mgr, document_t *doc) {
    if (mgr == NULL || doc == NULL) {
        return;
    }
    lsp_doc_t *state = find_doc_state(mgr, doc);
    if (state == NULL || !state->opened) {
        return;
    }
    state->version++;
    state->change_pending = true;
    state->change_due_ms = now_ms() + 150;
}

void lsp_schedule_auto_completion(lsp_manager_t *mgr, document_t *doc) {
    if (mgr == NULL || doc == NULL || !mgr->ed->config.lsp_autocomplete) {
        return;
    }
    lsp_doc_t *state = find_doc_state(mgr, doc);
    if (state == NULL || !state->opened || state->client < 0) {
        return;
    }
    lsp_client_t *client = &mgr->clients[state->client];
    if (client->dead || !client->completion) {
        return;
    }
    state->auto_complete = true;
    if (!state->change_pending) {
        state->version++;
        state->change_pending = true;
        state->change_due_ms = now_ms() + 150;
    }
}

void lsp_cancel_completion(lsp_manager_t *mgr, document_t *doc) {
    if (mgr == NULL) return;
    lsp_doc_t *state = doc != NULL ? find_doc_state(mgr, doc) : NULL;
    if (state != NULL) {
        state->auto_complete = false;
    }
    for (int i = 0; i < LSP_MAX_PENDING; i++) {
        lsp_pending_t *p = &mgr->pending[i];
        if (!p->used || p->kind != LSP_REQ_COMPLETION) continue;
        if (doc != NULL && p->doc != doc) continue;
        json_writer_t cancel;
        json_writer_init(&cancel);
        json_writer_begin_object(&cancel);
        json_writer_key(&cancel, "id");
        json_writer_int(&cancel, p->id);
        json_writer_end_object(&cancel);
        lsp_send_notification(mgr, p->client, "$/cancelRequest", cancel.data);
        json_writer_free(&cancel);
        pending_free(p);
    }
}

void lsp_notify_save(lsp_manager_t *mgr, document_t *doc) {
    if (mgr == NULL || doc == NULL) {
        return;
    }
    lsp_doc_t *state = find_doc_state(mgr, doc);
    if (state == NULL || !state->opened || state->client < 0 ||
        !client_ready(mgr, state->client)) {
        return;
    }
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_end_object(&params);
    json_writer_end_object(&params);
    lsp_send_notification(mgr, state->client, "textDocument/didSave", params.data);
    json_writer_free(&params);
}

void lsp_notify_close(lsp_manager_t *mgr, document_t *doc) {
    if (mgr == NULL || doc == NULL) {
        return;
    }
    lsp_doc_t *state = find_doc_state(mgr, doc);
    if (state == NULL) {
        return;
    }
    if (state->opened && state->client >= 0 && state->client < mgr->client_count) {
        json_writer_t params;
        json_writer_init(&params);
        json_writer_begin_object(&params);
        json_writer_key(&params, "textDocument");
        json_writer_begin_object(&params);
        json_writer_key(&params, "uri");
        json_writer_string(&params, state->uri);
        json_writer_end_object(&params);
        json_writer_end_object(&params);
        lsp_send_notification(mgr, state->client, "textDocument/didClose", params.data);
        json_writer_free(&params);
    }
    for (int i = 0; i < LSP_MAX_PENDING; i++) {
        if (mgr->pending[i].used && mgr->pending[i].doc == doc) {
            pending_free(&mgr->pending[i]);
        }
    }
    int index = (int)(state - mgr->docs);
    doc_state_clear(state);
    if (index >= 0 && index + 1 < mgr->doc_count) {
        memmove(&mgr->docs[index], &mgr->docs[index + 1],
                (size_t)(mgr->doc_count - index - 1) * sizeof(*mgr->docs));
    }
    if (mgr->doc_count > 0) {
        mgr->doc_count--;
    }
    rebuild_problems(mgr);
}

void lsp_rebind_documents(lsp_manager_t *mgr, document_t *a, document_t *b) {
    if (mgr == NULL) return;
    for (int i = 0; i < mgr->doc_count; i++) {
        if (mgr->docs[i].doc == a) mgr->docs[i].doc = b;
        else if (mgr->docs[i].doc == b) mgr->docs[i].doc = a;
    }
    for (int i = 0; i < LSP_MAX_PENDING; i++) {
        if (mgr->pending[i].used) {
            if (mgr->pending[i].doc == a) mgr->pending[i].doc = b;
            else if (mgr->pending[i].doc == b) mgr->pending[i].doc = a;
        }
    }
}

void lsp_tick(lsp_manager_t *mgr) {
    if (mgr == NULL) {
        return;
    }
    for (int ci = 0; ci < mgr->client_count; ci++) {
        lsp_client_t *client = &mgr->clients[ci];
        if (client->dead || client->write_fd < 0) {
            continue;
        }
        while (client->write_off < client->write_len) {
            ssize_t n = write(client->write_fd,
                              client->write_buf + client->write_off,
                              client->write_len - client->write_off);
            if (n > 0) {
                client->write_off += (size_t)n;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            } else {
                client_mark_dead(mgr, ci);
                break;
            }
        }
        if (client->write_off >= client->write_len) {
            client->write_len = 0;
            client->write_off = 0;
            if (client->write_cap > 32768) {
                free(client->write_buf);
                client->write_buf = NULL;
                client->write_cap = 0;
            }
        }
    }
    if (mgr->ed != NULL && mgr->ed->explorer.view == EXPLORER_VIEW_OUTLINE &&
        mgr->ed->active >= 0 &&
        (size_t)mgr->ed->active < mgr->ed->doc_count) {
        lsp_request_outline(mgr, &mgr->ed->docs[mgr->ed->active]);
    }
    uint64_t now = now_ms();
    for (int d = 0; d < mgr->doc_count; d++) {
        lsp_doc_t *state = &mgr->docs[d];
        if (!state->change_pending || state->client < 0 ||
            !client_ready(mgr, state->client)) {
            continue;
        }
        if (now >= state->change_due_ms) {
            send_did_change(mgr, state->client, state);
            state->change_pending = false;
            state->change_due_ms = 0;
            start_semantic_tokens(mgr, state);
            if (state->auto_complete) {
                state->auto_complete = false;
                if (mgr->ed->config.lsp_autocomplete &&
                    mgr->ed->mode == MODE_INSERT &&
                    !mgr->ed->config_editor_open &&
                    !mgr->ed->quick_open) {
                    send_position_params(mgr, state->client,
                                         "textDocument/completion",
                                         state->doc, LSP_REQ_COMPLETION,
                                         NULL, NULL);
                }
            }
        }
    }
}

int lsp_collect_fds(lsp_manager_t *mgr, int *fds, int max_fds) {
    if (mgr == NULL || fds == NULL) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < mgr->client_count && count < max_fds; i++) {
        lsp_client_t *client = &mgr->clients[i];
        if (!client->dead && client->read_fd >= 0) {
            fds[count++] = client->read_fd;
        }
    }
    return count;
}

void lsp_process_fd(lsp_manager_t *mgr, int fd) {
    if (mgr == NULL) {
        return;
    }
    for (int i = 0; i < mgr->client_count; i++) {
        if (mgr->clients[i].read_fd == fd) {
            read_client(mgr, i);
            return;
        }
    }
}

int lsp_next_timeout(const lsp_manager_t *mgr) {
    if (mgr == NULL) {
        return -1;
    }
    int timeout = -1;
    uint64_t now = now_ms();
    for (int i = 0; i < mgr->client_count; i++) {
        if (mgr->clients[i].write_off < mgr->clients[i].write_len) {
            timeout = 10;
        }
    }
    for (int d = 0; d < mgr->doc_count; d++) {
        const lsp_doc_t *state = &mgr->docs[d];
        if (state->change_pending) {
            int remaining = state->change_due_ms > now
                ? (int)(state->change_due_ms - now) : 0;
            if (timeout < 0 || remaining < timeout) {
                timeout = remaining;
            }
        }
    }
    return timeout;
}

static int ensure_ready_client(lsp_manager_t *mgr, document_t *doc,
                               const char *need) {
    if (mgr == NULL || doc == NULL) {
        return -1;
    }
    if (manager_lsp_disabled(mgr)) {
        editor_set_message(mgr->ed, true, "LSP is disabled");
        return -1;
    }
    int ci = ensure_doc_client(mgr, doc, true);
    if (ci < 0) {
        editor_set_message(mgr->ed, true, "No LSP server configured for %s",
                           language_name(doc->language));
        return -1;
    }
    if (!client_ready(mgr, ci)) {
        editor_set_message(mgr->ed, false, "LSP server is starting...");
        return -1;
    }
    if (need != NULL) {
        lsp_client_t *client = &mgr->clients[ci];
        bool supported = true;
        if (strcmp(need, "completion") == 0) supported = client->completion;
        else if (strcmp(need, "hover") == 0) supported = client->hover;
        else if (strcmp(need, "definition") == 0) supported = client->definition;
        else if (strcmp(need, "declaration") == 0) supported = client->declaration;
        else if (strcmp(need, "typeDefinition") == 0) supported = client->type_definition;
        else if (strcmp(need, "implementation") == 0) supported = client->implementation;
        else if (strcmp(need, "references") == 0) supported = client->references;
        else if (strcmp(need, "rename") == 0) supported = client->rename_provider;
        else if (strcmp(need, "formatting") == 0) supported = client->formatting;
        else if (strcmp(need, "codeAction") == 0) supported = client->code_action;
        else if (strcmp(need, "documentSymbol") == 0) supported = client->document_symbols;
        else if (strcmp(need, "workspaceSymbol") == 0) supported = client->workspace_symbols;
        else if (strcmp(need, "signatureHelp") == 0) supported = client->signature_help;
        if (!supported) {
            editor_set_message(mgr->ed, false, "Server does not support %s", need);
            return -1;
        }
    }
    lsp_doc_t *state = find_doc_state(mgr, doc);
    if (state != NULL && !state->opened) {
        send_did_open(mgr, ci, state);
        start_semantic_tokens(mgr, state);
    }
    return ci;
}

void lsp_request_completion(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, "completion");
    if (ci < 0) return;
    send_position_params(mgr, ci, "textDocument/completion", doc,
                         LSP_REQ_COMPLETION, NULL, NULL);
}

void lsp_request_hover(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, "hover");
    if (ci < 0) return;
    send_position_params(mgr, ci, "textDocument/hover", doc,
                         LSP_REQ_HOVER, NULL, NULL);
}

static void request_definition_kind(lsp_manager_t *mgr, document_t *doc,
                                    int kind) {
    const char *need = kind == 1 ? "definition" :
                       kind == 2 ? "declaration" :
                       kind == 3 ? "typeDefinition" : "implementation";
    const char *method = kind == 1 ? "textDocument/definition" :
                         kind == 2 ? "textDocument/declaration" :
                         kind == 3 ? "textDocument/typeDefinition" :
                                     "textDocument/implementation";
    lsp_req_kind_t rk = kind == 1 ? LSP_REQ_DEFINITION :
                        kind == 2 ? LSP_REQ_DECLARATION :
                        kind == 3 ? LSP_REQ_TYPE_DEF : LSP_REQ_IMPL;
    int ci = ensure_ready_client(mgr, doc, need);
    if (ci < 0) return;
    send_position_params(mgr, ci, method, doc, rk, NULL, NULL);
}

void lsp_request_definition(lsp_manager_t *mgr, document_t *doc, int kind) {
    request_definition_kind(mgr, doc, kind);
}

void lsp_request_references(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, "references");
    if (ci < 0) return;
    send_position_params(mgr, ci, "textDocument/references", doc,
                         LSP_REQ_REFERENCES, NULL, NULL);
}

void lsp_request_rename(lsp_manager_t *mgr, document_t *doc, const char *name) {
    int ci = ensure_ready_client(mgr, doc, "rename");
    if (ci < 0) return;
    if (name == NULL || *name == '\0') {
        editor_set_message(mgr->ed, true, "Rename needs a non-empty name");
        return;
    }
    send_position_params(mgr, ci, "textDocument/rename", doc,
                         LSP_REQ_RENAME, "newName", name);
}

void lsp_request_format(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, "formatting");
    if (ci < 0) return;
    lsp_doc_t *state = ensure_doc_state(mgr, doc);
    if (state == NULL) return;
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_end_object(&params);
    json_writer_key(&params, "options");
    json_writer_begin_object(&params);
    json_writer_key(&params, "tabSize");
    json_writer_int(&params, mgr->ed->config.tab_width);
    json_writer_key(&params, "insertSpaces");
    json_writer_bool(&params, true);
    json_writer_end_object(&params);
    json_writer_end_object(&params);
    lsp_send_request(mgr, ci, "textDocument/formatting", params.data,
                     LSP_REQ_FORMAT, doc, NULL, 0);
    json_writer_free(&params);
}

void lsp_request_code_actions(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, "codeAction");
    if (ci < 0) return;
    lsp_doc_t *state = ensure_doc_state(mgr, doc);
    if (state == NULL) return;
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_end_object(&params);
    json_writer_key(&params, "range");
    json_writer_begin_object(&params);
    json_writer_key(&params, "start");
    json_writer_begin_object(&params);
    json_writer_key(&params, "line");
    json_writer_int(&params, doc->buf.cursor.line);
    json_writer_key(&params, "character");
    line_t *ln = buffer_line_at(&doc->buf, doc->buf.cursor.line);
    json_writer_int(&params, ln != NULL
        ? byte_to_utf16_col(ln->text, ln->len, (size_t)doc->buf.cursor.pos)
        : 0);
    json_writer_end_object(&params);
    json_writer_key(&params, "end");
    json_writer_begin_object(&params);
    json_writer_key(&params, "line");
    json_writer_int(&params, doc->buf.cursor.line);
    json_writer_key(&params, "character");
    json_writer_int(&params, ln != NULL
        ? byte_to_utf16_col(ln->text, ln->len, (size_t)doc->buf.cursor.pos)
        : 0);
    json_writer_end_object(&params);
    json_writer_end_object(&params);
    json_writer_key(&params, "context");
    json_writer_begin_object(&params);
    json_writer_key(&params, "diagnostics");
    json_writer_begin_array(&params);
    json_writer_end_array(&params);
    json_writer_end_object(&params);
    json_writer_end_object(&params);
    lsp_send_request(mgr, ci, "textDocument/codeAction", params.data,
                     LSP_REQ_CODE_ACTION, doc, NULL, 0);
    json_writer_free(&params);
}

void lsp_request_document_symbols(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, "documentSymbol");
    if (ci < 0) return;
    lsp_doc_t *state = ensure_doc_state(mgr, doc);
    if (state == NULL) return;
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_end_object(&params);
    json_writer_end_object(&params);
    lsp_send_request(mgr, ci, "textDocument/documentSymbol", params.data,
                     LSP_REQ_DOC_SYMBOLS, doc, NULL, 0);
    json_writer_free(&params);
}

void lsp_request_outline(lsp_manager_t *mgr, document_t *doc) {
    if (mgr == NULL || doc == NULL) return;
    lsp_doc_t *state = find_doc_state(mgr, doc);
    if (state == NULL || !state->opened || state->client < 0 ||
        state->outline_pending || !client_ready(mgr, state->client)) {
        return;
    }
    lsp_client_t *client = &mgr->clients[state->client];
    if (!client->document_symbols) {
        state->outline_loaded = true;
        state->outline_supported = false;
        return;
    }
    state->outline_supported = true;
    if (state->outline_loaded && state->outline_version == state->version) {
        return;
    }
    state->outline_pending = true;
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "textDocument");
    json_writer_begin_object(&params);
    json_writer_key(&params, "uri");
    json_writer_string(&params, state->uri);
    json_writer_end_object(&params);
    json_writer_end_object(&params);
    lsp_send_request(mgr, state->client, "textDocument/documentSymbol",
                     params.data, LSP_REQ_OUTLINE, doc, NULL, state->version);
    json_writer_free(&params);
}

void lsp_request_workspace_symbols(lsp_manager_t *mgr, const char *query) {
    if (mgr == NULL) return;
    int ci = -1;
    for (int i = 0; i < mgr->client_count; i++) {
        if (client_ready(mgr, i)) {
            ci = i;
            break;
        }
    }
    if (ci < 0) {
        editor_set_message(mgr->ed, false, "No running LSP server");
        return;
    }
    json_writer_t params;
    json_writer_init(&params);
    json_writer_begin_object(&params);
    json_writer_key(&params, "query");
    json_writer_string(&params, query != NULL ? query : "");
    json_writer_end_object(&params);
    lsp_send_request(mgr, ci, "workspace/symbol", params.data,
                     LSP_REQ_WS_SYMBOLS, NULL, NULL, 0);
    json_writer_free(&params);
}

void lsp_request_signature(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, "signatureHelp");
    if (ci < 0) return;
    send_position_params(mgr, ci, "textDocument/signatureHelp", doc,
                         LSP_REQ_SIGNATURE, NULL, NULL);
}

void lsp_request_incoming_calls(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, NULL);
    if (ci < 0) return;
    mgr->call_direction = 0;
    send_position_params(mgr, ci, "textDocument/prepareCallHierarchy", doc,
                         LSP_REQ_PREPARE_CALL, NULL, NULL);
}

void lsp_request_outgoing_calls(lsp_manager_t *mgr, document_t *doc) {
    int ci = ensure_ready_client(mgr, doc, NULL);
    if (ci < 0) return;
    mgr->call_direction = 1;
    send_position_params(mgr, ci, "textDocument/prepareCallHierarchy", doc,
                         LSP_REQ_PREPARE_CALL, NULL, NULL);
}

void lsp_request_semantic_tokens(lsp_manager_t *mgr, document_t *doc) {
    lsp_doc_t *state = find_doc_state(mgr, doc);
    if (state == NULL) return;
    start_semantic_tokens(mgr, state);
}

void lsp_stop(lsp_manager_t *mgr) {
    if (mgr == NULL) return;
    for (int i = 0; i < mgr->client_count; i++) {
        lsp_client_t *c = &mgr->clients[i];
        if (c->pid > 0) {
            kill(c->pid, SIGTERM);
            int status = 0;
            for (int tries = 0; tries < 20; tries++) {
                pid_t r = waitpid(c->pid, &status, WNOHANG);
                if (r == c->pid || r < 0) break;
                struct timespec ts = { 0, 5000000 };
                nanosleep(&ts, NULL);
            }
            if (waitpid(c->pid, &status, WNOHANG) == 0) {
                kill(c->pid, SIGKILL);
                waitpid(c->pid, &status, 0);
            }
        }
        if (c->read_fd >= 0) close(c->read_fd);
        if (c->write_fd >= 0) close(c->write_fd);
        c->read_fd = -1;
        c->write_fd = -1;
        c->pid = -1;
        c->dead = true;
        c->initialized = false;
        c->initializing = false;
    }
    for (int d = 0; d < mgr->doc_count; d++) {
        mgr->docs[d].opened = false;
        mgr->docs[d].client = -1;
        mgr->docs[d].semantic_pending = false;
        mgr->docs[d].change_pending = false;
    }
    for (int i = 0; i < LSP_MAX_PENDING; i++) {
        if (mgr->pending[i].used) {
            pending_free(&mgr->pending[i]);
        }
    }
}


void lsp_start(lsp_manager_t *mgr) {
    if (mgr == NULL) return;
    if (manager_lsp_disabled(mgr)) {
        editor_set_message(mgr->ed, true, "LSP is disabled");
        return;
    }
    int started = 0;
    int missing = 0;
    int source_docs = 0;
    for (int d = 0; d < mgr->doc_count; d++) {
        lsp_doc_t *state = &mgr->docs[d];
        if (state->doc == NULL || state->doc->path == NULL) continue;
        const char *lang = language_lsp_id(state->doc->language);
        if (lang == NULL || strcmp(lang, "plaintext") == 0) continue;
        source_docs++;
        state->outline_loaded = false;
        state->outline_pending = false;
        state->outline_version = -1;
        int ci = ensure_doc_client(mgr, state->doc, true);
        if (ci >= 0) {
            state->client = ci;
            started++;
            if (client_ready(mgr, ci) && !state->opened) {
                send_did_open(mgr, ci, state);
                start_semantic_tokens(mgr, state);
            }
        } else {
            char command[512];
            if (!find_server_command(mgr, lang, command, sizeof(command))) {
                missing++;
            }
        }
    }
    if (started > 0) {
        editor_set_message(mgr->ed, false, "LSP starting...");
    } else if (source_docs == 0) {
        editor_set_message(mgr->ed, false,
                           "LSP: open a source file to start a server");
    } else if (missing > 0) {
        editor_set_message(mgr->ed, true,
            "No LSP server found for this file (set lsp.<language> in config)");
    } else {
        editor_set_message(mgr->ed, true, "Could not start LSP server");
    }
}

void lsp_restart(lsp_manager_t *mgr) {
    if (mgr == NULL) return;
    lsp_stop(mgr);
    for (int i = 0; i < mgr->client_count; i++) {
        lsp_client_t *c = &mgr->clients[i];
        c->initialized = false;
        c->initializing = false;
        c->dead = false;
        c->next_id = 0;
        c->sync_kind = 1;
        c->completion = c->hover = c->definition = c->declaration = false;
        c->type_definition = c->implementation = c->references = false;
        c->rename_provider = c->formatting = c->code_action = false;
        c->document_symbols = c->workspace_symbols = c->signature_help = false;
        c->semantic_tokens = false;
        if (c->semantic_types != NULL) {
            for (size_t j = 0; j < c->semantic_type_count; j++) {
                free(c->semantic_types[j]);
            }
            free(c->semantic_types);
            c->semantic_types = NULL;
            c->semantic_type_count = 0;
        }
    }
    for (int d = 0; d < mgr->doc_count; d++) {
        lsp_doc_t *state = &mgr->docs[d];
        if (state->doc == NULL) continue;
        int ci = ensure_doc_client(mgr, state->doc,
                                   mgr->ed->config.lsp_autostart || true);
        if (ci >= 0 && client_ready(mgr, ci) && !state->opened) {
            send_did_open(mgr, ci, state);
            start_semantic_tokens(mgr, state);
        }
    }
    editor_set_message(mgr->ed, false, "LSP restarted");
}

void lsp_server_status(lsp_manager_t *mgr) {
    if (mgr == NULL) return;
    char buf[512];
    buf[0] = '\0';
    int active = 0;
    for (int i = 0; i < mgr->client_count; i++) {
        lsp_client_t *c = &mgr->clients[i];
        if (!c->dead && c->pid > 0) {
            char line[256];
            snprintf(line, sizeof(line), "%s%s (%s, pid %d)", active ? " | " : "",
                     c->language, c->initialized ? "ready" : "starting",
                     (int)c->pid);
            strncat(buf, line, sizeof(buf) - strlen(buf) - 1);
            active++;
        }
    }
    if (active == 0) {
        editor_set_message(mgr->ed, false, "LSP: no running servers");
    } else {
        editor_set_message(mgr->ed, false, "LSP: %s", buf);
    }
}

bool lsp_has_server_for_document(lsp_manager_t *mgr, document_t *doc) {
    if (mgr == NULL || doc == NULL) return false;
    const char *lang = language_lsp_id(doc->language);
    char command[512];
    return find_server_command(mgr, lang, command, sizeof(command));
}

const lsp_popup_t *lsp_popup_get(const lsp_manager_t *mgr) {
    return mgr != NULL ? &mgr->popup : NULL;
}

bool lsp_popup_active(const lsp_manager_t *mgr) {
    return mgr != NULL && mgr->popup.active;
}

void lsp_popup_move(lsp_manager_t *mgr, int delta) {
    if (mgr == NULL || !mgr->popup.active) return;
    if (mgr->popup.kind == LSP_POPUP_HOVER ||
        mgr->popup.kind == LSP_POPUP_SIGNATURE) {
        return;
    }
    if (mgr->popup.count == 0) return;
    int next = mgr->popup.selected + delta;
    if (next < 0) next = 0;
    if (next >= (int)mgr->popup.count) next = (int)mgr->popup.count - 1;
    mgr->popup.selected = next;
}

void lsp_popup_close(lsp_manager_t *mgr) {
    if (mgr != NULL) {
        popup_clear(mgr);
    }
}

bool lsp_popup_accept(editor_t *ed, lsp_manager_t *mgr) {
    if (mgr == NULL || !mgr->popup.active) return false;
    lsp_popup_t *popup = &mgr->popup;
    if (popup->kind == LSP_POPUP_HOVER || popup->kind == LSP_POPUP_SIGNATURE) {
        popup_clear(mgr);
        return true;
    }
    if (popup->count == 0 || popup->selected < 0 ||
        (size_t)popup->selected >= popup->count) {
        popup_clear(mgr);
        return true;
    }
    lsp_popup_item_t *item = &popup->items[popup->selected];
    if (popup->kind == LSP_POPUP_COMPLETION) {
        const char *text = item->insert_text != NULL ? item->insert_text : item->label;
        bool applied = false;
        if (text != NULL && item->has_replace_range) {
            lsp_text_edit_t edit = {
                .start = { .line = item->replace_start_line,
                           .character = item->replace_start_character },
                .end = { .line = item->replace_end_line,
                         .character = item->replace_end_character },
                .new_text = item->insert_text != NULL ? item->insert_text
                                                       : item->label,
            };
            applied = editor_lsp_apply_completion(ed, &edit);
        }
        if (!applied && text != NULL) {
            editor_lsp_insert_text(ed, text);
        }
        popup_clear(mgr);
        return true;
    }
    if (popup->kind == LSP_POPUP_LOCATIONS || popup->kind == LSP_POPUP_SYMBOLS) {
        char *path = dup_str(item->path);
        int line = item->line;
        int ch = item->character;
        popup_clear(mgr);
        if (path != NULL) {
            editor_lsp_goto_location(ed, path, line, ch);
            free(path);
        }
        return true;
    }
    if (popup->kind == LSP_POPUP_CODE_ACTIONS) {
        json_value_t *payload = mgr->popup_payload;
        mgr->popup_payload = NULL;
        int index = item->source_index;
        if (payload != NULL && json_type(payload) == JSON_ARRAY) {
            const json_value_t *action = json_array_get(payload, (size_t)index);
            const json_value_t *edit = json_object_get(action, "edit");
            if (edit != NULL) {
                apply_workspace_edit(mgr, edit);
            } else {
                const json_value_t *command = json_object_get(action, "command");
                if (command != NULL && json_type(command) == JSON_OBJECT) {
                    const char *cmd = json_get_string(command, "command", NULL);
                    int ci = -1;
                    for (int i = 0; i < mgr->client_count; i++) {
                        if (client_ready(mgr, i)) { ci = i; break; }
                    }
                    if (ci >= 0 && cmd != NULL) {
                        json_writer_t params;
                        json_writer_init(&params);
                        json_writer_begin_object(&params);
                        json_writer_key(&params, "command");
                        json_writer_string(&params, cmd);
                        json_writer_key(&params, "arguments");
                        const json_value_t *args = json_object_get(command, "arguments");
                        if (args != NULL) lsp_json_emit(&params, args);
                        else json_writer_begin_array(&params), json_writer_end_array(&params);
                        json_writer_end_object(&params);
                        lsp_send_request(mgr, ci, "workspace/executeCommand",
                                         params.data, LSP_REQ_EXECUTE,
                                         NULL, NULL, 0);
                        json_writer_free(&params);
                    }
                }
            }
        }
        json_free(payload);
        popup_clear(mgr);
        return true;
    }
    popup_clear(mgr);
    return true;
}

size_t lsp_problem_count(const lsp_manager_t *mgr) {
    return mgr != NULL ? mgr->problem_count : 0;
}

const lsp_problem_t *lsp_problem_at(const lsp_manager_t *mgr, size_t index) {
    if (mgr == NULL || index >= mgr->problem_count) return NULL;
    return &mgr->problems[index];
}

int lsp_line_severity(const lsp_manager_t *mgr, const document_t *doc,
                      int line) {
    if (mgr == NULL || doc == NULL) return 0;
    lsp_doc_t *state = find_doc_state((lsp_manager_t *)mgr, (document_t *)doc);
    if (state == NULL) return 0;
    int best = 0;
    for (size_t i = 0; i < state->diag_count; i++) {
        if (state->diagnostics[i].line == line) {
            int sev = state->diagnostics[i].severity;
            if (sev <= 0) sev = 1;
            if (best == 0 || sev < best) best = sev;
        }
    }
    return best;
}

const lsp_diagnostic_t *lsp_document_diagnostics(const lsp_manager_t *mgr,
                                                const document_t *doc,
                                                size_t *count) {
    if (count != NULL) *count = 0;
    if (mgr == NULL || doc == NULL) return NULL;
    lsp_doc_t *state = find_doc_state((lsp_manager_t *)mgr, (document_t *)doc);
    if (state == NULL) return NULL;
    if (count != NULL) *count = state->diag_count;
    return state->diagnostics;
}

bool lsp_outline_loaded(lsp_manager_t *mgr, const document_t *doc) {
    lsp_doc_t *state = find_doc_state(mgr, (document_t *)doc);
    return state != NULL && state->outline_loaded;
}

size_t lsp_outline_count(lsp_manager_t *mgr, const document_t *doc) {
    lsp_doc_t *state = find_doc_state(mgr, (document_t *)doc);
    return state != NULL ? state->outline_count : 0;
}

const lsp_outline_symbol_t *lsp_outline_at(lsp_manager_t *mgr,
                                           const document_t *doc,
                                           size_t index) {
    lsp_doc_t *state = find_doc_state(mgr, (document_t *)doc);
    if (state == NULL || index >= state->outline_count) return NULL;
    return &state->outline[index];
}
