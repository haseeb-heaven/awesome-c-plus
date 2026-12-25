/*
 * launcher_core.h — public API of the macos-launcher C+ core: a prefix-indexed
 * fuzzy matcher over a contiguous pool of application names. The SDL3 panel
 * lives in launcher_run_gui().
 */
#ifndef LAUNCHER_CORE_H
#define LAUNCHER_CORE_H
#include <stdint.h>
#include "cplus/cplus.h"

#define LCH_MAX_APPS 4096
#define LCH_POOL_BYTES (1u << 19)
#define LCH_MAX_QUERY 128

typedef struct {
    uint32_t name_off;
    uint32_t path_off;
    uint16_t idx;      /* index of bucket order entry */
} LchApp;

typedef struct {
    char *pool;
    uint32_t pool_used;
    uint32_t pool_cap;
    LchApp apps[LCH_MAX_APPS];
    int napps;
    uint16_t order[LCH_MAX_APPS * 6];
    uint16_t sorted[LCH_MAX_APPS];
    int bucket_start[27];
    int bucket_end[27];
} LchIndex;

typedef struct {
    int score;
    const char *name;
    const char *path;
} LchHit;

int launcher_query_into(CPLUS_NULLABLE const char *q, int max, LchHit *out);
int launcher_app_count(void);
int launcher_run_gui(CPLUS_NULLABLE const char *initial_query);

#endif
