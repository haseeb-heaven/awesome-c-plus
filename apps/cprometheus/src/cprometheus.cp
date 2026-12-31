#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
/*
 * cprometheus — a Prometheus-compatible metrics collector in Modern C+.
 *
 *   cprometheus serve  [--config FILE] [--listen HOST:PORT] [--target URL]...
 *   cprometheus scrape URL [--format text|json] [--timeout DUR]
 *   cprometheus parse  FILE [--format text|json]
 *   cprometheus query  EXPR [--url http://127.0.0.1:9090] [--time T]
 *                            [--start T --end T --step DUR]
 *   cprometheus targets [--url http://127.0.0.1:9090]
 *   cprometheus --selftest | --version | --help
 *
 * Single binary, no third-party dependencies: scrape client (HTTP/1.1 over
 * TCP), Prometheus text exposition parser, in-memory TSDB with per-series ring
 * buffers, a PromQL subset (selectors, range vectors, rate/irate/increase/
 * delta, aggregations with by/without, scalar arithmetic), Prometheus HTTP
 * API (/api/v1/query, query_range, series, labels, targets, status), a /metrics
 * self-instrumentation endpoint and a small web UI.
 *
 * Everything below is in the compiler's default safe mode (no --legacy-c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <regex.h>
#include <time.h>
#include <strings.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#if !defined(__APPLE__)
/* glibc declares strptime only when _XOPEN_SOURCE is set before any header;
   the C+ compiler emits its own preamble, so declare it explicitly here. */
extern char *strptime(const char *s, const char *format, struct tm *tm);
#endif

#include <cplus/cplus.h>
#include "stdlib/arena.hp"
#include "stdlib/error.hp"
#include "stdlib/ctl/string.hp"
#include "stdlib/ctl/vector.hp"

#define CPROM_VERSION "0.1.0"

#define MAX_SERIES 1024
#define MAX_LABELS 12
#define MAX_LNAME 40
#define MAX_LVALUE 128
#define MAX_METRIC 96
#define MAX_TARGETS 64
#define HASH_SLOTS 4096
#define LOOKBACK_MS (5LL * 60LL * 1000LL)
#define MAX_SCRAPE_BODY (8L * 1024L * 1024L)
#define MAX_QUERY_ARENA (256L * 1024L)
#define MAX_FAMILIES 1024
#define MAX_MATCHERS 16
#define MAX_TOKENS 256
#define MAX_QVEC MAX_SERIES
#define MAX_MATRIX_ROWS 256
#define MAX_MATRIX_STEPS 500
#define MAX_SCRAPE_OUT 20000

class Label {
    char name[MAX_LNAME];
    char value[MAX_LVALUE];
};

class ParseStats {
    long lines;
    long samples;
    long families;
    long counters;
    long gauges;
    long histograms;
    long summaries;
    long untyped;
};

class FamilyInfo {
    char name[MAX_METRIC];
    char type[16];
};

class OutSample {
    char name[MAX_METRIC];
    int nlabels;
    Label labels[MAX_LABELS];
    double value;
    int has_ts;
    int64_t ts;
};


/* ------------------------------------------------------------------ */
/* small utilities                                                     */
/* ------------------------------------------------------------------ */

static int64_t now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000LL + (int64_t)(tv.tv_usec / 1000);
}

static double now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000000.0 + (double)ts.tv_nsec / 1000.0;
}

static void cstr_copy(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static CPLUS_NULLABLE char *cstr_dup(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p == NULL) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

/* growable byte/string buffer backed by the C+ stdlib string<arena> */
class SBuf {
    string<arena> buf;
    CPLUS_NULLABLE char *raw;

    SBuf(void) { this->raw = NULL; }
    void drop(void) { this->buf.drop(); this->raw = NULL; }
    void reset(void) { this->buf.clear(); this->raw = NULL; }
    const char *c_str(void) {
        if (this->raw == NULL) return "";
        return this->raw;
    }
    size_t len(void) { return this->buf.len(); }
    int append_n(const char *s, size_t n) {
        for (size_t i = 0; i < n; i++) this->buf.push_back(s[i]);
        this->raw = (CPLUS_NULLABLE char *)this->buf.c_str();
        return 0;
    }
    int append(const char *s) {
        this->buf.append(s);
        this->raw = (CPLUS_NULLABLE char *)this->buf.c_str();
        return 0;
    }
    int putc(char c) {
        this->buf.push_back(c);
        this->raw = (CPLUS_NULLABLE char *)this->buf.c_str();
        return 0;
    }
    int appendf(const char *fmt, ...) {
        char tmp[2048];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        if (n < 0) return -1;
        if ((size_t)n >= sizeof(tmp)) n = (int)sizeof(tmp) - 1;
        return this->append_n(tmp, (size_t)n);
    }
};

static void write_stdout(const char *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        size_t n = fwrite(data + off, 1, len - off, stdout);
        if (n == 0) break;
        off += n;
    }
}

/* parse Prometheus duration ("5s", "1m30s", "100ms", "2h") into milliseconds */
static int parse_duration_ms(const char *s, int64_t *out) {
    if (s == NULL || *s == 0) return -1;
    int64_t total = 0;
    const char *p = s;
    int any = 0;
    while (*p) {
        if (!isdigit((unsigned char)*p)) return -1;
        int64_t v = 0;
        while (isdigit((unsigned char)*p)) {
            v = v * 10 + (*p - '0');
            if (v > 1000000000LL) return -1;
            p++;
        }
        int64_t mul = 0;
        if (strncmp(p, "ms", 2) == 0) { mul = 1; p += 2; }
        else if (*p == 's') { mul = 1000LL; p++; }
        else if (*p == 'm') { mul = 60LL * 1000LL; p++; }
        else if (*p == 'h') { mul = 3600LL * 1000LL; p++; }
        else if (*p == 'd') { mul = 86400LL * 1000LL; p++; }
        else if (*p == 'w') { mul = 7LL * 86400LL * 1000LL; p++; }
        else if (*p == 'y') { mul = 365LL * 86400LL * 1000LL; p++; }
        else return -1;
        total += v * mul;
        any = 1;
    }
    if (!any) return -1;
    *out = total;
    return 0;
}

/* parse a float the way the exposition format allows (NaN, +Inf, -Inf) */
static int parse_float_strict(const char *s, size_t len, double *out) {
    if (len == 0 || len >= 64) return -1;
    char tmp[64];
    memcpy(tmp, s, len);
    tmp[len] = 0;
    if (strcmp(tmp, "NaN") == 0 || strcmp(tmp, "nan") == 0) { *out = NAN; return 0; }
    if (strcmp(tmp, "+Inf") == 0 || strcmp(tmp, "Inf") == 0 || strcmp(tmp, "inf") == 0) { *out = INFINITY; return 0; }
    if (strcmp(tmp, "-Inf") == 0 || strcmp(tmp, "-inf") == 0) { *out = -INFINITY; return 0; }
    CPLUS_NULLABLE char *end = NULL;
    errno = 0;
    double v = strtod(tmp, &end);
    if (end == tmp || *end != 0) return -1;
    *out = v;
    return 0;
}

static void fmt_float(double v, char *out, size_t cap) {
    if (isnan(v)) { cstr_copy(out, cap, "NaN"); return; }
    if (isinf(v)) { cstr_copy(out, cap, v > 0 ? "+Inf" : "-Inf"); return; }
    snprintf(out, cap, "%.15g", v);
}

/* ------------------------------------------------------------------ */
/* label sets                                                          */
/* ------------------------------------------------------------------ */


static int label_cmp(const void *a, const void *b) {
    const Label *x = (const Label *)a;
    const Label *y = (const Label *)b;
    return strcmp(x->name, y->name);
}

static void sort_labels(Label *labels, int n) {
    if (n > 1) qsort(labels, (size_t)n, sizeof(Label), label_cmp);
}

static const char *label_get(const Label *labels, int n, const char *name) {
    for (int i = 0; i < n; i++) {
        if (strcmp(labels[i].name, name) == 0) return labels[i].value;
    }
    return "";
}

/* canonical text: name{k="v",...} with sorted labels; used as series key */
static void label_canon(const Label *labels, int n, char *out, size_t cap) {
    Label sorted[MAX_LABELS];
    int m = n < MAX_LABELS ? n : MAX_LABELS;
    if (m > 0) memcpy(sorted, labels, (size_t)m * sizeof(Label));
    sort_labels(sorted, m);
    size_t pos = 0;
    out[0] = 0;
    for (int i = 0; i < m; i++) {
        const char *sep = i == 0 ? "" : ",";
        size_t need = strlen(sep) + strlen(sorted[i].name) + strlen(sorted[i].value) + 8;
        if (pos + need >= cap) break;
        pos += (size_t)snprintf(out + pos, cap - pos, "%s%s=\"", sep, sorted[i].name);
        for (const char *p = sorted[i].value; *p && pos + 3 < cap; p++) {
            if (*p == '"' || *p == '\\') { out[pos++] = '\\'; out[pos++] = *p; }
            else if (*p == '\n') { if (pos + 2 < cap) { out[pos++] = '\\'; out[pos++] = 'n'; } }
            else out[pos++] = *p;
        }
        if (pos + 2 < cap) { out[pos++] = '"'; }
        out[pos] = 0;
    }
}

/* ------------------------------------------------------------------ */
/* Prometheus text exposition parser                                   */
/* ------------------------------------------------------------------ */



typedef int (*SampleSink)(void *ctx, const char *name, const Label *labels, int nlabels,
                          double value, int has_ts, int64_t ts);

static int g_noop_ctx = 0;

static int sink_noop(void *ctx, const char *name, const Label *labels, int nlabels,
                     double value, int has_ts, int64_t ts) {
    (void)ctx; (void)name; (void)labels; (void)nlabels; (void)value; (void)has_ts; (void)ts;
    return 0;
}

static int valid_metric_start(char c) {
    return isalpha((unsigned char)c) || c == '_' || c == ':';
}
static int valid_metric_char(char c) {
    return isalnum((unsigned char)c) || c == '_' || c == ':';
}
static int valid_label_start(char c) {
    return isalpha((unsigned char)c) || c == '_';
}
static int valid_label_char(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

class ParserCtx {
    ParseStats stats;
    vector<FamilyInfo, arena> families;
    CPLUS_NULLABLE char *err;
    size_t errcap;
    int line_no;

    ParserCtx(CPLUS_NULLABLE char *err, size_t errcap) {
        memset(&this->stats, 0, sizeof(this->stats));
        this->err = err;
        this->errcap = errcap;
        this->line_no = 0;
    }
    void drop(void) { this->families.drop(); }

    void error(const char *fmt, ...) {
        if (this->err == NULL || this->errcap == 0 || this->err[0] != 0) return;
        char msg[320];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(msg, sizeof(msg), fmt, ap);
        va_end(ap);
        snprintf(this->err, this->errcap, "line %d: %s", this->line_no, msg);
    }

    int family_index(const char *name) {
        int n = (int)this->families.length();
        for (int i = 0; i < n; i++) {
            FamilyInfo f = this->families.at((size_t)i);
            if (strcmp(f.name, name) == 0) return i;
        }
        return -1;
    }

    int family_add(const char *name, const char *type) {
        if ((int)this->families.length() >= MAX_FAMILIES) return -1;
        FamilyInfo f;
        cstr_copy(f.name, sizeof(f.name), name);
        cstr_copy(f.type, sizeof(f.type), type);
        this->families.push(f);
        this->stats.families = (long)this->families.length();
        if (strcmp(type, "counter") == 0) this->stats.counters++;
        else if (strcmp(type, "gauge") == 0) this->stats.gauges++;
        else if (strcmp(type, "histogram") == 0) this->stats.histograms++;
        else if (strcmp(type, "summary") == 0) this->stats.summaries++;
        else this->stats.untyped++;
        return 0;
    }

    /* parse a quoted label value; *pp points at the opening quote */
    int parse_quoted(const char **pp, const char *end, char *out, size_t cap) {
        const char *p = *pp;
        if (p >= end || *p != '"') { this->error("expected '\"' to start label value"); return -1; }
        p++;
        size_t n = 0;
        while (p < end && *p != '"') {
            char c = *p;
            if (c == '\\') {
                p++;
                if (p >= end) { this->error("unterminated escape in label value"); return -1; }
                char e = *p;
                if (e == 'n') c = '\n';
                else if (e == '\\') c = '\\';
                else if (e == '"') c = '"';
                else { this->error("invalid escape '\\%c' in label value", e); return -1; }
            } else if (c == '\n') {
                this->error("unterminated label value");
                return -1;
            }
            if (n + 1 >= cap) { this->error("label value too long"); return -1; }
            out[n++] = c;
            p++;
        }
        if (p >= end || *p != '"') { this->error("unterminated label value"); return -1; }
        out[n] = 0;
        *pp = p + 1;
        return 0;
    }

    int parse(const char *text, size_t len, SampleSink sink, void *ctx, ParseStats *out_stats) {

    size_t pos = 0;
    while (pos < len) {
        size_t line_start = pos;
        size_t line_end = pos;
        while (line_end < len && text[line_end] != '\n') line_end++;
        pos = line_end < len ? line_end + 1 : len;
        const char *p = text;
        for (size_t k = 0; k < line_start; k++) p++;
        const char *line_start_p = p;
        const char *end = p;
        for (size_t k = line_start; k < line_end; k++) end++;
        if (end > p && end[-1] == '\r') end--;
        this->line_no++;
        this->stats.lines++;

        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (p >= end) continue;

        if (*p == '#') {
            p++;
            while (p < end && (*p == ' ' || *p == '\t')) p++;
            if (end - p >= 5 && strncmp(p, "TYPE", 4) == 0 && (p[4] == ' ' || p[4] == '\t')) {
                p += 4;
                while (p < end && (*p == ' ' || *p == '\t')) p++;
                const char *ns = p;
                if (p >= end || !valid_metric_start(*p)) { this->error( "bad metric name in TYPE"); return -1; }
                while (p < end && valid_metric_char(*p)) p++;
                size_t nn = (size_t)(p - ns);
                if (nn >= MAX_METRIC) { this->error( "metric name too long"); return -1; }
                char name[MAX_METRIC];
                memcpy(name, ns, nn);
                name[nn] = 0;
                while (p < end && (*p == ' ' || *p == '\t')) p++;
                const char *ts = p;
                while (p < end && isalpha((unsigned char)*p)) p++;
                size_t tn = (size_t)(p - ts);
                while (p < end && (*p == ' ' || *p == '\t')) p++;
                if (tn == 0 || p != end) { this->error( "malformed TYPE line"); return -1; }
                char type[16];
                if (tn >= sizeof(type)) { this->error( "unknown metric type"); return -1; }
                memcpy(type, ts, tn);
                type[tn] = 0;
                if (strcmp(type, "counter") != 0 && strcmp(type, "gauge") != 0 &&
                    strcmp(type, "histogram") != 0 && strcmp(type, "summary") != 0 &&
                    strcmp(type, "untyped") != 0) {
                    this->error( "unknown metric type '%s'", type);
                    return -1;
                }
                if (this->family_index(name) >= 0) {
                    this->error( "second TYPE line for metric '%s'", name);
                    return -1;
                }
                if (this->family_add(name, type) != 0) { this->error( "too many metric families"); return -1; }
            } else if (end - p >= 4 && strncmp(p, "HELP", 4) == 0 && (p[4] == ' ' || p[4] == '\t')) {
                /* HELP text is accepted and ignored */
            }
            continue;
        }

        /* sample line: name [{labels}] value [timestamp] */
        const char *ns = p;
        if (!valid_metric_start(*p)) { this->error( "invalid metric name"); return -1; }
        while (p < end && valid_metric_char(*p)) p++;
        size_t nn = (size_t)(p - ns);
        if (nn >= MAX_METRIC) { this->error( "metric name too long"); return -1; }
        char name[MAX_METRIC];
        memcpy(name, ns, nn);
        name[nn] = 0;

        Label labels[MAX_LABELS];
        int nlabels = 0;
        if (p < end && (*p == ' ' || *p == '\t')) {
            while (p < end && (*p == ' ' || *p == '\t')) p++;
        }
        if (p < end && *p == '{') {
            p++;
            while (p < end) {
                while (p < end && (*p == ' ' || *p == '\t')) p++;
                if (p >= end) { this->error( "unterminated label set"); return -1; }
                if (*p == '}') { p++; break; }
                if (nlabels >= MAX_LABELS) { this->error( "too many labels (max %d)", MAX_LABELS); return -1; }
                const char *ls = p;
                if (!valid_label_start(*p)) { this->error( "invalid label name"); return -1; }
                while (p < end && valid_label_char(*p)) p++;
                size_t ln = (size_t)(p - ls);
                if (ln >= MAX_LNAME) { this->error( "label name too long"); return -1; }
                Label *lab = &labels[nlabels];
                memcpy(lab->name, ls, ln);
                lab->name[ln] = 0;
                while (p < end && (*p == ' ' || *p == '\t')) p++;
                if (p >= end || *p != '=') { this->error( "expected '=' after label name"); return -1; }
                p++;
                while (p < end && (*p == ' ' || *p == '\t')) p++;
                if (this->parse_quoted(&p, end, lab->value, sizeof(lab->value)) != 0) return -1;
                for (int j = 0; j < nlabels; j++) {
                    if (strcmp(labels[j].name, lab->name) == 0) {
                        this->error( "duplicate label name '%s'", lab->name);
                        return -1;
                    }
                }
                nlabels++;
                while (p < end && (*p == ' ' || *p == '\t')) p++;
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; break; }
                this->error( "expected ',' or '}' in label set");
                return -1;
            }
            if (p > end || (nlabels > 0 && (p <= line_start_p || p[-1] != '}'))) {
                this->error( "unterminated label set");
                return -1;
            }
        }

        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (p >= end) { this->error( "missing value"); return -1; }
        const char *vs = p;
        while (p < end && *p != ' ' && *p != '\t') p++;
        double value = 0.0;
        if (parse_float_strict(vs, (size_t)(p - vs), &value) != 0) {
            this->error( "invalid sample value");
            return -1;
        }
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        int has_ts = 0;
        int64_t ts = 0;
        if (p < end) {
            const char *ts_start = p;
            while (p < end && *p != ' ' && *p != '\t') p++;
            char tbuf[32];
            size_t tn = (size_t)(p - ts_start);
            if (tn == 0 || tn >= sizeof(tbuf)) { this->error( "invalid timestamp"); return -1; }
            memcpy(tbuf, ts_start, tn);
            tbuf[tn] = 0;
    CPLUS_NULLABLE char *tend = NULL;
            errno = 0;
            long long tv = strtoll(tbuf, &tend, 10);
            if (tend == tbuf || *tend != 0) { this->error( "invalid timestamp '%s'", tbuf); return -1; }
            ts = (int64_t)tv;
            has_ts = 1;
            while (p < end && (*p == ' ' || *p == '\t')) p++;
            if (p < end) { this->error( "unexpected trailing tokens"); return -1; }
        }

        if (this->family_index(name) < 0) {
            if (this->family_add(name, "untyped") != 0) { this->error( "too many metric families"); return -1; }
        }
        this->stats.samples++;
        if (sink != NULL && sink(ctx, name, labels, nlabels, value, has_ts, ts) != 0) {
            this->error( "storing sample failed");
            return -1;
        }
    }
    if (out_stats != NULL) *out_stats = this->stats;
    return 0;
    }
};

/* Parse Prometheus text exposition format from a buffer. Calls sink for each
 * sample; returns 0 on success, -1 on error with a line-numbered message. */
static int parse_exposition(const char *text, size_t len, SampleSink sink, void *ctx,
                            ParseStats *out_stats, char *err, size_t errcap) {
    if (err != NULL && errcap > 0) err[0] = 0;
    ParserCtx pc = ParserCtx(err, errcap);
    return pc.parse(text, len, sink, ctx, out_stats);
}

/* ------------------------------------------------------------------ */
/* in-memory TSDB                                                      */
/* ------------------------------------------------------------------ */

class Sample {
    int64_t ts;
    double value;
};

class Series {
    int used;
    int nlabels;
    Label labels[MAX_LABELS];      /* includes __name__ as a label */
    char canon[768];
    uint32_t hash;
    CPLUS_NULLABLE Sample *samples; /* ring buffer of .cap entries */
    int cap;
    int head;                      /* index of oldest sample */
    int count;
    int64_t last_ts;

    void drop(void) {
        if (this->samples != NULL) free(this->samples);
        this->samples = NULL;
    }
};

static const Sample *series_sample(const Series *s, int i) {
    return &s->samples[(s->head + i) % s->cap];
}

static Series g_series_table[MAX_SERIES];
static int g_hash_table[HASH_SLOTS];

static uint32_t fnv1a(const char *s) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return h;
}


class Tsdb {
    Series *series;                /* array of MAX_SERIES */
    int nseries;
    int *hash;                     /* open addressing: series index or -1 */
    int retention;                 /* samples kept per series */
    int64_t ingested;
    int64_t dropped;               /* evicted by retention */
    int64_t rejected;              /* out-of-order or capacity errors */
    int64_t out_of_order;

    Tsdb(void) {
        this->series = NULL;
        this->nseries = 0;
        this->hash = NULL;
        this->retention = 0;
        this->ingested = 0;
        this->dropped = 0;
        this->rejected = 0;
        this->out_of_order = 0;
    }

    void cleanup(void) {
        for (int i = 0; i < this->nseries; i++) this->series[i].drop();
        this->nseries = 0;
    }

    void init(int retention) {
        this->series = g_series_table;
        memset(this->series, 0, sizeof(g_series_table));
        this->hash = g_hash_table;
        for (int i = 0; i < HASH_SLOTS; i++) this->hash[i] = -1;
        this->nseries = 0;
        this->retention = retention > 1 ? retention : 1;
        this->ingested = 0;
        this->dropped = 0;
        this->rejected = 0;
        this->out_of_order = 0;
    }

    int find(const char *canon, uint32_t h) {
        int mask = HASH_SLOTS - 1;
        int slot = (int)(h & (uint32_t)mask);
        for (int probe = 0; probe < HASH_SLOTS; probe++) {
            int idx = this->hash[slot];
            if (idx < 0) return -1;
            if (this->series[idx].hash == h && strcmp(this->series[idx].canon, canon) == 0) return idx;
            slot = (slot + 1) & mask;
        }
        return -1;
    }

