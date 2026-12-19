#ifndef YALTE_DAP_H
#define YALTE_DAP_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#define DAP_MAX_BREAKPOINTS 128
#define DAP_PATH_CAP 1024

typedef struct {
    char path[DAP_PATH_CAP];
    int line; /* 0-based */
} dap_breakpoint_t;

typedef struct dap_client {
    int fd;
    pid_t pid;
    int next_seq;
    int wait_seq;
    bool wait_done;
    bool wait_ok;
    char *wait_raw;
    bool running;
    bool stopped;
    int stop_thread;
    char *inbuf;
    size_t inlen;
    size_t incap;
    void *ctx;
    void (*on_output)(void *ctx, const char *text);
    void (*on_stopped)(void *ctx, const char *reason, int thread_id);
    void (*on_terminated)(void *ctx);
    dap_breakpoint_t breakpoints[DAP_MAX_BREAKPOINTS];
    size_t breakpoint_count;
} dap_client_t;

void dap_init(dap_client_t *client);
void dap_free(dap_client_t *client);
bool dap_start(dap_client_t *client, const char *command, void *ctx,
               void (*on_output)(void *, const char *),
               void (*on_stopped)(void *, const char *, int),
               void (*on_terminated)(void *));
void dap_poll(dap_client_t *client);
bool dap_request(dap_client_t *client, const char *command,
                 const char *args_json, char **raw_response,
                 bool *success, int timeout_ms);
void dap_stop(dap_client_t *client);
bool dap_toggle_breakpoint(dap_client_t *client, const char *path, int line);
void dap_sync_breakpoints(dap_client_t *client, const char *path);

#endif
