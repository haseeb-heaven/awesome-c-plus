/* hashtable.h — a string-keyed open-addressing map. */
#ifndef HASHTABLE_H
#define HASHTABLE_H

#include <stddef.h>

typedef struct Entry {
    char *key;
    int value;
    int used;
} Entry;

typedef struct Map {
    Entry *entries;
    size_t capacity;
    size_t count;
} Map;

void map_init(Map *map, size_t initial_capacity);
void map_free(Map *map);
int map_put(Map *map, const char *key, int value);
int map_get(const Map *map, const char *key, int *out_value);
int map_remove(Map *map, const char *key);
size_t map_hash(const char *key);

#endif
