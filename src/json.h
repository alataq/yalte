#ifndef YALTE_JSON_H
#define YALTE_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT,
} json_type_t;

typedef struct json_value json_value_t;

json_value_t *json_parse(const char *data, size_t len);
json_value_t *json_clone(const json_value_t *value);
void json_free(json_value_t *value);
json_type_t json_type(const json_value_t *value);
const json_value_t *json_object_get(const json_value_t *object,
                                    const char *key);
const json_value_t *json_array_get(const json_value_t *array, size_t index);
size_t json_array_size(const json_value_t *array);
size_t json_object_size(const json_value_t *object);
const char *json_object_key(const json_value_t *object, size_t index);
const json_value_t *json_object_value(const json_value_t *object,
                                      size_t index);
const char *json_string_value(const json_value_t *value);
bool json_bool_value(const json_value_t *value);
double json_number_value(const json_value_t *value);
int json_int_value(const json_value_t *value);
const char *json_get_string(const json_value_t *object, const char *key,
                            const char *fallback);
int json_get_int(const json_value_t *object, const char *key, int fallback);
bool json_get_bool(const json_value_t *object, const char *key,
                   bool fallback);

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int depth;
    bool container_object[64];
    bool first[64];
    bool after_key;
} json_writer_t;

void json_writer_init(json_writer_t *writer);
void json_writer_free(json_writer_t *writer);
void json_writer_begin_object(json_writer_t *writer);
void json_writer_end_object(json_writer_t *writer);
void json_writer_begin_array(json_writer_t *writer);
void json_writer_end_array(json_writer_t *writer);
void json_writer_key(json_writer_t *writer, const char *key);
void json_writer_string(json_writer_t *writer, const char *value);
void json_writer_int(json_writer_t *writer, long long value);
void json_writer_bool(json_writer_t *writer, bool value);
void json_writer_null(json_writer_t *writer);
void json_writer_raw(json_writer_t *writer, const char *json);

#endif