    int intern(const char *name, const Label *labels, int nlabels) {
        Label all[MAX_LABELS];
        if (nlabels >= MAX_LABELS) return -1;
        for (int i = 0; i < nlabels; i++) all[i] = labels[i];
        cstr_copy(all[nlabels].name, MAX_LNAME, "__name__");
        cstr_copy(all[nlabels].value, MAX_LVALUE, name);
        int total = nlabels + 1;
        sort_labels(all, total);
        char canon[768];
        label_canon(all, total, canon, sizeof(canon));
        uint32_t h = fnv1a(canon);
        int idx = this->find(canon, h);
        if (idx >= 0) return idx;
        if (this->nseries >= MAX_SERIES) return -1;
        idx = this->nseries;
        Series *s = &this->series[idx];
        memset(s, 0, sizeof(*s));
        s->used = 1;
        s->nlabels = total;
        memcpy(s->labels, all, (size_t)total * sizeof(Label));
        cstr_copy(s->canon, sizeof(s->canon), canon);
        s->hash = h;
        s->cap = this->retention;
        s->samples = (Sample *)malloc((size_t)s->cap * sizeof(Sample));
        if (s->samples == NULL) return -1;
        this->nseries++;
        int mask = HASH_SLOTS - 1;
        int slot = (int)(h & (uint32_t)mask);
        while (this->hash[slot] >= 0) slot = (slot + 1) & mask;
        this->hash[slot] = idx;
        return idx;
    }

    /* append one sample; returns 0 on success, -1 on error */
    int append(const char *name, const Label *labels, int nlabels, int64_t ts, double value) {
        int idx = this->intern(name, labels, nlabels);
        if (idx < 0) { this->rejected++; return -1; }
        Series *s = &this->series[idx];
        if (s->count > 0) {
            if (ts < s->last_ts) { this->out_of_order++; this->rejected++; return -1; }
            if (ts == s->last_ts) {
                s->samples[(s->head + s->count - 1) % s->cap].value = value;
                this->ingested++;
                return 0;
            }
        }
        if (s->count == s->cap) {
            s->samples[s->head].ts = ts;
            s->samples[s->head].value = value;
            s->head = (s->head + 1) % s->cap;
            this->dropped++;
        } else {
            int pos = (s->head + s->count) % s->cap;
            s->samples[pos].ts = ts;
            s->samples[pos].value = value;
            s->count++;
        }
        s->last_ts = ts;
        this->ingested++;
        return 0;
    }
};


/* ------------------------------------------------------------------ */
/* PromQL subset: lexer, parser, evaluator                             */
/* ------------------------------------------------------------------ */

typedef enum {
    T_EOF, T_IDENT, T_NUMBER, T_DURATION, T_STRING,
    T_LBRACE, T_RBRACE, T_LPAREN, T_RPAREN, T_LBRACKET, T_RBRACKET, T_COMMA,
    T_EQ, T_NEQ, T_RE, T_NRE, T_PLUS, T_MINUS, T_MUL, T_DIV, T_MOD, T_POW
} TokKind;

class Token {
    TokKind kind;
    char text[256];
    double num;
    int64_t dur_ms;
};

typedef enum { M_EQ, M_NEQ, M_RE, M_NRE } MatchOp;

class Matcher {
    char label[MAX_LNAME];
    MatchOp op;
    char value[MAX_LVALUE];
    regex_t re;
    int has_re;
};

typedef enum { E_NUM, E_SELECTOR, E_CALL, E_AGG, E_BINARY, E_NEG } ExprKind;
typedef enum { AGG_SUM, AGG_AVG, AGG_MIN, AGG_MAX, AGG_COUNT } AggKind;


static double apply_op(char op, double a, double b);

class Expr {
    ExprKind kind;
    double num;
    char name[MAX_METRIC];
    Matcher matchers[MAX_MATCHERS];
    int nmatchers;
    int has_range;
    int64_t range_ms;
    int64_t offset_ms;
    char func[16];
    AggKind agg;
    int without;
    char by_labels[MAX_LABELS][MAX_LNAME];
    int nby;
    char op;
    CPLUS_NULLABLE struct Expr *left;
    CPLUS_NULLABLE struct Expr *right;
    CPLUS_NULLABLE struct Expr *arg;

    int matches(const Series *s) {
        if (this->name[0] != 0) {
            const char *n = label_get(s->labels, s->nlabels, "__name__");
            if (strcmp(n, this->name) != 0) return 0;
        }
        for (int i = 0; i < this->nmatchers; i++) {
            const Matcher *m = &this->matchers[i];
            const char *v = label_get(s->labels, s->nlabels, m->label);
            if (m->op == M_EQ) { if (strcmp(v, m->value) != 0) return 0; }
            else if (m->op == M_NEQ) { if (strcmp(v, m->value) == 0) return 0; }
            else if (m->op == M_RE) { if (regexec(&m->re, v, 0, NULL, 0) != 0) return 0; }
            else if (m->op == M_NRE) { if (regexec(&m->re, v, 0, NULL, 0) == 0) return 0; }
        }
        return 1;
    }

    int scalar_value(double *out) {
        if (this->kind == E_NUM) { *out = this->num; return 1; }
        if (this->kind == E_NEG) {
            double v = 0;
            if (this->arg == NULL || !this->arg->scalar_value(&v)) return 0;
            *out = -v;
            return 1;
        }
        if (this->kind == E_BINARY) {
            double a = 0, b = 0;
            if (this->left == NULL || this->right == NULL) return 0;
            if (!this->left->scalar_value(&a) || !this->right->scalar_value(&b)) return 0;
            *out = apply_op(this->op, a, b);
            return 1;
        }
        return 0;
    }

    int exclude_label(const char *name) {
        for (int i = 0; i < this->nby; i++) {
            if (strcmp(this->by_labels[i], name) == 0) return 1;
        }
        return 0;
    }
};

class QArena {
    CPLUS_NULLABLE char *mem;
    size_t cap;
    size_t used;

    QArena(CPLUS_NULLABLE char *mem, size_t cap) {
        this->mem = mem;
        this->cap = cap;
        this->used = 0;
    }
    void drop(void) { }

    CPLUS_NULLABLE void *alloc(size_t n) {
        size_t off = (this->used + 7u) & ~(size_t)7u;
        if (off + n > this->cap) return NULL;
        void *p = this->mem + off;
        memset(p, 0, n);
        this->used = off + n;
        return p;
    }
};

class RegexTrack {
    regex_t *list[128];
    int n;

    RegexTrack(void) { this->n = 0; }
    void drop(void) { this->reset(); }
    void reset(void) {
        for (int i = 0; i < this->n; i++) {
            if (this->list[i] != NULL) regfree(this->list[i]);
        }
        this->n = 0;
    }
    void add(regex_t *re) {
        if (this->n < 128) this->list[this->n++] = re;
    }
};

class QParser {
    Token toks[MAX_TOKENS];
    int ntok;
    int pos;
    QArena *arena;
    RegexTrack *regexes;
    char err[256];
    int failed;

    QParser(QArena *arena, RegexTrack *rt) {
        this->ntok = 0;
        this->pos = 0;
        this->arena = arena;
        this->regexes = rt;
        this->err[0] = 0;
        this->failed = 0;
    }
    void drop(void) { }



    void error(const char *fmt, ...) {
    if (this->failed) return;
    this->failed = 1;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(this->err, sizeof(this->err), fmt, ap);
    va_end(ap);
}

    Token *peek(void) { return &this->toks[this->pos < this->ntok ? this->pos : this->ntok - 1]; }
    Token *next(void) {
    Token *t = this->peek();
    if (this->pos < this->ntok - 1) this->pos++;
    return t;
}
    int is(TokKind k) { return this->peek()->kind == k; }
    int accept(TokKind k) {
    if (this->is(k)) { this->next(); return 1; }
    return 0;
}

    int tokenize(const char *src) {
    this->ntok = 0;
    const char *s = src;
    while (*s) {
        while (*s && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')) s++;
        if (!*s) break;
        if (this->ntok >= MAX_TOKENS - 1) { this->error( "query is too long"); return -1; }
        Token *t = &this->toks[this->ntok];
        memset(t, 0, sizeof(*t));
        char c = *s;
        if (c == '{') { t->kind = T_LBRACE; s++; this->ntok++; continue; }
        if (c == '}') { t->kind = T_RBRACE; s++; this->ntok++; continue; }
        if (c == '(') { t->kind = T_LPAREN; s++; this->ntok++; continue; }
        if (c == ')') { t->kind = T_RPAREN; s++; this->ntok++; continue; }
        if (c == '[') { t->kind = T_LBRACKET; s++; this->ntok++; continue; }
        if (c == ']') { t->kind = T_RBRACKET; s++; this->ntok++; continue; }
        if (c == ',') { t->kind = T_COMMA; s++; this->ntok++; continue; }
        if (c == '+') { t->kind = T_PLUS; s++; this->ntok++; continue; }
        if (c == '-') { t->kind = T_MINUS; s++; this->ntok++; continue; }
        if (c == '*') { t->kind = T_MUL; s++; this->ntok++; continue; }
        if (c == '/') { t->kind = T_DIV; s++; this->ntok++; continue; }
        if (c == '%') { t->kind = T_MOD; s++; this->ntok++; continue; }
        if (c == '^') { t->kind = T_POW; s++; this->ntok++; continue; }
        if (c == '=') {
            if (s[1] == '=') { t->kind = T_EQ; s += 2; }
            else if (s[1] == '~') { t->kind = T_RE; s += 2; }
            else { t->kind = T_EQ; s += 1; }
            this->ntok++;
            continue;
        }
        if (c == '!' && s[1] == '=') { t->kind = T_NEQ; s += 2; this->ntok++; continue; }
        if (c == '!' && s[1] == '~') { t->kind = T_NRE; s += 2; this->ntok++; continue; }
        if (c == '"' || c == '\'') {
            char quote = c;
            s++;
            size_t n = 0;
            while (*s && *s != quote) {
                char ch = *s;
                if (ch == '\\') {
                    s++;
                    if (!*s) break;
                    if (*s == 'n') ch = '\n';
                    else if (*s == '\\') ch = '\\';
                    else if (*s == '"') ch = '"';
                    else if (*s == '\'') ch = '\'';
                    else { this->error( "unknown escape in string literal"); return -1; }
                }
                if (n + 1 >= sizeof(t->text)) { this->error( "string literal too long"); return -1; }
                t->text[n++] = ch;
                s++;
            }
            if (*s != quote) { this->error( "unterminated string literal"); return -1; }
            s++;
            t->text[n] = 0;
            t->kind = T_STRING;
            this->ntok++;
            continue;
        }
        if (isdigit((unsigned char)c) || (c == '.' && isdigit((unsigned char)s[1]))) {
            const char *start = s;
            while (*s && (isalnum((unsigned char)*s) || *s == '.' || *s == '_')) s++;
            size_t n = (size_t)(s - start);
            if (n >= sizeof(t->text)) { this->error( "number too long"); return -1; }
            memcpy(t->text, start, n);
            t->text[n] = 0;
            int64_t dur = 0;
            if (parse_duration_ms(t->text, &dur) == 0) {
                t->kind = T_DURATION;
                t->dur_ms = dur;
            } else {
                CPLUS_NULLABLE char *end = NULL;
                double v = strtod(t->text, &end);
                if (end == t->text || *end != 0) { this->error( "invalid number '%s'", t->text); return -1; }
                t->kind = T_NUMBER;
                t->num = v;
            }
            this->ntok++;
            continue;
        }
        if (valid_metric_start(c)) {
            const char *start = s;
            while (*s && valid_metric_char(*s)) s++;
            size_t n = (size_t)(s - start);
            if (n >= sizeof(t->text)) { this->error( "identifier too long"); return -1; }
            memcpy(t->text, start, n);
            t->text[n] = 0;
            t->kind = T_IDENT;
            this->ntok++;
            continue;
        }
        this->error( "unexpected character '%c' in query", c);
        return -1;
    }
    this->toks[this->ntok].kind = T_EOF;
    this->toks[this->ntok].text[0] = 0;
    this->ntok++;
    return 0;
}


    int parse_label_list(Expr *e, int *is_by, int *has_clause) {
    if (!(this->is(T_IDENT) && (strcmp(this->peek()->text, "by") == 0 || strcmp(this->peek()->text, "without") == 0))) {
        *has_clause = 0;
        return 0;
    }
    *has_clause = 1;
    Token *kw = this->next();
    *is_by = strcmp(kw->text, "by") == 0;
    if (!this->accept(T_LPAREN)) { this->error( "expected '(' after %s", kw->text); return -1; }
    e->nby = 0;
    if (!this->is(T_RPAREN)) {
        for (;;) {
            if (!this->is(T_IDENT)) { this->error( "expected label name in grouping clause"); return -1; }
            if (e->nby >= MAX_LABELS) { this->error( "too many grouping labels"); return -1; }
            cstr_copy(e->by_labels[e->nby], MAX_LNAME, this->next()->text);
            e->nby++;
            if (this->accept(T_COMMA)) continue;
            break;
        }
    }
    if (!this->accept(T_RPAREN)) { this->error( "expected ')' after grouping labels"); return -1; }
    return 0;
}

    int parse_matchers(Expr *e) {
    if (!this->accept(T_LBRACE)) return 0;
    for (;;) {
        if (this->accept(T_RBRACE)) break;
        if (e->nmatchers >= MAX_MATCHERS) { this->error( "too many label matchers"); return -1; }
        if (!this->is(T_IDENT)) { this->error( "expected label name in selector"); return -1; }
        Matcher *m = &e->matchers[e->nmatchers];
        cstr_copy(m->label, MAX_LNAME, this->next()->text);
        if (this->accept(T_EQ)) m->op = M_EQ;
        else if (this->accept(T_NEQ)) m->op = M_NEQ;
        else if (this->accept(T_RE)) m->op = M_RE;
        else if (this->accept(T_NRE)) m->op = M_NRE;
        else { this->error( "expected =, !=, =~ or !~ in label matcher"); return -1; }
        if (!this->is(T_STRING)) { this->error( "expected quoted label value"); return -1; }
        cstr_copy(m->value, MAX_LVALUE, this->next()->text);
        if (m->op == M_RE || m->op == M_NRE) {
            char pattern[512];
            snprintf(pattern, sizeof(pattern), "^(%s)$", m->value);
            if (regcomp(&m->re, pattern, REG_EXTENDED | REG_NOSUB) != 0) {
                this->error( "invalid regular expression '%s'", m->value);
                return -1;
            }
            m->has_re = 1;
            this->regexes->add(&m->re);
        }
        e->nmatchers++;
        if (this->accept(T_COMMA)) continue;
        if (this->accept(T_RBRACE)) break;
        this->error( "expected ',' or '}' in label selector");
        return -1;
    }
    return 0;
}

    int parse_range_suffix(Expr *e) {
    if (this->accept(T_LBRACKET)) {
        if (!this->is(T_DURATION)) { this->error( "expected duration inside [...]"); return -1; }
        e->range_ms = this->next()->dur_ms;
        if (e->range_ms <= 0) { this->error( "range duration must be positive"); return -1; }
        e->has_range = 1;
        if (!this->accept(T_RBRACKET)) { this->error( "expected ']' after range duration"); return -1; }
    }
    if (this->is(T_IDENT) && strcmp(this->peek()->text, "offset") == 0) {
        this->next();
        if (!this->is(T_DURATION)) { this->error( "expected duration after offset"); return -1; }
        int64_t off = this->next()->dur_ms;
        if (off < 0) { this->error( "offset must not be negative"); return -1; }
        e->offset_ms = off;
    }
    return 0;
}

    CPLUS_NULLABLE Expr *parse_selector(CPLUS_NULLABLE const char *name) {
    Expr *e = (Expr *)this->arena->alloc(sizeof(Expr));
    if (e == NULL) { this->error( "query is too complex"); return NULL; }
    e->kind = E_SELECTOR;
    if (name != NULL) cstr_copy(e->name, MAX_METRIC, name);
    if (this->parse_matchers(e) != 0) return NULL;
    if (this->parse_range_suffix(e) != 0) return NULL;
    if (e->name[0] == 0 && e->nmatchers == 0) {
        this->error( "empty selector: expected a metric name or label matchers");
        return NULL;
    }
    return e;
}

    CPLUS_NULLABLE Expr *make_binary(char op, Expr *l, Expr *r) {
    Expr *e = (Expr *)this->arena->alloc(sizeof(Expr));
    if (e == NULL) { this->error( "query is too complex"); return NULL; }
    e->kind = E_BINARY;
    e->op = op;
    e->left = l;
    e->right = r;
    return e;
}


    CPLUS_NULLABLE Expr *parse_primary(void) {
    Token *t = this->peek();
    if (t->kind == T_NUMBER) {
        this->next();
        Expr *e = (Expr *)this->arena->alloc(sizeof(Expr));
        if (e == NULL) { this->error( "query is too complex"); return NULL; }
        e->kind = E_NUM;
        e->num = t->num;
        return e;
    }
    if (this->accept(T_LPAREN)) {
        Expr *e = this->parse_expr();
        if (e == NULL) return NULL;
        if (!this->accept(T_RPAREN)) { this->error( "expected ')'"); return NULL; }
        return e;
    }
    if (t->kind == T_LBRACE) {
        return this->parse_selector(NULL);
    }
    if (t->kind == T_IDENT) {
        char ident[256];
        cstr_copy(ident, sizeof(ident), t->text);
        this->next();
        int is_agg = strcmp(ident, "sum") == 0 || strcmp(ident, "avg") == 0 ||
                     strcmp(ident, "min") == 0 || strcmp(ident, "max") == 0 ||
                     strcmp(ident, "count") == 0;
        int is_func = strcmp(ident, "rate") == 0 || strcmp(ident, "irate") == 0 ||
                      strcmp(ident, "increase") == 0 || strcmp(ident, "delta") == 0;
        int follows_call = this->is(T_LPAREN) ||
                           (this->is(T_IDENT) && (strcmp(this->peek()->text, "by") == 0 ||
                                                   strcmp(this->peek()->text, "without") == 0));
        if (is_agg && follows_call) {
            Expr *e = (Expr *)this->arena->alloc(sizeof(Expr));
            if (e == NULL) { this->error( "query is too complex"); return NULL; }
            e->kind = E_AGG;
            if (strcmp(ident, "sum") == 0) e->agg = AGG_SUM;
            else if (strcmp(ident, "avg") == 0) e->agg = AGG_AVG;
            else if (strcmp(ident, "min") == 0) e->agg = AGG_MIN;
            else if (strcmp(ident, "max") == 0) e->agg = AGG_MAX;
            else e->agg = AGG_COUNT;
            int is_by = 0, has_clause = 0;
            if (this->parse_label_list(e, &is_by, &has_clause) != 0) return NULL;
            if (has_clause) e->without = !is_by;
            if (!this->accept(T_LPAREN)) { this->error( "expected '(' after aggregation"); return NULL; }
            e->arg = this->parse_expr();
            if (e->arg == NULL) return NULL;
            if (!this->accept(T_RPAREN)) { this->error( "expected ')' after aggregation argument"); return NULL; }
            if (!has_clause) {
                int is_by2 = 0, has2 = 0;
                if (this->parse_label_list(e, &is_by2, &has2) != 0) return NULL;
                if (has2) e->without = !is_by2;
            }
            return e;
        }
        if (is_func && follows_call) {
            Expr *e = (Expr *)this->arena->alloc(sizeof(Expr));
            if (e == NULL) { this->error( "query is too complex"); return NULL; }
            e->kind = E_CALL;
            cstr_copy(e->func, sizeof(e->func), ident);
            if (!this->accept(T_LPAREN)) { this->error( "expected '(' after function name"); return NULL; }
            e->arg = this->parse_expr();
            if (e->arg == NULL) return NULL;
            if (!this->accept(T_RPAREN)) { this->error( "expected ')' after function argument"); return NULL; }
            return e;
        }
        if (follows_call) {
            this->error( "unknown function '%s'", ident);
            return NULL;
        }
        return this->parse_selector(ident);
    }
    this->error( "unexpected token in query");
    return NULL;
}

    CPLUS_NULLABLE Expr *parse_unary(void) {
    if (this->accept(T_MINUS)) {
        Expr *inner = this->parse_unary();
        if (inner == NULL) return NULL;
        Expr *e = (Expr *)this->arena->alloc(sizeof(Expr));
        if (e == NULL) { this->error( "query is too complex"); return NULL; }
        e->kind = E_NEG;
        e->arg = inner;
        return e;
    }
    if (this->accept(T_PLUS)) return this->parse_unary();
    return this->parse_primary();
}

    CPLUS_NULLABLE Expr *parse_mul(void) {
    Expr *left = this->parse_unary();
    if (left == NULL) return NULL;
    for (;;) {
        char op = 0;
        if (this->accept(T_MUL)) op = '*';
        else if (this->accept(T_DIV)) op = '/';
        else if (this->accept(T_MOD)) op = '%';
        else break;
        Expr *right = this->parse_unary();
        if (right == NULL) return NULL;
        left = this->make_binary(op, left, right);
        if (left == NULL) return NULL;
    }
    return left;
}

    CPLUS_NULLABLE Expr *parse_add(void) {
    Expr *left = this->parse_mul();
    if (left == NULL) return NULL;
    for (;;) {
        char op = 0;
        if (this->accept(T_PLUS)) op = '+';
        else if (this->accept(T_MINUS)) op = '-';
        else break;
        Expr *right = this->parse_mul();
        if (right == NULL) return NULL;
        left = this->make_binary(op, left, right);
        if (left == NULL) return NULL;
    }
    return left;
}

    CPLUS_NULLABLE Expr *parse_expr(void) {
    Expr *left = this->parse_add();
    if (left == NULL) return NULL;
    if (this->accept(T_POW)) {
        Expr *right = this->parse_unary();
        if (right == NULL) return NULL;
        left = this->make_binary('^', left, right);
    }
    return left;
}

/* parse a query string into an AST; returns NULL with err filled on error */

    CPLUS_NULLABLE Expr *parse_query(const char *src, char *err, size_t errcap) {
        const char *s = src;
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        if (*s == 0) {
            if (err != NULL && errcap > 0) cstr_copy(err, errcap, "empty query");
            return NULL;
        }
        if (this->tokenize(src) != 0) {
            if (err != NULL && errcap > 0) cstr_copy(err, errcap, this->err);
            return NULL;
        }
        Expr *e = this->parse_expr();
        if (e == NULL) {
            if (err != NULL && errcap > 0) cstr_copy(err, errcap, this->failed ? this->err : "invalid query");
            return NULL;
        }
        if (!this->is(T_EOF)) {
            if (err != NULL && errcap > 0) cstr_copy(err, errcap, "unexpected trailing tokens in query");
            return NULL;
        }
        return e;
    }
};

/* parse a query string into an AST; returns NULL with err filled on error */
static CPLUS_NULLABLE Expr *promql_parse(const char *src, QArena *arena, RegexTrack *rt, char *err, size_t errcap) {
    QParser p = QParser(arena, rt);
    return p.parse_query(src, err, errcap);
}

/* ------------------------------------------------------------------ */
/* PromQL evaluator                                                    */
/* ------------------------------------------------------------------ */

class QS {
    int nlabels;
    Label labels[MAX_LABELS];
    double value;
};

class QVec {
    QS *items;
    int n;
    double scalar;
};

static QS g_qbuf_a[MAX_QVEC];
static QS g_qbuf_b[MAX_QVEC];
static int g_group_count[MAX_QVEC];


static void qs_from_labels(QS *q, const Label *labels, int n, double value, int keep_name) {
    q->nlabels = 0;
    for (int i = 0; i < n && q->nlabels < MAX_LABELS; i++) {
        if (!keep_name && strcmp(labels[i].name, "__name__") == 0) continue;
        q->labels[q->nlabels++] = labels[i];
    }
    q->value = value;
}

static double apply_op(char op, double a, double b) {
    if (op == '+') return a + b;
    if (op == '-') return a - b;
    if (op == '*') return a * b;
    if (op == '/') return a / b;
    if (op == '%') return fmod(a, b);
    if (op == '^') return pow(a, b);
    return 0.0;
}


/* compare two label sets that are both sorted by label name */
static int labelset_cmp_sorted(const Label *a, int an, const Label *b, int bn) {
    if (an != bn) return an < bn ? -1 : 1;
    for (int i = 0; i < an; i++) {
        int c = strcmp(a[i].name, b[i].name);
        if (c != 0) return c;
        c = strcmp(a[i].value, b[i].value);
        if (c != 0) return c;
    }
    return 0;
}

static int qs_cmp(const void *pa, const void *pb) {
    const QS *a = (const QS *)pa;
    const QS *b = (const QS *)pb;
    return labelset_cmp_sorted(a->labels, a->nlabels, b->labels, b->nlabels);
}

class QueryEngine {
    Tsdb *db;
    char *err;
    size_t errcap;

