/* fc_net_prefetch.cp — concurrent prefetch into the net response cache. */
#include <stdint.h>
#include <string.h>
#include "../include/fc_base.hp"
#include "../include/fc_net.hp"
#include "fc_net_ext.hp"

#ifdef FC_HAVE_PREFETCH
extern uintptr_t fc_pf_run(const char **urls, uint32_t count, uint32_t max_workers);
extern uint32_t fc_pf_count(uintptr_t h);
extern const char *fc_pf_url(uintptr_t h, uint32_t i);
extern const unsigned char *fc_pf_body(uintptr_t h, uint32_t i, uint32_t *len);
extern const char *fc_pf_ctype(uintptr_t h, uint32_t i);
extern const char *fc_pf_final(uintptr_t h, uint32_t i);
extern int fc_pf_ok(uintptr_t h, uint32_t i);
extern void fc_pf_free(uintptr_t h);
#endif

int fc_net_prefetch_available(void) {
#ifdef FC_HAVE_PREFETCH
    return 1;
#else
    return 0;
#endif
}

void fc_net_prefetch_urls(const char **urls, uint32_t count) {
#ifdef FC_HAVE_PREFETCH
    uintptr_t h;
    uint32_t i;
    uint32_t n;
    if (urls == (const char **)0 || count == 0u)
        return;
    h = fc_pf_run((const char **)urls, count, 8u);
    if (h == (uintptr_t)0)
        return;
    n = fc_pf_count(h);
    for (i = 0u; i < n; i++) {
        uint32_t blen = 0u;
        const unsigned char *body;
        if (fc_pf_ok(h, i) == 0)
            continue;
        body = fc_pf_body(h, i, &blen);
        if (body == (const unsigned char *)0)
            continue;
        fc_net_cache_put(fc_pf_url(h, i), body, blen, fc_pf_ctype(h, i),
                         fc_pf_final(h, i));
    }
    fc_pf_free(h);
#else
    (void)urls;
    (void)count;
#endif
}
