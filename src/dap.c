#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "dap.h"
#include "json.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void dap_init(dap_client_t *c) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->pid = -1;
    c->next_seq = 1;
    c->wait_seq = -1;
    c->stop_thread = 1;
}

void dap_free(dap_client_t *c) {
    dap_stop(c);
    free(c->inbuf);
    free(c->wait_raw);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->pid = -1;
}

static bool dap_write_all(int fd, const char *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, data + sent, len - sent);
        if (n > 0) { sent += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

/* Reopen model: use a bidirectional pipe pair stored as fd read and
   pid with write via /proc? Simpler: use two pipes and stash write fd
   in a static slot attached to client via pid lookup. */
static int dap_write_fd = -1;

bool dap_start(dap_client_t *client, const char *command, void *ctx,
               void (*on_output)(void *, const char *),
               void (*on_stopped)(void *, const char *, int),
               void (*on_terminated)(void *)) {
    dap_stop(client);
    int to_child[2];
    int from_child[2];
    if (pipe(to_child) != 0) return false;
    if (pipe(from_child) != 0) {
        close(to_child[0]); close(to_child[1]);
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(to_child[0]); close(to_child[1]);
        close(from_child[0]); close(from_child[1]);
        return false;
    }
    if (pid == 0) {
        dup2(to_child[0], STDIN_FILENO);
        dup2(from_child[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        close(to_child[0]); close(to_child[1]);
        close(from_child[0]); close(from_child[1]);
        execl("/bin/sh", "sh", "-c", command, (char *)NULL);
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    int flags = fcntl(from_child[0], F_GETFL, 0);
    if (flags >= 0) fcntl(from_child[0], F_SETFL, flags | O_NONBLOCK);
    client->pid = pid;
    client->fd = from_child[0];
    dap_write_fd = to_child[1];
    client->ctx = ctx;
    client->on_output = on_output;
    client->on_stopped = on_stopped;
    client->on_terminated = on_terminated;
    client->running = true;
    client->stopped = false;
    client->next_seq = 1;
    client->inlen = 0;
    free(client->inbuf);
    client->inbuf = NULL;
    client->incap = 0;
    return true;
}

void dap_stop(dap_client_t *client) {
    if (client->pid > 0) {
        kill(client->pid, SIGTERM);
        waitpid(client->pid, NULL, WNOHANG);
    }
    if (client->fd >= 0) close(client->fd);
    if (dap_write_fd >= 0) { close(dap_write_fd); dap_write_fd = -1; }
    client->fd = -1;
    client->pid = -1;
    client->running = false;
    client->stopped = false;
}

static void dap_handle_message(dap_client_t *client, const char *raw,
                               size_t len) {
    char *copy = malloc(len + 1);
    if (copy == NULL) return;
    memcpy(copy, raw, len);
    copy[len] = '\0';
    json_value_t *v = json_parse(copy, len);
    if (v != NULL) {
        const char *type = json_get_string(v, "type", "");
        if (strcmp(type, "response") == 0) {
            int req_seq = json_get_int(v, "request_seq", -1);
            if (req_seq == client->wait_seq) {
                client->wait_done = true;
                client->wait_ok = json_get_bool(v, "success", false);
                free(client->wait_raw);
                client->wait_raw = copy;
                copy = NULL;
            }
        } else if (strcmp(type, "event") == 0) {
            const char *event = json_get_string(v, "event", "");
            const json_value_t *body = json_object_get(v, "body");
            if (strcmp(event, "output") == 0 && body != NULL &&
                client->on_output != NULL) {
                const char *text = json_get_string(body, "output", "");
                if (*text != '\0') client->on_output(client->ctx, text);
            } else if (strcmp(event, "stopped") == 0) {
                int thread = 1;
                const char *reason = "breakpoint";
                if (body != NULL) {
                    thread = json_get_int(body, "threadId", 1);
                    reason = json_get_string(body, "reason", "breakpoint");
                }
                client->stopped = true;
                client->stop_thread = thread;
                if (client->on_stopped != NULL) {
                    client->on_stopped(client->ctx, reason, thread);
                }
            } else if ((strcmp(event, "terminated") == 0 ||
                        strcmp(event, "exited") == 0) &&
                       client->on_terminated != NULL) {
                client->on_terminated(client->ctx);
            }
        }
        json_free(v);
    }
    free(copy);
}

void dap_poll(dap_client_t *client) {
    if (client == NULL || client->fd < 0) return;
    char tmp[4096];
    for (;;) {
        ssize_t n = read(client->fd, tmp, sizeof(tmp));
        if (n > 0) {
            if (client->inlen + (size_t)n + 1 > client->incap) {
                size_t next = client->incap == 0 ? 8192 : client->incap * 2;
                while (next < client->inlen + (size_t)n + 1) next *= 2;
                char *grown = realloc(client->inbuf, next);
                if (grown == NULL) return;
                client->inbuf = grown;
                client->incap = next;
            }
            memcpy(client->inbuf + client->inlen, tmp, (size_t)n);
            client->inlen += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n < 0 && errno == EINTR) continue;
        close(client->fd);
        client->fd = -1;
        client->running = false;
        break;
    }
    while (client->inbuf != NULL && client->inlen > 0) {
        char *header_end = NULL;
        for (size_t hi = 0; hi + 4 <= client->inlen; hi++) {
            if (memcmp(client->inbuf + hi, "\r\n\r\n", 4) == 0) {
                header_end = client->inbuf + hi;
                break;
            }
        }
        if (header_end == NULL) break;
        size_t header_len = (size_t)(header_end - client->inbuf) + 4;
        long content_len = -1;
        char header[256];
        size_t hcopy = header_len < sizeof(header) ? header_len : sizeof(header) - 1;
        memcpy(header, client->inbuf, hcopy);
        header[hcopy] = '\0';
        char *cl = strstr(header, "Content-Length:");
        if (cl != NULL) content_len = strtol(cl + 15, NULL, 10);
        if (content_len < 0 || header_len + (size_t)content_len > client->inlen) break;
        dap_handle_message(client, client->inbuf + header_len,
                           (size_t)content_len);
        size_t consumed = header_len + (size_t)content_len;
        memmove(client->inbuf, client->inbuf + consumed,
                client->inlen - consumed);
        client->inlen -= consumed;
    }
}

bool dap_request(dap_client_t *client, const char *command,
                 const char *args_json, char **raw_response,
                 bool *success, int timeout_ms) {
    if (client->pid <= 0 || dap_write_fd < 0) return false;
    int seq = client->next_seq++;
    json_writer_t w;
    json_writer_init(&w);
    json_writer_begin_object(&w);
    json_writer_key(&w, "seq");
    json_writer_int(&w, seq);
    json_writer_key(&w, "type");
    json_writer_string(&w, "request");
    json_writer_key(&w, "command");
    json_writer_string(&w, command);
    json_writer_key(&w, "arguments");
    if (args_json != NULL && *args_json != '\0') {
        /* splice raw arguments by building manually */
        json_writer_free(&w);
        json_writer_init(&w);
        char head[256];
        int hn = snprintf(head, sizeof(head),
                          "{\"seq\":%d,\"type\":\"request\",\"command\":\"%s\",\"arguments\":",
                          seq, command);
        size_t alen = strlen(args_json);
        size_t total = (size_t)(hn > 0 ? hn : 0) + alen + 1;
        char *body = malloc(total + 1);
        if (body == NULL) { json_writer_free(&w); return false; }
        memcpy(body, head, (size_t)hn);
        memcpy(body + hn, args_json, alen);
        body[hn + alen] = '}';
        body[hn + alen + 1] = '\0';
        char header[64];
        int hlen = snprintf(header, sizeof(header), "Content-Length: %zu\r\n\r\n",
                            strlen(body));
        bool ok = dap_write_all(dap_write_fd, header, (size_t)hlen) &&
                  dap_write_all(dap_write_fd, body, strlen(body));
        free(body);
        if (!ok) return false;
    } else {
        json_writer_key(&w, "arguments");
        json_writer_begin_object(&w);
        json_writer_end_object(&w);
        json_writer_end_object(&w);
        char header[64];
        int hlen = snprintf(header, sizeof(header), "Content-Length: %zu\r\n\r\n",
                            w.len);
        bool ok = dap_write_all(dap_write_fd, header, (size_t)hlen) &&
                  dap_write_all(dap_write_fd, w.data, w.len);
        json_writer_free(&w);
        if (!ok) return false;
    }
    client->wait_seq = seq;
    client->wait_done = false;
    client->wait_ok = false;
    free(client->wait_raw);
    client->wait_raw = NULL;
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (!client->wait_done && client->pid > 0) {
        dap_poll(client);
        if (client->wait_done) break;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed = (now.tv_sec - start.tv_sec) * 1000 +
                       (now.tv_nsec - start.tv_nsec) / 1000000;
        if (elapsed >= timeout_ms) break;
        usleep(5000);
    }
    if (!client->wait_done) return false;
    if (raw_response != NULL) {
        *raw_response = client->wait_raw;
        client->wait_raw = NULL;
    }
    if (success != NULL) *success = client->wait_ok;
    return true;
}

static void dap_escape_path(const char *path, char *out, size_t cap) {
    size_t pos = 0;
    for (const char *p = path; *p != '\0' && pos + 3 < cap; p++) {
        if (*p == '"' || *p == '\\') out[pos++] = '\\';
        out[pos++] = *p;
    }
    out[pos] = '\0';
}

void dap_sync_breakpoints(dap_client_t *client, const char *path) {
    if (!client->running) return;
    char escaped[DAP_PATH_CAP * 2];
    dap_escape_path(path, escaped, sizeof(escaped));
    char args[8192];
    size_t pos = 0;
    pos += (size_t)snprintf(args + pos, sizeof(args) - pos,
                            "{\"source\":{\"path\":\"%s\"},\"breakpoints\":[",
                            escaped);
    bool first = true;
    for (size_t i = 0; i < client->breakpoint_count; i++) {
        if (strcmp(client->breakpoints[i].path, path) != 0) continue;
        if (pos + 64 >= sizeof(args)) break;
        pos += (size_t)snprintf(args + pos, sizeof(args) - pos,
                                "%s{\"line\":%d}", first ? "" : ",",
                                client->breakpoints[i].line + 1);
        first = false;
    }
    snprintf(args + pos, sizeof(args) - pos, "]}");
    char *resp = NULL;
    bool ok = false;
    dap_request(client, "setBreakpoints", args, &resp, &ok, 1000);
    free(resp);
}

bool dap_toggle_breakpoint(dap_client_t *client, const char *path, int line) {
    for (size_t i = 0; i < client->breakpoint_count; i++) {
        if (strcmp(client->breakpoints[i].path, path) == 0 &&
            client->breakpoints[i].line == line) {
            memmove(&client->breakpoints[i], &client->breakpoints[i + 1],
                    (client->breakpoint_count - i - 1) *
                        sizeof(dap_breakpoint_t));
            client->breakpoint_count--;
            dap_sync_breakpoints(client, path);
            return false;
        }
    }
    if (client->breakpoint_count >= DAP_MAX_BREAKPOINTS) return false;
    dap_breakpoint_t *bp = &client->breakpoints[client->breakpoint_count++];
    snprintf(bp->path, sizeof(bp->path), "%s", path);
    bp->line = line;
    dap_sync_breakpoints(client, path);
    return true;
}