    QueryEngine(Tsdb *db, char *err, size_t errcap) {
        this->db = db;
        this->err = err;
        this->errcap = errcap;
    }
    void drop(void) { }


    int eval_selector_instant(const Expr *e, int64_t t_ms, QVec *out) {
    int64_t t_eff = t_ms - e->offset_ms;
    out->n = 0;
    for (int i = 0; i < this->db->nseries; i++) {
        Series *s = &this->db->series[i];
        if (!s->used || !e->matches(s)) continue;
    int have_hit = 0;
        double hit_value = 0;
        for (int k = s->count - 1; k >= 0; k--) {
            const Sample *sm = series_sample(s, k);
            if (sm->ts <= t_eff) {
                if (sm->ts >= t_eff - LOOKBACK_MS) { have_hit = 1; hit_value = sm->value; }
                break;
            }
        }
        if (!have_hit) continue;
        if (out->n >= MAX_QVEC) break;
        QS *q = &out->items[out->n++];
        qs_from_labels(q, s->labels, s->nlabels, hit_value, 1);
    }
    return 0;
}

    int eval_call(const Expr *e, int64_t t_ms, QVec *out) {
    const Expr *sel = e->arg;
    if (sel == NULL || sel->kind != E_SELECTOR || !sel->has_range) {
        cstr_copy(this->err, this->errcap, "function argument must be a range selector like metric[1m]");
        return -1;
    }
    int64_t t_eff = t_ms - sel->offset_ms;
    int64_t t0 = t_eff - sel->range_ms;
    int is_rate = strcmp(e->func, "rate") == 0;
    int is_irate = strcmp(e->func, "irate") == 0;
    int is_increase = strcmp(e->func, "increase") == 0;
    int is_delta = strcmp(e->func, "delta") == 0;
    out->n = 0;
    for (int i = 0; i < this->db->nseries; i++) {
        Series *s = &this->db->series[i];
        if (!s->used || !sel->matches(s)) continue;
        int n = 0;
        int64_t first_ts = 0, last_ts = 0, prev_ts = 0, prevprev_ts = 0;
        double first_v = 0, last_v = 0, prev_v = 0, prevprev_v = 0;
        double total = 0;
        for (int k = 0; k < s->count; k++) {
            const Sample *sm = series_sample(s, k);
            if (sm->ts <= t0) continue;
            if (sm->ts > t_eff) break;
            if (n == 0) {
                first_ts = sm->ts;
                first_v = sm->value;
            } else if (sm->value >= prev_v) {
                total += sm->value - prev_v;
            } else {
                total += sm->value; /* counter reset */
            }
            prevprev_ts = prev_ts;
            prevprev_v = prev_v;
            prev_ts = sm->ts;
            prev_v = sm->value;
            last_ts = sm->ts;
            last_v = sm->value;
            n++;
        }
        if (n < 2) continue;
        double span = (double)(last_ts - first_ts) / 1000.0;
        double value = 0;
        if (is_rate || is_increase) {
            if (span <= 0) continue;
            value = is_rate ? total / span : total;
        } else if (is_irate) {
            double dt = (double)(last_ts - prevprev_ts) / 1000.0;
            if (dt <= 0) continue;
            double dv = last_v >= prevprev_v ? last_v - prevprev_v : last_v;
            value = dv / dt;
        } else if (is_delta) {
            value = last_v - first_v;
        }
        if (out->n >= MAX_QVEC) break;
        QS *q = &out->items[out->n++];
        qs_from_labels(q, s->labels, s->nlabels, value, 0);
    }
    return 0;
}


    int eval_agg(QVec *child, const Expr *e, QVec *out, int slot) {
    out->n = 0;
    for (int i = 0; i < child->n; i++) {
        QS *in = &child->items[i];
        Label gl[MAX_LABELS];
        int gn = 0;
        int skip = 0;
        if (e->nby > 0 && !e->without) {
            for (int k = 0; k < e->nby; k++) {
                int found = 0;
                for (int j = 0; j < in->nlabels; j++) {
                    if (strcmp(in->labels[j].name, e->by_labels[k]) == 0) {
                        gl[gn++] = in->labels[j];
                        found = 1;
                        break;
                    }
                }
                if (!found) { skip = 1; break; }
            }
        } else if (e->without) {
            for (int j = 0; j < in->nlabels; j++) {
                if (strcmp(in->labels[j].name, "__name__") == 0) continue;
                if (!e->exclude_label(in->labels[j].name)) gl[gn++] = in->labels[j];
            }
        }
        if (skip) continue;
        sort_labels(gl, gn);
        int gi = -1;
        for (int k = 0; k < out->n; k++) {
            if (labelset_cmp_sorted(out->items[k].labels, out->items[k].nlabels, gl, gn) == 0) {
                gi = k;
                break;
            }
        }
        if (gi < 0) {
            if (out->n >= MAX_QVEC) { cstr_copy(this->err, this->errcap, "aggregation produced too many groups"); return -1; }
            gi = out->n++;
            QS *q = &out->items[gi];
            q->nlabels = gn;
            if (gn > 0) memcpy(q->labels, gl, (size_t)gn * sizeof(Label));
            q->value = 0;
            g_group_count[gi] = 0;
            if (e->agg == AGG_MIN || e->agg == AGG_MAX) {
                q->value = in->value;
            } else if (e->agg == AGG_COUNT) {
                q->value = 1;
                g_group_count[gi] = 1;
                continue;
            } else {
                q->value = in->value;
                g_group_count[gi] = 1;
                continue;
            }
        } else if (e->agg == AGG_SUM || e->agg == AGG_AVG) {
            out->items[gi].value += in->value;
        } else if (e->agg == AGG_MIN) {
            if (in->value < out->items[gi].value) out->items[gi].value = in->value;
        } else if (e->agg == AGG_MAX) {
            if (in->value > out->items[gi].value) out->items[gi].value = in->value;
        } else if (e->agg == AGG_COUNT) {
            out->items[gi].value += 1;
        }
        g_group_count[gi]++;
    }
    if (e->agg == AGG_AVG) {
        for (int k = 0; k < out->n; k++) {
            if (g_group_count[k] > 0) out->items[k].value /= (double)g_group_count[k];
        }
    }
    if (out->n > 1) qsort(out->items, (size_t)out->n, sizeof(QS), qs_cmp);
    (void)slot;
    return 0;
}

    int eval(Expr *e, int64_t t_ms, int slot, QVec *out, int *is_scalar) {
    out->items = slot == 0 ? g_qbuf_a : g_qbuf_b;
    out->n = 0;
    out->scalar = 0;
    *is_scalar = 0;
    if (e->kind == E_NUM) {
        out->scalar = e->num;
        *is_scalar = 1;
        return 0;
    }
    if (e->kind == E_NEG) {
        double sv = 0;
        if (e->scalar_value(&sv)) {
            out->scalar = sv;
            *is_scalar = 1;
            return 0;
        }
        QVec child;
        int cscalar = 0;
        if (this->eval(e->arg, t_ms, slot ^ 1, &child, &cscalar) != 0) return -1;
        if (cscalar) { out->scalar = -child.scalar; *is_scalar = 1; return 0; }
        for (int i = 0; i < child.n; i++) {
            out->items[out->n] = child.items[i];
            out->items[out->n].value = -out->items[out->n].value;
            out->n++;
        }
        return 0;
    }
    if (e->kind == E_BINARY) {
        double sv = 0;
        if (e->scalar_value(&sv)) {
            out->scalar = sv;
            *is_scalar = 1;
            return 0;
        }
        double lconst = 0, rconst = 0;
        int lscalar = e->left->scalar_value(&lconst);
        int rscalar = e->right->scalar_value(&rconst);
        if (!lscalar && !rscalar) {
            cstr_copy(this->err, this->errcap, "vector matching is not supported (one side must be a scalar)");
            return -1;
        }
        Expr *vexpr = lscalar ? e->right : e->left;
        QVec child;
        int cscalar = 0;
        if (this->eval(vexpr, t_ms, slot ^ 1, &child, &cscalar) != 0) return -1;
        if (cscalar) {
            out->scalar = lscalar ? apply_op(e->op, lconst, child.scalar)
                                  : apply_op(e->op, child.scalar, rconst);
            *is_scalar = 1;
            return 0;
        }
        for (int i = 0; i < child.n; i++) {
            out->items[out->n] = child.items[i];
            double lhs = lscalar ? lconst : child.items[i].value;
            double rhs = lscalar ? child.items[i].value : rconst;
            out->items[out->n].value = apply_op(e->op, lhs, rhs);
            out->n++;
        }
        return 0;
    }
    if (e->kind == E_SELECTOR) {
        if (e->has_range) {
            cstr_copy(this->err, this->errcap, "range selector must be wrapped in a function such as rate()");
            return -1;
        }
        return this->eval_selector_instant(e, t_ms, out);
    }
    if (e->kind == E_CALL) {
        return this->eval_call(e, t_ms, out);
    }
    if (e->kind == E_AGG) {
        QVec child;
        int cscalar = 0;
        if (this->eval(e->arg, t_ms, slot ^ 1, &child, &cscalar) != 0) return -1;
        if (cscalar) {
            cstr_copy(this->err, this->errcap, "aggregation argument must be an instant vector");
            return -1;
        }
        return this->eval_agg(&child, e, out, slot);
    }
    (void)this->err;
    (void)this->errcap;
    return -1;
}

};

/* ------------------------------------------------------------------ */
/* URL parsing and a minimal HTTP/1.1 client                           */
/* ------------------------------------------------------------------ */

class UrlParts {
    char scheme[8];
    char host[256];
    int port;
    char path[1024];

    UrlParts(void) {
        this->scheme[0] = 0;
        this->host[0] = 0;
        this->port = 0;
        this->path[0] = 0;
    }
    void drop(void) { }

    int parse(const char *url, char *err, size_t errcap) {
        cstr_copy(this->scheme, sizeof(this->scheme), "http");
        const char *p = url;
        const char *sep = strstr(url, "://");
        if (sep != NULL) {
            size_t sl = (size_t)(sep - url);
            if (sl == 0 || sl >= sizeof(this->scheme)) { cstr_copy(err, errcap, "bad URL scheme"); return -1; }
            memcpy(this->scheme, url, sl);
            this->scheme[sl] = 0;
            for (size_t qi = 0; this->scheme[qi]; qi++) this->scheme[qi] = (char)tolower((unsigned char)this->scheme[qi]);
            p = sep + 3;
        }
        if (strcmp(this->scheme, "http") != 0) {
            snprintf(err, errcap, "unsupported URL scheme '%s' (only http:// is supported)", this->scheme);
            return -1;
        }
        const char *end = p + strlen(p);
        const char *slash = strchr(p, '/');
        const char *qmark = strchr(p, '?');
        const char *auth_end = end;
        if (slash != NULL && slash < auth_end) auth_end = slash;
        if (qmark != NULL && qmark < auth_end) auth_end = qmark;
        size_t al = (size_t)(auth_end - p);
        if (al == 0 || al >= 256) { cstr_copy(err, errcap, "bad URL host"); return -1; }
        char auth[256];
        memcpy(auth, p, al);
        auth[al] = 0;
        if (strchr(auth, '@') != NULL) {
            cstr_copy(err, errcap, "URL userinfo is not supported");
            return -1;
        }
        int port = 80;
        char *colon = strrchr(auth, ':');
        if (colon != NULL) {
            *colon = 0;
            const char *ps = colon + 1;
            if (*ps == 0) { cstr_copy(err, errcap, "bad URL port"); return -1; }
            CPLUS_NULLABLE char *pend = NULL;
            long pv = strtol(ps, &pend, 10);
            if (pend == ps || *pend != 0 || pv <= 0 || pv > 65535) {
                cstr_copy(err, errcap, "bad URL port");
                return -1;
            }
            port = (int)pv;
        }
        if (auth[0] == 0) { cstr_copy(err, errcap, "bad URL host"); return -1; }
        cstr_copy(this->host, sizeof(this->host), auth);
        this->port = port;
        if (*auth_end == 0) cstr_copy(this->path, sizeof(this->path), "/");
        else if (*auth_end == '?') snprintf(this->path, sizeof(this->path), "/%s", auth_end);
        else cstr_copy(this->path, sizeof(this->path), auth_end);
        return 0;
    }
};

static void url_encode(SBuf *b, const char *s) {
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') b->putc( (char)c);
        else {
            char enc[3];
            enc[0] = '%';
            enc[1] = hex[c >> 4];
            enc[2] = hex[c & 15];
            b->append_n( enc, 3);
        }
    }
}

static int wait_fd(int fd, short events, int timeout_ms) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    for (;;) {
        int pr = poll(&pfd, 1, timeout_ms);
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) return 0;
        return (pfd.revents & (events | POLLERR | POLLHUP)) ? 1 : 0;
    }
}

static int send_all(int fd, const char *buf, size_t len, int timeout_ms) {
    size_t sent = 0;
    while (sent < len) {
        if (!wait_fd(fd, POLLOUT, timeout_ms)) return -1;
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n > 0) sent += (size_t)n;
        else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        else return -1;
    }
    return 0;
}

class HttpResp {
    int status;
    string<arena> body_buf;
    char error[256];

    HttpResp(void) {
        this->status = 0;
        this->error[0] = 0;
    }
    void drop(void) { this->body_buf.drop(); }
    void body_reset(void) { this->body_buf.clear(); }
    void body_append(const char *s, size_t n) {
        for (size_t i = 0; i < n; i++) this->body_buf.push_back(s[i]);
    }
    size_t body_len(void) { return this->body_buf.len(); }
    const char *body_cstr(void) {
        const char *p = this->body_buf.c_str();
        if (p == NULL) return "";
        return p;
    }

    /* fetch an http:// URL. Returns 0 when an HTTP response was received (any
     * status), -1 on transport failure with the reason in error. */
    int get(const char *url, int timeout_ms) {
        this->status = 0;
        this->body_reset();
        this->error[0] = 0;
        UrlParts u;
        if (u.parse(url, this->error, sizeof(this->error)) != 0) return -1;

        char portstr[16];
        snprintf(portstr, sizeof(portstr), "%d", u.port);
        struct addrinfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo *res = nullptr;
        int gai = getaddrinfo(u.host, portstr, &hints, &res);
        if (gai != 0) {
            snprintf(this->error, sizeof(this->error), "resolve %s: %s", u.host, gai_strerror(gai));
            return -1;
        }
        int fd = -1;
        int last_errno = 0;
        for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
            fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (fd < 0) { last_errno = errno; continue; }
            int flags = fcntl(fd, F_GETFL, 0);
            if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
            int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
            if (rc == 0) break;
            if (errno == EINPROGRESS) {
                if (wait_fd(fd, POLLOUT, timeout_ms)) {
                    int soerr = 0;
                    socklen_t slen = sizeof(soerr);
                    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) == 0 && soerr == 0) break;
                    last_errno = soerr ? soerr : ETIMEDOUT;
                } else {
                    last_errno = ETIMEDOUT;
                }
            } else {
                last_errno = errno;
            }
            close(fd);
            fd = -1;
        }
        freeaddrinfo(res);
        if (fd < 0) {
            snprintf(this->error, sizeof(this->error), "connect %s:%d failed (errno %d)", u.host, u.port, last_errno);
            return -1;
        }

        SBuf req;
        if (u.port == 80) req.appendf("GET %s HTTP/1.1\r\nHost: %s\r\n", u.path, u.host);
        else req.appendf("GET %s HTTP/1.1\r\nHost: %s:%d\r\n", u.path, u.host, u.port);
        req.append("User-Agent: cprometheus/" CPROM_VERSION "\r\n");
        req.append("Accept: text/plain;version=0.0.4;q=1,*/*;q=0.1\r\n");
        req.append("Accept-Encoding: identity\r\nConnection: close\r\n\r\n");
        if (send_all(fd, req.c_str(), req.len(), timeout_ms) != 0) {
            snprintf(this->error, sizeof(this->error), "send request failed (errno %d)", errno);
            req.drop();
            close(fd);
            return -1;
        }
        req.drop();

        SBuf raw;
        char tmp[8192];
        int failed = 0;
        for (;;) {
            int ready = wait_fd(fd, POLLIN, timeout_ms);
            if (!ready) {
                if (raw.len() == 0) { snprintf(this->error, sizeof(this->error), "read timed out after %dms", timeout_ms); failed = 1; }
                break;
            }
            ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
            if (n > 0) {
                if (raw.len() + (size_t)n > (size_t)MAX_SCRAPE_BODY + 65536) {
                    snprintf(this->error, sizeof(this->error), "response exceeds %ld bytes", MAX_SCRAPE_BODY);
                    failed = 1;
                    break;
                }
                if (raw.append_n(tmp, (size_t)n) != 0) { failed = 1; cstr_copy(this->error, sizeof(this->error), "out of memory"); break; }
            } else if (n == 0) {
                break;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                continue;
            } else {
                snprintf(this->error, sizeof(this->error), "recv failed (errno %d)", errno);
                failed = 1;
                break;
            }
        }
        close(fd);
        if (failed) { raw.drop(); return -1; }
        if (raw.len() == 0) { cstr_copy(this->error, sizeof(this->error), "empty response"); raw.drop(); return -1; }

        /* status line */
        CPLUS_NULLABLE char *hdr_end = NULL;
        const char *rawp = raw.c_str();
        for (size_t i = 0; i + 3 < raw.len(); i++) {
            if (rawp[i] == '\r' && rawp[i + 1] == '\n' && rawp[i + 2] == '\r' && rawp[i + 3] == '\n') {
                hdr_end = (char *)(rawp + i);
                break;
            }
        }
        if (hdr_end == NULL) {
            cstr_copy(this->error, sizeof(this->error), "malformed HTTP response (no header terminator)");
            raw.drop();
            return -1;
        }
        if (raw.len() < 12 || strncmp(rawp, "HTTP/1.", 7) != 0) {
            cstr_copy(this->error, sizeof(this->error), "malformed HTTP status line");
            raw.drop();
            return -1;
        }
        const char *sp = strchr(rawp, ' ');
        if (sp == NULL) { cstr_copy(this->error, sizeof(this->error), "malformed HTTP status line"); raw.drop(); return -1; }
        int status = atoi(sp + 1);
        if (status < 100 || status > 999) { cstr_copy(this->error, sizeof(this->error), "malformed HTTP status code"); raw.drop(); return -1; }
        size_t head_len = (size_t)(hdr_end - rawp) + 4;
        const char *body_start = rawp + head_len;
        size_t body_avail = raw.len() - head_len;

        int chunked = 0;
        long long content_len = -1;
        /* scan headers line by line */
        const char *hp = rawp;
        const char *hend = hdr_end;
        {
            const char *nl = strstr(hp, "\r\n");
            if (nl != NULL) hp = nl + 2;
            while (hp < hend) {
                const char *le = strstr(hp, "\r\n");
                if (le == NULL || le > hend) break;
                char line[512];
                size_t ln = (size_t)(le - hp);
                if (ln >= sizeof(line)) ln = sizeof(line) - 1;
                memcpy(line, hp, ln);
                line[ln] = 0;
                const char *colonp = strchr(line, ':');
                if (colonp != NULL) {
                    char key[64];
                    size_t kl = (size_t)(colonp - line);
                    if (kl >= sizeof(key)) kl = sizeof(key) - 1;
                    memcpy(key, line, kl);
                    key[kl] = 0;
                    const char *val = colonp + 1;
                    while (*val == ' ' || *val == '\t') val++;
                    if (strcasecmp(key, "transfer-encoding") == 0 && strcasestr(val, "chunked") != NULL) chunked = 1;
                    else if (strcasecmp(key, "content-length") == 0) content_len = atoll(val);
                    else if (strcasecmp(key, "content-encoding") == 0 && strcasestr(val, "gzip") != NULL) {
                        cstr_copy(this->error, sizeof(this->error), "gzip content encoding is not supported");
                        raw.drop();
                        return -1;
                    }
                }
                hp = le + 2;
            }
        }

        if (chunked) {
            size_t pos = 0;
            while (pos < body_avail) {
                size_t line_end = pos;
                while (line_end + 1 < body_avail && !(body_start[line_end] == '\r' && body_start[line_end + 1] == '\n')) line_end++;
                if (line_end + 1 >= body_avail) break;
                char szbuf[32];
                size_t szn = line_end - pos;
                if (szn >= sizeof(szbuf)) szn = sizeof(szbuf) - 1;
                memcpy(szbuf, body_start + pos, szn);
                szbuf[szn] = 0;
                char *semi = strchr(szbuf, ';');
                if (semi != NULL) *semi = 0;
                long chunk = strtol(szbuf, NULL, 16);
                pos = line_end + 2;
                if (chunk <= 0) break;
                if (pos + (size_t)chunk > body_avail) chunk = (long)(body_avail - pos);
                this->body_append(body_start + pos, (size_t)chunk);
                pos += (size_t)chunk;
                if (pos + 1 < body_avail && body_start[pos] == '\r' && body_start[pos + 1] == '\n') pos += 2;
            }
        } else if (content_len >= 0) {
            size_t take = body_avail;
            if ((long long)take > content_len) take = (size_t)content_len;
            this->body_append(body_start, take);
        } else {
            this->body_append(body_start, body_avail);
        }
        raw.drop();
        this->status = status;
        return 0;
    }
};

