/* json_mini.c — a compact recursive-descent JSON parser and writer. */
#include "json_mini.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Parser {
    const char *text;
    size_t pos;
    char *error;
} Parser;

static JsonValue *parse_value(Parser *p);

static void parser_error(Parser *p, const char *message) {
    if (p->error == NULL) {
        char buffer[128];
        snprintf(buffer, sizeof(buffer), "%s at offset %lu", message, (unsigned long)p->pos);
        p->error = strdup(buffer);
    }
}

static void skip_space(Parser *p) {
    while (p->text[p->pos] != '\0' && isspace((unsigned char)p->text[p->pos]))
        p->pos++;
}

static JsonValue *value_new(JsonType type) {
    JsonValue *value = (JsonValue *)calloc(1, sizeof(JsonValue));
    if (value != NULL)
        value->type = type;
    return value;
}

static char *parse_string_raw(Parser *p) {
    size_t capacity = 32;
    size_t length = 0;
    char *buffer = (char *)malloc(capacity);
    if (buffer == NULL) {
        parser_error(p, "out of memory");
        return NULL;
    }
    if (p->text[p->pos] != '"') {
        parser_error(p, "expected string");
        free(buffer);
        return NULL;
    }
    p->pos++;
    while (p->text[p->pos] != '\0' && p->text[p->pos] != '"') {
        char ch = p->text[p->pos++];
        if (ch == '\\') {
            char esc = p->text[p->pos++];
            if (esc == '\0') {
                parser_error(p, "unterminated escape");
                free(buffer);
                return NULL;
            }
            if (esc == 'n')
                ch = '\n';
            else if (esc == 't')
                ch = '\t';
            else if (esc == 'r')
                ch = '\r';
            else if (esc == '"' || esc == '\\' || esc == '/')
                ch = esc;
            else {
                parser_error(p, "unknown escape");
                free(buffer);
                return NULL;
            }
        }
        if (length + 2 > capacity) {
            char *grown;
            capacity *= 2;
            grown = (char *)realloc(buffer, capacity);
            if (grown == NULL) {
                parser_error(p, "out of memory");
                free(buffer);
                return NULL;
            }
            buffer = grown;
        }
        buffer[length++] = ch;
    }
    if (p->text[p->pos] != '"') {
        parser_error(p, "unterminated string");
        free(buffer);
        return NULL;
    }
    p->pos++;
    buffer[length] = '\0';
    return buffer;
}

static JsonValue *parse_number(Parser *p) {
    const char *start = p->text + p->pos;
    char *end = NULL;
    double number;
    JsonValue *value;
    number = strtod(start, &end);
    if (end == start) {
        parser_error(p, "invalid number");
        return NULL;
    }
    p->pos = (size_t)(end - p->text);
    value = value_new(JSON_NUMBER);
    if (value != NULL)
        value->as.number = number;
    return value;
}

static int parse_literal(Parser *p, const char *word) {
    size_t n = strlen(word);
    if (strncmp(p->text + p->pos, word, n) == 0) {
        p->pos += n;
        return 1;
    }
    return 0;
}

static JsonValue *parse_array(Parser *p) {
    JsonValue *array = value_new(JSON_ARRAY);
    if (array == NULL)
        return NULL;
    p->pos++;
    skip_space(p);
    if (p->text[p->pos] == ']') {
        p->pos++;
        return array;
    }
    for (;;) {
        JsonValue *item = parse_value(p);
        if (item == NULL) {
            json_free(array);
            return NULL;
        }
        if (array->as.array.count == array->as.array.capacity) {
            size_t next = array->as.array.capacity == 0 ? 4 : array->as.array.capacity * 2;
            JsonValue **grown = (JsonValue **)realloc(array->as.array.items, next * sizeof(JsonValue *));
            if (grown == NULL) {
                json_free(item);
                json_free(array);
                parser_error(p, "out of memory");
                return NULL;
            }
            array->as.array.items = grown;
            array->as.array.capacity = next;
        }
        array->as.array.items[array->as.array.count++] = item;
        skip_space(p);
        if (p->text[p->pos] == ',') {
            p->pos++;
            skip_space(p);
            continue;
        }
        if (p->text[p->pos] == ']') {
            p->pos++;
            return array;
        }
        parser_error(p, "expected ',' or ']'");
        json_free(array);
        return NULL;
    }
}

