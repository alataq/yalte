#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "plugin.h"
#include "editor.h"
#include "language.h"
#include "paths.h"

#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void api_set_message(void *host, bool error, const char *text) {
    editor_t *ed = host;
    editor_set_message(ed, error, "%s", text != NULL ? text : "");
}

static void api_insert_text(void *host, const char *text) {
    editor_t *ed = host;
    if (text != NULL) editor_lsp_insert_text(ed, text);
}

static const char *api_get_path(void *host) {
    editor_t *ed = host;
    if (ed->active < 0 || (size_t)ed->active >= ed->doc_count) return "";
    document_t *doc = &ed->docs[ed->active];
    return doc->path != NULL ? doc->path : "";
}

static const char *api_get_language(void *host) {
    editor_t *ed = host;
    if (ed->active < 0 || (size_t)ed->active >= ed->doc_count) return "";
    document_t *doc = &ed->docs[ed->active];
    return language_lsp_id(doc->language);
}

static bool api_register_command(void *host, const char *name,
                                 plugin_command_fn fn, void *user) {
    editor_t *ed = host;
    plugin_manager_t *mgr = &ed->plugins;
    if (name == NULL || fn == NULL || mgr->command_count >= PLUGIN_MAX_COMMANDS) {
        return false;
    }
    plugin_command_t *cmd = &mgr->commands[mgr->command_count++];
    snprintf(cmd->name, sizeof(cmd->name), "%s", name);
    cmd->fn = fn;
    cmd->user = user;
    return true;
}

void plugin_manager_init(plugin_manager_t *mgr, void *editor) {
    memset(mgr, 0, sizeof(*mgr));
    mgr->editor = editor;
}

typedef bool (*plugin_init_fn)(const yalte_plugin_api_t *api);
typedef const char *(*plugin_name_fn)(void);

static void load_dir(plugin_manager_t *mgr, const char *dir) {
    DIR *handle = opendir(dir);
    if (handle == NULL) return;
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
        size_t len = strlen(entry->d_name);
        if (len < 4 || strcmp(entry->d_name + len - 3, ".so") != 0) continue;
        if (mgr->handle_count >= PLUGIN_MAX_HANDLES) break;
        char path[2048];
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (lib == NULL) continue;
        plugin_init_fn init = (plugin_init_fn)dlsym(lib, "yalte_plugin_init");
        if (init == NULL) {
            dlclose(lib);
            continue;
        }
        yalte_plugin_api_t *api_ptr = (yalte_plugin_api_t *)&mgr->api_storage;
        yalte_plugin_api_t api = {
            .version = 1,
            .host = mgr->editor,
            .set_message = api_set_message,
            .insert_text = api_insert_text,
            .get_path = api_get_path,
            .get_language = api_get_language,
            .register_command = api_register_command,
        };
        *api_ptr = api;
        if (init(api_ptr)) {
            mgr->handles[mgr->handle_count++] = lib;
        } else {
            dlclose(lib);
        }
    }
    closedir(handle);
}

void plugin_manager_load(plugin_manager_t *mgr) {
    if (mgr == NULL) return;
    yalte_paths_t paths;
    paths_init(&paths);
    char dir[1024];
    if (paths_join(dir, sizeof(dir), paths.project_dir, "extensions")) {
        load_dir(mgr, dir);
    }
    if (paths_join(dir, sizeof(dir), paths.user_dir, "extensions")) {
        load_dir(mgr, dir);
    }
}

void plugin_manager_free(plugin_manager_t *mgr) {
    if (mgr == NULL) return;
    for (size_t i = 0; i < mgr->handle_count; i++) {
        if (mgr->handles[i] != NULL) dlclose(mgr->handles[i]);
    }
    mgr->handle_count = 0;
    mgr->command_count = 0;
}

bool plugin_manager_execute(plugin_manager_t *mgr, const char *name,
                            const char *arg) {
    if (mgr == NULL || name == NULL) return false;
    for (size_t i = 0; i < mgr->command_count; i++) {
        if (strcmp(mgr->commands[i].name, name) == 0) {
            mgr->commands[i].fn(mgr->commands[i].user, arg != NULL ? arg : "");
            return true;
        }
    }
    return false;
}