/* ------------------------------------------------------------------ */
/* scrape targets and configuration                                    */
/* ------------------------------------------------------------------ */

class Target {
    char job[64];
    char instance[160];
    char url[640];
    Label labels[MAX_LABELS];
    int nlabels;
    int64_t interval_ms;
    int64_t timeout_ms;
    int64_t next_scrape;
    int up;                    /* -1 unknown, 0 down, 1 up */
    char last_error[256];
    int64_t last_scrape_ms;
    double last_duration_s;
    int last_samples;
    int64_t scrapes;
    int64_t errors;

    void drop(void) { }
    void add_labels(const Label *extra, int nextra) {
        for (int i = 0; i < nextra && this->nlabels < MAX_LABELS; i++) {
            if (strcmp(extra[i].name, "job") == 0 || strcmp(extra[i].name, "instance") == 0) continue;
            this->labels[this->nlabels++] = extra[i];
        }
    }
};

static char g_reqbuf[65536];
class HttpReq {
    char method[16];
    char target[2048];
    char path[1024];
    char query[1024];
    char body[8192];
    int body_len;

    HttpReq(void) {
        memset(&this->method[0], 0, sizeof(this->method));
        memset(&this->target[0], 0, sizeof(this->target));
        memset(&this->path[0], 0, sizeof(this->path));
        memset(&this->query[0], 0, sizeof(this->query));
        memset(&this->body[0], 0, sizeof(this->body));
        this->body_len = 0;
    }
    void drop(void) { }

    int read(int fd, char *err, size_t errcap) {
    
    size_t len = 0;
    int hdr_end = -1;
    while (hdr_end < 0) {
        if (len >= sizeof(g_reqbuf) - 1) { cstr_copy(err, errcap, "request too large"); return -1; }
        if (!wait_fd(fd, POLLIN, 4000)) { cstr_copy(err, errcap, "request read timeout"); return -1; }
        ssize_t n = recv(fd, g_reqbuf + len, sizeof(g_reqbuf) - 1 - len, 0);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        if (n <= 0) { cstr_copy(err, errcap, "connection closed before request"); return -1; }
        len += (size_t)n;
        g_reqbuf[len] = 0;
        for (size_t i = 0; i + 3 < len; i++) {
            if (g_reqbuf[i] == '\r' && g_reqbuf[i + 1] == '\n' && g_reqbuf[i + 2] == '\r' && g_reqbuf[i + 3] == '\n') {
                hdr_end = (int)i;
                break;
            }
        }
    }
    int head_len = hdr_end + 4;
    char *line_end = strstr(g_reqbuf, "\r\n");
    if (line_end == NULL) { cstr_copy(err, errcap, "malformed request line"); return -1; }
    *line_end = 0;
    char *sp1 = strchr(g_reqbuf, ' ');
    char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
    if (sp1 == NULL || sp2 == NULL) { cstr_copy(err, errcap, "malformed request line"); return -1; }
    *sp1 = 0;
    *sp2 = 0;
    if (strlen(g_reqbuf) >= sizeof(this->method)) { cstr_copy(err, errcap, "method too long"); return -1; }
    cstr_copy(this->method, sizeof(this->method), g_reqbuf);
    cstr_copy(this->target, sizeof(this->target), sp1 + 1);
    *sp1 = ' ';
    *sp2 = ' ';
    *line_end = '\r';

    long content_len = 0;
    {
        const char *hp = g_reqbuf;
        const char *nl = strstr(hp, "\r\n");
        if (nl != NULL) hp = nl + 2;
        const char *hend = g_reqbuf + hdr_end;
        while (hp < hend) {
            const char *le = strstr(hp, "\r\n");
            if (le == NULL || le > hend) break;
            size_t ln = (size_t)(le - hp);
            if (ln > 15 && strncasecmp(hp, "content-length:", 15) == 0) {
                content_len = atol(hp + 15);
                break;
            }
            hp = le + 2;
        }
    }
    if (content_len < 0 || content_len >= (long)sizeof(this->body)) {
        cstr_copy(err, errcap, "request body too large");
        return -1;
    }
    while (len < (size_t)(head_len + content_len)) {
        if (!wait_fd(fd, POLLIN, 4000)) { cstr_copy(err, errcap, "request body timeout"); return -1; }
        ssize_t n = recv(fd, g_reqbuf + len, sizeof(g_reqbuf) - 1 - len, 0);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        if (n <= 0) { cstr_copy(err, errcap, "connection closed while reading body"); return -1; }
        len += (size_t)n;
    }
    memcpy(this->body, g_reqbuf + head_len, (size_t)content_len);
    this->body[content_len] = 0;
    this->body_len = (int)content_len;

    char *qmark = strchr(this->target, '?');
    if (qmark != NULL) {
        *qmark = 0;
        cstr_copy(this->query, sizeof(this->query), qmark + 1);
    }
    cstr_copy(this->path, sizeof(this->path), this->target);
    return 0;
    }
};

class JobCfg {
    char name[64];
    int64_t interval_ms;
    int64_t timeout_ms;
    char metrics_path[160];
    Label labels[MAX_LABELS];
    int nlabels;
    void drop(void) { }
};

static char *trim_inplace(char *s);
static void unquote_inplace(char *s);
static void strip_comment(char *s);
static int parse_inline_targets(char *list, char **items, int max_items);

class AppendCtx {
    struct App *app;
    int64_t ts;
    const Label *target_labels;
    int ntarget_labels;
};

static volatile sig_atomic_t g_stop = 0;
class MatrixRow {
    char key[768];
    int nlabels;
    Label labels[MAX_LABELS];
    CPLUS_NULLABLE double *vals;
    CPLUS_NULLABLE int64_t *tss;
    int n;
    int cap;

    void drop(void) {
        if (this->vals != NULL) free(this->vals);
        if (this->tss != NULL) free(this->tss);
        this->vals = NULL;
        this->tss = NULL;
    }
    void reset(void) {
        if (this->vals != NULL) free(this->vals);
        if (this->tss != NULL) free(this->tss);
        this->vals = NULL;
        this->tss = NULL;
        this->n = 0;
        this->cap = 0;
        this->nlabels = 0;
    }
};
static MatrixRow g_rows[MAX_MATRIX_ROWS];
static char g_qarena_mem[MAX_QUERY_ARENA];
static int sink_tsdb(void *ctx, const char *name, const Label *labels, int nlabels,
                     double value, int has_ts, int64_t ts);
static void json_escape(SBuf *b, const char *s);
static void json_labels(SBuf *b, const Label *labels, int n);
static void json_ts_value(SBuf *b, int64_t ts_ms, double value);
static void iso_time(int64_t ms, char *out, size_t cap);
static void respond_json_error(SBuf *out, int status, const char *errtype, const char *msg);
static int url_decode_n(const char *in, size_t n, char *out, size_t cap);
static int qparam(const char *qs, const char *key, char *out, size_t cap);
static int parse_time_param(const char *s, int64_t *out_ms);
static int parse_step_param(const char *s, int64_t *out_ms);
static int collect_params(const char *qs, const char *key, char out[][1024], int *count, int max);
static int has_label_in(const Label *labels, int n, const char *name);
static void append_expo_labels(SBuf *b, const Label *labels, int n);
static void append_ui_html(SBuf *b);
static void respond_raw(SBuf *out, int status, const char *reason, const char *ctype,
                        const char *body, size_t len);
static void client_send(int fd, SBuf *out);
static int bind_listener(const char *host, int port);

class App {
    Tsdb db;
    Target targets[MAX_TARGETS];
    int ntargets;
    pthread_mutex_t mu;
    char listen_host[64];
    int listen_port;
    int64_t started_ms;
    int64_t scrape_interval_ms;
    int64_t scrape_timeout_ms;
    int retention;
    int verbose;
    int64_t scrapes_total;
    int64_t scrape_errors_total;
    int64_t http_requests_total;
    int64_t queries_total;

