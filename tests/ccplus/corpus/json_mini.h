/* json_mini.h — a tiny JSON document model used by the ccplus corpus. */
#ifndef JSON_MINI_H
#define JSON_MINI_H

#include <stddef.h>

typedef enum JsonType {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} JsonType;

typedef struct JsonValue JsonValue;

typedef struct JsonMember {
    char *key;
    JsonValue *value;
} JsonMember;

struct JsonValue {
    JsonType type;
    union {
        int boolean;
        double number;
        char *string;
        struct {
            JsonValue **items;
            size_t count;
            size_t capacity;
        } array;
        struct {
            JsonMember *members;
            size_t count;
            size_t capacity;
        } object;
    } as;
};

JsonValue *json_parse(const char *text, char **error);
void json_free(JsonValue *value);
JsonValue *json_object_get(const JsonValue *object, const char *key);
const char *json_type_name(JsonType type);
int json_write(const JsonValue *value, char *out, size_t out_size);

#endif
