#ifndef YALTE_PLUGIN_H
#define YALTE_PLUGIN_H

#include <stdbool.h>
#include <stddef.h>

#define PLUGIN_MAX_HANDLES 32
#define PLUGIN_MAX_COMMANDS 64

typedef void (*plugin_command_fn)(void *user, const char *arg);

typedef struct {
    char name[64];
    plugin_command_fn fn;
    void *user;
} plugin_command_t;

typedef struct {
    void *editor;
    void *handles[PLUGIN_MAX_HANDLES];
    size_t handle_count;
    plugin_command_t commands[PLUGIN_MAX_COMMANDS];
    size_t command_count;
    struct { int version; void *host; void *set_message; void *insert_text;
             void *get_path; void *get_language; void *register_command; } api_storage;
} plugin_manager_t;

typedef struct {
    int version;
    void *host;
    void (*set_message)(void *host, bool error, const char *text);
    void (*insert_text)(void *host, const char *text);
    const char *(*get_path)(void *host);
    const char *(*get_language)(void *host);
    bool (*register_command)(void *host, const char *name,
                             plugin_command_fn fn, void *user);
} yalte_plugin_api_t;

void plugin_manager_init(plugin_manager_t *mgr, void *editor);
void plugin_manager_load(plugin_manager_t *mgr);
void plugin_manager_free(plugin_manager_t *mgr);
bool plugin_manager_execute(plugin_manager_t *mgr, const char *name,
                            const char *arg);

#endif