static JsonValue *parse_object(Parser *p) {
    JsonValue *object = value_new(JSON_OBJECT);
    if (object == NULL)
        return NULL;
    p->pos++;
    skip_space(p);
    if (p->text[p->pos] == '}') {
        p->pos++;
        return object;
    }
    for (;;) {
        char *key;
        JsonValue *item;
        skip_space(p);
        key = parse_string_raw(p);
        if (key == NULL) {
            json_free(object);
            return NULL;
        }
        skip_space(p);
        if (p->text[p->pos] != ':') {
            parser_error(p, "expected ':'");
            free(key);
            json_free(object);
            return NULL;
        }
        p->pos++;
        item = parse_value(p);
        if (item == NULL) {
            free(key);
            json_free(object);
            return NULL;
        }
        if (object->as.object.count == object->as.object.capacity) {
            size_t next = object->as.object.capacity == 0 ? 4 : object->as.object.capacity * 2;
            JsonMember *grown = (JsonMember *)realloc(object->as.object.members, next * sizeof(JsonMember));
            if (grown == NULL) {
                parser_error(p, "out of memory");
                free(key);
                json_free(item);
                json_free(object);
                return NULL;
            }
            object->as.object.members = grown;
            object->as.object.capacity = next;
        }
        {
            size_t idx = object->as.object.count++;
            object->as.object.members[idx].key = key;
            object->as.object.members[idx].value = item;
        }
        skip_space(p);
        if (p->text[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->text[p->pos] == '}') {
            p->pos++;
            return object;
        }
        parser_error(p, "expected ',' or '}'");
        json_free(object);
        return NULL;
    }
}

static JsonValue *parse_value(Parser *p) {
    JsonValue *value;
    skip_space(p);
    switch (p->text[p->pos]) {
    case '{':
        return parse_object(p);
    case '[':
        return parse_array(p);
    case '"': {
        char *string = parse_string_raw(p);
        if (string == NULL)
            return NULL;
        value = value_new(JSON_STRING);
        if (value == NULL) {
            free(string);
            return NULL;
        }
        value->as.string = string;
        return value;
    }
    case 't':
        if (parse_literal(p, "true")) {
            value = value_new(JSON_BOOL);
            if (value != NULL)
                value->as.boolean = 1;
            return value;
        }
        break;
    case 'f':
        if (parse_literal(p, "false")) {
            value = value_new(JSON_BOOL);
            if (value != NULL)
                value->as.boolean = 0;
            return value;
        }
        break;
    case 'n':
        if (parse_literal(p, "null"))
            return value_new(JSON_NULL);
        break;
    default:
        break;
    }
    if (p->text[p->pos] == '-' || isdigit((unsigned char)p->text[p->pos]))
        return parse_number(p);
    parser_error(p, "unexpected token");
    return NULL;
}

JsonValue *json_parse(const char *text, char **error) {
    Parser parser;
    JsonValue *value;
    parser.text = text;
    parser.pos = 0;
    parser.error = NULL;
    value = parse_value(&parser);
    if (value != NULL) {
        skip_space(&parser);
        if (parser.text[parser.pos] != '\0') {
            parser_error(&parser, "trailing input");
            json_free(value);
            value = NULL;
        }
    }
    if (value == NULL && error != NULL)
        *error = parser.error != NULL ? parser.error : strdup("parse error");
    else if (error != NULL)
        *error = NULL;
    return value;
}

void json_free(JsonValue *value) {
    size_t i;
    if (value == NULL)
        return;
    if (value->type == JSON_STRING) {
        free(value->as.string);
    } else if (value->type == JSON_ARRAY) {
        for (i = 0; i < value->as.array.count; i++)
            json_free(value->as.array.items[i]);
        free(value->as.array.items);
    } else if (value->type == JSON_OBJECT) {
        for (i = 0; i < value->as.object.count; i++) {
            free(value->as.object.members[i].key);
            json_free(value->as.object.members[i].value);
        }
        free(value->as.object.members);
    }
    free(value);
}

JsonValue *json_object_get(const JsonValue *object, const char *key) {
    size_t i;
    if (object == NULL || object->type != JSON_OBJECT)
        return NULL;
    for (i = 0; i < object->as.object.count; i++) {
        if (strcmp(object->as.object.members[i].key, key) == 0)
            return object->as.object.members[i].value;
    }
    return NULL;
}

const char *json_type_name(JsonType type) {
    switch (type) {
    case JSON_NULL:
        return "null";
    case JSON_BOOL:
        return "bool";
    case JSON_NUMBER:
        return "number";
    case JSON_STRING:
        return "string";
    case JSON_ARRAY:
        return "array";
    case JSON_OBJECT:
        return "object";
    }
    return "unknown";
}

typedef struct Writer {
    char *out;
    size_t size;
    size_t pos;
} Writer;

static void writer_put(Writer *w, const char *text) {
    while (*text != '\0' && w->pos + 1 < w->size)
        w->out[w->pos++] = *text++;
    if (w->size > 0)
        w->out[w->pos] = '\0';
}

static void writer_printf_number(Writer *w, double value) {
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "%.6g", value);
    writer_put(w, buffer);
}

