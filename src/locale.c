#define _POSIX_C_SOURCE 200809L

#include "locale.h"
#include "paths.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOCALE_MAX_ENTRIES 512
#define LOCALE_KEY_CAP 96
#define LOCALE_VAL_CAP 256

typedef struct {
    char key[LOCALE_KEY_CAP];
    char value[LOCALE_VAL_CAP];
} locale_entry_t;

static locale_entry_t entries[LOCALE_MAX_ENTRIES];
static int entry_count = 0;
static char current_locale[32] = "en";
static char thousands_sep[8] = ",";
static char decimal_sep[8] = ".";

static void trim_in_place(char *s) {
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

static void unescape_value(char *s) {
    char *out = s;
    for (char *p = s; *p; p++) {
        if (*p == '\\' && p[1] == 'n') {
            *out++ = '\n';
            p++;
        } else if (*p == '\\' && p[1] == 't') {
            *out++ = '\t';
            p++;
        } else {
            *out++ = *p;
        }
    }
    *out = '\0';
}

static bool load_locale_file(const char *path) {
    FILE *file = fopen(path, "r");
    if (file == NULL) return false;
    char line[512];
    while (fgets(line, sizeof(line), file) != NULL) {
        char *comment = strpbrk(line, "#;");
        if (comment != NULL) *comment = '\0';
        char *eq = strchr(line, '=');
        if (eq == NULL) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        trim_in_place(key);
        trim_in_place(val);
        if (*key == '\0' || *val == '\0') continue;
        int slot = -1;
        for (int i = 0; i < entry_count; i++) {
            if (strcmp(entries[i].key, key) == 0) { slot = i; break; }
        }
        if (slot < 0) {
            if (entry_count >= LOCALE_MAX_ENTRIES) continue;
            slot = entry_count++;
        }
        snprintf(entries[slot].key, sizeof(entries[slot].key), "%s", key);
        unescape_value(val);
        snprintf(entries[slot].value, sizeof(entries[slot].value), "%s", val);
        if (strcmp(key, "number.thousands_sep") == 0) {
            snprintf(thousands_sep, sizeof(thousands_sep), "%s", val);
        } else if (strcmp(key, "number.decimal_sep") == 0) {
            snprintf(decimal_sep, sizeof(decimal_sep), "%s", val);
        }
    }
    fclose(file);
    return true;
}

static void derive_language(const char *source, char *out, size_t cap) {
    const char *lang = "en";
    if (source != NULL && *source != '\0' && strcmp(source, "auto") != 0) {
        lang = source;
    } else {
        const char *env = getenv("LC_ALL");
        if (env == NULL || *env == '\0') env = getenv("LC_MESSAGES");
        if (env == NULL || *env == '\0') env = getenv("LANG");
        if (env != NULL && *env != '\0') lang = env;
    }
    size_t n = 0;
    while (lang[n] != '\0' && lang[n] != '_' && lang[n] != '-' &&
           lang[n] != '.' && n + 1 < cap) {
        out[n] = (char)tolower((unsigned char)lang[n]);
        n++;
    }
    out[n] = '\0';
    if (n == 0 || strcmp(out, "c") == 0 || strcmp(out, "posix") == 0) {
        snprintf(out, cap, "en");
    }
}

void locale_set(const char *lang) {
    entry_count = 0;
    snprintf(thousands_sep, sizeof(thousands_sep), ",");
    snprintf(decimal_sep, sizeof(decimal_sep), ".");
    derive_language(lang, current_locale, sizeof(current_locale));
    if (strcmp(current_locale, "en") == 0) return;
    yalte_paths_t paths;
    paths_init(&paths);
    char name[64];
    snprintf(name, sizeof(name), "%s.locale", current_locale);
    char path[1024];
    if (!paths_find_resource(&paths, "locales", name, path, sizeof(path))) {
        snprintf(name, sizeof(name), "%s.ini", current_locale);
        if (!paths_find_resource(&paths, "locales", name, path, sizeof(path))) {
            return;
        }
    }
    load_locale_file(path);
}

const char *locale_current(void) {
    return current_locale;
}

const char *locale_tr(const char *key, const char *fallback) {
    if (key == NULL) return fallback != NULL ? fallback : "";
    for (int i = 0; i < entry_count; i++) {
        if (strcmp(entries[i].key, key) == 0) return entries[i].value;
    }
    return fallback != NULL ? fallback : "";
}

void locale_format_int(long value, char *out, size_t cap) {
    if (out == NULL || cap == 0) return;
    char digits[32];
    snprintf(digits, sizeof(digits), "%ld", value < 0 ? -value : value);
    size_t dlen = strlen(digits);
    size_t pos = 0;
    if (value < 0 && pos + 1 < cap) out[pos++] = '-';
    size_t sep_len = strlen(thousands_sep);
    for (size_t i = 0; i < dlen && pos + 1 < cap; i++) {
        if (i > 0 && (dlen - i) % 3 == 0 && sep_len > 0) {
            size_t copy = sep_len;
            if (pos + copy + 1 >= cap) copy = cap - pos - 1;
            memcpy(out + pos, thousands_sep, copy);
            pos += copy;
        }
        if (pos + 1 < cap) out[pos++] = digits[i];
    }
    out[pos] = '\0';
}
