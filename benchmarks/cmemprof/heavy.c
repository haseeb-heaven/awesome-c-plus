/* Allocation-heavy benchmark workload for cmemprof.
 *
 * Each iteration allocates a 16..255 byte block, occasionally reallocs it,
 * keeps every seventh block alive for a while, and frees the rest. Usage:
 *   ./heavy [iterations]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIVE_SLOTS 64

int main(int argc, char **argv) {
    long iters = argc > 1 ? atol(argv[1]) : 150000L;
    void *live[LIVE_SLOTS];
    long i = 0;
    memset(live, 0, sizeof(live));
    for (i = 0; i < iters; i++) {
        size_t sz = 16u + (size_t)((i * 37L) % 240L);
        char *p = (char *)malloc(sz);
        if (!p)
            return 1;
        p[0] = (char)i;
        p[sz - 1] = 1;
        if ((i % 50) == 0) {
            char *q = (char *)realloc(p, sz + 32u);
            if (q)
                p = q;
        }
        if ((i % 7) == 0) {
            int slot = (int)(i % LIVE_SLOTS);
            if (live[slot])
                free(live[slot]);
            live[slot] = p;
        } else {
            free(p);
        }
    }
    for (i = 0; i < LIVE_SLOTS; i++) {
        if (live[i])
            free(live[i]);
    }
    return 0;
}