    App(void) {
        this->db.series = NULL;
        this->db.nseries = 0;
        this->db.hash = NULL;
        this->db.retention = 0;
        this->db.ingested = 0;
        this->db.dropped = 0;
        this->db.rejected = 0;
        this->db.out_of_order = 0;
        memset(&this->targets[0], 0, sizeof(this->targets));
        this->ntargets = 0;
        memset(&this->mu, 0, sizeof(this->mu));
        memset(&this->listen_host[0], 0, sizeof(this->listen_host));
        this->listen_port = 0;
        this->started_ms = 0;
        this->scrape_interval_ms = 0;
        this->scrape_timeout_ms = 0;
        this->retention = 0;
        this->verbose = 0;
        this->scrapes_total = 0;
        this->scrape_errors_total = 0;
        this->http_requests_total = 0;
        this->queries_total = 0;
    }
    void drop(void) { }

int add_target(const char *job, const char *spec, const char *metrics_path,
                      int64_t interval_ms, int64_t timeout_ms, const Label *extra, int nextra,
                      char *err, size_t errcap) {
    if (this->ntargets >= MAX_TARGETS) {
        snprintf(err, errcap, "too many targets (max %d)", MAX_TARGETS);
        return -1;
    }
    char base[512];
    char path[160];
    char instance[160];
    cstr_copy(path, sizeof(path), metrics_path && metrics_path[0] ? metrics_path : "/metrics");
    if (strstr(spec, "://") != NULL) {
        UrlParts u;
        char uerr[128];
        if (u.parse(spec, uerr, sizeof(uerr)) != 0) {
            snprintf(err, errcap, "bad target '%s': %s", spec, uerr);
            return -1;
        }
        snprintf(instance, sizeof(instance), "%s:%d", u.host, u.port);
        if (strcmp(spec + strlen(spec) - strlen(u.path), u.path) == 0 && strcmp(u.path, "/") != 0) {
            /* a URL with an explicit path uses that path */
            if (strchr(spec, '?') != NULL || strcmp(u.path, "/metrics") != 0) cstr_copy(path, sizeof(path), u.path);
        }
        snprintf(base, sizeof(base), "http://%s:%d", u.host, u.port);
    } else {
        /* host:port (port optional defaults to 80 only if empty) */
        const char *colon = strrchr(spec, ':');
        if (colon == NULL) {
            snprintf(err, errcap, "bad target '%s': expected host:port or http://host:port", spec);
            return -1;
        }
        int port = atoi(colon + 1);
        if (port <= 0 || port > 65535) {
            snprintf(err, errcap, "bad target '%s': invalid port", spec);
            return -1;
        }
        cstr_copy(instance, sizeof(instance), spec);
        snprintf(base, sizeof(base), "http://%s", spec);
    }
    Target *t = &this->targets[this->ntargets];
    memset(t, 0, sizeof(*t));
    cstr_copy(t->job, sizeof(t->job), job);
    cstr_copy(t->instance, sizeof(t->instance), instance);
    cstr_copy(t->labels[0].name, MAX_LNAME, "job");
    cstr_copy(t->labels[0].value, MAX_LVALUE, job);
    cstr_copy(t->labels[1].name, MAX_LNAME, "instance");
    cstr_copy(t->labels[1].value, MAX_LVALUE, instance);
    t->nlabels = 2;
    t->add_labels(extra, nextra);
    snprintf(t->url, sizeof(t->url), "%s%s", base, path);
    t->interval_ms = interval_ms > 0 ? interval_ms : this->scrape_interval_ms;
    t->timeout_ms = timeout_ms > 0 ? timeout_ms : this->scrape_timeout_ms;
    if (t->timeout_ms > t->interval_ms) t->timeout_ms = t->interval_ms;
    t->next_scrape = now_ms();
    t->up = -1;
    this->ntargets++;
    return 0;
}

int flush_pending_targets(JobCfg *job, char pending[][256], int *npending,
                                 char *err, size_t errcap) {
    for (int k = 0; k < *npending; k++) {
        if (this->add_target(job->name, pending[k], job->metrics_path, job->interval_ms,
                       job->timeout_ms, job->labels, job->nlabels, err, errcap) != 0) {
            *npending = 0;
            return -1;
        }
    }
    *npending = 0;
    return 0;
}

int load_config(const char *path, char *err, size_t errcap) {
    FILE *f = fopen(path, "rb");
    if (f == (FILE *)0) {
        snprintf(err, errcap, "cannot open config '%s': %s", path, strerror(errno));
        return -1;
    }
    SBuf buf;
    
    char tmp[4096];
    size_t got;
    while ((got = fread(tmp, 1, sizeof(tmp), f)) > 0) {
        if (buf.append_n( tmp, got) != 0) { fclose(f); buf.drop(); cstr_copy(err, errcap, "out of memory"); return -1; }
        if (buf.len() > 1024 * 1024) { fclose(f); buf.drop(); cstr_copy(err, errcap, "config file is too large"); return -1; }
    }
    fclose(f);

    int section = 0;   /* 1 = global, 2 = scrape_configs */
    int in_labels = 0;
    int labels_indent = 0;
    JobCfg job;
    memset(&job, 0, sizeof(job));
    int have_job = 0;
    int rc = 0;
    char pending[64][256];
    int npending = 0;

    size_t pos = 0;
    const char *text = buf.c_str();
    while (pos < buf.len()) {
        size_t ls = pos;
        size_t le = pos;
        while (le < buf.len() && text[le] != '\n') le++;
        pos = le < buf.len() ? le + 1 : buf.len();
        char line[1024];
        size_t ln = le - ls;
        if (ln >= sizeof(line)) ln = sizeof(line) - 1;
        memcpy(line, text + ls, ln);
        line[ln] = 0;
        char *hash = line;
        strip_comment(hash);
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n')) line[--n] = 0;
        int indent = 0;
        while (line[indent] == ' ') indent++;
        char *content = line + indent;
        if (*content == 0) continue;

        if (indent == 0) {
            in_labels = 0;
            if (strcmp(content, "global:") == 0) { section = 1; continue; }
            if (strcmp(content, "scrape_configs:") == 0) { section = 2; continue; }
            section = 0;
            continue;
        }
        char *colon = strchr(content, ':');
        if (colon == NULL) continue;
        *colon = 0;
        char *key = trim_inplace(content);
        char *val = trim_inplace(colon + 1);

        if (section == 1) {
            if (strcmp(key, "scrape_interval") == 0) {
                int64_t d = 0;
                if (parse_duration_ms(val, &d) != 0) { snprintf(err, errcap, "bad global scrape_interval '%s'", val); rc = -1; break; }
                this->scrape_interval_ms = d;
            } else if (strcmp(key, "scrape_timeout") == 0) {
                int64_t d = 0;
                if (parse_duration_ms(val, &d) != 0) { snprintf(err, errcap, "bad global scrape_timeout '%s'", val); rc = -1; break; }
                this->scrape_timeout_ms = d;
            }
            continue;
        }
        if (section != 2) continue;

        if (in_labels) {
            if (indent > labels_indent) {
                if (job.nlabels < MAX_LABELS) {
                    Label *lab = &job.labels[job.nlabels++];
                    cstr_copy(lab->name, MAX_LNAME, key);
                    cstr_copy(lab->value, MAX_LVALUE, val);
                    unquote_inplace(lab->value);
                }
                continue;
            }
            in_labels = 0;
        }

        char *c = content;
        int dashed = 0;
        if (strncmp(c, "- ", 2) == 0) {
            dashed = 1;
            c += 2;
            while (*c == ' ') c++;
        }
        if (dashed) {
            if (strncmp(key, "- ", 2) == 0) key = trim_inplace(key + 2);
            if (strcmp(key, "job_name") == 0) {
                if (this->flush_pending_targets(&job, pending, &npending, err, errcap) != 0) { rc = -1; break; }
                memset(&job, 0, sizeof(job));
                cstr_copy(job.name, sizeof(job.name), val);
                unquote_inplace(job.name);
                job.interval_ms = this->scrape_interval_ms;
                job.timeout_ms = this->scrape_timeout_ms;
                cstr_copy(job.metrics_path, sizeof(job.metrics_path), "/metrics");
                have_job = 1;
                continue;
            }
        }

        if (!have_job) continue;
        if (strcmp(key, "job_name") == 0) {
            if (this->flush_pending_targets(&job, pending, &npending, err, errcap) != 0) { rc = -1; break; }
            memset(&job, 0, sizeof(job));
            cstr_copy(job.name, sizeof(job.name), val);
            unquote_inplace(job.name);
            job.interval_ms = this->scrape_interval_ms;
            job.timeout_ms = this->scrape_timeout_ms;
            cstr_copy(job.metrics_path, sizeof(job.metrics_path), "/metrics");
        } else if (strcmp(key, "scrape_interval") == 0) {
            int64_t d = 0;
            if (parse_duration_ms(val, &d) != 0) { snprintf(err, errcap, "bad scrape_interval '%s'", val); rc = -1; break; }
            job.interval_ms = d;
        } else if (strcmp(key, "scrape_timeout") == 0) {
            int64_t d = 0;
            if (parse_duration_ms(val, &d) != 0) { snprintf(err, errcap, "bad scrape_timeout '%s'", val); rc = -1; break; }
            job.timeout_ms = d;
        } else if (strcmp(key, "metrics_path") == 0) {
            cstr_copy(job.metrics_path, sizeof(job.metrics_path), val);
            unquote_inplace(job.metrics_path);
        } else if (strcmp(key, "labels") == 0 && *val == 0) {
            in_labels = 1;
            labels_indent = indent;
        } else if (strcmp(key, "targets") == 0) {
            if (this->flush_pending_targets(&job, pending, &npending, err, errcap) != 0) { rc = -1; break; }
            char *items[64];
            int ni = parse_inline_targets(val, items, 64);
            for (int k = 0; k < ni && npending < 64; k++) {
                cstr_copy(pending[npending], 256, items[k]);
                npending++;
            }
        } else if (strcmp(key, "scheme") == 0) {
            if (strcmp(val, "http") != 0) { snprintf(err, errcap, "scheme '%s' is not supported (only http)", val); rc = -1; break; }
        } else if (strcmp(key, "static_configs") == 0) {
            if (this->flush_pending_targets(&job, pending, &npending, err, errcap) != 0) { rc = -1; break; }
            job.nlabels = 0;
        }
    }
    if (rc == 0 && have_job && npending > 0) {
        if (this->flush_pending_targets(&job, pending, &npending, err, errcap) != 0) rc = -1;
    }
    buf.drop();
    return rc;
}

void scrape_target(int idx) {
    Target *t = &this->targets[idx];
    int64_t t_start = now_ms();
    char errbuf[256];
    errbuf[0] = 0;
    int ok = 0;
    int samples = 0;
    int64_t scrape_ts = t_start;
    HttpResp resp;
    int timeout = (int)t->timeout_ms;
    if (timeout < 100) timeout = 100;
    if (resp.get(t->url, timeout) != 0) {
        snprintf(errbuf, sizeof(errbuf), "%s", resp.error);
    } else if (resp.status != 200) {
        snprintf(errbuf, sizeof(errbuf), "server returned HTTP status %d", resp.status);
        resp.drop();
    } else {
        ParseStats pst;
        char perr[256];
        int valid = parse_exposition(resp.body_cstr(), resp.body_len(), sink_noop, &g_noop_ctx, &pst, perr, sizeof(perr)) == 0;
        if (!valid) {
            snprintf(errbuf, sizeof(errbuf), "%s", perr);
        } else {
            scrape_ts = now_ms();
            pthread_mutex_lock(&this->mu);
            AppendCtx ac;
            ac.app = this;
            ac.ts = scrape_ts;
            ac.target_labels = t->labels;
            ac.ntarget_labels = t->nlabels;
            ParseStats pst2;
            if (parse_exposition(resp.body_cstr(), resp.body_len(), sink_tsdb, &ac, &pst2,
                                 perr, sizeof(perr)) == 0) {
                ok = 1;
                samples = (int)pst2.samples;
            } else {
                snprintf(errbuf, sizeof(errbuf), "%s", perr);
            }
            pthread_mutex_unlock(&this->mu);
        }
        resp.drop();
    }

    double duration_s = (double)(now_ms() - t_start) / 1000.0;
    pthread_mutex_lock(&this->mu);
    this->scrapes_total++;
    if (!ok) this->scrape_errors_total++;
    int64_t stat_ts = now_ms();
    if (stat_ts < scrape_ts) stat_ts = scrape_ts;
    char upname[] = "up";
    char dur_name[] = "scrape_duration_seconds";
    char smp_name[] = "scrape_samples_scraped";
    if (this->db.append(upname, t->labels, t->nlabels, stat_ts, ok ? 1.0 : 0.0) != 0) { /* counted */ }
    if (this->db.append(dur_name, t->labels, t->nlabels, stat_ts, duration_s) != 0) { /* counted */ }
    if (this->db.append(smp_name, t->labels, t->nlabels, stat_ts, (double)samples) != 0) { /* counted */ }
    t->up = ok ? 1 : 0;
    t->scrapes++;
    if (!ok) t->errors++;
    t->last_scrape_ms = stat_ts;
    t->last_duration_s = duration_s;
    t->last_samples = samples;
    cstr_copy(t->last_error, sizeof(t->last_error), errbuf);
    t->next_scrape = stat_ts + t->interval_ms;
    if (this->verbose) {
        fprintf(stderr, "cprometheus: scrape %s -> %s (%d samples, %.1f ms)%s%s\n",
                t->url, ok ? "up" : "down", samples, duration_s * 1000.0,
                errbuf[0] ? " error: " : "", errbuf);
    }
    pthread_mutex_unlock(&this->mu);
}

void scraper_loop(void) {
    while (!g_stop) {
        int64_t now = now_ms();
        int did = 0;
        for (int ti = 0; ti < this->ntargets; ti++) {
            pthread_mutex_lock(&this->mu);
            int64_t due = this->targets[ti].next_scrape;
            pthread_mutex_unlock(&this->mu);
            if (now >= due) {
                this->scrape_target(ti);
                did = 1;
            }
        }
        if (!did) {
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 50L * 1000L * 1000L;
            nanosleep(&ts, NULL);
        }
    }
}

int api_query(const char *expr_src, int64_t t_ms, int range_mode,
                     int64_t start_ms, int64_t end_ms, int64_t step_ms,
                     SBuf *body, int *out_status) {
    QArena arena = QArena(g_qarena_mem, sizeof(g_qarena_mem));
    RegexTrack rt;
    char perr[256];
    Expr *e = promql_parse(expr_src, &arena, &rt, perr, sizeof(perr));
    if (e == NULL) {
        rt.reset();
        *out_status = 400;
        body->reset();
        body->append( "{\"status\":\"error\",\"errorType\":\"bad_data\",\"error\":\"");
        json_escape(body, perr);
        body->append( "\"}\n");
        return -1;
    }
    if (range_mode) {
        if (end_ms < start_ms) {
            rt.reset();
            *out_status = 400;
            body->reset();
            body->append( "{\"status\":\"error\",\"errorType\":\"bad_data\",\"error\":\"end timestamp must not be before start time\"}\n");
            return -1;
        }
        int64_t steps = (end_ms - start_ms) / step_ms + 1;
        if (steps > MAX_MATRIX_STEPS) {
            rt.reset();
            *out_status = 400;
            body->reset();
            body->append( "{\"status\":\"error\",\"errorType\":\"bad_data\",\"error\":\"exceeded maximum resolution of 500 points per timeseries\"}\n");
            return -1;
        }
        for (int i = 0; i < MAX_MATRIX_ROWS; i++) g_rows[i].reset();
        int nrows = 0;
        pthread_mutex_lock(&this->mu);
        int nsteps = (int)steps;
        char eval_err[256];
        eval_err[0] = 0;
        for (int stepi = 0; stepi < nsteps; stepi++) {
            int64_t t = start_ms + (int64_t)stepi * step_ms;
            QVec v;
            int is_scalar = 0;
            QueryEngine qe = QueryEngine(&this->db, eval_err, sizeof(eval_err));
            if (qe.eval(e, t, 0, &v, &is_scalar) != 0) break;
            for (int j = 0; j < v.n; j++) {
                QS *q = &v.items[j];
                char key[768];
                label_canon(q->labels, q->nlabels, key, sizeof(key));
                int ri = -1;
                for (int k = 0; k < nrows; k++) {
                    if (strcmp(g_rows[k].key, key) == 0) { ri = k; break; }
                }
                if (ri < 0) {
                    if (nrows >= MAX_MATRIX_ROWS) continue;
                    ri = nrows++;
                    MatrixRow *row = &g_rows[ri];
                    cstr_copy(row->key, sizeof(row->key), key);
                    row->nlabels = q->nlabels;
                    if (q->nlabels > 0) memcpy(row->labels, q->labels, (size_t)q->nlabels * sizeof(Label));
                    row->cap = nsteps;
                    row->n = 0;
                    row->vals = (double *)malloc((size_t)nsteps * sizeof(double));
                    row->tss = (int64_t *)malloc((size_t)nsteps * sizeof(int64_t));
                    if (row->vals == NULL || row->tss == NULL) { row->cap = 0; continue; }
                }
                MatrixRow *row = &g_rows[ri];
                if (row->cap > 0 && row->n < row->cap) {
                    row->vals[row->n] = q->value;
                    row->tss[row->n] = t;
                    row->n++;
                }
            }
        }
        pthread_mutex_unlock(&this->mu);
        this->queries_total++;
        if (eval_err[0] != 0) {
            *out_status = 400;
            body->reset();
            body->append( "{\"status\":\"error\",\"errorType\":\"execution\",\"error\":\"");
            json_escape(body, eval_err);
            body->append( "\"}\n");
        } else {
            *out_status = 200;
            body->reset();
            body->append( "{\"status\":\"success\",\"data\":{\"resultType\":\"matrix\",\"result\":[");
            for (int r = 0; r < nrows; r++) {
                MatrixRow *row = &g_rows[r];
                if (r > 0) body->putc( ',');
                body->append( "{\"metric\":");
                json_labels(body, row->labels, row->nlabels);
                body->append( ",\"values\":[");
                for (int k = 0; k < row->n; k++) {
                    if (k > 0) body->putc( ',');
                    json_ts_value(body, row->tss[k], row->vals[k]);
                }
                body->append( "]}");
            }
            body->append( "]}}\n");
        }
        for (int i = 0; i < nrows; i++) g_rows[i].drop();
        rt.reset();
        return 0;
    }

    QVec v;
    int is_scalar = 0;
    char eval_err[256];
    pthread_mutex_lock(&this->mu);
    QueryEngine qe = QueryEngine(&this->db, eval_err, sizeof(eval_err));
    int rc = qe.eval(e, t_ms, 0, &v, &is_scalar);
    pthread_mutex_unlock(&this->mu);
    this->queries_total++;
    *out_status = 200;
    body->reset();
    if (rc != 0) {
        *out_status = 400;
        body->append( "{\"status\":\"error\",\"errorType\":\"execution\",\"error\":\"");
        json_escape(body, eval_err);
        body->append( "\"}\n");
    } else if (is_scalar) {
        body->append( "{\"status\":\"success\",\"data\":{\"resultType\":\"scalar\",\"result\":");
        json_ts_value(body, t_ms, v.scalar);
        body->append( "}}\n");
    } else {
        body->append( "{\"status\":\"success\",\"data\":{\"resultType\":\"vector\",\"result\":[");
        for (int i = 0; i < v.n; i++) {
            QS *q = &v.items[i];
            if (i > 0) body->putc( ',');
            body->append( "{\"metric\":");
            json_labels(body, q->labels, q->nlabels);
            body->append( ",\"value\":");
            json_ts_value(body, t_ms, q->value);
            body->putc( '}');
        }
        body->append( "]}}\n");
    }
    rt.reset();
    return 0;
}

void handle_series(const char *qs, SBuf *body, int *status) {
    static char matches[32][1024];
    int nm = 0;
    if (collect_params(qs, "match[]", matches, &nm, 32) != 0 || nm == 0) {
        *status = 400;
        body->append( "{\"status\":\"error\",\"errorType\":\"bad_data\",\"error\":\"no match[] parameter provided\"}\n");
        return;
    }
    QArena arena = QArena(g_qarena_mem, sizeof(g_qarena_mem));
    RegexTrack rt;
    Expr *sel[32];
    char perr[256];
    for (int i = 0; i < nm; i++) {
        sel[i] = promql_parse(matches[i], &arena, &rt, perr, sizeof(perr));
        if (sel[i] == NULL || sel[i]->kind != E_SELECTOR || sel[i]->has_range) {
            rt.reset();
            *status = 400;
            body->reset();
            body->append( "{\"status\":\"error\",\"errorType\":\"bad_data\",\"error\":\"");
            json_escape(body, sel[i] == NULL ? perr : "match[] must be a vector selector");
            body->append( "\"}\n");
            return;
        }
    }
    int idx[MAX_SERIES];
    int n = 0;
    pthread_mutex_lock(&this->mu);
    for (int i = 0; i < this->db.nseries; i++) {
        Series *s = &this->db.series[i];
        if (!s->used) continue;
        for (int k = 0; k < nm; k++) {
            if (sel[k]->matches(s)) { idx[n++] = i; break; }
        }
    }
    pthread_mutex_unlock(&this->mu);
    for (int i = 1; i < n; i++) {
        int cur = idx[i];
        int j = i - 1;
        while (j >= 0 && strcmp(this->db.series[idx[j]].canon, this->db.series[cur].canon) > 0) {
            idx[j + 1] = idx[j];
            j--;
        }
        idx[j + 1] = cur;
    }
    body->append( "{\"status\":\"success\",\"data\":[");
    for (int i = 0; i < n; i++) {
        if (i > 0) body->putc( ',');
        Series *s = &this->db.series[idx[i]];
        json_labels(body, s->labels, s->nlabels);
    }
    body->append( "]}\n");
    rt.reset();
    *status = 200;
}

void handle_labels(SBuf *body, int *status) {
    char names[128][MAX_LNAME];
    int n = 0;
    pthread_mutex_lock(&this->mu);
    for (int i = 0; i < this->db.nseries; i++) {
        Series *s = &this->db.series[i];
        if (!s->used) continue;
        for (int j = 0; j < s->nlabels; j++) {
            int found = 0;
            for (int k = 0; k < n; k++) if (strcmp(names[k], s->labels[j].name) == 0) { found = 1; break; }
            if (!found && n < 128) cstr_copy(names[n++], MAX_LNAME, s->labels[j].name);
        }
    }
    pthread_mutex_unlock(&this->mu);
    for (int i = 1; i < n; i++) {
        char tmp[MAX_LNAME];
        cstr_copy(tmp, sizeof(tmp), names[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(names[j], tmp) > 0) { cstr_copy(names[j + 1], MAX_LNAME, names[j]); j--; }
        cstr_copy(names[j + 1], MAX_LNAME, tmp);
    }
    body->append( "{\"status\":\"success\",\"data\":[");
    for (int i = 0; i < n; i++) {
        if (i > 0) body->putc( ',');
        body->putc( '"');
        json_escape(body, names[i]);
        body->putc( '"');
    }
    body->append( "]}\n");
    *status = 200;
}

void handle_label_values(const char *name, SBuf *body, int *status) {
    char vals[256][MAX_LVALUE];
    int n = 0;
    pthread_mutex_lock(&this->mu);
    for (int i = 0; i < this->db.nseries; i++) {
        Series *s = &this->db.series[i];
        if (!s->used) continue;
        for (int j = 0; j < s->nlabels; j++) {
            if (strcmp(s->labels[j].name, name) != 0) continue;
            int found = 0;
            for (int k = 0; k < n; k++) if (strcmp(vals[k], s->labels[j].value) == 0) { found = 1; break; }
            if (!found && n < 256) cstr_copy(vals[n++], MAX_LVALUE, s->labels[j].value);
        }
    }
    pthread_mutex_unlock(&this->mu);
    for (int i = 1; i < n; i++) {
        char tmp[MAX_LVALUE];
        cstr_copy(tmp, sizeof(tmp), vals[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(vals[j], tmp) > 0) { cstr_copy(vals[j + 1], MAX_LVALUE, vals[j]); j--; }
        cstr_copy(vals[j + 1], MAX_LVALUE, tmp);
    }
    body->append( "{\"status\":\"success\",\"data\":[");
    for (int i = 0; i < n; i++) {
        if (i > 0) body->putc( ',');
        body->putc( '"');
        json_escape(body, vals[i]);
        body->putc( '"');
    }
    body->append( "]}\n");
    *status = 200;
}

void handle_targets(SBuf *body, int *status) {
    body->append( "{\"status\":\"success\",\"data\":{\"activeTargets\":[");
    pthread_mutex_lock(&this->mu);
    for (int i = 0; i < this->ntargets; i++) {
        Target *t = &this->targets[i];
        if (i > 0) body->putc( ',');
        char last_scrape[40];
        iso_time(t->last_scrape_ms, last_scrape, sizeof(last_scrape));
        body->append( "{\"discoveredLabels\":");
        json_labels(body, t->labels, t->nlabels);
        body->append( ",\"labels\":");
        json_labels(body, t->labels, t->nlabels);
        body->append( ",\"scrapePool\":\"");
        json_escape(body, t->job);
        body->append( "\",\"scrapeUrl\":\"");
        json_escape(body, t->url);
        body->appendf( "\",\"globalScrapeIntervalSeconds\":%.3f,\"scrapeInterval\":\"%.3gs\",\"scrapeTimeout\":\"%.3gs\"",
                   (double)this->scrape_interval_ms / 1000.0,
                   (double)t->interval_ms / 1000.0,
                   (double)t->timeout_ms / 1000.0);
        body->append( ",\"lastError\":\"");
        json_escape(body, t->last_error);
        body->append( "\",\"lastScrape\":\"");
        body->append( last_scrape);
        body->appendf( "\",\"lastScrapeDuration\":%.6f,\"health\":\"%s\",\"scrapes\":%lld,\"errors\":%lld,\"samplesScraped\":%d}",
                   t->last_duration_s,
                   t->up > 0 ? "up" : (t->up == 0 ? "down" : "unknown"),
                   (long long)t->scrapes, (long long)t->errors, t->last_samples);
    }
    pthread_mutex_unlock(&this->mu);
    body->append( "],\"droppedTargets\":[]}}\n");
    *status = 200;
}

void handle_tsdb_status(SBuf *body, int *status) {
    long long samples = 0;
    long long min_ts = 0, max_ts = 0;
    pthread_mutex_lock(&this->mu);
    for (int i = 0; i < this->db.nseries; i++) {
        Series *s = &this->db.series[i];
        if (!s->used || s->count == 0) continue;
        samples += s->count;
        int64_t a = series_sample(s, 0)->ts;
        int64_t b = series_sample(s, s->count - 1)->ts;
        if (min_ts == 0 || a < min_ts) min_ts = a;
        if (b > max_ts) max_ts = b;
    }
    body->appendf(
               "{\"status\":\"success\",\"data\":{\"headStats\":{\"numSeries\":%d,\"numSamples\":%lld,\"chunkCount\":0,\"minTime\":%lld,\"maxTime\":%lld},"
               "\"samplesIngested\":%lld,\"samplesDropped\":%lld,\"samplesRejected\":%lld,\"outOfOrderSamples\":%lld,\"scrapesTotal\":%lld,\"scrapeErrorsTotal\":%lld,\"retentionPoints\":%d}}\n",
               this->db.nseries, samples, (long long)min_ts, (long long)max_ts,
               (long long)this->db.ingested, (long long)this->db.dropped, (long long)this->db.rejected,
               (long long)this->db.out_of_order, (long long)this->scrapes_total,
               (long long)this->scrape_errors_total, this->retention);
    pthread_mutex_unlock(&this->mu);
    *status = 200;
}

void handle_metrics(SBuf *body, int *status) {
    char vbuf[64];
    body->append( "# HELP cprometheus_build_info cprometheus build information.\n");
    body->append( "# TYPE cprometheus_build_info gauge\n");
    body->appendf( "cprometheus_build_info{version=\"%s\"} 1\n", CPROM_VERSION);
    body->append( "# HELP cprometheus_uptime_seconds Process uptime in seconds.\n");
    body->append( "# TYPE cprometheus_uptime_seconds gauge\n");
    snprintf(vbuf, sizeof(vbuf), "%.3f", (double)(now_ms() - this->started_ms) / 1000.0);
    body->appendf( "cprometheus_uptime_seconds %s\n", vbuf);
    body->append( "# HELP cprometheus_tsdb_series Number of series in the in-memory TSDB.\n");
    body->append( "# TYPE cprometheus_tsdb_series gauge\n");
    pthread_mutex_lock(&this->mu);
    body->appendf( "cprometheus_tsdb_series %d\n", this->db.nseries);
    body->append( "# HELP cprometheus_samples_ingested_total Samples ingested into the TSDB.\n");
    body->append( "# TYPE cprometheus_samples_ingested_total counter\n");
    body->appendf( "cprometheus_samples_ingested_total %lld\n", (long long)this->db.ingested);
    body->append( "# HELP cprometheus_samples_dropped_total Samples evicted by retention.\n");
    body->append( "# TYPE cprometheus_samples_dropped_total counter\n");
    body->appendf( "cprometheus_samples_dropped_total %lld\n", (long long)this->db.dropped);
    body->append( "# HELP cprometheus_samples_rejected_total Samples rejected (series cap, out of order).\n");
    body->append( "# TYPE cprometheus_samples_rejected_total counter\n");
    body->appendf( "cprometheus_samples_rejected_total %lld\n", (long long)this->db.rejected);
    body->append( "# HELP cprometheus_scrapes_total Scrapes attempted.\n");
    body->append( "# TYPE cprometheus_scrapes_total counter\n");
    body->appendf( "cprometheus_scrapes_total %lld\n", (long long)this->scrapes_total);
    body->append( "# HELP cprometheus_scrape_errors_total Scrapes that failed.\n");
    body->append( "# TYPE cprometheus_scrape_errors_total counter\n");
    body->appendf( "cprometheus_scrape_errors_total %lld\n", (long long)this->scrape_errors_total);
    body->append( "# HELP cprometheus_queries_total PromQL queries evaluated.\n");
    body->append( "# TYPE cprometheus_queries_total counter\n");
    body->appendf( "cprometheus_queries_total %lld\n", (long long)this->queries_total);
    body->append( "# HELP cprometheus_http_requests_total HTTP requests served.\n");
    body->append( "# TYPE cprometheus_http_requests_total counter\n");
    body->appendf( "cprometheus_http_requests_total %lld\n", (long long)this->http_requests_total);
    body->append( "# HELP up Target health (1=up, 0=down).\n");
    body->append( "# TYPE up gauge\n");
    body->append( "# HELP scrape_duration_seconds Target scrape duration in seconds.\n");
    body->append( "# TYPE scrape_duration_seconds gauge\n");
    body->append( "# HELP scrape_samples_scraped Samples returned by the target.\n");
    body->append( "# TYPE scrape_samples_scraped gauge\n");
    body->append( "# HELP cprometheus_target_up Target health (1=up, 0=down).\n");
    body->append( "# TYPE cprometheus_target_up gauge\n");
    for (int i = 0; i < this->ntargets; i++) {
        Target *t = &this->targets[i];
        body->append( "up");
        append_expo_labels(body, t->labels, t->nlabels);
        body->appendf( " %d\nscrape_duration_seconds", t->up > 0 ? 1 : 0);
        append_expo_labels(body, t->labels, t->nlabels);
        snprintf(vbuf, sizeof(vbuf), "%.6f", t->last_duration_s);
        body->appendf( " %s\nscrape_samples_scraped", vbuf);
        append_expo_labels(body, t->labels, t->nlabels);
        body->appendf( " %d\n", t->last_samples);
    }
    for (int i = 0; i < this->ntargets; i++) {
        Target *t = &this->targets[i];
        body->append( "cprometheus_target_up");
        append_expo_labels(body, t->labels, t->nlabels);
        body->appendf( " %d\n", t->up > 0 ? 1 : 0);
    }
    for (int i = 0; i < this->db.nseries; i++) {
        Series *s = &this->db.series[i];
        if (!s->used || s->count == 0) continue;
        const Sample *last = series_sample(s, s->count - 1);
        body->append( label_get(s->labels, s->nlabels, "__name__"));
        append_expo_labels(body, s->labels, s->nlabels);
        fmt_float(last->value, vbuf, sizeof(vbuf));
        body->appendf( " %s\n", vbuf);
    }
    pthread_mutex_unlock(&this->mu);
    *status = 200;
}

void dispatch_request(HttpReq *rq, SBuf *out) {
    const char *path = rq->path;
    const char *qs = rq->query;
    int is_get = strcmp(rq->method, "GET") == 0;
    int is_post = strcmp(rq->method, "POST") == 0;
    SBuf body;
    
    int status = 200;
    const char *ctype = "application/json";

    if (!is_get && !is_post) {
        const char *m = "{\"status\":\"error\",\"errorType\":\"bad_data\",\"error\":\"method not allowed\"}\n";
        respond_raw(out, 405, "Method Not Allowed", "application/json", m, strlen(m));
        body.drop();
        return;
    }

    if (strcmp(path, "/-/healthy") == 0 || strcmp(path, "/-/ready") == 0) {
        const char *txt = strcmp(path, "/-/healthy") == 0 ? "cprometheus is Healthy.\n" : "cprometheus is Ready.\n";
        respond_raw(out, 200, "OK", "text/plain; charset=utf-8", txt, strlen(txt));
        body.drop();
        return;
    }
    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
        append_ui_html(&body);
        respond_raw(out, 200, "OK", "text/html; charset=utf-8", body.c_str() ? body.c_str() : "", body.len());
        body.drop();
        return;
    }
    if (strcmp(path, "/favicon.ico") == 0) {
        respond_raw(out, 204, "No Content", "image/x-icon", "", 0);
        body.drop();
        return;
    }
    if (strcmp(path, "/metrics") == 0) {
        this->handle_metrics(&body, &status);
        ctype = "text/plain; version=0.0.4; charset=utf-8";
    } else if (strcmp(path, "/api/v1/query") == 0) {
        char expr[2048];
        char tbuf[128];
        const char *pq = (is_post && rq->body_len > 0) ? rq->body : qs;
        int found = qparam(pq, "query", expr, sizeof(expr));
        if (found != 1) {
            respond_json_error(out, 400, "bad_data", found == -2 ? "query parameter too long" : "missing query parameter");
            body.drop();
            return;
        }
        int64_t t_ms = now_ms();
        if (qparam(pq, "time", tbuf, sizeof(tbuf)) == 1) {
            if (parse_time_param(tbuf, &t_ms) != 0) {
                respond_json_error(out, 400, "bad_data", "cannot parse time parameter");
                body.drop();
                return;
            }
        }
        this->api_query(expr, t_ms, 0, 0, 0, 0, &body, &status);
    } else if (strcmp(path, "/api/v1/query_range") == 0) {
        char expr[2048];
        char sbuf[128], ebuf[128], stbuf[64];
        const char *pq = (is_post && rq->body_len > 0) ? rq->body : qs;
        if (qparam(pq, "query", expr, sizeof(expr)) != 1) {
            respond_json_error(out, 400, "bad_data", "missing query parameter");
            body.drop();
            return;
        }
        if (qparam(pq, "start", sbuf, sizeof(sbuf)) != 1 ||
            qparam(pq, "end", ebuf, sizeof(ebuf)) != 1 ||
            qparam(pq, "step", stbuf, sizeof(stbuf)) != 1) {
            respond_json_error(out, 400, "bad_data", "missing start, end or step parameter");
            body.drop();
            return;
        }
        int64_t start_ms = 0, end_ms = 0, step_ms = 0;
        if (parse_time_param(sbuf, &start_ms) != 0 || parse_time_param(ebuf, &end_ms) != 0 ||
            parse_step_param(stbuf, &step_ms) != 0) {
            respond_json_error(out, 400, "bad_data", "cannot parse start, end or step parameter");
            body.drop();
            return;
        }
        this->api_query(expr, 0, 1, start_ms, end_ms, step_ms, &body, &status);
    } else if (strcmp(path, "/api/v1/series") == 0) {
        this->handle_series(qs, &body, &status);
        if (status != 200) { respond_json_error(out, status, "bad_data", "invalid match[] parameter"); body.drop(); return; }
    } else if (strcmp(path, "/api/v1/labels") == 0) {
        this->handle_labels(&body, &status);
    } else if (strncmp(path, "/api/v1/label/", 14) == 0 && strstr(path + 14, "/values") != NULL) {
        const char *name = path + 14;
        const char *suf = strstr(name, "/values");
        char lname[128];
        size_t ln = (size_t)(suf - name);
        if (ln >= sizeof(lname)) ln = sizeof(lname) - 1;
        memcpy(lname, name, ln);
        lname[ln] = 0;
        this->handle_label_values(lname, &body, &status);
    } else if (strcmp(path, "/api/v1/targets") == 0) {
        this->handle_targets(&body, &status);
    } else if (strcmp(path, "/api/v1/status/tsdb") == 0) {
        this->handle_tsdb_status(&body, &status);
    } else if (strcmp(path, "/api/v1/status/buildinfo") == 0) {
        body.appendf( "{\"status\":\"success\",\"data\":{\"version\":\"%s\",\"revision\":\"\",\"branch\":\"\",\"buildUser\":\"cprometheus\",\"buildDate\":\"\",\"goVersion\":\"c+ 0.4.0-alpha\"}}\n", CPROM_VERSION);
    } else {
        char msg[256];
        snprintf(msg, sizeof(msg), "path not found: %s", path);
        respond_json_error(out, 404, "not_found", msg);
        body.drop();
        return;
    }
    const char *reason = status == 200 ? "OK" : status == 400 ? "Bad Request" : "Error";
    respond_raw(out, status, reason, ctype, body.c_str() ? body.c_str() : "", body.len());
    body.drop();
}

void handle_client(int fd) {
    HttpReq rq;
    char err[128];
    SBuf out;
    
    if (rq.read(fd, err, sizeof(err)) != 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "{\"status\":\"error\",\"errorType\":\"bad_data\",\"error\":\"%s\"}\n", err);
        respond_raw(&out, 400, "Bad Request", "application/json", msg, strlen(msg));
        client_send(fd, &out);
        out.drop();
        return;
    }
    pthread_mutex_lock(&this->mu);
    this->http_requests_total++;
    pthread_mutex_unlock(&this->mu);
    this->dispatch_request(&rq, &out);
    client_send(fd, &out);
    out.drop();
}

};


