/* fc_prefetch_shim.c — concurrent HTTP(S) prefetch via libcurl.
 *
 * Fetches a list of URLs across a small pthread pool and returns the decoded
 * bodies to the C+ side, which inserts them into the in-memory response cache.
 * Purely a latency optimisation: every URL is still requested with the same
 * user agent and timeout as the serial fetch path.
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>

typedef struct FcPrefetchItem {
    const char *url;
    unsigned char *body;
    uint32_t len;
    char content_type[128];
    char final_url[2048];
    int ok;
} FcPrefetchItem;

typedef struct FcPrefetchBatch {
    FcPrefetchItem *items;
    uint32_t count;
    uint32_t next;
    pthread_mutex_t mu;
} FcPrefetchBatch;

typedef struct FcPrefetchCtx {
    FcPrefetchBatch *batch;
    uint32_t workers;
} FcPrefetchCtx;

static const char FC_PF_UA[] =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";

typedef struct FcPrefetchBuf {
    unsigned char *data;
    size_t len;
    size_t cap;
    int overflow;
} FcPrefetchBuf;

static size_t fc_pf_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    FcPrefetchBuf *b = (FcPrefetchBuf *)userdata;
    size_t n = size * nmemb;
    if (b->overflow)
        return 0;
    if (b->len + n > 64u * 1024u * 1024u) {
        b->overflow = 1;
        return 0;
    }
    if (b->len + n > b->cap) {
        size_t ncap = b->cap ? b->cap * 2u : 4096u;
        while (ncap < b->len + n)
            ncap *= 2u;
        unsigned char *nd = (unsigned char *)realloc(b->data, ncap);
        if (!nd)
            return 0;
        b->data = nd;
        b->cap = ncap;
    }
    memcpy(b->data + b->len, ptr, n);
    b->len += n;
    return n;
}

static void fc_pf_fetch_item(FcPrefetchItem *it) {
    CURL *curl;
    CURLcode rc;
    long status = 0;
    FcPrefetchBuf buf;
    struct curl_slist *hdrs = NULL;
    memset(&buf, 0, sizeof(buf));
    curl = curl_easy_init();
    if (!curl)
        return;
    hdrs = curl_slist_append(hdrs, "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8");
    hdrs = curl_slist_append(hdrs, "Accept-Language: en-US,en;q=0.9");
    curl_easy_setopt(curl, CURLOPT_URL, it->url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 15000L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 15000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, FC_PF_UA);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "gzip, deflate");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, fc_pf_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
    rc = curl_easy_perform(curl);
    if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        if (status >= 200 && status < 300) {
            const char *ct = NULL;
            const char *eff = NULL;
            curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct);
            curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &eff);
            it->body = buf.data;
            it->len = (uint32_t)buf.len;
            buf.data = NULL;
            if (ct)
                snprintf(it->content_type, sizeof(it->content_type), "%s", ct);
            if (eff)
                snprintf(it->final_url, sizeof(it->final_url), "%s", eff);
            else
                snprintf(it->final_url, sizeof(it->final_url), "%s", it->url);
            it->ok = 1;
        }
    }
    if (buf.data)
        free(buf.data);
    if (hdrs)
        curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
}

static void *fc_pf_worker(void *arg) {
    FcPrefetchCtx *ctx = (FcPrefetchCtx *)arg;
    FcPrefetchBatch *b = ctx->batch;
    for (;;) {
        uint32_t idx;
        pthread_mutex_lock(&b->mu);
        idx = b->next++;
        pthread_mutex_unlock(&b->mu);
        if (idx >= b->count)
            break;
        {
            FcPrefetchItem *items = b->items;
            fc_pf_fetch_item(&items[idx]);
        }
    }
    return NULL;
}

static void fc_pf_init(void) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

static pthread_once_t fc_pf_once = PTHREAD_ONCE_INIT;

uintptr_t fc_pf_run(const char **urls, uint32_t count, uint32_t max_workers) {
    FcPrefetchBatch *batch;
    FcPrefetchCtx ctx;
    pthread_t threads[16];
    uint32_t nthreads;
    uint32_t i;
    if (!urls || count == 0)
        return 0u;
    if (count > 256)
        count = 256;
    pthread_once(&fc_pf_once, fc_pf_init);
    batch = (FcPrefetchBatch *)calloc(1, sizeof(*batch));
    if (!batch)
        return 0u;
    batch->items = (FcPrefetchItem *)calloc(count, sizeof(FcPrefetchItem));
    if (!batch->items) {
        free(batch);
        return 0u;
    }
    batch->count = count;
    pthread_mutex_init(&batch->mu, NULL);
    {
        FcPrefetchItem *items = batch->items;
        for (i = 0; i < count; i++) {
            items[i].url = urls[i] ? urls[i] : "";
        }
    }
    ctx.batch = batch;
    ctx.workers = max_workers == 0 ? 8u : max_workers;
    if (ctx.workers > 16u)
        ctx.workers = 16u;
    nthreads = count < ctx.workers ? count : ctx.workers;
    for (i = 0; i < nthreads; i++) {
        if (pthread_create(&threads[i], NULL, fc_pf_worker, &ctx) != 0)
            break;
    }
    if (i == 0)
        fc_pf_worker(&ctx);
    else
        for (uint32_t j = 0; j < i; j++)
            pthread_join(threads[j], NULL);
    return (uintptr_t)batch;
}

uint32_t fc_pf_count(uintptr_t h) {
    return h ? ((FcPrefetchBatch *)h)->count : 0u;
}

const char *fc_pf_url(uintptr_t h, uint32_t i) {
    FcPrefetchBatch *b = (FcPrefetchBatch *)h;
    FcPrefetchItem *items;
    if (!b || i >= b->count)
        return "";
    items = b->items;
    return items[i].url ? items[i].url : "";
}

const unsigned char *fc_pf_body(uintptr_t h, uint32_t i, uint32_t *len) {
    FcPrefetchBatch *b = (FcPrefetchBatch *)h;
    FcPrefetchItem *items;
    if (!b || i >= b->count) {
        if (len)
            *len = 0;
        return NULL;
    }
    items = b->items;
    if (len)
        *len = items[i].len;
    return items[i].body;
}

const char *fc_pf_ctype(uintptr_t h, uint32_t i) {
    FcPrefetchBatch *b = (FcPrefetchBatch *)h;
    FcPrefetchItem *items;
    if (!b || i >= b->count)
        return "";
    items = b->items;
    return items[i].content_type;
}

const char *fc_pf_final(uintptr_t h, uint32_t i) {
    FcPrefetchBatch *b = (FcPrefetchBatch *)h;
    FcPrefetchItem *items;
    if (!b || i >= b->count)
        return "";
    items = b->items;
    return items[i].final_url;
}

int fc_pf_ok(uintptr_t h, uint32_t i) {
    FcPrefetchBatch *b = (FcPrefetchBatch *)h;
    FcPrefetchItem *items;
    if (!b || i >= b->count)
        return 0;
    items = b->items;
    return items[i].ok;
}

void fc_pf_free(uintptr_t h) {
    FcPrefetchBatch *b = (FcPrefetchBatch *)h;
    uint32_t i;
    if (!b)
        return;
    {
        FcPrefetchItem *items = b->items;
        for (i = 0; i < b->count; i++) {
            if (items[i].body)
                free(items[i].body);
            items[i].body = NULL;
        }
    }
    free(b->items);
    pthread_mutex_destroy(&b->mu);
    free(b);
}