static void write_value(Writer *w, const JsonValue *value) {
    size_t i;
    if (value == NULL) {
        writer_put(w, "null");
        return;
    }
    switch (value->type) {
    case JSON_NULL:
        writer_put(w, "null");
        break;
    case JSON_BOOL:
        writer_put(w, value->as.boolean ? "true" : "false");
        break;
    case JSON_NUMBER:
        writer_printf_number(w, value->as.number);
        break;
    case JSON_STRING:
        writer_put(w, "\"");
        writer_put(w, value->as.string);
        writer_put(w, "\"");
        break;
    case JSON_ARRAY:
        writer_put(w, "[");
        for (i = 0; i < value->as.array.count; i++) {
            if (i > 0)
                writer_put(w, ",");
            write_value(w, value->as.array.items[i]);
        }
        writer_put(w, "]");
        break;
    case JSON_OBJECT:
        writer_put(w, "{");
        for (i = 0; i < value->as.object.count; i++) {
            if (i > 0)
                writer_put(w, ",");
            writer_put(w, "\"");
            writer_put(w, value->as.object.members[i].key);
            writer_put(w, "\":");
            write_value(w, value->as.object.members[i].value);
        }
        writer_put(w, "}");
        break;
    }
}

int json_write(const JsonValue *value, char *out, size_t out_size) {
    Writer writer;
    writer.out = out;
    writer.size = out_size;
    writer.pos = 0;
    write_value(&writer, value);
    return (int)writer.pos;
}

int main(void) {
    const char *text = "{\"name\":\"ccplus\",\"version\":1.5,\"tags\":[\"c11\",\"frontend\"],\"ok\":true}";
    char *error = NULL;
    char output[256];
    JsonValue *doc = json_parse(text, &error);
    if (doc == NULL) {
        printf("parse error: %s\n", error != NULL ? error : "?");
        return 1;
    }
    json_write(doc, output, sizeof(output));
    printf("%s\n", output);
    printf("name=%s tags=%lu type=%s\n", json_object_get(doc, "name")->as.string,
           (unsigned long)json_object_get(doc, "tags")->as.array.count,
           json_type_name(json_object_get(doc, "ok")->type));
    json_free(doc);
    return 0;
}