static Label g_no_labels[1];


/* --------------------------- minimal YAML subset ------------------- */

static char *trim_inplace(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
    return s;
}

static void unquote_inplace(char *s) {
    size_t n = strlen(s);
    if (n >= 2 && (s[0] == '\'' || s[0] == '"') && s[n - 1] == s[0]) {
        memmove(s, s + 1, n - 2);
        s[n - 2] = 0;
    }
}

static void strip_comment(char *s) {
    int in_q = 0;
    char q = 0;
    for (size_t i = 0; s[i]; i++) {
        if (in_q) {
            if (s[i] == q) in_q = 0;
        } else if (s[i] == '\'' || s[i] == '"') {
            in_q = 1;
            q = s[i];
        } else if (s[i] == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) {
            s[i] = 0;
            return;
        }
    }
}



static int parse_inline_targets(char *list, char **items, int max_items) {
    char *p = trim_inplace(list);
    size_t n = strlen(p);
    if (n >= 2 && p[0] == '[' && p[n - 1] == ']') {
        p[n - 1] = 0;
        p++;
    }
    int count = 0;
    char *cur = p;
    int in_q = 0;
    char q = 0;
    for (char *c = p;; c++) {
        if (*c == 0 || (*c == ',' && !in_q)) {
            char saved = *c;
            *c = 0;
            char *it = trim_inplace(cur);
            unquote_inplace(it);
            it = trim_inplace(it);
            if (*it != 0 && count < max_items) items[count++] = it;
            if (saved == 0) break;
            cur = c + 1;
        } else if (in_q) {
            if (*c == q) in_q = 0;
        } else if (*c == '\'' || *c == '"') {
            in_q = 1;
            q = *c;
        }
    }
    return count;
}


/* ------------------------------------------------------------------ */
/* scraper                                                             */
/* ------------------------------------------------------------------ */

static void on_signal(int sig) { (void)sig; g_stop = 1; }


static int sink_tsdb(void *ctx, const char *name, const Label *labels, int nlabels,
                     double value, int has_ts, int64_t ts) {
    (void)has_ts;
    (void)ts;
    AppendCtx *ac = (AppendCtx *)ctx;
    Label merged[MAX_LABELS];
    int nm = 0;
    for (int i = 0; i < ac->ntarget_labels && nm < MAX_LABELS; i++) {
        if (strcmp(ac->target_labels[i].name, "__name__") == 0) continue;
        merged[nm++] = ac->target_labels[i];
    }
    for (int i = 0; i < nlabels && nm < MAX_LABELS; i++) {
        if (strcmp(labels[i].name, "__name__") == 0) continue;
        int conflict = 0;
        for (int j = 0; j < nm; j++) {
            if (strcmp(merged[j].name, labels[i].name) == 0) { conflict = 1; break; }
        }
        if (conflict) {
            char renamed[MAX_LNAME];
            snprintf(renamed, sizeof(renamed), "exported_%s", labels[i].name);
            int conflict2 = 0;
            for (int j = 0; j < nm; j++) {
                if (strcmp(merged[j].name, renamed) == 0) { conflict2 = 1; break; }
            }
            if (conflict2) continue;
            cstr_copy(merged[nm].name, MAX_LNAME, renamed);
            cstr_copy(merged[nm].value, MAX_LVALUE, labels[i].value);
            nm++;
            continue;
        }
        merged[nm++] = labels[i];
    }
    (void)ac->app->db.append(name, merged, nm, ac->ts, value);
    return 0;
}



static CPLUS_NULLABLE void *scrape_thread(void *arg) {
    App *app = (App *)arg;
    app->scraper_loop();
    return NULL;
}

/* ------------------------------------------------------------------ */
/* JSON helpers                                                        */
/* ------------------------------------------------------------------ */

static void json_escape(SBuf *b, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
            case '"': b->append( "\\\""); break;
            case '\\': b->append( "\\\\"); break;
            case '\n': b->append( "\\n"); break;
            case '\r': b->append( "\\r"); break;
            case '\t': b->append( "\\t"); break;
            default:
                if (*p < 0x20) b->appendf( "\\u%04x", (unsigned)*p);
                else b->putc( (char)*p);
        }
    }
}

static void json_labels(SBuf *b, const Label *labels, int n) {
    b->putc( '{');
    for (int i = 0; i < n; i++) {
        if (i > 0) b->putc( ',');
        b->putc( '"');
        json_escape(b, labels[i].name);
        b->append( "\":\"");
        json_escape(b, labels[i].value);
        b->putc( '"');
    }
    b->putc( '}');
}

static void json_ts_value(SBuf *b, int64_t ts_ms, double value) {
    char vbuf[64];
    char tbuf[64];
    fmt_float(value, vbuf, sizeof(vbuf));
    snprintf(tbuf, sizeof(tbuf), "%.3f", (double)ts_ms / 1000.0);
    b->appendf( "[%s,\"%s\"]", tbuf, vbuf);
}

static void iso_time(int64_t ms, char *out, size_t cap) {
    if (ms <= 0) { cstr_copy(out, cap, ""); return; }
    time_t t = (time_t)(ms / 1000);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &tmv);
}

static void respond_json_error(SBuf *out, int status, const char *errtype, const char *msg) {
    out->reset();
    out->appendf( "HTTP/1.1 %d %s\r\n", status, status == 400 ? "Bad Request" : status == 404 ? "Not Found" : status == 405 ? "Method Not Allowed" : "Internal Server Error");
    out->append( "Content-Type: application/json\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n");
    SBuf body;
    
    body.append( "{\"status\":\"error\",\"errorType\":\"");
    json_escape(&body, errtype);
    body.append( "\",\"error\":\"");
    json_escape(&body, msg);
    body.append( "\"}\n");
    out->appendf( "Content-Length: %zu\r\n\r\n", body.len());
    out->append_n( body.c_str() ? body.c_str() : "", body.len());
    body.drop();
}

/* ------------------------------------------------------------------ */
/* query-string helpers                                                */
/* ------------------------------------------------------------------ */

static int url_decode_n(const char *in, size_t n, char *out, size_t cap) {
    size_t pos = 0;
    for (size_t i = 0; i < n; i++) {
        char c = in[i];
        if (c == '+') c = ' ';
        else if (c == '%' && i + 2 < n && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {
            char hx[3];
            hx[0] = in[i + 1];
            hx[1] = in[i + 2];
            hx[2] = 0;
            c = (char)strtol(hx, NULL, 16);
            i += 2;
        }
        if (pos + 1 >= cap) return -1;
        out[pos++] = c;
    }
    out[pos] = 0;
    return 0;
}

/* find the first value for key in a query string (already split from path) */
static int qparam(const char *qs, const char *key, char *out, size_t cap) {
    if (qs == NULL) return 0;
    size_t klen = strlen(key);
    const char *p = qs;
    while (*p) {
        const char *amp = strchr(p, '&');
        const char *end = amp ? amp : p + strlen(p);
        const char *eq = memchr(p, '=', (size_t)(end - p));
        if (eq != NULL) {
            size_t kl = (size_t)(eq - p);
            if (kl == klen && strncmp(p, key, klen) == 0) {
                if (url_decode_n(eq + 1, (size_t)(end - eq - 1), out, cap) != 0) return -2;
                return 1;
            }
        }
        if (amp == NULL) break;
        p = amp + 1;
    }
    return 0;
}

static int parse_time_param(const char *s, int64_t *out_ms) {
    if (s == NULL || s[0] == 0) { *out_ms = now_ms(); return 0; }
    /* RFC3339 timestamp */
    if (strchr(s, 'T') != NULL && strchr(s, '-') != NULL) {
        struct tm tmv;
        memset(&tmv, 0, sizeof(tmv));
        char *end = strptime(s, "%Y-%m-%dT%H:%M:%S", &tmv);
        if (end == NULL) return -1;
        time_t secs = timegm(&tmv);
        double frac = 0;
        if (*end == '.') frac = strtod(end, NULL);
        *out_ms = (int64_t)secs * 1000 + (int64_t)(frac * 1000.0);
        return 0;
    }
    CPLUS_NULLABLE char *end = NULL;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || *end != 0 || errno != 0) return -1;
    *out_ms = (int64_t)(v * 1000.0);
    return 0;
}

static int parse_step_param(const char *s, int64_t *out_ms) {
    if (s == NULL || s[0] == 0) return -1;
    if (parse_duration_ms(s, out_ms) == 0) return *out_ms > 0 ? 0 : -1;
    CPLUS_NULLABLE char *end = NULL;
    double v = strtod(s, &end);
    if (end == s || *end != 0 || v <= 0) return -1;
    *out_ms = (int64_t)(v * 1000.0);
    return *out_ms > 0 ? 0 : -1;
}





/* ------------------------------------------------------------------ */
/* query evaluation into the Prometheus HTTP API JSON shape            */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* HTTP API handlers                                                   */
/* ------------------------------------------------------------------ */



static int collect_params(const char *qs, const char *key, char out[][1024], int *count, int max) {
    int n = 0;
    if (qs == NULL) { *count = 0; return 0; }
    size_t klen = strlen(key);
    const char *p = qs;
    while (*p) {
        const char *amp = strchr(p, '&');
        const char *end = amp ? amp : p + strlen(p);
        const char *eq = memchr(p, '=', (size_t)(end - p));
        if (eq != NULL) {
            size_t kl = (size_t)(eq - p);
            if (kl == klen && strncmp(p, key, klen) == 0) {
                if (n >= max) { *count = n; return 0; }
                if (url_decode_n(eq + 1, (size_t)(end - eq - 1), out[n], 1024) != 0) { *count = n; return -1; }
                n++;
            }
        }
        if (amp == NULL) break;
        p = amp + 1;
    }
    *count = n;
    return 0;
}

static int has_label_in(const Label *labels, int n, const char *name) {
    for (int i = 0; i < n; i++) if (strcmp(labels[i].name, name) == 0) return 1;
    return 0;
}






static void append_expo_labels(SBuf *b, const Label *labels, int n) {
    int first = 1;
    for (int i = 0; i < n; i++) {
        if (strcmp(labels[i].name, "__name__") == 0) continue;
        b->append( first ? "{" : ",");
        first = 0;
        b->append( labels[i].name);
        b->append( "=\"");
        for (const char *p = labels[i].value; *p; p++) {
            if (*p == '"' || *p == '\\') { b->putc( '\\'); b->putc( *p); }
            else if (*p == '\n') b->append( "\\n");
            else b->putc( *p);
        }
        b->putc( '"');
    }
    if (!first) b->putc( '}');
}


/* ------------------------------------------------------------------ */
/* web UI                                                              */
/* ------------------------------------------------------------------ */

static void append_ui_html(SBuf *b) {
    b->append( "<!doctype html>\n<html lang='en'><head><meta charset='utf-8'>");
    b->append( "<meta name='viewport' content='width=device-width,initial-scale=1'>");
    b->append( "<title>cprometheus</title><style>");
    b->append( "*{box-sizing:border-box}body{margin:0;background:#0d1117;color:#e6edf3;font:14px/1.5 -apple-system,BlinkMacSystemFont,'Segoe UI',Helvetica,Arial,sans-serif}");
    b->append( "header{display:flex;align-items:center;gap:16px;padding:14px 24px;background:#161b22;border-bottom:1px solid #30363d}");
    b->append( "h1{margin:0;font-size:18px;letter-spacing:.3px}header .tag{font-size:12px;color:#8b949e;border:1px solid #30363d;border-radius:10px;padding:1px 8px}");
    b->append( "#stats{margin-left:auto;color:#8b949e;font-size:12px}");
    b->append( "main{padding:20px 24px;display:grid;gap:20px;grid-template-columns:1fr;max-width:1200px;margin:0 auto}");
    b->append( "section{background:#161b22;border:1px solid #30363d;border-radius:10px;padding:16px 18px}");
    b->append( "h2{margin:0 0 12px;font-size:14px;color:#c9d1d9;text-transform:uppercase;letter-spacing:.6px}");
    b->append( "form{display:flex;gap:8px}input#q{flex:1;padding:9px 11px;border-radius:7px;border:1px solid #30363d;background:#0d1117;color:#e6edf3;font:13px ui-monospace,SFMono-Regular,Menlo,monospace}");
    b->append( "button{padding:9px 16px;border-radius:7px;border:1px solid #2ea043;background:#238636;color:#fff;font-weight:600;cursor:pointer}");
    b->append( "button:hover{background:#2ea043}#qerr{color:#f85149;margin-top:8px;font:12px ui-monospace,Menlo,monospace;white-space:pre-wrap}");
    b->append( "table{width:100%;border-collapse:collapse;margin-top:12px;font:12px ui-monospace,SFMono-Regular,Menlo,monospace}");
    b->append( "th{text-align:left;color:#8b949e;font-weight:600;border-bottom:1px solid #30363d;padding:6px 8px}");
    b->append( "td{padding:6px 8px;border-bottom:1px solid #21262d;vertical-align:top}td.v{color:#7ee787;text-align:right;white-space:nowrap}");
    b->append( ".pill{display:inline-block;padding:0 7px;border-radius:9px;font-size:11px;border:1px solid #30363d}");
    b->append( ".up{color:#7ee787;border-color:#238636}.down{color:#f85149;border-color:#8b2c2c}.unknown{color:#d29922;border-color:#9e6a03}");
    b->append( "#metrics{display:flex;flex-wrap:wrap;gap:6px;margin-top:12px;max-height:150px;overflow:auto}");
    b->append( "#metrics a{color:#79c0ff;text-decoration:none;border:1px solid #30363d;border-radius:6px;padding:2px 7px;font:11px ui-monospace,Menlo,monospace;cursor:pointer}");
    b->append( "#metrics a:hover{border-color:#58a6ff}footer{color:#8b949e;font-size:12px;text-align:center;padding:8px 0 24px}");
    b->append( "</style></head><body>");
    b->append( "<header><h1>cprometheus</h1><span class='tag'>Prometheus-compatible collector</span><span id='stats'></span></header>");
    b->append( "<main><section><h2>Query (PromQL subset)</h2>");
    b->append( "<form id='qform'><input id='q' name='query' placeholder='sum by (job) (rate(cprometheus_scrapes_total[1m]))' autocomplete='off' spellcheck='false'><button type='submit'>Execute</button></form>");
    b->append( "<div id='qerr'></div><table id='qres'><thead><tr><th style='width:30%'>Metric</th><th>Labels</th><th style='text-align:right'>Value</th></tr></thead><tbody></tbody></table>");
    b->append( "<div id='metrics'></div></section>");
    b->append( "<section><h2>Targets</h2><table id='targets'><thead><tr><th>Job</th><th>Instance</th><th>Health</th><th>Last scrape</th><th>Scrape URL</th></tr></thead><tbody></tbody></table></section>");
    b->append( "</main><footer>cprometheus ");
    b->append( CPROM_VERSION);
    b->append( " &mdash; /metrics &middot; /api/v1/query &middot; /api/v1/query_range &middot; /api/v1/targets</footer>");
    b->append( "<script>");
    b->append( "const q=document.getElementById('q'),qform=document.getElementById('qform'),qres=document.querySelector('#qres tbody'),qerr=document.getElementById('qerr');");
    b->append( "function esc(s){return String(s).replace(/[&<>]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;'}[c]));}");
    b->append( "async function runQuery(expr){qerr.textContent='';try{const r=await fetch('/api/v1/query?query='+encodeURIComponent(expr));const j=await r.json();qres.innerHTML='';");
    b->append( "if(j.status!=='success'){qerr.textContent=j.error||'query failed';return;}const data=j.data;const rows=data.resultType==='vector'?data.result:[{metric:{},value:data.result}];");
    b->append( "for(const row of rows){const name=row.metric.__name__||'';const labels=Object.entries(row.metric).filter(([k])=>k!=='__name__').map(([k,v])=>k+'=\"'+v+'\"').join(', ');");
    b->append( "qres.innerHTML+='<tr><td>'+esc(name)+'</td><td>'+esc(labels)+'</td><td class=\"v\">'+esc(row.value[1])+'</td></tr>';}");
    b->append( "if(rows.length===0){qres.innerHTML='<tr><td colspan=\"3\" style=\"color:#8b949e\">empty result</td></tr>';}");
    b->append( "}catch(e){qerr.textContent=String(e);}}");
    b->append( "qform.addEventListener('submit',ev=>{ev.preventDefault();runQuery(q.value.trim());});");
    b->append( "async function loadMeta(){try{const t=await (await fetch('/api/v1/targets')).json();const tb=document.querySelector('#targets tbody');tb.innerHTML='';");
    b->append( "let up=0;for(const tgt of t.data.activeTargets){const h=tgt.health;if(h==='up')up++;const l=tgt.labels;");
    b->append( "tb.innerHTML+='<tr><td>'+esc(l.job)+'</td><td>'+esc(l.instance)+'</td><td><span class=\"pill '+(h==='up'?'up':h==='down'?'down':'unknown')+'\">'+esc(h)+'</span></td><td>'+esc(tgt.lastScrape)+'</td><td>'+esc(tgt.scrapeUrl)+'</td></tr>';}");
    b->append( "const st=await (await fetch('/api/v1/status/tsdb')).json();document.getElementById('stats').textContent=st.data.headStats.numSeries+' series · '+up+'/'+t.data.activeTargets.length+' targets up';");
    b->append( "const m=await (await fetch('/api/v1/label/__name__/values')).json();const box=document.getElementById('metrics');box.innerHTML='';");
    b->append( "for(const name of m.data){const a=document.createElement('a');a.textContent=name;a.addEventListener('click',()=>{q.value=name;runQuery(name);});box.appendChild(a);}");
    b->append( "}catch(e){document.getElementById('stats').textContent='error: '+e;}}");
    b->append( "loadMeta();setInterval(loadMeta,5000);const params=new URLSearchParams(location.search);if(params.get('q')){q.value=params.get('q');runQuery(q.value);}");
    b->append( "</script></body></html>\n");
}

/* ------------------------------------------------------------------ */
/* request dispatch                                                    */
/* ------------------------------------------------------------------ */

static void respond_raw(SBuf *out, int status, const char *reason, const char *ctype,
                        const char *body, size_t blen) {
    out->reset();
    out->appendf( "HTTP/1.1 %d %s\r\n", status, reason);
    out->appendf( "Content-Type: %s\r\n", ctype);
    out->append( "Access-Control-Allow-Origin: *\r\nConnection: close\r\n");
    out->appendf( "Content-Length: %zu\r\n\r\n", blen);
    if (blen > 0) out->append_n( body, blen);
}


/* ------------------------------------------------------------------ */
/* HTTP server loop                                                    */
/* ------------------------------------------------------------------ */



static void client_send(int fd, SBuf *out) {
    size_t sent = 0;
    int spins = 0;
    while (sent < out->len() && spins < 1000) {
        if (!wait_fd(fd, POLLOUT, 2000)) break;
        ssize_t n = send(fd, out->c_str() + sent, out->len() - sent, 0);
        if (n > 0) sent += (size_t)n;
        else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) { spins++; continue; }
        else break;
    }
}


