#include "json.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct json_value {
    json_type_t type;
    union {
        bool boolean;
        double number;
        char *string;
        struct {
            json_value_t **items;
            size_t count;
        } array;
        struct {
            char **keys;
            json_value_t **values;
            size_t count;
        } object;
    } as;
};

typedef struct {
    const char *data;
    size_t len;
    size_t pos;
    int depth;
} parser_t;

static void skip_ws(parser_t *p) {
    while (p->pos < p->len &&
           (p->data[p->pos] == ' ' || p->data[p->pos] == '\t' ||
            p->data[p->pos] == '\n' || p->data[p->pos] == '\r')) {
        p->pos++;
    }
}

static json_value_t *parse_value(parser_t *p);

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool append_byte(char **buf, size_t *len, size_t *cap, char c) {
    if (*len + 1 >= *cap) {
        size_t next = *cap == 0 ? 32 : *cap * 2;
        char *grown = realloc(*buf, next);
        if (grown == NULL) {
            return false;
        }
        *buf = grown;
        *cap = next;
    }
    (*buf)[(*len)++] = c;
    return true;
}

static bool append_utf8(char **buf, size_t *len, size_t *cap,
                        unsigned int cp) {
    if (cp <= 0x7f) {
        return append_byte(buf, len, cap, (char)cp);
    }
    if (cp <= 0x7ff) {
        return append_byte(buf, len, cap, (char)(0xc0 | (cp >> 6))) &&
               append_byte(buf, len, cap, (char)(0x80 | (cp & 0x3f)));
    }
    if (cp <= 0xffff) {
        return append_byte(buf, len, cap, (char)(0xe0 | (cp >> 12))) &&
               append_byte(buf, len, cap, (char)(0x80 | ((cp >> 6) & 0x3f))) &&
               append_byte(buf, len, cap, (char)(0x80 | (cp & 0x3f)));
    }
    return append_byte(buf, len, cap, (char)(0xf0 | (cp >> 18))) &&
           append_byte(buf, len, cap, (char)(0x80 | ((cp >> 12) & 0x3f))) &&
           append_byte(buf, len, cap, (char)(0x80 | ((cp >> 6) & 0x3f))) &&
           append_byte(buf, len, cap, (char)(0x80 | (cp & 0x3f)));
}

static char *parse_string_raw(parser_t *p, size_t *out_len) {
    if (p->pos >= p->len || p->data[p->pos] != '"') {
        return NULL;
    }
    p->pos++;
    char *buf = NULL;
    size_t len = 0;
    size_t cap = 0;
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->data[p->pos++];
        if (c == '"') {
            if (!append_byte(&buf, &len, &cap, '\0')) {
                free(buf);
                return NULL;
            }
            if (out_len != NULL) {
                *out_len = len - 1;
            }
            return buf;
        }
        if (c < 0x20) {
            free(buf);
            return NULL;
        }
        if (c != '\\') {
            if (!append_byte(&buf, &len, &cap, (char)c)) {
                free(buf);
                return NULL;
            }
            continue;
        }
        if (p->pos >= p->len) {
            free(buf);
            return NULL;
        }
        char esc = p->data[p->pos++];
        switch (esc) {
            case '"': case '\\': case '/':
                if (!append_byte(&buf, &len, &cap, esc)) {
                    free(buf);
                    return NULL;
                }
                break;
            case 'b':
                if (!append_byte(&buf, &len, &cap, '\b')) { free(buf); return NULL; }
                break;
            case 'f':
                if (!append_byte(&buf, &len, &cap, '\f')) { free(buf); return NULL; }
                break;
            case 'n':
                if (!append_byte(&buf, &len, &cap, '\n')) { free(buf); return NULL; }
                break;
            case 'r':
                if (!append_byte(&buf, &len, &cap, '\r')) { free(buf); return NULL; }
                break;
            case 't':
                if (!append_byte(&buf, &len, &cap, '\t')) { free(buf); return NULL; }
                break;
            case 'u': {
                if (p->pos + 4 > p->len) {
                    free(buf);
                    return NULL;
                }
                unsigned int cp = 0;
                for (int i = 0; i < 4; i++) {
                    int hv = hex_value(p->data[p->pos++]);
                    if (hv < 0) {
                        free(buf);
                        return NULL;
                    }
                    cp = (cp << 4) | (unsigned int)hv;
                }
                if (cp >= 0xd800 && cp <= 0xdbff && p->pos + 6 <= p->len &&
                    p->data[p->pos] == '\\' && p->data[p->pos + 1] == 'u') {
                    p->pos += 2;
                    unsigned int low = 0;
                    for (int i = 0; i < 4; i++) {
                        int hv = hex_value(p->data[p->pos++]);
                        if (hv < 0) {
                            free(buf);
                            return NULL;
                        }
                        low = (low << 4) | (unsigned int)hv;
                    }
                    if (low >= 0xdc00 && low <= 0xdfff) {
                        cp = 0x10000 + ((cp - 0xd800) << 10) +
                             (low - 0xdc00);
                    }
                }
                if (!append_utf8(&buf, &len, &cap, cp)) {
                    free(buf);
                    return NULL;
                }
                break;
            }
            default:
                free(buf);
                return NULL;
        }
    }
    free(buf);
    return NULL;
}

