/*
 * cwriter_mem.cp — thin allocation helpers. Keeping raw malloc/free behind
 * these wrappers keeps the document model and renderer free of compiler
 * managed-allocation bookkeeping, so all buffers share one ownership policy
 * (explicit cw_mem_free by the owning structure).
 */
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

void *cw_mem_alloc(size_t n) {
    if (n == 0) n = 1;
    return malloc(n);
}

void *cw_mem_alloc0(size_t n) {
    if (n == 0) n = 1;
    void *p = malloc(n);
    if (p != NULL) memset(p, 0, n);
    return p;
}

void cw_mem_free(void *p) {
    free(p);
}