static int bind_listener(const char *host, int port) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { perror("socket"); return -1; }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        fprintf(stderr, "cprometheus: bad listen address '%s'\n", host);
        close(lfd);
        return -1;
    }
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "cprometheus: cannot bind %s:%d: %s\n", host, port, strerror(errno));
        close(lfd);
        return -1;
    }
    if (listen(lfd, 64) != 0) {
        perror("listen");
        close(lfd);
        return -1;
    }
    return lfd;
}

/* ------------------------------------------------------------------ */
/* --selftest                                                          */
/* ------------------------------------------------------------------ */

static int g_st_total = 0;
static int g_st_failed = 0;

static void st_check(int cond, const char *name) {
    g_st_total++;
    if (!cond) {
        g_st_failed++;
        printf("  FAIL: %s\n", name);
    }
}

class StSink {
    int n;
    char last_name[MAX_METRIC];
    Label last_labels[MAX_LABELS];
    int last_nlabels;
    double last_value;
    int last_has_ts;
    int64_t last_ts;
};

static int st_sink(void *ctx, const char *name, const Label *labels, int nlabels,
                   double value, int has_ts, int64_t ts) {
    StSink *s = (StSink *)ctx;
    s->n++;
    cstr_copy(s->last_name, sizeof(s->last_name), name);
    s->last_nlabels = nlabels;
    if (nlabels > 0) memcpy(s->last_labels, labels, (size_t)nlabels * sizeof(Label));
    s->last_value = value;
    s->last_has_ts = has_ts;
    s->last_ts = ts;
    return 0;
}

static int st_parse(const char *text, CPLUS_NULLABLE StSink *sink, ParseStats *stats, char *err, size_t errcap) {
    if (sink != NULL) memset(sink, 0, sizeof(*sink));
    if (sink != NULL) return parse_exposition(text, strlen(text), st_sink, sink, stats, err, errcap);
    return parse_exposition(text, strlen(text), sink_noop, &g_noop_ctx, stats, err, errcap);
}

static int st_eval(Tsdb *db, const char *query, int64_t t, QVec *out, int *is_scalar, char *err, size_t errcap) {
    QArena arena = QArena(g_qarena_mem, sizeof(g_qarena_mem));
    RegexTrack rt;
    Expr *e = promql_parse(query, &arena, &rt, err, errcap);
    if (e == NULL) { rt.reset(); return -1; }
    QueryEngine qe = QueryEngine(db, err, errcap);
    int rc = qe.eval(e, t, 0, out, is_scalar);
    rt.reset();
    return rc;
}

static double st_find(QVec *v, const char *label_name, const char *label_value) {
    for (int i = 0; i < v->n; i++) {
        if (strcmp(label_get(v->items[i].labels, v->items[i].nlabels, label_name), label_value) == 0) {
            return v->items[i].value;
        }
    }
    return NAN;
}

