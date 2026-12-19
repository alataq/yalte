#define _POSIX_C_SOURCE 200809L

#include "document.h"
#include "syntax.h"
#include "wrap.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static bool parent_dir_exists(const char *path) {
    const char *slash = strrchr(path, '/');
    if (slash == NULL) {
        return true;
    }
    size_t len = (size_t)(slash - path);
    if (len == 0) {
        return true; /* "/" */
    }
    char *dir = malloc(len + 1);
    if (dir == NULL) {
        return false;
    }
    memcpy(dir, path, len);
    dir[len] = '\0';
    struct stat st;
    bool ok = (stat(dir, &st) == 0 && S_ISDIR(st.st_mode));
    free(dir);
    return ok;
}

void document_init(document_t *doc) {
    memset(doc, 0, sizeof(*doc));
    buffer_init(&doc->buf);
    undo_init(&doc->undo);
    highlight_layer_init(&doc->highlights);
    highlight_layer_init(&doc->syntax);
    doc->syntax_enabled = true;
    doc->highlights_dirty = true;
    doc->syntax_dirty_line = 0;
}

bool document_open(document_t *doc, const char *path, bool *created_out) {
    document_init(doc);

    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        errno = EISDIR;
        return false;
    }

    doc->path = strdup(path);
    if (doc->path == NULL) {
        return false;
    }

    bool created = false;
    bool read_only = false;
    FILE *file = fopen(path, "r+");
    if (file == NULL && errno == ENOENT) {
        if (!parent_dir_exists(path)) {
            free(doc->path);
            doc->path = NULL;
            errno = ENOENT;
            return false;
        }
        if (!buffer_new_blank(&doc->buf)) {
            free(doc->path);
            doc->path = NULL;
            return false;
        }
        created = true;
    } else if (file == NULL &&
               (errno == EACCES || errno == EROFS || errno == EPERM)) {
        file = fopen(path, "r");
        if (file == NULL) {
            free(doc->path);
            doc->path = NULL;
            return false;
        }
        read_only = true;
    } else if (file == NULL) {
        free(doc->path);
        doc->path = NULL;
        return false;
    }

    if (file != NULL && !buffer_load_from_file(&doc->buf, file)) {
        fclose(file);
        free(doc->path);
        doc->path = NULL;
        buffer_free(&doc->buf);
        return false;
    }

    doc->file = file;
    doc->created = created;
    doc->read_only = read_only;
    if (created_out != NULL) {
        *created_out = created;
    }
    document_refresh_language(doc);
    return true;
}

void document_init_untitled(document_t *doc, const char *name) {
    document_init(doc);
    snprintf(doc->untitled, sizeof(doc->untitled), "%s", name);
    buffer_new_blank(&doc->buf);
    doc->created = true;
}

bool document_write(document_t *doc) {
    if (doc == NULL || doc->path == NULL || doc->read_only) {
        return false;
    }
    if (doc->file == NULL) {
        doc->file = fopen(doc->path, "w+");
        if (doc->file == NULL) {
            return false;
        }
    }
    if (!buffer_write_to_file(&doc->buf, doc->file)) {
        return false;
    }
    undo_mark_saved(&doc->undo);
    doc->buf.dirty = false;
    doc->created = false;
    return true;
}

bool document_force_write(document_t *doc) {
    if (doc == NULL || doc->path == NULL) {
        return false;
    }
    if (doc->file != NULL) {
        fclose(doc->file);
        doc->file = NULL;
    }
    FILE *file = fopen(doc->path, "w+");
    if (file == NULL) {
        return false;
    }
    if (!buffer_write_to_file(&doc->buf, file)) {
        fclose(file);
        return false;
    }
    doc->file = file;
    doc->read_only = false;
    undo_mark_saved(&doc->undo);
    doc->buf.dirty = false;
    doc->created = false;
    return true;
}

void document_free(document_t *doc) {
    if (doc == NULL) {
        return;
    }
    if (doc->file != NULL) {
        fclose(doc->file);
    }
    free(doc->path);
    undo_free(&doc->undo);
    syntax_free_cache(doc);
    wrap_cache_free(doc);
    highlight_layer_free(&doc->highlights);
    highlight_layer_free(&doc->syntax);
    buffer_free(&doc->buf);
    free(doc->fold_ranges);
    memset(doc, 0, sizeof(*doc));
}

const char *document_title(const document_t *doc) {
    if (doc->path == NULL) {
        return doc->untitled;
    }
    const char *slash = strrchr(doc->path, '/');
    return slash != NULL ? slash + 1 : doc->path;
}

const char *document_path_text(const document_t *doc) {
    if (doc->path != NULL) {
        return doc->path;
    }
    return doc->untitled;
}

bool document_is_dirty(const document_t *doc) {
    return undo_is_dirty(&doc->undo);
}

void document_mark_saved(document_t *doc) {
    undo_mark_saved(&doc->undo);
    doc->buf.dirty = false;
}

void document_refresh_language(document_t *doc) {
    if (doc == NULL) {
        return;
    }
    const char *first = doc->buf.head != NULL ? doc->buf.head->text : NULL;
    doc->language = language_detect(doc->path, first);
    doc->highlights_dirty = true;
    doc->syntax_dirty_line = 0;
    wrap_invalidate(doc);
}

void document_mark_syntax_dirty(document_t *doc, int line) {
    if (doc == NULL) {
        return;
    }
    size_t from = line > 0 ? (size_t)line : 0;
    if (from < doc->syntax_dirty_line) {
        doc->syntax_dirty_line = from;
    }
    wrap_invalidate(doc);
}
