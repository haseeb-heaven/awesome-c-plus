/* hashtable.c — string-keyed open-addressing hash map with linear probing. */
#include "hashtable.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

size_t map_hash(const char *key) {
    size_t hash = 1469598103934665603UL;
    const unsigned char *p = (const unsigned char *)key;
    while (*p != 0) {
        hash ^= (size_t)*p++;
        hash *= 1099511628211UL;
    }
    return hash;
}

void map_init(Map *map, size_t initial_capacity) {
    size_t cap = 8;
    while (cap < initial_capacity)
        cap *= 2;
    map->entries = (Entry *)calloc(cap, sizeof(Entry));
    map->capacity = cap;
    map->count = 0;
}

void map_free(Map *map) {
    size_t i;
    if (map->entries == NULL)
        return;
    for (i = 0; i < map->capacity; i++) {
        if (map->entries[i].used && map->entries[i].key != NULL)
            free(map->entries[i].key);
    }
    free(map->entries);
    map->entries = NULL;
    map->capacity = 0;
    map->count = 0;
}

static int map_insert_raw(Entry *entries, size_t capacity, const char *key, int value) {
    size_t mask = capacity - 1;
    size_t slot = map_hash(key) & mask;
    size_t probes = 0;
    while (probes < capacity) {
        Entry *entry = &entries[slot];
        if (!entry->used) {
            entry->key = strdup(key);
            if (entry->key == NULL)
                return -1;
            entry->value = value;
            entry->used = 1;
            return 1;
        }
        if (strcmp(entry->key, key) == 0) {
            entry->value = value;
            return 0;
        }
        slot = (slot + 1) & mask;
        probes++;
    }
    return -1;
}

static int map_grow(Map *map) {
    size_t next_capacity = map->capacity * 2;
    Entry *next_entries = (Entry *)calloc(next_capacity, sizeof(Entry));
    size_t i;
    if (next_entries == NULL)
        return -1;
    for (i = 0; i < map->capacity; i++) {
        Entry *entry = &map->entries[i];
        if (!entry->used)
            continue;
        if (map_insert_raw(next_entries, next_capacity, entry->key, entry->value) < 0) {
            free(next_entries);
            return -1;
        }
        free(entry->key);
    }
    free(map->entries);
    map->entries = next_entries;
    map->capacity = next_capacity;
    return 0;
}

int map_put(Map *map, const char *key, int value) {
    if (map->entries == NULL)
        map_init(map, 8);
    if ((map->count + 1) * 10 >= map->capacity * 7) {
        if (map_grow(map) != 0)
            return -1;
    }
    {
        int result = map_insert_raw(map->entries, map->capacity, key, value);
        if (result == 1)
            map->count++;
        return result < 0 ? -1 : 0;
    }
}

int map_get(const Map *map, const char *key, int *out_value) {
    size_t mask;
    size_t slot;
    size_t probes = 0;
    if (map->entries == NULL || map->capacity == 0)
        return 0;
    mask = map->capacity - 1;
    slot = map_hash(key) & mask;
    while (probes < map->capacity) {
        const Entry *entry = &map->entries[slot];
        if (!entry->used)
            return 0;
        if (strcmp(entry->key, key) == 0) {
            if (out_value != NULL)
                *out_value = entry->value;
            return 1;
        }
        slot = (slot + 1) & mask;
        probes++;
    }
    return 0;
}

int map_remove(Map *map, const char *key) {
    size_t mask;
    size_t slot;
    size_t probes = 0;
    if (map->entries == NULL || map->capacity == 0)
        return 0;
    mask = map->capacity - 1;
    slot = map_hash(key) & mask;
    while (probes < map->capacity) {
        Entry *entry = &map->entries[slot];
        if (!entry->used)
            return 0;
        if (strcmp(entry->key, key) == 0) {
            size_t next = (slot + 1) & mask;
            free(entry->key);
            entry->key = NULL;
            entry->used = 0;
            map->count--;
            /* re-insert the cluster that follows to keep probing valid */
            while (map->entries[next].used) {
                Entry moving = map->entries[next];
                map->entries[next].used = 0;
                map->entries[next].key = NULL;
                map->count--;
                if (map_insert_raw(map->entries, map->capacity, moving.key, moving.value) == 1)
                    map->count++;
                free(moving.key);
                next = (next + 1) & mask;
            }
            return 1;
        }
        slot = (slot + 1) & mask;
        probes++;
    }
    return 0;
}

int main(void) {
    static const char *keys[] = {"alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta"};
    Map map;
    size_t i;
    int value = 0;
    int removed = 0;
    map_init(&map, 8);
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (map_put(&map, keys[i], (int)(i * 10 + 1)) != 0) {
            fprintf(stderr, "insert failed\n");
            map_free(&map);
            return 1;
        }
    }
    printf("count=%lu capacity=%lu\n", (unsigned long)map.count, (unsigned long)map.capacity);
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (map_get(&map, keys[i], &value))
            printf("%s=%d\n", keys[i], value);
        else
            printf("%s missing\n", keys[i]);
    }
    removed = map_remove(&map, "gamma");
    printf("removed gamma=%d still=%d count=%lu\n", removed, map_get(&map, "gamma", &value),
           (unsigned long)map.count);
    map_put(&map, "gamma", 7);
    printf("gamma=%d\n", map_get(&map, "gamma", &value) ? value : -1);
    map_free(&map);
    return 0;
}