static char *dup_str_local(const char *s) {
    if (s == NULL) return NULL;
    size_t len = strlen(s);
    char *out = malloc(len + 1);
    if (out != NULL) memcpy(out, s, len + 1);
    return out;
}

static json_value_t *json_new(json_type_t type) {
    json_value_t *value = calloc(1, sizeof(*value));
    if (value != NULL) {
        value->type = type;
    }
    return value;
}

static json_value_t *parse_array(parser_t *p) {
    p->pos++;
    json_value_t *array = json_new(JSON_ARRAY);
    if (array == NULL) {
        return NULL;
    }
    skip_ws(p);
    if (p->pos < p->len && p->data[p->pos] == ']') {
        p->pos++;
        return array;
    }
    for (;;) {
        skip_ws(p);
        json_value_t *item = parse_value(p);
        if (item == NULL) {
            json_free(array);
            return NULL;
        }
        size_t next = array->as.array.count + 1;
        json_value_t **items =
            realloc(array->as.array.items, next * sizeof(*items));
        if (items == NULL) {
            json_free(item);
            json_free(array);
            return NULL;
        }
        array->as.array.items = items;
        array->as.array.items[array->as.array.count++] = item;
        skip_ws(p);
        if (p->pos < p->len && p->data[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->data[p->pos] == ']') {
            p->pos++;
            return array;
        }
        json_free(array);
        return NULL;
    }
}

static json_value_t *parse_object(parser_t *p) {
    p->pos++;
    json_value_t *object = json_new(JSON_OBJECT);
    if (object == NULL) {
        return NULL;
    }
    skip_ws(p);
    if (p->pos < p->len && p->data[p->pos] == '}') {
        p->pos++;
        return object;
    }
    for (;;) {
        skip_ws(p);
        char *key = parse_string_raw(p, NULL);
        if (key == NULL) {
            json_free(object);
            return NULL;
        }
        skip_ws(p);
        if (p->pos >= p->len || p->data[p->pos] != ':') {
            free(key);
            json_free(object);
            return NULL;
        }
        p->pos++;
        skip_ws(p);
        json_value_t *value = parse_value(p);
        if (value == NULL) {
            free(key);
            json_free(object);
            return NULL;
        }
        size_t next = object->as.object.count + 1;
        char **keys = realloc(object->as.object.keys, next * sizeof(*keys));
        if (keys == NULL) {
            free(key);
            json_free(value);
            json_free(object);
            return NULL;
        }
        object->as.object.keys = keys;
        json_value_t **values =
            realloc(object->as.object.values, next * sizeof(*values));
        if (values == NULL) {
            free(key);
            json_free(value);
            json_free(object);
            return NULL;
        }
        object->as.object.values = values;
        object->as.object.keys[object->as.object.count] = key;
        object->as.object.values[object->as.object.count] = value;
        object->as.object.count++;
        skip_ws(p);
        if (p->pos < p->len && p->data[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->data[p->pos] == '}') {
            p->pos++;
            return object;
        }
        json_free(object);
        return NULL;
    }
}

static json_value_t *parse_number(parser_t *p) {
    size_t start = p->pos;
    if (p->pos < p->len && p->data[p->pos] == '-') {
        p->pos++;
    }
    if (p->pos >= p->len || !isdigit((unsigned char)p->data[p->pos])) {
        return NULL;
    }
    if (p->data[p->pos] == '0') {
        p->pos++;
    } else {
        while (p->pos < p->len &&
               isdigit((unsigned char)p->data[p->pos])) {
            p->pos++;
        }
    }
    if (p->pos < p->len && p->data[p->pos] == '.') {
        p->pos++;
        if (p->pos >= p->len || !isdigit((unsigned char)p->data[p->pos])) {
            return NULL;
        }
        while (p->pos < p->len &&
               isdigit((unsigned char)p->data[p->pos])) {
            p->pos++;
        }
    }
    if (p->pos < p->len &&
        (p->data[p->pos] == 'e' || p->data[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len &&
            (p->data[p->pos] == '+' || p->data[p->pos] == '-')) {
            p->pos++;
        }
        if (p->pos >= p->len || !isdigit((unsigned char)p->data[p->pos])) {
            return NULL;
        }
        while (p->pos < p->len &&
               isdigit((unsigned char)p->data[p->pos])) {
            p->pos++;
        }
    }
    char buf[64];
    size_t len = p->pos - start;
    if (len >= sizeof(buf)) {
        return NULL;
    }
    memcpy(buf, p->data + start, len);
    buf[len] = '\0';
    char *end = NULL;
    double number = strtod(buf, &end);
    if (end == buf || *end != '\0') {
        return NULL;
    }
    json_value_t *value = json_new(JSON_NUMBER);
    if (value != NULL) {
        value->as.number = number;
    }
    return value;
}

static bool match_literal(parser_t *p, const char *literal) {
    size_t len = strlen(literal);
    if (p->pos + len > p->len ||
        memcmp(p->data + p->pos, literal, len) != 0) {
        return false;
    }
    p->pos += len;
    return true;
}

static json_value_t *parse_value(parser_t *p) {
    if (p->depth++ > 200) {
        p->depth--;
        return NULL;
    }
    skip_ws(p);
    if (p->pos >= p->len) {
        p->depth--;
        return NULL;
    }
    json_value_t *value = NULL;
    char c = p->data[p->pos];
    if (c == '{') {
        value = parse_object(p);
    } else if (c == '[') {
        value = parse_array(p);
    } else if (c == '"') {
        char *str = parse_string_raw(p, NULL);
        if (str != NULL) {
            value = json_new(JSON_STRING);
            if (value != NULL) {
                value->as.string = str;
            } else {
                free(str);
            }
        }
    } else if (c == 't' && match_literal(p, "true")) {
        value = json_new(JSON_BOOL);
        if (value != NULL) value->as.boolean = true;
    } else if (c == 'f' && match_literal(p, "false")) {
        value = json_new(JSON_BOOL);
        if (value != NULL) value->as.boolean = false;
    } else if (c == 'n' && match_literal(p, "null")) {
        value = json_new(JSON_NULL);
    } else {
        value = parse_number(p);
    }
    p->depth--;
    return value;
}

json_value_t *json_parse(const char *data, size_t len) {
    if (data == NULL) {
        return NULL;
    }
    parser_t parser = { .data = data, .len = len };
    json_value_t *value = parse_value(&parser);
    if (value == NULL) {
        return NULL;
    }
    skip_ws(&parser);
    if (parser.pos != parser.len) {
        json_free(value);
        return NULL;
    }
    return value;
}


json_value_t *json_clone(const json_value_t *value) {
    if (value == NULL) {
        return NULL;
    }
    json_value_t *copy = json_new(value->type);
    if (copy == NULL) {
        return NULL;
    }
    switch (value->type) {
        case JSON_BOOL:
            copy->as.boolean = value->as.boolean;
            break;
        case JSON_NUMBER:
            copy->as.number = value->as.number;
            break;
        case JSON_STRING:
            copy->as.string = dup_str_local(value->as.string);
            if (copy->as.string == NULL) {
                free(copy);
                return NULL;
            }
            break;
        case JSON_ARRAY:
            copy->as.array.count = value->as.array.count;
            if (value->as.array.count > 0) {
                copy->as.array.items = calloc(value->as.array.count,
                                              sizeof(json_value_t *));
                if (copy->as.array.items == NULL) {
                    free(copy);
                    return NULL;
                }
                for (size_t i = 0; i < value->as.array.count; i++) {
                    copy->as.array.items[i] =
                        json_clone(value->as.array.items[i]);
                    if (copy->as.array.items[i] == NULL) {
                        json_free(copy);
                        return NULL;
                    }
                }
            }
            break;
        case JSON_OBJECT:
            copy->as.object.count = value->as.object.count;
            if (value->as.object.count > 0) {
                copy->as.object.keys = calloc(value->as.object.count,
                                              sizeof(char *));
                copy->as.object.values = calloc(value->as.object.count,
                                                sizeof(json_value_t *));
                if (copy->as.object.keys == NULL ||
                    copy->as.object.values == NULL) {
                    free(copy->as.object.keys);
                    free(copy->as.object.values);
                    free(copy);
                    return NULL;
                }
                for (size_t i = 0; i < value->as.object.count; i++) {
                    copy->as.object.keys[i] =
                        dup_str_local(value->as.object.keys[i]);
                    copy->as.object.values[i] =
                        json_clone(value->as.object.values[i]);
                    if (copy->as.object.keys[i] == NULL ||
                        copy->as.object.values[i] == NULL) {
                        json_free(copy);
                        return NULL;
                    }
                }
            }
            break;
        default:
            break;
    }
    return copy;
}

void json_free(json_value_t *value) {
    if (value == NULL) {
        return;
    }
    if (value->type == JSON_STRING) {
        free(value->as.string);
    } else if (value->type == JSON_ARRAY) {
        for (size_t i = 0; i < value->as.array.count; i++) {
            json_free(value->as.array.items[i]);
        }
        free(value->as.array.items);
    } else if (value->type == JSON_OBJECT) {
        for (size_t i = 0; i < value->as.object.count; i++) {
            free(value->as.object.keys[i]);
            json_free(value->as.object.values[i]);
        }
        free(value->as.object.keys);
        free(value->as.object.values);
    }
    free(value);
}

json_type_t json_type(const json_value_t *value) {
    return value != NULL ? value->type : JSON_NULL;
}

const json_value_t *json_object_get(const json_value_t *object,
                                    const char *key) {
    if (object == NULL || object->type != JSON_OBJECT || key == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < object->as.object.count; i++) {
        if (strcmp(object->as.object.keys[i], key) == 0) {
            return object->as.object.values[i];
        }
    }
    return NULL;
}

const json_value_t *json_array_get(const json_value_t *array, size_t index) {
    if (array == NULL || array->type != JSON_ARRAY ||
        index >= array->as.array.count) {
        return NULL;
    }
    return array->as.array.items[index];
}

size_t json_array_size(const json_value_t *array) {
    if (array == NULL || array->type != JSON_ARRAY) {
        return 0;
    }
    return array->as.array.count;
}

size_t json_object_size(const json_value_t *object) {
    if (object == NULL || object->type != JSON_OBJECT) {
        return 0;
    }
    return object->as.object.count;
}

const char *json_object_key(const json_value_t *object, size_t index) {
    if (object == NULL || object->type != JSON_OBJECT ||
        index >= object->as.object.count) {
        return NULL;
    }
    return object->as.object.keys[index];
}

const json_value_t *json_object_value(const json_value_t *object,
                                      size_t index) {
    if (object == NULL || object->type != JSON_OBJECT ||
        index >= object->as.object.count) {
        return NULL;
    }
    return object->as.object.values[index];
}

const char *json_string_value(const json_value_t *value) {
    if (value == NULL || value->type != JSON_STRING) {
        return NULL;
    }
    return value->as.string;
}

bool json_bool_value(const json_value_t *value) {
    return value != NULL && value->type == JSON_BOOL && value->as.boolean;
}

double json_number_value(const json_value_t *value) {
    return value != NULL && value->type == JSON_NUMBER ? value->as.number : 0.0;
}

int json_int_value(const json_value_t *value) {
    return value != NULL && value->type == JSON_NUMBER
        ? (int)value->as.number : 0;
}

const char *json_get_string(const json_value_t *object, const char *key,
                            const char *fallback) {
    const json_value_t *v = json_object_get(object, key);
    const char *s = json_string_value(v);
    return s != NULL ? s : fallback;
}

int json_get_int(const json_value_t *object, const char *key, int fallback) {
    const json_value_t *v = json_object_get(object, key);
    if (v != NULL && v->type == JSON_NUMBER) {
        return (int)v->as.number;
    }
    return fallback;
}

bool json_get_bool(const json_value_t *object, const char *key,
                   bool fallback) {
    const json_value_t *v = json_object_get(object, key);
    if (v != NULL && v->type == JSON_BOOL) {
        return v->as.boolean;
    }
    return fallback;
}

static bool jw_reserve(json_writer_t *writer, size_t extra) {
    if (writer->len + extra + 1 <= writer->cap) {
        return true;
    }
    size_t next = writer->cap == 0 ? 256 : writer->cap;
    while (next < writer->len + extra + 1) {
        next *= 2;
    }
    char *data = realloc(writer->data, next);
    if (data == NULL) {
        return false;
    }
    writer->data = data;
    writer->cap = next;
    return true;
}

static void jw_append(json_writer_t *writer, const char *data, size_t len) {
    if (jw_reserve(writer, len)) {
        memcpy(writer->data + writer->len, data, len);
        writer->len += len;
        writer->data[writer->len] = '\0';
    }
}

static void jw_putc(json_writer_t *writer, char c) {
    if (jw_reserve(writer, 1)) {
        writer->data[writer->len++] = c;
        writer->data[writer->len] = '\0';
    }
}

static void jw_escape_string(json_writer_t *writer, const char *value) {
    jw_putc(writer, '"');
    if (value != NULL) {
        for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
            switch (*p) {
                case '"': jw_append(writer, "\\\"", 2); break;
                case '\\': jw_append(writer, "\\\\", 2); break;
                case '\b': jw_append(writer, "\\b", 2); break;
                case '\f': jw_append(writer, "\\f", 2); break;
                case '\n': jw_append(writer, "\\n", 2); break;
                case '\r': jw_append(writer, "\\r", 2); break;
                case '\t': jw_append(writer, "\\t", 2); break;
                default:
                    if (*p < 0x20) {
                        char buf[8];
                        snprintf(buf, sizeof(buf), "\\u%04x", *p);
                        jw_append(writer, buf, 6);
                    } else {
                        jw_putc(writer, (char)*p);
                    }
                    break;
            }
        }
    }
    jw_putc(writer, '"');
}

static void jw_value_prefix(json_writer_t *writer) {
    if (writer->after_key) {
        writer->after_key = false;
        return;
    }
    if (writer->depth > 0) {
        int d = writer->depth - 1;
        if (!writer->first[d]) {
            jw_putc(writer, ',');
        }
        writer->first[d] = false;
    }
}

void json_writer_init(json_writer_t *writer) {
    memset(writer, 0, sizeof(*writer));
    writer->depth = 1;
    writer->container_object[0] = false;
    writer->first[0] = true;
}

void json_writer_free(json_writer_t *writer) {
    free(writer->data);
    memset(writer, 0, sizeof(*writer));
}

void json_writer_begin_object(json_writer_t *writer) {
    jw_value_prefix(writer);
    jw_putc(writer, '{');
    if (writer->depth < 64) {
        writer->container_object[writer->depth] = true;
        writer->first[writer->depth] = true;
        writer->depth++;
    }
}

void json_writer_end_object(json_writer_t *writer) {
    if (writer->depth > 0) {
        writer->depth--;
    }
    jw_putc(writer, '}');
}

void json_writer_begin_array(json_writer_t *writer) {
    jw_value_prefix(writer);
    jw_putc(writer, '[');
    if (writer->depth < 64) {
        writer->container_object[writer->depth] = false;
        writer->first[writer->depth] = true;
        writer->depth++;
    }
}

void json_writer_end_array(json_writer_t *writer) {
    if (writer->depth > 0) {
        writer->depth--;
    }
    jw_putc(writer, ']');
}

void json_writer_key(json_writer_t *writer, const char *key) {
    if (writer->depth > 0) {
        int d = writer->depth - 1;
        if (!writer->first[d]) {
            jw_putc(writer, ',');
        }
        writer->first[d] = false;
    }
    jw_escape_string(writer, key);
    jw_putc(writer, ':');
    writer->after_key = true;
}

void json_writer_string(json_writer_t *writer, const char *value) {
    jw_value_prefix(writer);
    jw_escape_string(writer, value);
}

void json_writer_int(json_writer_t *writer, long long value) {
    jw_value_prefix(writer);
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", value);
    jw_append(writer, buf, strlen(buf));
}

void json_writer_bool(json_writer_t *writer, bool value) {
    jw_value_prefix(writer);
    jw_append(writer, value ? "true" : "false", value ? 4 : 5);
}

void json_writer_null(json_writer_t *writer) {
    jw_value_prefix(writer);
    jw_append(writer, "null", 4);
}

void json_writer_raw(json_writer_t *writer, const char *json) {
    jw_value_prefix(writer);
    if (json != NULL) {
        jw_append(writer, json, strlen(json));
    } else {
        jw_append(writer, "null", 4);
    }
}
