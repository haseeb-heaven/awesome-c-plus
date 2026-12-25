/* YAML event-stream benchmark — C+ port of benches/yaml/c/main.c
 * (anomalyco/blood-benchmarks) using the system libyaml via FFI:
 *   yaml <iters> <file>
 * Parses the document ITERS times and prints the same event-stream FNV-1a
 * digest on stdout that the C / Blood / rapidyaml drivers produce. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cplus/cplus.h"
#include <yaml.h>

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static inline uint64_t fnv_u8(uint64_t h, uint8_t b) {
    return (h ^ (uint64_t)b) * 1099511628211ULL;
}

static inline uint64_t fnv_u64(uint64_t h, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        h = fnv_u8(h, (uint8_t)(v & 0xffu));
        v >>= 8;
    }
    return h;
}

static inline uint64_t fnv_bytes(uint64_t h, const unsigned char *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        h = fnv_u8(h, (uint8_t)(*p));
        p++;
    }
    return h;
}

int main(int argc, char **argv) {
    if (argc < 3) return 1;
    int iters = atoi(*(argv + 1));
    const char *path = *(argv + 2);
    if (iters <= 0) return 1;
    FILE *f = fopen(path, "rb");
    if (f == NULL) return 2;
    long szl = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        szl = ftell(f);
        if (fseek(f, 0, SEEK_SET) != 0) szl = -1;
    }
    int size_ok = szl >= 0;
    size_t sz = size_ok ? (size_t)szl : 0;
    managed unsigned char *buf = cplus_new_array(unsigned char, sz + 1);
    size_t got = 0;
    if (size_ok && sz > 0) got = fread(buf, 1, sz, f);
    fclose(f);
    if (!size_ok || got != sz) return 2;
    buf[sz] = 0;

    uint64_t t0 = now_ns(), acc = 0, last_h = 0;
    for (int it = 0; it < iters; it++) {
        yaml_parser_t p;
        yaml_parser_initialize(&p);
        yaml_parser_set_input_string(&p, buf, sz);
        yaml_event_t ev;
        uint64_t h = 14695981039346656037ULL;
        uint64_t cnt = 0;
        while (yaml_parser_parse(&p, &ev)) {
            cnt++;
            if (it == 0) {
                switch (ev.type) {
                    case YAML_DOCUMENT_START_EVENT: h = fnv_u8(h, 1); break;
                    case YAML_DOCUMENT_END_EVENT: h = fnv_u8(h, 2); break;
                    case YAML_MAPPING_START_EVENT: h = fnv_u8(h, 3); break;
                    case YAML_MAPPING_END_EVENT: h = fnv_u8(h, 4); break;
                    case YAML_SEQUENCE_START_EVENT: h = fnv_u8(h, 5); break;
                    case YAML_SEQUENCE_END_EVENT: h = fnv_u8(h, 6); break;
                    case YAML_SCALAR_EVENT:
                        h = fnv_bytes(fnv_u64(fnv_u8(h, 7), ev.data.scalar.length),
                                      ev.data.scalar.value, ev.data.scalar.length);
                        break;
                    case YAML_ALIAS_EVENT:
                        h = fnv_bytes(fnv_u64(fnv_u8(h, 8), strlen((const char *)ev.data.alias.anchor)),
                                      ev.data.alias.anchor, strlen((const char *)ev.data.alias.anchor));
                        break;
                    default: break;
                }
            }
            int done = (ev.type == YAML_STREAM_END_EVENT);
            yaml_event_delete(&ev);
            if (done) break;
        }
        yaml_parser_delete(&p);
        acc += cnt;
        if (it == 0) last_h = h;
    }
    double dt = (double)(now_ns() - t0) / (double)iters;
    fprintf(stderr, "libyaml bytes=%zu acc=%llu avg_ns=%llu\n", sz,
            (unsigned long long)acc, (unsigned long long)dt);
    printf("ok bytes=%zu fnv=%016llx\n", sz, (unsigned long long)last_h);
    return 0;
}