static int run_selftest(void) {
    char err[256];
    ParseStats stats;
    g_st_total = 0;
    g_st_failed = 0;
    printf("cprometheus selftest\n");

    /* durations */
    int64_t d = 0;
    st_check(parse_duration_ms("5s", &d) == 0 && d == 5000, "duration 5s");
    st_check(parse_duration_ms("1m30s", &d) == 0 && d == 90000, "duration 1m30s");
    st_check(parse_duration_ms("2h", &d) == 0 && d == 7200000, "duration 2h");
    st_check(parse_duration_ms("100ms", &d) == 0 && d == 100, "duration 100ms");
    st_check(parse_duration_ms("abc", &d) != 0, "duration rejects garbage");
    st_check(parse_duration_ms("5x", &d) != 0, "duration rejects unknown unit");

    /* exposition parsing */
    const char *good =
        "# HELP req_total Total requests\n"
        "# TYPE req_total counter\n"
        "req_total{job=\"api\",method=\"GET\"} 42\n"
        "req_total{job=\"api\",method=\"POST\"} 3.5 1700000000000\n"
        "# a plain comment\n"
        "temp_c 21.5\n";
    StSink sk;
    st_check(st_parse(good, &sk, &stats, err, sizeof(err)) == 0, "exposition valid parses");
    st_check(stats.samples == 3 && stats.families == 2 && stats.counters == 1, "exposition stats");
    st_check(sk.last_name[0] != 0, "exposition sink invoked");
    st_check(st_parse("x{a=\"b\"} 1 1700000000000\n", &sk, &stats, err, sizeof(err)) == 0, "sample with timestamp");
    st_check(sk.last_has_ts == 1 && sk.last_ts == 1700000000000LL, "timestamp captured");
    st_check(st_parse("x{l=\"a\\\"b\\\\c\\nd\"} 1\n", &sk, &stats, err, sizeof(err)) == 0, "label escapes parse");
    st_check(strcmp(sk.last_labels[0].value, "a\"b\\c\nd") == 0, "label escapes decoded");
    st_check(st_parse("x 1e3\n", &sk, &stats, err, sizeof(err)) == 0 && sk.last_value == 1000.0, "scientific value");
    st_check(st_parse("x NaN\ny +Inf\nz -Inf\n", &sk, &stats, err, sizeof(err)) == 0, "special float values");
    st_check(st_parse("m{} 7\n", &sk, &stats, err, sizeof(err)) == 0 && sk.last_nlabels == 0, "empty label set");

    /* negative exposition cases */
    st_check(st_parse("x{a=\"b\"} abc\n", NULL, &stats, err, sizeof(err)) != 0, "rejects non-numeric value");
    st_check(st_parse("x{a=\"b\" 1\n", NULL, &stats, err, sizeof(err)) != 0, "rejects unterminated label set");
    st_check(st_parse("x{a=\"b\",a=\"c\"} 1\n", NULL, &stats, err, sizeof(err)) != 0, "rejects duplicate labels");
    st_check(st_parse("1bad 1\n", NULL, &stats, err, sizeof(err)) != 0, "rejects invalid metric name");
    st_check(st_parse("x{a=\"b\"} 1 123 extra\n", NULL, &stats, err, sizeof(err)) != 0, "rejects trailing tokens");
    st_check(st_parse("x{a=\"b\"} 1 notanint\n", NULL, &stats, err, sizeof(err)) != 0, "rejects bad timestamp");
    st_check(st_parse("x{a=\"b\"}\n", NULL, &stats, err, sizeof(err)) != 0, "rejects missing value");
    st_check(st_parse("# TYPE x nonsense\nx 1\n", NULL, &stats, err, sizeof(err)) != 0, "rejects unknown type");
    st_check(st_parse("# TYPE x counter\n# TYPE x gauge\nx 1\n", NULL, &stats, err, sizeof(err)) != 0, "rejects duplicate TYPE");
    st_check(st_parse("x{a=\"b\\q\"} 1\n", NULL, &stats, err, sizeof(err)) != 0, "rejects bad escape");
    st_check(st_parse("x{a=\"b} 1\n", NULL, &stats, err, sizeof(err)) != 0, "rejects unterminated quote");
    st_check(st_parse("x{a=b} 1\n", NULL, &stats, err, sizeof(err)) != 0, "rejects unquoted label value");

    /* TSDB */
    Tsdb db;
    db.init(4);
    Label lb[2];
    cstr_copy(lb[0].name, MAX_LNAME, "job");
    cstr_copy(lb[0].value, MAX_LVALUE, "api");
    cstr_copy(lb[1].name, MAX_LNAME, "code");
    cstr_copy(lb[1].value, MAX_LVALUE, "200");
    st_check(db.append("req_total", lb, 2, 1000, 1.0) == 0, "tsdb append");
    st_check(db.append("req_total", lb, 2, 2000, 2.0) == 0, "tsdb append 2");
    st_check(db.append("req_total", lb, 2, 1500, 9.0) != 0, "tsdb rejects out-of-order");
    st_check(db.nseries == 1, "tsdb intern dedupes series");
    st_check(db.append("req_total", lb, 2, 3000, 3.0) == 0, "tsdb append 3");
    st_check(db.append("req_total", lb, 2, 4000, 4.0) == 0, "tsdb append 4");
    st_check(db.append("req_total", lb, 2, 5000, 5.0) == 0, "tsdb append 5");
    st_check(db.series[0].count == 4 && db.dropped == 1, "tsdb retention evicts oldest");
    QVec v;
    int is_scalar = 0;
    st_check(st_eval(&db, "req_total", 5000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1, "selector finds series");
    st_check(is_scalar == 0 && v.n == 1 && v.items[0].value == 5.0, "selector returns latest value");
    st_check(strcmp(label_get(v.items[0].labels, v.items[0].nlabels, "__name__"), "req_total") == 0, "selector keeps metric name");
    st_check(st_eval(&db, "req_total{job=\"api\",code=\"200\"}", 5000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1, "matcher equality");
    st_check(st_eval(&db, "req_total{job=\"other\"}", 5000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 0, "matcher mismatch");
    st_check(st_eval(&db, "req_total{job!=\"other\"}", 5000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1, "matcher inequality");
    st_check(st_eval(&db, "req_total{code=~\"2..\"}", 5000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1, "matcher regex");
    st_check(st_eval(&db, "req_total{code=~\"3..\"}", 5000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 0, "matcher regex mismatch");
    st_check(st_eval(&db, "{__name__=\"req_total\"}", 5000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1, "selector by __name__");
    st_check(st_eval(&db, "req_total", 400000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 0, "lookback expires old samples");

    /* PromQL range functions and aggregation */
    db.init(16);
    for (int i = 0; i < 6; i++) {
        Label l[2];
        cstr_copy(l[0].name, MAX_LNAME, "job");
        cstr_copy(l[0].value, MAX_LVALUE, i < 3 ? "api" : "web");
        cstr_copy(l[1].name, MAX_LNAME, "inst");
        cstr_copy(l[1].value, MAX_LVALUE, i % 3 == 0 ? "a" : (i % 3 == 1 ? "b" : "c"));
        double val = i < 3 ? (double)(i + 1) * 10.0 : (double)(i + 1) * 100.0;
        db.append("http_requests_total", l, 2, 10000 + i * 1000, val);
    }
    /* counter series api/a: 10 at t=10s, then 15 at 20s, 25 at 30s, 20 (reset) at 40s */
    db.init(32);
    Label cl[1];
    cstr_copy(cl[0].name, MAX_LNAME, "job");
    cstr_copy(cl[0].value, MAX_LVALUE, "api");
    db.append("http_requests_total", cl, 1, 10000, 10);
    db.append("http_requests_total", cl, 1, 20000, 15);
    db.append("http_requests_total", cl, 1, 30000, 25);
    db.append("http_requests_total", cl, 1, 40000, 20);
    Label wl[1];
    cstr_copy(wl[0].name, MAX_LNAME, "job");
    cstr_copy(wl[0].value, MAX_LVALUE, "web");
    db.append("http_requests_total", wl, 1, 10000, 100);
    db.append("http_requests_total", wl, 1, 20000, 120);
    db.append("http_requests_total", wl, 1, 30000, 150);
    db.append("http_requests_total", wl, 1, 40000, 180);

    st_check(st_eval(&db, "sum(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1 && v.items[0].value == 200.0, "sum aggregation");
    st_check(st_eval(&db, "sum by (job) (http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 2, "sum by job");
    st_check(st_eval(&db, "sum by (job) (http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && st_find(&v, "job", "api") == 20.0 && st_find(&v, "job", "web") == 180.0, "sum by job values");
    st_check(v.items[0].nlabels == 1 && strcmp(v.items[0].labels[0].name, "job") == 0, "aggregation drops metric name");
    st_check(st_eval(&db, "avg(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1 && v.items[0].value == 100.0, "avg aggregation");
    st_check(st_eval(&db, "count(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.items[0].value == 2.0, "count aggregation");
    st_check(st_eval(&db, "min(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.items[0].value == 20.0, "min aggregation");
    st_check(st_eval(&db, "max(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.items[0].value == 180.0, "max aggregation");
    st_check(st_eval(&db, "sum without (job) (http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1 && v.items[0].value == 200.0, "sum without");
    /* api: increase over 30s = 15 (10->15) + 10 (15->25) + 20 (reset to 20) = 45; span 30s -> rate 1.5 */
    st_check(st_eval(&db, "rate(http_requests_total{job=\"api\"}[30s])", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1 && fabs(v.items[0].value - 1.5) < 1e-9, "rate handles counter reset");
    st_check(st_eval(&db, "increase(http_requests_total{job=\"web\"}[30s])", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && fabs(v.items[0].value - 60.0) < 1e-9, "increase");
    st_check(st_eval(&db, "irate(http_requests_total{job=\"web\"}[30s])", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && fabs(v.items[0].value - 3.0) < 1e-9, "irate last two samples");
    st_check(st_eval(&db, "delta(http_requests_total{job=\"web\"}[30s])", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && fabs(v.items[0].value - 60.0) < 1e-9, "delta");
    st_check(st_eval(&db, "sum(rate(http_requests_total[30s]))", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 1 && fabs(v.items[0].value - 4.5) < 1e-9, "sum of rate");
    st_check(st_eval(&db, "sum by (job) (rate(http_requests_total[30s]))", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 2, "sum by job over rate");
    st_check(st_eval(&db, "rate(http_requests_total{job=\"web\"}[30s] offset 10s)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && fabs(v.items[0].value - 2.5) < 1e-9, "offset modifier");
    st_check(st_eval(&db, "2 * sum(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && !is_scalar && v.n == 1 && v.items[0].value == 400.0, "scalar multiply");
    st_check(st_eval(&db, "sum(http_requests_total) / 2", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && !is_scalar && v.items[0].value == 100.0, "scalar divide");
    st_check(st_eval(&db, "-(1 + 2) * 2", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && is_scalar && v.scalar == -6.0, "scalar expression");
    st_check(st_eval(&db, "http_requests_total", 400000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 0, "stale data outside lookback");

    /* query parse / eval errors */
    st_check(st_eval(&db, "http_requests_total{", 40000, &v, &is_scalar, err, sizeof(err)) != 0, "rejects unterminated matcher");
    st_check(st_eval(&db, "bogus_fn(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) != 0, "rejects unknown function");
    st_check(st_eval(&db, "rate(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) != 0, "rejects rate without range");
    st_check(st_eval(&db, "", 40000, &v, &is_scalar, err, sizeof(err)) != 0, "rejects empty query");
    st_check(st_eval(&db, "http_requests_total{a=~\"[\"}", 40000, &v, &is_scalar, err, sizeof(err)) != 0, "rejects invalid regex");
    st_check(st_eval(&db, "sum(http_requests_total) + sum(http_requests_total)", 40000, &v, &is_scalar, err, sizeof(err)) != 0, "rejects vector matching");
    st_check(st_eval(&db, "http_requests_total[1m]", 40000, &v, &is_scalar, err, sizeof(err)) != 0, "rejects bare range selector");
    st_check(st_eval(&db, "unknown_metric", 40000, &v, &is_scalar, err, sizeof(err)) == 0 && v.n == 0, "unknown metric returns empty vector");

    /* URL parsing */
    UrlParts u;
    st_check(u.parse("http://127.0.0.1:9090/metrics?x=1", err, sizeof(err)) == 0 && strcmp(u.host, "127.0.0.1") == 0 && u.port == 9090 && strcmp(u.path, "/metrics?x=1") == 0, "parse_url host+port+path");
    st_check(u.parse("http://example.com", err, sizeof(err)) == 0 && u.port == 80 && strcmp(u.path, "/") == 0, "parse_url default port");
    st_check(u.parse("https://example.com/x", err, sizeof(err)) != 0, "parse_url rejects https");
    st_check(u.parse("http://host:notaport/x", err, sizeof(err)) != 0, "parse_url rejects bad port");
    st_check(u.parse("http://user@host/x", err, sizeof(err)) != 0, "parse_url rejects userinfo");

    /* query parameter helpers */
    char pv[256];
    st_check(qparam("query=up&time=1", "query", pv, sizeof(pv)) == 1 && strcmp(pv, "up") == 0, "qparam query");
    st_check(qparam("query=sum%28up%29%20by%20%28job%29", "query", pv, sizeof(pv)) == 1 && strcmp(pv, "sum(up) by (job)") == 0, "qparam url-decodes");
    st_check(qparam("a=1", "missing", pv, sizeof(pv)) == 0, "qparam missing");
    st_check(parse_time_param("1700000000", &d) == 0 && d == 1700000000000LL, "parse_time_param seconds");
    st_check(parse_time_param("1700000000.5", &d) == 0 && d == 1700000000500LL, "parse_time_param fractional");
    st_check(parse_time_param("2026-01-02T03:04:05Z", &d) == 0 && d == 1767323045000LL, "parse_time_param rfc3339");
    st_check(parse_step_param("15s", &d) == 0 && d == 15000, "parse_step_param duration");
    st_check(parse_step_param("0", &d) != 0, "parse_step_param rejects zero");

    printf("selftest: %d/%d checks passed\n", g_st_total - g_st_failed, g_st_total);
    return g_st_failed == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* CLI: parse / scrape helpers                                         */
/* ------------------------------------------------------------------ */


class OutList {
    vector<OutSample, arena> items;
    int truncated;

    OutList(void) { this->truncated = 0; }
    void drop(void) { this->items.drop(); }
    int count(void) { return (int)this->items.length(); }
    OutSample get(int i) { return this->items.at((size_t)i); }

    void add(const char *name, const Label *labels, int nlabels,
             double value, int has_ts, int64_t ts) {
        if ((int)this->items.length() >= MAX_SCRAPE_OUT) { this->truncated = 1; return; }
        OutSample s;
        memset(&s, 0, sizeof(OutSample));
        cstr_copy(s.name, MAX_METRIC, name);
        s.nlabels = nlabels;
        if (nlabels > 0) memcpy(s.labels, labels, (size_t)nlabels * sizeof(Label));
        s.value = value;
        s.has_ts = has_ts;
        s.ts = ts;
        this->items.push(s);
    }
};

static int sink_collect(void *ctx, const char *name, const Label *labels, int nlabels,
                        double value, int has_ts, int64_t ts) {
    OutList *ol = (OutList *)ctx;
    ol->add(name, labels, nlabels, value, has_ts, ts);
    return 0;
}

static void emit_sample_text(SBuf *out, const OutSample *s) {
    out->append( s->name);
    if (s->nlabels > 0) {
        out->putc( '{');
        for (int i = 0; i < s->nlabels; i++) {
            if (i > 0) out->putc( ',');
            out->append( s->labels[i].name);
            out->append( "=\"");
            for (const char *p = s->labels[i].value; *p; p++) {
                if (*p == '"' || *p == '\\') { out->putc( '\\'); out->putc( *p); }
                else if (*p == '\n') out->append( "\\n");
                else out->putc( *p);
            }
            out->putc( '"');
        }
        out->putc( '}');
    }
    char vbuf[64];
    fmt_float(s->value, vbuf, sizeof(vbuf));
    out->appendf( " %s", vbuf);
    if (s->has_ts) out->appendf( " %lld", (long long)s->ts);
    out->putc( '\n');
}

static int emit_parse_result(const char *label, const char *source, ParseStats *st,
                             OutList *ol, int fmt_json) {
    SBuf out;
    
    if (fmt_json) {
        out.appendf( "{\"ok\":true,\"source\":\"%s\",\"samples\":%ld,\"families\":%ld,\"lines\":%ld,"
                         "\"types\":{\"counter\":%ld,\"gauge\":%ld,\"histogram\":%ld,\"summary\":%ld,\"untyped\":%ld},"
                         "\"truncated\":%s,\"metrics\":[",
                   source, st->samples, st->families, st->lines, st->counters, st->gauges,
                   st->histograms, st->summaries, st->untyped, ol->truncated ? "true" : "false");
        for (int i = 0; i < ol->count(); i++) {
            OutSample s = ol->get(i);
            if (i > 0) out.putc( ',');
            out.append( "{\"name\":\"");
            json_escape(&out, s.name);
            out.append( "\",\"labels\":");
            json_labels(&out, s.labels, s.nlabels);
            char vbuf[64];
            fmt_float(s.value, vbuf, sizeof(vbuf));
            out.appendf( ",\"value\":\"%s\"", vbuf);
            if (s.has_ts) out.appendf( ",\"timestamp\":%lld", (long long)s.ts);
            out.putc( '}');
        }
        out.append( "]}\n");
    } else {
        out.appendf( "%s: %s\n", label, source);
        out.appendf( "samples: %ld  families: %ld  lines: %ld\n", st->samples, st->families, st->lines);
        out.appendf( "types: counter=%ld gauge=%ld histogram=%ld summary=%ld untyped=%ld\n",
                   st->counters, st->gauges, st->histograms, st->summaries, st->untyped);
        for (int i = 0; i < ol->count(); i++) {
            OutSample s = ol->get(i);
            emit_sample_text(&out, &s);
        }
        if (ol->truncated) out.append( "# output truncated\n");
    }
    write_stdout(out.c_str() ? out.c_str() : "", out.len());
    out.drop();
    return 0;
}

static int read_all_stream(FILE *f, SBuf *out) {
    char tmp[8192];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0) {
        if (out->append_n(tmp, n) != 0) return -1;
        if (out->len() > 64L * 1024L * 1024L) return -1;
    }
    return 0;
}

static int cmd_parse(int argc, char **argv) {
    CPLUS_NULLABLE const char *path = NULL;
    int fmt_json = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            fmt_json = strcmp(argv[++i], "json") == 0;
        } else if (strncmp(argv[i], "--format=", 9) == 0) {
            fmt_json = strcmp(argv[i] + 9, "json") == 0;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: cprometheus parse [FILE|-] [--format text|json]\n");
            return 0;
        } else if (argv[i][0] == '-' && argv[i][1] != 0) {
            fprintf(stderr, "cprometheus parse: unknown option '%s'\n", argv[i]);
            return 2;
        } else {
            path = argv[i];
        }
    }
    SBuf data;
    char source[512];
    int read_ok = 1;
    if (path == NULL || strcmp(path, "-") == 0) {
        if (read_all_stream(stdin, &data) != 0) read_ok = 0;
        cstr_copy(source, sizeof(source), "<stdin>");
    } else {
        FILE *f = fopen(path, "rb");
        if (f) {
            if (read_all_stream(f, &data) != 0) read_ok = 0;
            fclose(f);
            cstr_copy(source, sizeof(source), path);
        } else {
            if (fmt_json) printf("{\"ok\":false,\"error\":\"cannot open %s\"}\n", path);
            else fprintf(stderr, "cprometheus parse: cannot open '%s': %s\n", path, strerror(errno));
            return 1;
        }
    }
    if (!read_ok) {
        if (fmt_json) printf("{\"ok\":false,\"error\":\"read failed or input too large\"}\n");
        else fprintf(stderr, "cprometheus parse: read failed or input too large\n");
        return 1;
    }
    char err[256];
    ParseStats stats;
    OutList ol;
    int rc = 1;
    if (parse_exposition(data.c_str(), data.len(), sink_collect, &ol, &stats, err, sizeof(err)) == 0) {
        emit_parse_result("parsed", source, &stats, &ol, fmt_json);
        rc = 0;
    } else if (fmt_json) {
        SBuf out;
        
        out.append( "{\"ok\":false,\"error\":\"");
        json_escape(&out, err);
        out.append( "\"}\n");
        write_stdout(out.c_str() ? out.c_str() : "", out.len());
        out.drop();
    } else {
        fprintf(stderr, "cprometheus parse: %s: %s\n", source, err);
    }
    ol.drop();
    return rc;
}

static int cmd_scrape(int argc, char **argv) {
    CPLUS_NULLABLE const char *url = NULL;
    int fmt_json = 0;
    int64_t timeout_ms = 5000;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) fmt_json = strcmp(argv[++i], "json") == 0;
        else if (strncmp(argv[i], "--format=", 9) == 0) fmt_json = strcmp(argv[i] + 9, "json") == 0;
        else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            if (parse_duration_ms(argv[++i], &timeout_ms) != 0) { fprintf(stderr, "cprometheus scrape: bad --timeout\n"); return 2; }
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: cprometheus scrape URL [--format text|json] [--timeout 5s]\n");
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "cprometheus scrape: unknown option '%s'\n", argv[i]);
            return 2;
        } else if (url == NULL) {
            url = argv[i];
        } else {
            fprintf(stderr, "cprometheus scrape: unexpected argument '%s'\n", argv[i]);
            return 2;
        }
    }
    if (url == NULL) {
        fprintf(stderr, "cprometheus scrape: URL required (try --help)\n");
        return 2;
    }
    int64_t t0 = now_ms();
    HttpResp resp;
    if (resp.get(url, (int)timeout_ms) != 0) {
        if (fmt_json) {
            SBuf out;
            
            out.append( "{\"ok\":false,\"url\":\"");
            json_escape(&out, url);
            out.append( "\",\"error\":\"");
            json_escape(&out, resp.error);
            out.append( "\"}\n");
            write_stdout(out.c_str() ? out.c_str() : "", out.len());
            out.drop();
        } else {
            fprintf(stderr, "cprometheus scrape: %s: %s\n", url, resp.error);
        }
        return 1;
    }
    double elapsed_ms = (double)(now_ms() - t0);
    if (resp.status != 200) {
        if (fmt_json) {
            SBuf out;
            
            out.append( "{\"ok\":false,\"url\":\"");
            json_escape(&out, url);
            out.appendf( "\",\"status\":%d,\"error\":\"server returned HTTP status %d\"}\n", resp.status, resp.status);
            write_stdout(out.c_str() ? out.c_str() : "", out.len());
            out.drop();
        } else {
            fprintf(stderr, "cprometheus scrape: %s: server returned HTTP status %d\n", url, resp.status);
        }
        resp.drop();
        return 1;
    }
    char err[256];
    ParseStats stats;
    OutList ol;
    int rc = 1;
    if (parse_exposition(resp.body_cstr(), resp.body_len(), sink_collect, &ol, &stats, err, sizeof(err)) == 0) {
        if (fmt_json) {
            char meta[256];
            snprintf(meta, sizeof(meta), "%s (%d bytes, %.1f ms)", url, resp.status, elapsed_ms);
            emit_parse_result("", meta, &stats, &ol, 1);
        } else {
            printf("scraped %s: HTTP %d, %zu bytes in %.1f ms\n", url, resp.status, resp.body_len(), elapsed_ms);
            emit_parse_result("source", url, &stats, &ol, 0);
        }
        rc = 0;
    } else if (fmt_json) {
        SBuf out;
        
        out.append( "{\"ok\":false,\"url\":\"");
        json_escape(&out, url);
        out.append( "\",\"error\":\"");
        json_escape(&out, err);
        out.append( "\"}\n");
        write_stdout(out.c_str() ? out.c_str() : "", out.len());
        out.drop();
    } else {
        fprintf(stderr, "cprometheus scrape: %s: %s\n", url, err);
    }
    ol.drop();
    resp.drop();
    return rc;
}

static int cmd_query(int argc, char **argv) {
    const char *base = "http://127.0.0.1:9090";
    CPLUS_NULLABLE const char *time_arg = NULL;
    CPLUS_NULLABLE const char *start_arg = NULL;
    CPLUS_NULLABLE const char *end_arg = NULL;
    CPLUS_NULLABLE const char *step_arg = NULL;
    char expr[2048];
    expr[0] = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--url") == 0 && i + 1 < argc) base = argv[++i];
        else if (strncmp(argv[i], "--url=", 6) == 0) base = argv[i] + 6;
        else if (strcmp(argv[i], "--time") == 0 && i + 1 < argc) time_arg = argv[++i];
        else if (strcmp(argv[i], "--start") == 0 && i + 1 < argc) start_arg = argv[++i];
        else if (strcmp(argv[i], "--end") == 0 && i + 1 < argc) end_arg = argv[++i];
        else if (strcmp(argv[i], "--step") == 0 && i + 1 < argc) step_arg = argv[++i];
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: cprometheus query [--url http://127.0.0.1:9090] [--time T] EXPR\n"
                   "       cprometheus query [--url URL] --start T --end T --step DUR EXPR\n");
            return 0;
        } else if (argv[i][0] == '-' && argv[i][1] == '-') {
            fprintf(stderr, "cprometheus query: unknown option '%s'\n", argv[i]);
            return 2;
        } else {
            size_t cur = strlen(expr);
            size_t add = strlen(argv[i]);
            if (cur + add + 2 >= sizeof(expr)) { fprintf(stderr, "cprometheus query: expression too long\n"); return 2; }
            if (cur > 0) expr[cur++] = ' ';
            memcpy(expr + cur, argv[i], add + 1);
        }
    }
    if (expr[0] == 0) {
        fprintf(stderr, "cprometheus query: expression required (try --help)\n");
        return 2;
    }
    SBuf url;
    
    url.append( base);
    if (start_arg != NULL || end_arg != NULL || step_arg != NULL) {
        if (start_arg == NULL || end_arg == NULL || step_arg == NULL) {
            fprintf(stderr, "cprometheus query: --start, --end and --step must be given together\n");
            url.drop();
            return 2;
        }
        url.append( "/api/v1/query_range?query=");
        url_encode(&url, expr);
        url.append( "&start=");
        url_encode(&url, start_arg);
        url.append( "&end=");
        url_encode(&url, end_arg);
        url.append( "&step=");
        url_encode(&url, step_arg);
    } else {
        url.append( "/api/v1/query?query=");
        url_encode(&url, expr);
        if (time_arg != NULL) {
            url.append( "&time=");
            url_encode(&url, time_arg);
        }
    }
    HttpResp resp;
    if (resp.get(url.c_str(), 10000) != 0) {
        fprintf(stderr, "cprometheus query: %s\n", resp.error);
        url.drop();
        return 1;
    }
    write_stdout(resp.body_cstr(), resp.body_len());
    if (resp.body_len() == 0 || resp.body_cstr()[resp.body_len() - 1] != '\n') fputc('\n', stdout);
    int ok = resp.status == 200 && strstr(resp.body_cstr(), "\"status\":\"success\"") != NULL;
    resp.drop();
    url.drop();
    return ok ? 0 : 1;
}

static int cmd_targets(int argc, char **argv) {
    const char *base = "http://127.0.0.1:9090";
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--url") == 0 && i + 1 < argc) base = argv[++i];
        else if (strncmp(argv[i], "--url=", 6) == 0) base = argv[i] + 6;
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: cprometheus targets [--url http://127.0.0.1:9090]\n");
            return 0;
        }
    }
    char url[1024];
    snprintf(url, sizeof(url), "%s/api/v1/targets", base);
    HttpResp resp;
    if (resp.get(url, 10000) != 0) {
        fprintf(stderr, "cprometheus targets: %s\n", resp.error);
        return 1;
    }
    write_stdout(resp.body_cstr(), resp.body_len());
    if (resp.body_len() == 0 || resp.body_cstr()[resp.body_len() - 1] != '\n') fputc('\n', stdout);
    int ok = resp.status == 200;
    resp.drop();
    return ok ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* in-process benchmark                                                */
/* ------------------------------------------------------------------ */

static int cmd_bench(int argc, char **argv) {
    long samples = 200000;
    int nseries = 500;
    int queries = 200;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--samples") == 0 && i + 1 < argc) samples = atol(argv[++i]);
        else if (strcmp(argv[i], "--series") == 0 && i + 1 < argc) nseries = atoi(argv[++i]);
        else if (strcmp(argv[i], "--queries") == 0 && i + 1 < argc) queries = atoi(argv[++i]);
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: cprometheus bench [--samples N] [--series N] [--queries N]\n");
            return 0;
        }
    }
    if (samples <= 0) samples = 1;
    if (nseries <= 0) nseries = 1;
    if (nseries > MAX_SERIES) nseries = MAX_SERIES;
    if (queries <= 0) queries = 1;
    long per_series = samples / nseries;
    if (per_series < 2) per_series = 2;
    if (per_series > 2048) per_series = 2048;

    SBuf text;
    
    text.append( "# TYPE bench_metrics gauge\n");
    long total = 0;
    for (long k = 0; k < per_series; k++) {
        for (int i = 0; i < nseries; i++) {
            text.appendf( "bench_metrics{idx=\"%d\",job=\"bench\",instance=\"host:9100\"} %d.%03ld\n",
                       i, (int)((i + k) % 1000), (long)(k % 1000));
            total++;
        }
    }
    ParseStats pst;
    char err[256];
    if (parse_exposition(text.c_str(), text.len(), sink_noop, &g_noop_ctx, &pst, err, sizeof(err)) != 0) {
        fprintf(stderr, "cprometheus bench: generated exposition failed to parse: %s\n", err);
        text.drop();
        return 1;
    }
    double t0 = now_us();
    parse_exposition(text.c_str(), text.len(), sink_noop, &g_noop_ctx, &pst, err, sizeof(err));
    double parse_us = now_us() - t0;
    if (parse_us <= 0) parse_us = 1;

    int retention = (int)(per_series + 16);
    if (retention > 2048) retention = 2048;
    Tsdb *db = (Tsdb *)malloc(sizeof(Tsdb));
    memset(db, 0, sizeof(*db));
    db->init(retention);
    Label lab[3];
    cstr_copy(lab[0].name, MAX_LNAME, "idx");
    cstr_copy(lab[1].name, MAX_LNAME, "job");
    cstr_copy(lab[1].value, MAX_LVALUE, "bench");
    cstr_copy(lab[2].name, MAX_LNAME, "instance");
    cstr_copy(lab[2].value, MAX_LVALUE, "host:9100");
    t0 = now_us();
    long appended = 0;
    for (long k = 0; k < per_series; k++) {
        for (int i = 0; i < nseries; i++) {
            char ibuf[16];
            snprintf(ibuf, sizeof(ibuf), "%d", i);
            cstr_copy(lab[0].value, MAX_LVALUE, ibuf);
            if (db->append("bench_metrics", lab, 3, 1700000000000LL + k * 1000LL, (double)(i + k)) == 0) appended++;
        }
    }
    double append_us = now_us() - t0;
    if (append_us <= 0) append_us = 1;

    int64_t t_query = 1700000000000LL + (per_series - 1) * 1000LL;
    const char *queries_list[4];
    queries_list[0] = "bench_metrics{idx=\"0\"}";
    queries_list[1] = "sum by (job) (bench_metrics)";
    queries_list[2] = "sum(rate(bench_metrics[1m]))";
    queries_list[3] = "avg(bench_metrics)";
    SBuf jb;
    
    jb.append( "{\n");
    jb.appendf( "  \"samples_generated\": %ld,\n", total);
    jb.appendf( "  \"series\": %d,\n", nseries);
    jb.appendf( "  \"exposition_bytes\": %zu,\n", text.len());
    jb.appendf( "  \"parse_ms\": %.3f,\n", parse_us / 1000.0);
    jb.appendf( "  \"parse_samples_per_sec\": %.0f,\n", (double)total * 1000000.0 / parse_us);
    jb.appendf( "  \"parse_mb_per_sec\": %.2f,\n", (double)text.len() / (1024.0 * 1024.0) * 1000000.0 / parse_us);
    jb.appendf( "  \"append_ms\": %.3f,\n", append_us / 1000.0);
    jb.appendf( "  \"append_samples_per_sec\": %.0f,\n", (double)appended * 1000000.0 / append_us);
    jb.appendf( "  \"append_series\": %d,\n", db->nseries);
    jb.append( "  \"queries\": [\n");
    for (int q = 0; q < 4; q++) {
        QVec v;
        int is_scalar = 0;
        double best_us = 1e18, sum_us = 0;
        int evaluated = 0;
        int last_size = 0;
        for (int it = 0; it < queries; it++) {
            double q0 = now_us();
            int rc = st_eval(db, queries_list[q], t_query, &v, &is_scalar, err, sizeof(err));
            double us = now_us() - q0;
            if (rc != 0) break;
            evaluated++;
            sum_us += us;
            if (us < best_us) best_us = us;
            last_size = v.n;
        }
        double avg_us = evaluated > 0 ? sum_us / evaluated : 0;
        jb.append( "    {\"query\": \"");
        json_escape(&jb, queries_list[q]);
        jb.appendf( "\", \"evaluations\": %d, \"avg_us\": %.2f, \"best_us\": %.2f, \"result_size\": %d}%s\n",
                   evaluated, avg_us, evaluated > 0 ? best_us : 0, last_size, q == 3 ? "" : ",");
    }
    jb.append( "  ]\n}\n");
    write_stdout(jb.c_str(), jb.len());
    jb.drop();
    db->cleanup();
    free(db);
    text.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* serve command and main                                              */
/* ------------------------------------------------------------------ */

static void usage(FILE *out) {
    fprintf(out,
        "cprometheus %s — Prometheus-compatible metrics collector in Modern C+\n"
        "\n"
        "usage: cprometheus <command> [options]\n"
        "\n"
        "commands:\n"
        "  serve      run the scraper, in-memory TSDB, HTTP API, /metrics and web UI\n"
        "               [--config FILE] [--listen HOST:PORT] [--target URL]...\n"
        "               [--scrape-interval DUR] [--scrape-timeout DUR]\n"
        "               [--retention-points N] [--verbose]\n"
        "  scrape URL fetch one metrics endpoint and print the parsed samples\n"
        "               [--format text|json] [--timeout DUR]\n"
        "  parse FILE parse a Prometheus text exposition file ('-' for stdin)\n"
        "               [--format text|json]\n"
        "  query EXPR evaluate a PromQL-subset expression against a running server\n"
        "               [--url URL] [--time T]\n"
        "               [--start T --end T --step DUR]\n"
        "  targets    list scrape targets of a running server [--url URL]\n"
        "  bench      in-process parser / TSDB / query benchmark (JSON output)\n"
        "  selftest   run built-in unit checks\n"
        "\n"
        "global options:\n"
        "  -h, --help       show this help\n"
        "  --version        print the version\n"
        "  --selftest       run built-in unit checks\n"
        "\n"
        "routes served by `serve`:\n"
        "  GET  /                              web UI (query box, targets, metric list)\n"
        "  GET  /metrics                       self-instrumentation exposition\n"
        "  GET  /-/healthy, /-/ready            liveness / readiness\n"
        "  GET  /api/v1/query                   instant PromQL query\n"
        "  GET  /api/v1/query_range             range PromQL query\n"
        "  GET  /api/v1/series?match[]=...      series matching selectors\n"
        "  GET  /api/v1/labels                  label names\n"
        "  GET  /api/v1/label/<name>/values     label values\n"
        "  GET  /api/v1/targets                 scrape target health\n"
        "  GET  /api/v1/status/tsdb             TSDB statistics\n",
        CPROM_VERSION);
}

static int split_host_port(const char *s, char *host, size_t hcap, int *port) {
    const char *colon = strrchr(s, ':');
    if (colon == NULL) return -1;
    size_t hl = (size_t)(colon - s);
    if (hl == 0 || hl >= hcap) return -1;
    memcpy(host, s, hl);
    host[hl] = 0;
    CPLUS_NULLABLE char *end = NULL;
    long p = strtol(colon + 1, &end, 10);
    if (end == colon + 1 || *end != 0 || p <= 0 || p > 65535) return -1;
    *port = (int)p;
    return 0;
}

static int cmd_serve(int argc, char **argv) {
    App app_obj = App();
    App *app = &app_obj;
    cstr_copy(app->listen_host, sizeof(app->listen_host), "127.0.0.1");
    app->listen_port = 9090;
    app->scrape_interval_ms = 15000;
    app->scrape_timeout_ms = 10000;
    app->retention = 720;
    app->started_ms = now_ms();
    CPLUS_NULLABLE const char *config_path = NULL;
    char *targets[MAX_TARGETS];
    int ntarget_args = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) config_path = argv[++i];
        else if (strncmp(argv[i], "--config=", 9) == 0) config_path = argv[i] + 9;
        else if (strcmp(argv[i], "--listen") == 0 && i + 1 < argc) {
            if (split_host_port(argv[++i], app->listen_host, sizeof(app->listen_host), &app->listen_port) != 0) {
                fprintf(stderr, "cprometheus: bad --listen value\n");
                return 2;
            }
        } else if (strncmp(argv[i], "--listen=", 9) == 0) {
            if (split_host_port(argv[i] + 9, app->listen_host, sizeof(app->listen_host), &app->listen_port) != 0) {
                fprintf(stderr, "cprometheus: bad --listen value\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--target") == 0 && i + 1 < argc) {
            if (ntarget_args < MAX_TARGETS) targets[ntarget_args++] = argv[++i];
        } else if (strcmp(argv[i], "--scrape-interval") == 0 && i + 1 < argc) {
            if (parse_duration_ms(argv[++i], &app->scrape_interval_ms) != 0 || app->scrape_interval_ms < 100) {
                fprintf(stderr, "cprometheus: bad --scrape-interval\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--scrape-timeout") == 0 && i + 1 < argc) {
            if (parse_duration_ms(argv[++i], &app->scrape_timeout_ms) != 0 || app->scrape_timeout_ms < 100) {
                fprintf(stderr, "cprometheus: bad --scrape-timeout\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--retention-points") == 0 && i + 1 < argc) {
            long r = atol(argv[++i]);
            if (r < 1 || r > 2048) { fprintf(stderr, "cprometheus: --retention-points must be 1..2048\n"); return 2; }
            app->retention = (int)r;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            app->verbose = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "cprometheus serve: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }
    app->db.init(app->retention);
    pthread_mutex_init(&app->mu, NULL);

    char err[256];
    if (config_path != NULL) {
        if (app->load_config(config_path, err, sizeof(err)) != 0) {
            fprintf(stderr, "cprometheus: config error: %s\n", err);
            return 2;
        }
    }
    for (int i = 0; i < ntarget_args; i++) {
        if (app->add_target("target", targets[i], "/metrics", app->scrape_interval_ms,
                       app->scrape_timeout_ms, g_no_labels, 0, err, sizeof(err)) != 0) {
            fprintf(stderr, "cprometheus: target error: %s\n", err);
            return 2;
        }
    }
    if (app->ntargets == 0) {
        char self[160];
        snprintf(self, sizeof(self), "127.0.0.1:%d", app->listen_port);
        if (app->add_target("cprometheus", self, "/metrics", app->scrape_interval_ms,
                       app->scrape_timeout_ms, g_no_labels, 0, err, sizeof(err)) != 0) {
            fprintf(stderr, "cprometheus: target error: %s\n", err);
            return 2;
        }
    }
    if (app->scrape_timeout_ms > app->scrape_interval_ms) app->scrape_timeout_ms = app->scrape_interval_ms;

    int lfd = bind_listener(app->listen_host, app->listen_port);
    if (lfd < 0) return 1;

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);
    g_stop = 0;

    pthread_t th;
    if (pthread_create(&th, NULL, scrape_thread, app) != 0) {
        fprintf(stderr, "cprometheus: cannot start scraper thread\n");
        close(lfd);
        return 1;
    }
    printf("cprometheus %s listening on http://%s:%d  targets=%d scrape_interval=%.3gs retention=%d\n",
           CPROM_VERSION, app->listen_host, app->listen_port, app->ntargets,
           (double)app->scrape_interval_ms / 1000.0, app->retention);
    fflush(stdout);

    while (!g_stop) {
        struct pollfd pfd;
        pfd.fd = lfd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 200);
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) continue;
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) continue;
        app->handle_client(cfd);
        close(cfd);
    }
    close(lfd);
    pthread_join(th, NULL);
    printf("cprometheus stopped (%lld scrapes, %lld http requests)\n",
           (long long)app->scrapes_total, (long long)app->http_requests_total);
    app->db.cleanup();
    pthread_mutex_destroy(&app->mu);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(stderr);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        usage(stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0 || strcmp(cmd, "version") == 0) {
        printf("cprometheus %s\n", CPROM_VERSION);
        return 0;
    }
    if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0) {
        return run_selftest();
    }
    if (strcmp(cmd, "serve") == 0) return cmd_serve(argc - 2, argv + 2);
    if (strcmp(cmd, "parse") == 0) return cmd_parse(argc - 2, argv + 2);
    if (strcmp(cmd, "scrape") == 0) return cmd_scrape(argc - 2, argv + 2);
    if (strcmp(cmd, "query") == 0) return cmd_query(argc - 2, argv + 2);
    if (strcmp(cmd, "targets") == 0) return cmd_targets(argc - 2, argv + 2);
    if (strcmp(cmd, "bench") == 0) return cmd_bench(argc - 2, argv + 2);
    fprintf(stderr, "cprometheus: unknown command '%s'\n", cmd);
    usage(stderr);
    return 2;
}
