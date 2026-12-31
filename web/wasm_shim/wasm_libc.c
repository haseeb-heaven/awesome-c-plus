/*
 * wasm_libc.c — a small freestanding libc for the C+ WebAssembly builds.
 *
 * The C+ projects are lowered to C by `c+ --emit-c` and compiled with
 * `clang --target=wasm32 -nostdlib` (no wasi-sdk, no emscripten). That needs
 * a libc, so this file provides the slice the showcase programs actually use:
 * a bin-based heap allocator, string/memory routines, a printf/scanf core,
 * math, time, and a tiny in-memory virtual file system that the JS harness
 * fills and drains across runs.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <termios.h>

/* ------------------------------------------------------------------ imports */

__attribute__((import_module("env"), import_name("now_ms"))) extern double env_now_ms(void);

/* ------------------------------------------------------------ output capture */

#define OUT_CAP (512u * 1024u)
static char g_out[OUT_CAP];
static size_t g_out_len;
static char g_err[OUT_CAP];
static size_t g_err_len;
static int g_exit_code;
static int g_exited;

static void out_ch(char c) {
    if (g_out_len + 1 < OUT_CAP) g_out[g_out_len++] = c;
}
static void err_ch(char c) {
    if (g_err_len + 1 < OUT_CAP) g_err[g_err_len++] = c;
}
static void out_mem(const char *p, size_t n) {
    for (size_t i = 0; i < n; i++) out_ch(p[i]);
}
static void err_mem(const char *p, size_t n) {
    for (size_t i = 0; i < n; i++) err_ch(p[i]);
}

/* ----------------------------------------------------------------- allocator */

#ifndef HEAP_BYTES
#define HEAP_BYTES (24u * 1024u * 1024u)
#endif

static uint8_t g_heap[HEAP_BYTES] __attribute__((aligned(16)));
typedef struct Blk { size_t size; struct Blk *next; size_t magic; } Blk;
#define BLK_MAGIC ((size_t)0xB10C4B10u)
#define NBINS 27
static Blk *g_bins[NBINS];
static uint8_t *g_brk;
static uint8_t *g_heap_end;

static void mem_init(void) {
    g_brk = g_heap;
    g_heap_end = g_heap + HEAP_BYTES;
    for (int i = 0; i < NBINS; i++) g_bins[i] = NULL;
}
static int bin_for(size_t n) {
    int b = 0;
    size_t s = 32;
    while (s < n && b < NBINS - 1) { s <<= 1; b++; }
    return b;
}
static void *xmalloc(size_t n) {
    if (!g_brk) mem_init();
    if (n == 0) n = 1;
    n = (n + 15u) & ~(size_t)15u;
    int b = bin_for(n);
    for (int i = b; i < NBINS; i++) {
        Blk **pp = &g_bins[i];
        while (*pp) {
            Blk *blk = *pp;
            if (blk->size >= n) {
                *pp = blk->next;
                if (blk->size >= n + sizeof(Blk) + 64) {
                    Blk *rest = (Blk *)((uint8_t *)blk + sizeof(Blk) + n);
                    rest->size = blk->size - n - sizeof(Blk);
                    rest->magic = BLK_MAGIC;
                    int rb = bin_for(rest->size);
                    rest->next = g_bins[rb];
                    g_bins[rb] = rest;
                    blk->size = n;
                }
                blk->magic = BLK_MAGIC;
                return (uint8_t *)blk + sizeof(Blk);
            }
            pp = &blk->next;
        }
    }
    size_t need = sizeof(Blk) + n;
    if ((size_t)(g_heap_end - g_brk) < need) { errno = ENOMEM; return NULL; }
    Blk *blk = (Blk *)g_brk;
    g_brk += need;
    blk->size = n;
    blk->next = NULL;
    blk->magic = BLK_MAGIC;
    return (uint8_t *)blk + sizeof(Blk);
}
static void xfree(void *p) {
    if (!p) return;
    Blk *blk = (Blk *)((uint8_t *)p - sizeof(Blk));
    if (blk->magic != BLK_MAGIC) return;
    blk->magic = 0;
    int b = bin_for(blk->size);
    blk->next = g_bins[b];
    g_bins[b] = blk;
}
void *malloc(size_t n) { return xmalloc(n); }
void free(void *p) { xfree(p); }
void *calloc(size_t n, size_t sz) {
    size_t total = n * sz;
    void *p = xmalloc(total);
    if (p) memset(p, 0, total);
    return p;
}
void *realloc(void *p, size_t n) {
    if (!p) return xmalloc(n);
    if (n == 0) { xfree(p); return NULL; }
    Blk *blk = (Blk *)((uint8_t *)p - sizeof(Blk));
    if (blk->size >= n) return p;
    void *np = xmalloc(n);
    if (!np) return NULL;
    memcpy(np, p, blk->size);
    xfree(p);
    return np;
}

int errno;

/* --------------------------------------------------------------- string/mem */

void *memset(void *dst, int c, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (unsigned char)c;
    return dst;
}
void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}
void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d == s || n == 0) return dst;
    if (d < s) { for (size_t i = 0; i < n; i++) d[i] = s[i]; }
    else { for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1]; }
    return dst;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}
void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; i < n; i++) if (p[i] == (unsigned char)c) return (void *)(p + i);
    return NULL;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
size_t strnlen(const char *s, size_t n) { size_t i = 0; while (i < n && s[i]) i++; return i; }
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
        if (!a[i]) return 0;
    }
    return 0;
}
char *strcpy(char *dst, const char *src) { char *d = dst; while ((*d++ = *src++)) {} return dst; }
char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = 0;
    return dst;
}
char *strcat(char *dst, const char *src) { char *d = dst + strlen(dst); while ((*d++ = *src++)) {} return dst; }
char *strncat(char *dst, const char *src, size_t n) {
    char *d = dst + strlen(dst);
    size_t i = 0;
    for (; i < n && src[i]; i++) d[i] = src[i];
    d[i] = 0;
    return dst;
}
char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}
char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) break;
    }
    return (char *)last;
}
char *strstr(const char *hay, const char *needle) {
    if (!*needle) return (char *)hay;
    size_t n = strlen(needle);
    for (; *hay; hay++) if (!strncmp(hay, needle, n)) return (char *)hay;
    return NULL;
}
size_t strspn(const char *s, const char *accept) {
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) n++;
    return n;
}
size_t strcspn(const char *s, const char *reject) {
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}
char *strpbrk(const char *s, const char *accept) {
    for (; *s; s++) if (strchr(accept, *s)) return (char *)s;
    return NULL;
}
char *strtok_r(char *s, const char *delim, char **save) {
    if (!s) s = *save;
    if (!s) return NULL;
    s += strspn(s, delim);
    if (!*s) { *save = NULL; return NULL; }
    char *end = s + strcspn(s, delim);
    if (*end) { *end = 0; *save = end + 1; } else *save = NULL;
    return s;
}
char *strtok(char *s, const char *delim) {
    static char *save;
    return strtok_r(s, delim, &save);
}
char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)xmalloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
char *strndup(const char *s, size_t n) {
    size_t len = strnlen(s, n);
    char *p = (char *)xmalloc(len + 1);
    if (p) { memcpy(p, s, len); p[len] = 0; }
    return p;
}
int strcasecmp(const char *a, const char *b) {
    for (;; a++, b++) {
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb || !ca) return ca - cb;
    }
}
int strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]), cb = tolower((unsigned char)b[i]);
        if (ca != cb || !ca) return ca - cb;
    }
    return 0;
}
char *strerror(int e) {
    switch (e) {
        case 0: return (char *)"Success";
        case ENOENT: return (char *)"No such file or directory";
        case EACCES: return (char *)"Permission denied";
        case EEXIST: return (char *)"File exists";
        case EINVAL: return (char *)"Invalid argument";
        case ENOMEM: return (char *)"Out of memory";
        case ENOTDIR: return (char *)"Not a directory";
        case EISDIR: return (char *)"Is a directory";
        case ENOTEMPTY: return (char *)"Directory not empty";
        case EROFS: return (char *)"Read-only file system";
        default: return (char *)"Unknown error";
    }
}

/* --------------------------------------------------------------------- ctype */

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isprint(int c) { return c >= 0x20 && c < 0x7f; }
int isgraph(int c) { return c > 0x20 && c < 0x7f; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int iscntrl(int c) { return (c >= 0 && c < 0x20) || c == 0x7f; }
int tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
int toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

/* -------------------------------------------------------------------- printf */

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    int sink; /* 0 = stdout, 1 = stderr, -1 = string */
} Emit;

static void em_ch(Emit *e, char c) {
    if (e->sink == -1) {
        if (e->buf && e->len + 1 < e->cap) e->buf[e->len] = c;
    } else if (e->sink == 0) out_ch(c);
    else err_ch(c);
    e->len++;
}
static void em_pad(Emit *e, char c, int n) { while (n-- > 0) em_ch(e, c); }
static void em_mem(Emit *e, const char *p, size_t n) { for (size_t i = 0; i < n; i++) em_ch(e, p[i]); }

static void em_uint(Emit *e, unsigned long long v, int base, int upper, char sign,
                    int width, int prec, int zero, int left, int alt) {
    char tmp[72];
    int n = 0;
    const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0) { if (prec != 0) tmp[n++] = '0'; }
    else { while (v) { tmp[n++] = dg[v % (unsigned)base]; v /= (unsigned)base; } }
    int zeros = prec > n ? prec - n : 0;
    const char *pfx = "";
    int plen = 0;
    if (alt && base == 16 && (n > 0 && !(n == 1 && tmp[0] == '0'))) { pfx = upper ? "0X" : "0x"; plen = 2; }
    if (alt && base == 8 && (n == 0 || tmp[n - 1] != '0')) zeros++;
    int total = n + zeros + (sign ? 1 : 0) + plen;
    if (!left && !zero) em_pad(e, ' ', width - total);
    if (sign) em_ch(e, sign);
    if (plen) em_mem(e, pfx, (size_t)plen);
    if (!left && zero) em_pad(e, '0', width - total);
    em_pad(e, '0', zeros);
    for (int i = n - 1; i >= 0; i--) em_ch(e, tmp[i]);
    if (left) em_pad(e, ' ', width - total);
}

static int fmt_double(char *out, double v, int prec, char spec, int alt) {
    /* writes the unsigned fixed/scientific body (digits only) into out */
    int n = 0;
    char tmp[64];
    if (v != v) { strcpy(out, "nan"); return 3; }
    if (v > 1.7e308 * 1.0 && v == v * 2) { strcpy(out, "inf"); return 3; }
    if (v == 0) {
        out[n++] = '0';
        if (prec > 0 || alt) { out[n++] = '.'; for (int i = 0; i < prec; i++) out[n++] = '0'; }
        out[n] = 0;
        return n;
    }
    if (spec == 'f' || spec == 'F') {
        if (prec > 18) prec = 18;
        double scale = 1.0;
        for (int i = 0; i < prec; i++) scale *= 10.0;
        double r = v * scale;
        if (r >= 1.8e19) {
            spec = 'e';
        } else {
            unsigned long long ip = (unsigned long long)(r + 0.5);
            unsigned long long whole = ip;
            unsigned long long frac = 0;
            unsigned long long p10 = 1;
            for (int i = 0; i < prec; i++) p10 *= 10ULL;
            whole = ip / p10;
            frac = ip % p10;
            int m = 0;
            if (whole == 0) tmp[m++] = '0';
            else { while (whole) { tmp[m++] = (char)('0' + whole % 10); whole /= 10; } }
            for (int i = m - 1; i >= 0; i--) out[n++] = tmp[i];
            if (prec > 0 || alt) {
                out[n++] = '.';
                char fb[24];
                for (int i = prec - 1; i >= 0; i--) { fb[i] = (char)('0' + frac % 10); frac /= 10; }
                for (int i = 0; i < prec; i++) out[n++] = fb[i];
            }
            out[n] = 0;
            return n;
        }
    }
    /* 'e' style */
    int exp10 = 0;
    double r = v;
    while (r >= 10.0) { r /= 10.0; exp10++; }
    while (r < 1.0) { r *= 10.0; exp10--; }
    double scale = 1.0;
    for (int i = 0; i < prec; i++) scale *= 10.0;
    unsigned long long ip = (unsigned long long)(r * scale + 0.5);
    int m = 0;
    unsigned long long whole = (scale > 1.0) ? ip / (unsigned long long)scale : ip;
    unsigned long long frac = (scale > 1.0) ? ip % (unsigned long long)scale : 0;
    if (whole >= 10) { whole /= 10; exp10++; }
    if (scale > 1.0) {
        unsigned long long p10 = 1;
        for (int i = 1; i < prec; i++) p10 *= 10ULL;
        if (prec == 1) { whole = ip / 10ULL; }
        if (whole >= 10) { whole /= 10; exp10++; }
    }
    out[n++] = (char)('0' + (int)whole);
    if (prec > 0 || alt) {
        out[n++] = '.';
        char fb[24];
        for (int i = prec - 1; i >= 0; i--) { fb[i] = (char)('0' + frac % 10); frac /= 10; }
        for (int i = 0; i < prec; i++) out[n++] = fb[i];
    }
    tmp[m++] = (spec == 'E') ? 'E' : 'e';
    tmp[m++] = exp10 < 0 ? '-' : '+';
    int ae = exp10 < 0 ? -exp10 : exp10;
    if (ae < 10) tmp[m++] = '0';
    { char eb[12]; int en = 0; int t = ae; if (!t) eb[en++] = '0'; while (t) { eb[en++] = (char)('0' + t % 10); t /= 10; } for (int i = en - 1; i >= 0; i--) tmp[m++] = eb[i]; }
    for (int i = 0; i < m; i++) out[n++] = tmp[i];
    out[n] = 0;
    return n;
}

static void em_float(Emit *e, double v, int prec, int width, int flags, char spec) {
    /* flags: 1 = left, 2 = plus, 4 = space, 8 = zero, 16 = alt */
    if (prec < 0) prec = 6;
    int neg = 0;
    unsigned long long bits;
    memcpy(&bits, &v, 8);
    if (bits >> 63) { neg = 1; v = -v; }
    char sign = neg ? '-' : ((flags & 2) ? '+' : ((flags & 4) ? ' ' : 0));
    int upper = (spec == 'F' || spec == 'E' || spec == 'G');
    char sp = spec;
    if (sp == 'F' || sp == 'G') sp = (char)(sp + 32);
    char body[128];
    int blen;
    if (sp == 'g') {
        if (prec == 0) prec = 1;
        int exp10 = 0;
        if (v != 0 && v == v) {
            double r = v;
            while (r >= 10.0) { r /= 10.0; exp10++; }
            while (r < 1.0) { r *= 10.0; exp10--; }
        }
        if (exp10 < -4 || exp10 >= prec) {
            blen = fmt_double(body, v, prec - 1, upper ? 'E' : 'e', (flags & 16) != 0);
        } else {
            int fp = prec - 1 - exp10;
            if (fp > 15) fp = 15; /* doubles carry ~15 trustworthy decimal digits */
            if (fp < 0) fp = 0;
            blen = fmt_double(body, v, fp, 'f', (flags & 16) != 0);
        }
        if (!(flags & 16)) {
            int cut = blen;
            for (int i = 0; i < blen; i++) { if (body[i] == 'e' || body[i] == 'E') { cut = i; break; } }
            int j = cut - 1;
            while (j > 0 && body[j] == '0') j--;
            if (body[j] == '.') j--;
            char tail[16];
            int tl = 0;
            for (int i = cut; i < blen; i++) tail[tl++] = body[i];
            blen = j + 1;
            for (int i = 0; i < tl; i++) body[blen + i] = tail[i];
            blen += tl;
            body[blen] = 0;
        }
    } else {
        blen = fmt_double(body, v, prec, sp, (flags & 16) != 0);
    }
    if (upper) for (int i = 0; i < blen; i++) if (body[i] >= 'a' && body[i] <= 'z') body[i] = (char)(body[i] - 32);
    int total = blen + (sign ? 1 : 0);
    if (!(flags & 1) && !(flags & 8)) em_pad(e, ' ', width - total);
    if (sign) em_ch(e, sign);
    if (!(flags & 1) && (flags & 8)) em_pad(e, '0', width - total);
    em_mem(e, body, (size_t)blen);
    if (flags & 1) em_pad(e, ' ', width - total);
}

static int vformat(Emit *e, const char *fmt, va_list ap) {
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { em_ch(e, *p); continue; }
        p++;
        int flags = 0;
        for (;; p++) {
            if (*p == '-') flags |= 1;
            else if (*p == '+') flags |= 2;
            else if (*p == ' ') flags |= 4;
            else if (*p == '0') flags |= 8;
            else if (*p == '#') flags |= 16;
            else break;
        }
        int width = 0;
        if (*p == '*') { width = va_arg(ap, int); if (width < 0) { flags |= 1; width = -width; } p++; }
        else while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        int prec = -1;
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') { prec = va_arg(ap, int); p++; }
            else while (*p >= '0' && *p <= '9') { prec = prec * 10 + (*p - '0'); p++; }
        }
        int len = 0; /* 0 = int, 1 = long, 2 = long long, 3 = short, 4 = char (hh), 5 = size_t */
        for (;; p++) {
            if (*p == 'l') { len++; if (*p == 'l' && *(p + 1) == 'l') { len = 2; p++; } }
            else if (*p == 'h') { len = 3; if (*(p + 1) == 'h') { len = 4; p++; } }
            else if (*p == 'z') len = 5;
            else if (*p == 'j') len = 2;
            else if (*p == 't') len = 5;
            else if (*p == 'L') len = 2;
            else break;
        }
        char spec = *p;
        if (!spec) break;
        switch (spec) {
            case 'd': case 'i': {
                long long v;
                if (len == 5) v = (long long)va_arg(ap, size_t);
                else if (len >= 2) v = va_arg(ap, long long);
                else v = va_arg(ap, int);
                if (len == 3) v = (short)v;
                if (len == 4) v = (signed char)v;
                char sign = 0;
                unsigned long long uv;
                if (v < 0) { sign = '-'; uv = (unsigned long long)(-(v + 1)) + 1ULL; } else uv = (unsigned long long)v;
                if (sign == 0 && (flags & 2)) sign = '+';
                else if (sign == 0 && (flags & 4)) sign = ' ';
                em_uint(e, uv, 10, 0, sign, width, prec, (flags & 8) != 0, (flags & 1) != 0, 0);
                break;
            }
            case 'u': case 'x': case 'X': case 'o': {
                unsigned long long uv;
                if (len == 5) uv = va_arg(ap, size_t);
                else if (len >= 2) uv = va_arg(ap, unsigned long long);
                else uv = va_arg(ap, unsigned int);
                if (len == 3) uv = (unsigned short)uv;
                if (len == 4) uv = (unsigned char)uv;
                int base = spec == 'o' ? 8 : (spec == 'u' ? 10 : 16);
                em_uint(e, uv, base, spec == 'X', 0, width, prec, (flags & 8) != 0, (flags & 1) != 0, (flags & 16) != 0);
                break;
            }
            case 'p': {
                unsigned long long uv = (unsigned long long)(uintptr_t)va_arg(ap, void *);
                em_uint(e, uv, 16, 0, 0, width, prec, (flags & 8) != 0, (flags & 1) != 0, 1);
                break;
            }
            case 'c': {
                char c = (char)va_arg(ap, int);
                if (!(flags & 1)) em_pad(e, ' ', width - 1);
                em_ch(e, c);
                if (flags & 1) em_pad(e, ' ', width - 1);
                break;
            }
            case 's': {
                const char *s = va_arg(ap, const char *);
                if (!s) s = "(null)";
                int slen = (int)strnlen(s, prec < 0 ? (size_t)1 << 30 : (size_t)prec);
                if (!(flags & 1)) em_pad(e, ' ', width - slen);
                em_mem(e, s, (size_t)slen);
                if (flags & 1) em_pad(e, ' ', width - slen);
                break;
            }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
                double v = va_arg(ap, double);
                em_float(e, v, prec, width, flags, spec);
                break;
            }
            case '%': em_ch(e, '%'); break;
            case 'n': { int *ip = va_arg(ap, int *); if (ip) *ip = (int)e->len; break; }
            default: em_ch(e, '%'); em_ch(e, spec); break;
        }
    }
    if (e->sink == -1 && e->buf && e->cap > 0) {
        size_t i = e->len < e->cap ? e->len : e->cap - 1;
        e->buf[i] = 0;
    }
    return (int)e->len;
}

int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap) {
    Emit e = { buf, n, 0, -1 };
    return vformat(&e, fmt, ap);
}
int vsprintf(char *buf, const char *fmt, va_list ap) { return vsnprintf(buf, (size_t)1 << 30, fmt, ap); }
int snprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}
int sprintf(char *buf, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsprintf(buf, fmt, ap);
    va_end(ap);
    return r;
}
/* Fortified entry points: clang lowers __builtin___snprintf_chk / memset_chk
 * (emitted when host headers or the C+ lowering expand the _chk forms) to
 * these symbols. */
void *__memset_chk(void *dst, int c, size_t n, size_t dstlen) {
    (void)dstlen;
    return memset(dst, c, n);
}
void *__memcpy_chk(void *dst, const void *src, size_t n, size_t dstlen) {
    (void)dstlen;
    return memcpy(dst, src, n);
}
void *__memmove_chk(void *dst, const void *src, size_t n, size_t dstlen) {
    (void)dstlen;
    return memmove(dst, src, n);
}
char *__strcpy_chk(char *dst, const char *src, size_t dstlen) {
    (void)dstlen;
    return strcpy(dst, src);
}
char *__strncpy_chk(char *dst, const char *src, size_t n, size_t dstlen) {
    (void)dstlen;
    return strncpy(dst, src, n);
}
int __snprintf_chk(char *buf, size_t n, int flag, size_t buflen, const char *fmt, ...) {
    (void)flag;
    (void)buflen;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}
int __vsnprintf_chk(char *buf, size_t n, int flag, size_t buflen, const char *fmt, va_list ap) {
    (void)flag;
    (void)buflen;
    return vsnprintf(buf, n, fmt, ap);
}
int __sprintf_chk(char *buf, int flag, size_t buflen, const char *fmt, ...) {
    (void)flag;
    (void)buflen;
    va_list ap;
    va_start(ap, fmt);
    int r = vsprintf(buf, fmt, ap);
    va_end(ap);
    return r;
}
int vfprintf(FILE *f, const char *fmt, va_list ap) {
    Emit e = { NULL, 0, 0, f == stderr ? 1 : 0 };
    return vformat(&e, fmt, ap);
}
int fprintf(FILE *f, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}
int vprintf(const char *fmt, va_list ap) {
    Emit e = { NULL, 0, 0, 0 };
    return vformat(&e, fmt, ap);
}
int printf(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vprintf(fmt, ap);
    va_end(ap);
    return r;
}

/* -------------------------------------------------------- virtual file system */

#define VFS_MAX 64
#define VFS_PATH_MAX 200
typedef struct {
    int used;
    int is_dir;
    char path[VFS_PATH_MAX];
    unsigned char *data;
    size_t len, cap;
} VFile;
static VFile g_vfs[VFS_MAX];

static VFile *vfs_find(const char *path) {
    for (int i = 0; i < VFS_MAX; i++)
        if (g_vfs[i].used && !g_vfs[i].is_dir && !strcmp(g_vfs[i].path, path)) return &g_vfs[i];
    return NULL;
}
static int vfs_is_dir(const char *path) {
    for (int i = 0; i < VFS_MAX; i++)
        if (g_vfs[i].used && g_vfs[i].is_dir && !strcmp(g_vfs[i].path, path)) return 1;
    return 0;
}
static VFile *vfs_create(const char *path) {
    VFile *f = vfs_find(path);
    if (f) return f;
    for (int i = 0; i < VFS_MAX; i++) {
        if (!g_vfs[i].used) {
            g_vfs[i].used = 1;
            g_vfs[i].is_dir = 0;
            strncpy(g_vfs[i].path, path, VFS_PATH_MAX - 1);
            g_vfs[i].path[VFS_PATH_MAX - 1] = 0;
            g_vfs[i].data = NULL;
            g_vfs[i].len = g_vfs[i].cap = 0;
            return &g_vfs[i];
        }
    }
    return NULL;
}
static int vfs_write_at(VFile *f, size_t pos, const void *src, size_t n) {
    if (pos + n > f->cap) {
        size_t ncap = f->cap ? f->cap : 256;
        while (ncap < pos + n) ncap *= 2;
        unsigned char *nd = (unsigned char *)xmalloc(ncap);
        if (!nd) return 0;
        if (f->len) memcpy(nd, f->data, f->len);
        if (f->data) xfree(f->data);
        f->data = nd;
        f->cap = ncap;
    }
    memcpy(f->data + pos, src, n);
    if (pos + n > f->len) f->len = pos + n;
    return 1;
}

struct _shim_FILE {
    int kind; /* 0 = file, 1 = stdout, 2 = stderr, 3 = stdin, 4 = closed */
    VFile *vf;
    size_t pos;
    int eof;
    int err;
    int append;
};

static struct _shim_FILE g_streams[32];
#define MAX_STREAMS 32
static struct _shim_FILE g_in  = { 3, NULL, 0, 0, 0, 0 };
static struct _shim_FILE g_sout = { 1, NULL, 0, 0, 0, 0 };
static struct _shim_FILE g_serr = { 2, NULL, 0, 0, 0, 0 };
FILE *stdin = &g_in;
FILE *stdout = &g_sout;
FILE *stderr = &g_serr;

/* stdin buffer, filled by the JS harness */
#define STDIN_CAP (1024u * 1024u)
static char g_stdin[STDIN_CAP];
static size_t g_stdin_len;
static size_t g_stdin_pos;

static struct _shim_FILE *alloc_stream(void) {
    for (int i = 0; i < MAX_STREAMS; i++)
        if (g_streams[i].kind == 4 || g_streams[i].kind == 0 && g_streams[i].vf == NULL) return &g_streams[i];
    return NULL;
}

FILE *fopen(const char *path, const char *mode) {
    if (!path || !mode) return NULL;
    int writing = strchr(mode, 'w') != NULL, appending = strchr(mode, 'a') != NULL, reading = strchr(mode, 'r') != NULL;
    VFile *f = NULL;
    if (writing || appending) {
        char norm[VFS_PATH_MAX];
        strncpy(norm, path, VFS_PATH_MAX - 1);
        norm[VFS_PATH_MAX - 1] = 0;
        f = vfs_create(norm);
        if (!f) return NULL;
        if (writing) f->len = 0;
    } else if (reading) {
        f = vfs_find(path);
        if (!f) { errno = ENOENT; return NULL; }
    } else return NULL;
    struct _shim_FILE *s = alloc_stream();
    if (!s) return NULL;
    s->kind = 0;
    s->vf = f;
    s->pos = appending ? f->len : 0;
    s->eof = 0;
    s->err = 0;
    s->append = appending;
    return s;
}
FILE *freopen(const char *path, const char *mode, FILE *f) { (void)f; return fopen(path, mode); }
FILE *fdopen(int fd, const char *mode) { (void)fd; (void)mode; return NULL; }
FILE *tmpfile(void) { return NULL; }
FILE *popen(const char *cmd, const char *mode) { (void)cmd; (void)mode; return NULL; }
int pclose(FILE *f) { (void)f; return -1; }

int fclose(FILE *f) {
    if (!f) return EOF;
    if (f == stdin || f == stdout || f == stderr) return 0;
    f->kind = 4;
    f->vf = NULL;
    return 0;
}
int fflush(FILE *f) { (void)f; return 0; }
void setbuf(FILE *f, char *buf) { (void)f; (void)buf; }
int setvbuf(FILE *f, char *buf, int mode, size_t size) { (void)f; (void)buf; (void)mode; (void)size; return 0; }
int fileno(FILE *f) { return f == stdin ? 0 : (f == stdout ? 1 : (f == stderr ? 2 : 3)); }

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *f) {
    if (!f) return 0;
    size_t want = size * nmemb;
    if (want == 0) return 0;
    if (f->kind == 3) {
        size_t avail = g_stdin_len > f->pos ? g_stdin_len - f->pos : 0;
        size_t n = want < avail ? want : avail;
        memcpy(ptr, g_stdin + f->pos, n);
        f->pos += n;
        if (n < want) f->eof = 1;
        return n / size;
    }
    if (f->kind != 0 || !f->vf) return 0;
    size_t avail = f->vf->len > f->pos ? f->vf->len - f->pos : 0;
    size_t n = want < avail ? want : avail;
    if (n) memcpy(ptr, f->vf->data + f->pos, n);
    f->pos += n;
    if (n < want) f->eof = 1;
    return n / size;
}
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *f) {
    if (!f) return 0;
    size_t want = size * nmemb;
    if (want == 0) return 0;
    if (f->kind == 1) { out_mem((const char *)ptr, want); return nmemb; }
    if (f->kind == 2) { err_mem((const char *)ptr, want); return nmemb; }
    if (f->kind != 0 || !f->vf) return 0;
    if (f->append) f->pos = f->vf->len;
    if (!vfs_write_at(f->vf, f->pos, ptr, want)) { f->err = 1; return 0; }
    f->pos += want;
    return nmemb;
}
int fseek(FILE *f, long offset, int whence) {
    if (!f) return -1;
    long base = 0, end = 0;
    if (f->kind == 0 && f->vf) end = (long)f->vf->len;
    else if (f->kind == 3) end = (long)g_stdin_len;
    if (whence == SEEK_SET) base = 0;
    else if (whence == SEEK_CUR) base = (long)f->pos;
    else if (whence == SEEK_END) base = end;
    long np = base + offset;
    if (np < 0) return -1;
    f->pos = (size_t)np;
    f->eof = 0;
    return 0;
}
long ftell(FILE *f) { return f ? (long)f->pos : -1; }
int fseeko(FILE *f, long o, int w) { return fseek(f, o, w); }
long ftello(FILE *f) { return ftell(f); }
void rewind(FILE *f) { if (f) { f->pos = 0; f->eof = 0; } }
int fgetpos(FILE *f, fpos_t *pos) { *pos = ftell(f); return 0; }
int fsetpos(FILE *f, const fpos_t *pos) { return fseek(f, (long)*pos, SEEK_SET); }
int feof(FILE *f) { return f ? f->eof : 1; }
int ferror(FILE *f) { return f ? f->err : 0; }
void clearerr(FILE *f) { if (f) { f->eof = 0; f->err = 0; } }

int fgetc(FILE *f) {
    unsigned char c;
    if (fread(&c, 1, 1, f) != 1) return EOF;
    return c;
}
int getc(FILE *f) { return fgetc(f); }
int getchar(void) { return fgetc(stdin); }
int ungetc(int c, FILE *f) {
    if (c == EOF || !f || f->pos == 0) return EOF;
    f->pos--;
    f->eof = 0;
    if (f->kind == 0 && f->vf && f->pos < f->vf->len) f->vf->data[f->pos] = (unsigned char)c;
    else if (f->kind == 3 && f->pos < g_stdin_len) g_stdin[f->pos] = (char)c;
    return c;
}
char *fgets(char *s, int size, FILE *f) {
    if (!f || size <= 0) return NULL;
    int i = 0;
    while (i < size - 1) {
        int c = fgetc(f);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return NULL;
    s[i] = 0;
    return s;
}
ssize_t getline(char **lineptr, size_t *n, FILE *f) {
    if (!lineptr || !n) return -1;
    if (!*lineptr || *n == 0) { *n = 256; *lineptr = (char *)xmalloc(*n); if (!*lineptr) return -1; }
    size_t len = 0;
    int c;
    while ((c = fgetc(f)) != EOF) {
        if (len + 2 > *n) { size_t nn = *n * 2; char *np = (char *)xmalloc(nn); if (!np) return -1; memcpy(np, *lineptr, len); xfree(*lineptr); *lineptr = np; *n = nn; }
        (*lineptr)[len++] = (char)c;
        if (c == '\n') break;
    }
    if (len == 0 && c == EOF) return -1;
    (*lineptr)[len] = 0;
    return (ssize_t)len;
}
int fputc(int c, FILE *f) { unsigned char ch = (unsigned char)c; return fwrite(&ch, 1, 1, f) == 1 ? ch : EOF; }
int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char *s, FILE *f) { size_t n = strlen(s); return fwrite(s, 1, n, f) == n ? 0 : EOF; }
int puts(const char *s) { fputs(s, stdout); fputc('\n', stdout); return 0; }
void perror(const char *s) {
    if (s && *s) { err_mem(s, strlen(s)); err_mem(": ", 2); }
    const char *m = strerror(errno);
    err_mem(m, strlen(m));
    err_ch('\n');
}
int remove(const char *path) {
    VFile *f = vfs_find(path);
    if (!f) { errno = ENOENT; return -1; }
    f->used = 0;
    return 0;
}
int rename(const char *a, const char *b) {
    VFile *f = vfs_find(a);
    if (!f) { errno = ENOENT; return -1; }
    VFile *g = vfs_create(b);
    if (!g) return -1;
    if (g != f) { g->len = f->len; g->data = f->data; g->cap = f->cap; g->is_dir = f->is_dir; f->used = 0; f->data = NULL; }
    return 0;
}

/* ---------------------------------------------------------------- scanf core */

typedef struct {
    const char *s;
    FILE *f;
    int back;
} ScanSrc;
static int sc_get(ScanSrc *sc) {
    if (sc->back != -2) { int c = sc->back; sc->back = -2; return c; }
    if (sc->s) { unsigned char c = (unsigned char)*sc->s; if (!c) return EOF; sc->s++; return c; }
    return fgetc(sc->f);
}
static void sc_unget(ScanSrc *sc, int c) { sc->back = c; }

static int vscan(ScanSrc *sc, const char *fmt, va_list ap) {
    int assigned = 0;
    for (const char *p = fmt; *p; p++) {
        if (isspace((unsigned char)*p)) {
            int c;
            while ((c = sc_get(sc)) != EOF && isspace(c)) {}
            if (c != EOF) sc_unget(sc, c);
            continue;
        }
        if (*p != '%') {
            int c = sc_get(sc);
            if (c != (unsigned char)*p) { if (c != EOF) sc_unget(sc, c); return assigned; }
            continue;
        }
        p++;
        int sup = 0;
        if (*p == '*') { sup = 1; p++; }
        int width = 0;
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        int len = 0;
        if (*p == 'l') { len = 1; p++; if (*p == 'l') { len = 2; p++; } }
        else if (*p == 'h') { len = 3; p++; }
        char spec = *p;
        if (!spec) break;
        if (spec == 'n') { if (!sup) { int *ip = va_arg(ap, int *); *ip = 0; } continue; }
        if (spec == '%') {
            int c = sc_get(sc);
            if (c != '%') return assigned;
            continue;
        }
        if (spec == 'c') {
            int c = sc_get(sc);
            if (c == EOF) return assigned;
            if (!sup) { char *cp = va_arg(ap, char *); *cp = (char)c; assigned++; }
            continue;
        }
        if (spec == 's') {
            int c;
            do { c = sc_get(sc); } while (c != EOF && isspace(c));
            if (c == EOF) return assigned;
            char *out = sup ? NULL : va_arg(ap, char *);
            int n = 0;
            while (c != EOF && !isspace(c) && (width == 0 || n < width)) { if (out) out[n] = (char)c; n++; c = sc_get(sc); }
            if (c != EOF) sc_unget(sc, c);
            if (out) { out[n] = 0; assigned++; }
            continue;
        }
        if (spec == '[') {
            p++;
            int neg = 0;
            if (*p == '^') { neg = 1; p++; }
            char set[256]; memset(set, 0, sizeof(set));
            if (*p == ']') { set[(unsigned char)']'] = 1; p++; }
            while (*p && *p != ']') {
                if (p[1] == '-' && p[2] && p[2] != ']') {
                    for (int ch = (unsigned char)p[0]; ch <= (unsigned char)p[2]; ch++) set[ch] = 1;
                    p += 3;
                } else { set[(unsigned char)*p] = 1; p++; }
            }
            int c = sc_get(sc);
            if (c == EOF) return assigned;
            char *out = sup ? NULL : va_arg(ap, char *);
            int n = 0;
            while (c != EOF && ((set[c] && !neg) || (!set[c] && neg)) && (width == 0 || n < width)) {
                if (out) out[n] = (char)c;
                n++;
                c = sc_get(sc);
            }
            if (c != EOF) sc_unget(sc, c);
            if (n == 0) return assigned;
            if (out) { out[n] = 0; assigned++; }
            continue;
        }
        /* numeric conversions: skip leading whitespace */
        {
            int c;
            do { c = sc_get(sc); } while (c != EOF && isspace(c));
            if (c == EOF) return assigned;
            char buf[128];
            int n = 0;
            int maxn = width > 0 && width < 127 ? width : 127;
            if (c == '+' || c == '-') { buf[n++] = (char)c; c = sc_get(sc); }
            if (spec == 'f' || spec == 'e' || spec == 'g' || spec == 'E' || spec == 'G') {
                while (c != EOF && n < maxn && (isdigit(c) || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-')) { buf[n++] = (char)c; c = sc_get(sc); }
            } else if (spec == 'x' || spec == 'X') {
                while (c != EOF && n < maxn && isxdigit(c)) { buf[n++] = (char)c; c = sc_get(sc); }
            } else {
                while (c != EOF && n < maxn && isdigit(c)) { buf[n++] = (char)c; c = sc_get(sc); }
            }
            if (c != EOF) sc_unget(sc, c);
            buf[n] = 0;
            if (n == 0) return assigned;
            if (!sup) {
                if (spec == 'f' || spec == 'e' || spec == 'g' || spec == 'E' || spec == 'G') {
                    double v = strtod(buf, NULL);
                    if (len == 1) *va_arg(ap, double *) = v;
                    else *va_arg(ap, float *) = (float)v;
                } else {
                    long long v = strtoll(buf, NULL, spec == 'x' || spec == 'X' ? 16 : 10);
                    if (spec == 'x' || spec == 'X' || spec == 'u' || spec == 'o') v = (long long)strtoull(buf, NULL, spec == 'x' || spec == 'X' ? 16 : (spec == 'o' ? 8 : 10));
                    if (len == 2) *va_arg(ap, long long *) = v;
                    else if (len == 1) *va_arg(ap, long *) = (long)v;
                    else *va_arg(ap, int *) = (int)v;
                }
                assigned++;
            }
        }
    }
    return assigned;
}

int sscanf(const char *str, const char *fmt, ...) {
    ScanSrc sc = { str, NULL, -2 };
    va_list ap; va_start(ap, fmt);
    int r = vscan(&sc, fmt, ap);
    va_end(ap);
    return r;
}
int fscanf(FILE *f, const char *fmt, ...) {
    ScanSrc sc = { NULL, f, -2 };
    va_list ap; va_start(ap, fmt);
    int r = vscan(&sc, fmt, ap);
    va_end(ap);
    return r;
}
int scanf(const char *fmt, ...) {
    ScanSrc sc = { NULL, stdin, -2 };
    va_list ap; va_start(ap, fmt);
    int r = vscan(&sc, fmt, ap);
    va_end(ap);
    return r;
}

/* -------------------------------------------------------------- stdlib extras */

void exit(int status) {
    g_exit_code = status;
    g_exited = 1;
    __builtin_trap();
}
void _Exit(int status) { exit(status); }
void abort(void) { err_mem("abort()\n", 8); __builtin_trap(); }
void __shim_assert_fail(const char *expr, const char *file, int line) {
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "%s:%d: assertion failed: %s\n", file, line, expr);
    err_mem(buf, (size_t)n);
    __builtin_trap();
}
int atexit(void (*fn)(void)) { (void)fn; return 0; }

int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }

long long strtoll(const char *s, char **end, int base) {
    const char *p = s;
    while (isspace((unsigned char)*p)) p++;
    int neg = 0;
    if (*p == '-' || *p == '+') { neg = *p == '-'; p++; }
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
    else if (base == 0) base = (*p == '0') ? 8 : 10;
    unsigned long long v = 0;
    const char *start = p;
    while (*p) {
        int d;
        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (*p >= 'a' && *p <= 'z') d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'Z') d = *p - 'A' + 10;
        else break;
        if (d >= base) break;
        v = v * (unsigned)base + (unsigned)d;
        p++;
    }
    if (end) *end = (char *)(p == start ? s : p);
    return neg ? -(long long)v : (long long)v;
}
long strtol(const char *s, char **end, int base) { return (long)strtoll(s, end, base); }
unsigned long long strtoull(const char *s, char **end, int base) {
    const char *p = s;
    while (isspace((unsigned char)*p)) p++;
    if (*p == '-') p++;
    else if (*p == '+') p++;
    char *e = NULL;
    long long v = strtoll(p, &e, base);
    if (end) *end = e;
    return (unsigned long long)v;
}
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)strtoull(s, end, base); }
double strtod(const char *s, char **end) {
    const char *p = s;
    while (isspace((unsigned char)*p)) p++;
    int neg = 0;
    if (*p == '-' || *p == '+') { neg = *p == '-'; p++; }
    double v = 0;
    int any = 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { return (double)strtoll(s, end, 16); }
    for (; *p >= '0' && *p <= '9'; p++) { v = v * 10.0 + (*p - '0'); any = 1; }
    if (*p == '.') {
        p++;
        double frac = 0.1;
        for (; *p >= '0' && *p <= '9'; p++) { v += (*p - '0') * frac; frac *= 0.1; any = 1; }
    }
    if (any && (*p == 'e' || *p == 'E')) {
        const char *q = p + 1;
        int eneg = 0;
        if (*q == '-' || *q == '+') { eneg = *q == '-'; q++; }
        int ex = 0;
        while (*q >= '0' && *q <= '9') { ex = ex * 10 + (*q - '0'); q++; }
        if (q > p + 1) {
            p = q;
            for (int i = 0; i < ex; i++) v = eneg ? v / 10.0 : v * 10.0;
        }
    }
    if (end) *end = (char *)(any ? p : s);
    return neg ? -v : v;
}
float strtof(const char *s, char **end) { return (float)strtod(s, end); }
double atof(const char *s) { return strtod(s, NULL); }
int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
long long atoll(const char *s) { return strtoll(s, NULL, 10); }

static unsigned int g_rand = 123456789u;
int rand(void) { g_rand = g_rand * 1103515245u + 12345u; return (int)((g_rand >> 1) & 0x7fffffff); }
void srand(unsigned seed) { g_rand = seed; }

static char g_envname[256];
static char g_envval[256];
int setenv(const char *name, const char *value, int overwrite) {
    (void)overwrite;
    strncpy(g_envname, name, sizeof(g_envname) - 1);
    strncpy(g_envval, value, sizeof(g_envval) - 1);
    return 0;
}
char *getenv(const char *name) {
    if (g_envname[0] && !strcmp(g_envname, name)) return g_envval;
    if (!strcmp(name, "PATH")) return (char *)"/usr/bin:/bin";
    if (!strcmp(name, "HOME")) return (char *)"/";
    if (!strcmp(name, "TMPDIR")) return (char *)"/tmp";
    return NULL;
}
int system(const char *cmd) { (void)cmd; return -1; }
int unsetenv(const char *name) { if (g_envname[0] && !strcmp(g_envname, name)) g_envname[0] = 0; return 0; }

static void qswap(void *a, void *b, size_t size) {
    unsigned char tmp[256];
    unsigned char *pa = (unsigned char *)a, *pb = (unsigned char *)b;
    for (size_t i = 0; i < size; i++) { tmp[i] = pa[i]; pa[i] = pb[i]; pb[i] = tmp[i]; }
}
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    if (size > 256 || n < 2) return;
    unsigned char *b = (unsigned char *)base;
    /* insertion sort: stable and plenty fast for CLI-sized arrays */
    for (size_t i = 1; i < n; i++) {
        size_t j = i;
        while (j > 0 && cmp(b + (j - 1) * size, b + j * size) > 0) {
            qswap(b + (j - 1) * size, b + j * size, size);
            j--;
        }
    }
}
void *bsearch(const void *key, const void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
    const unsigned char *b = (const unsigned char *)base;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int c = cmp(key, b + mid * size);
        if (c == 0) return (void *)(b + mid * size);
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return NULL;
}
int raise(int sig) { (void)sig; return 0; }
void (*signal(int sig, void (*fn)(int)))(int) { (void)sig; return fn; }
size_t mbstowcs(wchar_t *dst, const char *src, size_t n) { (void)dst; (void)src; (void)n; return 0; }
int mkstemp(char *tmpl) {
    /* virtual FS has no descriptors: create the named file and return a fake fd */
    size_t n = strlen(tmpl);
    if (n >= 6 && !strcmp(tmpl + n - 6, "XXXXXX")) {
        const char *hex = "0123456789abcdef";
        for (int i = 0; i < 6; i++) tmpl[n - 6 + i] = hex[(g_rand >> (i * 4)) & 15];
        VFile *f = vfs_create(tmpl);
        if (!f) return -1;
        f->len = 0;
        return 3;
    }
    return -1;
}
char *mktemp(char *tmpl) { return mkstemp(tmpl) >= 0 ? tmpl : NULL; }
char *realpath(const char *path, char *resolved) { if (resolved) { strcmp(resolved, path); strcpy(resolved, path); } return resolved; }
int fchmod(int fd, mode_t mode) { (void)fd; (void)mode; return 0; }

/* --------------------------------------------------------------------- math */

double fabs(double x) { return __builtin_fabs(x); }
float fabsf(float x) { return __builtin_fabsf(x); }
double floor(double x) { return __builtin_floor(x); }
float floorf(float x) { return __builtin_floorf(x); }
double ceil(double x) { return __builtin_ceil(x); }
float ceilf(float x) { return __builtin_ceilf(x); }
double trunc(double x) { return __builtin_trunc(x); }
float truncf(float x) { return __builtin_truncf(x); }
double round(double x) {
    if (x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;
    return x >= 0 ? floor(x + 0.5) : ceil(x - 0.5);
}
float roundf(float x) { return (float)round((double)x); }
long long llround(double x) {
    if (x >= 9.2e18 || x <= -9.2e18) return 0;
    return (long long)round(x);
}
long long llroundf(float x) { return llround((double)x); }
long lround(double x) { return (long)llround(x); }
double sqrt(double x) { return __builtin_sqrt(x); }
float sqrtf(float x) { return __builtin_sqrtf(x); }
double fmin(double a, double b) { return a < b ? a : (b != b ? b : (a != a ? a : b)); }
float fminf(float a, float b) { return a < b ? a : (b != b ? b : (a != a ? a : b)); }
double fmax(double a, double b) { return a > b ? a : (b != b ? b : (a != a ? a : b)); }
float fmaxf(float a, float b) { return a > b ? a : (b != b ? b : (a != a ? a : b)); }
double copysign(double x, double y) { return (y < 0 || (y == 0 && 1.0 / y < 0)) ? -fabs(x) : fabs(x); }
float copysignf(float x, float y) { return (float)copysign((double)x, (double)y); }
double fmod(double x, double y) {
    if (y == 0) return 0.0 / 0.0;
    double q = trunc(x / y);
    return x - q * y;
}
float fmodf(float x, float y) { return (float)fmod((double)x, (double)y); }

static const double SHIM_PI = 3.14159265358979323846;
static const double SHIM_PIO2 = 1.57079632679489661923;
static const double SHIM_LN2 = 0.69314718055994530942;

static double ksin(double x) {
    double x2 = x * x;
    return x * (1.0 - x2 / 6.0 + x2 * x2 / 120.0 - x2 * x2 * x2 / 5040.0
                + x2 * x2 * x2 * x2 / 362880.0 - x2 * x2 * x2 * x2 * x2 / 39916800.0
                + x2 * x2 * x2 * x2 * x2 * x2 / 6227020800.0);
}
static double kcos(double x) {
    double x2 = x * x;
    return 1.0 - x2 / 2.0 + x2 * x2 / 24.0 - x2 * x2 * x2 / 720.0
           + x2 * x2 * x2 * x2 / 40320.0 - x2 * x2 * x2 * x2 * x2 / 3628800.0
           + x2 * x2 * x2 * x2 * x2 * x2 / 479001600.0;
}
static double reduce_quad(double x, int *quad) {
    /* reduce x to [-pi/4, pi/4] with quadrant index */
    double k = round(x / SHIM_PIO2);
    int ki = (int)k;
    *quad = ((ki % 4) + 4) % 4;
    /* Cody-Waite split of pi/2 for accuracy at large arguments */
    const double p1 = 1.57079632673412561417e+00;
    const double p2 = 6.07710050650619224932e-11;
    const double p3 = 2.02226624879595063154e-21;
    return ((x - k * p1) - k * p2) - k * p3;
}
double sin(double x) {
    int q;
    double r = reduce_quad(x, &q);
    switch (q) {
        case 0: return ksin(r);
        case 1: return kcos(r);
        case 2: return -ksin(r);
        default: return -kcos(r);
    }
}
double cos(double x) {
    int q;
    double r = reduce_quad(x, &q);
    switch (q) {
        case 0: return kcos(r);
        case 1: return -ksin(r);
        case 2: return -kcos(r);
        default: return ksin(r);
    }
}
double tan(double x) { return sin(x) / cos(x); }
float sinf(float x) { return (float)sin((double)x); }
float cosf(float x) { return (float)cos((double)x); }
float tanf(float x) { return (float)tan((double)x); }

double atan(double x) {
    int neg = 0, inv = 0;
    if (x < 0) { x = -x; neg = 1; }
    if (x > 1.0) { x = 1.0 / x; inv = 1; }
    for (int i = 0; i < 4; i++) x = x / (1.0 + __builtin_sqrt(1.0 + x * x));
    double x2 = x * x;
    double s = x * (1.0 - x2 / 3.0 + x2 * x2 / 5.0 - x2 * x2 * x2 / 7.0
                    + x2 * x2 * x2 * x2 / 9.0 - x2 * x2 * x2 * x2 * x2 / 11.0
                    + x2 * x2 * x2 * x2 * x2 * x2 / 13.0);
    s *= 16.0;
    if (inv) s = SHIM_PIO2 - s;
    return neg ? -s : s;
}
float atanf(float x) { return (float)atan((double)x); }
double atan2(double y, double x) {
    if (x > 0) return atan(y / x);
    if (x < 0) return y >= 0 ? atan(y / x) + SHIM_PI : atan(y / x) - SHIM_PI;
    if (y > 0) return SHIM_PIO2;
    if (y < 0) return -SHIM_PIO2;
    return 0.0;
}
float atan2f(float y, float x) { return (float)atan2((double)y, (double)x); }
double asin(double x) { return atan2(x, __builtin_sqrt(1.0 - x * x)); }
float asinf(float x) { return (float)asin((double)x); }
double acos(double x) { return atan2(__builtin_sqrt(1.0 - x * x), x); }
float acosf(float x) { return (float)acos((double)x); }

static double pow2i(int e) {
    double r = 1.0;
    if (e > 0) { for (int i = 0; i < e && i < 1024; i++) r *= 2.0; }
    else if (e < 0) { for (int i = 0; i < -e && i < 1024; i++) r *= 0.5; }
    return r;
}
double exp(double x) {
    if (x > 709.0) return 1e999;
    if (x < -745.0) return 0.0;
    int k = (int)round(x / SHIM_LN2);
    double r = x - k * SHIM_LN2;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i <= 18; i++) { term *= r / (double)i; sum += term; }
    return sum * pow2i(k);
}
float expf(float x) { return (float)exp((double)x); }
double log(double x) {
    if (x <= 0) return x == 0 ? -1e999 : 0.0 / 0.0;
    int k = 0;
    while (x >= 1.4142135623730951) { x *= 0.5; k++; }
    while (x < 0.7071067811865476) { x *= 2.0; k--; }
    double u = (x - 1.0) / (x + 1.0), u2 = u * u;
    double s = 0.0, t = u;
    for (int i = 1; i <= 20; i += 2) { s += t / (double)i; t *= u2; }
    return 2.0 * s + k * SHIM_LN2;
}
float logf(float x) { return (float)log((double)x); }
double log2(double x) { return log(x) / SHIM_LN2; }
float log2f(float x) { return (float)log2((double)x); }
double log10(double x) { return log(x) / 2.30258509299404568402; }
float log10f(float x) { return (float)log10((double)x); }
double pow(double x, double y) {
    if (y == 0.0) return 1.0;
    if (x == 0.0) return y > 0 ? 0.0 : 1e999;
    if (x < 0) {
        long long yi = (long long)y;
        if ((double)yi != y) return 0.0 / 0.0;
        double r = exp(y * log(-x));
        return (yi & 1) ? -r : r;
    }
    if (y == (double)(int)y && y > -64 && y < 64) {
        int n = (int)y;
        double r = 1.0, b = x;
        int neg = n < 0;
        if (neg) n = -n;
        while (n) { if (n & 1) r *= b; b *= b; n >>= 1; }
        return neg ? 1.0 / r : r;
    }
    return exp(y * log(x));
}
float powf(float x, float y) { return (float)pow((double)x, (double)y); }
double hypot(double x, double y) { return __builtin_sqrt(x * x + y * y); }
float hypotf(float x, float y) { return (float)hypot((double)x, (double)y); }
double ldexp(double x, int e) { return x * pow2i(e); }
double frexp(double x, int *e) {
    int k = 0;
    if (x != 0) { while (fabs(x) >= 1.0) { x *= 0.5; k++; } while (fabs(x) < 0.5) { x *= 2.0; k--; } }
    if (e) *e = k;
    return x;
}

/* ----------------------------------------------------------- time / unistd */

time_t time(time_t *t) {
    long long ms = (long long)env_now_ms() + 1767225600000LL; /* base epoch for determinism */
    time_t s = (time_t)(ms / 1000);
    if (t) *t = s;
    return s;
}
clock_t clock(void) { return (clock_t)(env_now_ms() * 1000.0); }
int clock_gettime(int clk, struct timespec *ts) {
    if (!ts) return -1;
    double ms = env_now_ms();
    if (clk == CLOCK_REALTIME) ms += 1767225600000.0; /* same epoch base as time() */
    long long us = (long long)(ms * 1000.0);
    ts->tv_sec = (time_t)(us / 1000000);
    ts->tv_nsec = (long)((us % 1000000) * 1000);
    return 0;
}
int gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    if (!tv) return -1;
    double ms = env_now_ms();
    tv->tv_sec = (time_t)(ms / 1000.0);
    tv->tv_usec = (long)((ms - (double)tv->tv_sec * 1000.0) * 1000.0);
    return 0;
}
double difftime(time_t a, time_t b) { return (double)(a - b); }
int timespec_get(struct timespec *ts, int base) { (void)base; return clock_gettime(0, ts) == 0 ? 1 : 0; }
static struct tm g_tm;
struct tm *gmtime(const time_t *t) {
    time_t v = t ? *t : 0;
    memset(&g_tm, 0, sizeof(g_tm));
    long long days = (long long)v / 86400;
    int rem = (int)(v % 86400);
    g_tm.tm_hour = rem / 3600; g_tm.tm_min = (rem % 3600) / 60; g_tm.tm_sec = rem % 60;
    g_tm.tm_wday = (int)((days + 4) % 7);
    int year = 1970;
    for (;;) {
        int leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
        int yd = leap ? 366 : 365;
        if (days < yd) break;
        days -= yd;
        year++;
    }
    static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int mon = 0;
    for (; mon < 12; mon++) {
        int md = mdays[mon] + (mon == 1 && (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ? 1 : 0);
        if (days < md) break;
        days -= md;
    }
    g_tm.tm_year = year - 1900; g_tm.tm_mon = mon; g_tm.tm_mday = (int)days + 1; g_tm.tm_yday = 0;
    return &g_tm;
}
struct tm *localtime(const time_t *t) { return gmtime(t); }
struct tm *gmtime_r(const time_t *t, struct tm *out) { *out = *gmtime(t); return out; }
struct tm *localtime_r(const time_t *t, struct tm *out) { return gmtime_r(t, out); }
size_t strftime(char *s, size_t max, const char *fmt, const struct tm *tm) {
    if (!s || max == 0) return 0;
    int n = 0;
#define PUT(ch) do { if ((size_t)n + 1 < max) s[n] = (ch); n++; } while (0)
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { PUT(*p); continue; }
        p++;
        char tmp[32]; int l = 0;
        switch (*p) {
            case 'Y': l = snprintf(tmp, sizeof(tmp), "%04d", tm->tm_year + 1900); break;
            case 'm': l = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mon + 1); break;
            case 'd': l = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_mday); break;
            case 'H': l = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_hour); break;
            case 'M': l = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_min); break;
            case 'S': l = snprintf(tmp, sizeof(tmp), "%02d", tm->tm_sec); break;
            case '%': tmp[0] = '%'; l = 1; break;
            default: tmp[0] = '%'; tmp[1] = *p; l = 2; break;
        }
        for (int i = 0; i < l; i++) PUT(tmp[i]);
    }
#undef PUT
    s[n < (int)max ? n : (int)max - 1] = 0;
    return (size_t)(n < (int)max ? n : (int)max - 1);
}
unsigned int sleep(unsigned int s) { (void)s; return 0; }
int usleep(unsigned int us) { (void)us; return 0; }

/* Entropy: a splitmix64 stream seeded once from the page clock plus an
 * incrementing counter, so UUIDs/passwords differ between calls. */
static uint64_t g_entropy_state;
static int g_entropy_seeded;

static uint64_t entropy_u64(void) {
    if (!g_entropy_seeded) {
        g_entropy_state = (uint64_t)(env_now_ms() * 1000.0) ^ 0x9E3779B97F4A7C15ULL;
        g_entropy_seeded = 1;
    }
    g_entropy_state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = g_entropy_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
int getentropy(void *buf, size_t len) {
    if (!buf || len > 256) { errno = EIO; return -1; }
    uint8_t *out = (uint8_t *)buf;
    size_t i = 0;
    while (i < len) {
        uint64_t v = entropy_u64();
        for (int k = 0; k < 8 && i < len; k++) out[i++] = (uint8_t)(v >> (k * 8));
    }
    return 0;
}
ssize_t getrandom(void *buf, size_t buflen, unsigned int flags) {
    (void)flags;
    if (getentropy(buf, buflen) != 0) return -1;
    return (ssize_t)buflen;
}

/* Terminal/poll shims: the virtual terminal is not a tty and never queues
 * input, so interactive TUIs fall back to their non-interactive modes. */
int poll(struct pollfd *fds, nfds_t nfds, int timeout) {
    (void)timeout;
    for (nfds_t i = 0; i < nfds; i++) fds[i].revents = 0;
    return 0;
}
int ioctl(int fd, unsigned long request, ...) { (void)fd; (void)request; return -1; }
int tcgetattr(int fd, struct termios *t) { (void)fd; (void)t; errno = ENOTTY; return -1; }
int tcsetattr(int fd, int action, const struct termios *t) { (void)fd; (void)action; (void)t; errno = ENOTTY; return -1; }
void cfmakeraw(struct termios *t) { if (t) memset(t, 0, sizeof(*t)); }
int access(const char *path, int mode) { (void)mode; return (vfs_find(path) || vfs_is_dir(path)) ? 0 : -1; }
int unlink(const char *path) { return remove(path); }
int rmdir(const char *path) { return 0; }
int close(int fd) { (void)fd; return 0; }
int fsync(int fd) { (void)fd; return 0; }
ssize_t write(int fd, const void *buf, size_t n) {
    if (fd == 1) { out_mem((const char *)buf, n); return (ssize_t)n; }
    if (fd == 2) { err_mem((const char *)buf, n); return (ssize_t)n; }
    return -1;
}
ssize_t read(int fd, void *buf, size_t n) {
    if (fd == 0) {
        size_t avail = g_stdin_len > g_stdin_pos ? g_stdin_len - g_stdin_pos : 0;
        size_t k = n < avail ? n : avail;
        memcpy(buf, g_stdin + g_stdin_pos, k);
        g_stdin_pos += k;
        return (ssize_t)k;
    }
    return -1;
}
int isatty(int fd) { (void)fd; return 0; }
int getpid(void) { return 4242; }
char *getcwd(char *buf, size_t size) { if (buf && size) { strncpy(buf, "/", size); } return buf; }
int chdir(const char *path) { (void)path; return 0; }
char *optarg;
int optind = 1, opterr = 0, optopt = 0;
int getopt(int argc, char *const argv[], const char *optstring) { (void)argc; (void)argv; (void)optstring; return -1; }
int open(const char *path, int flags, ...) {
    (void)flags;
    return vfs_find(path) ? 3 : -1;
}
int stat(const char *path, struct stat *st) {
    if (!st) return -1;
    memset(st, 0, sizeof(*st));
    VFile *f = vfs_find(path);
    if (f) { st->st_size = (long)f->len; st->st_mode = S_IFREG | 0644; return 0; }
    if (vfs_is_dir(path) || !strcmp(path, "/") || !strcmp(path, ".")) { st->st_mode = S_IFDIR | 0755; return 0; }
    /* treat a path that is a directory prefix as a directory */
    size_t pl = strlen(path);
    if (pl == 0) { errno = ENOENT; return -1; }
    for (int i = 0; i < VFS_MAX; i++) {
        if (g_vfs[i].used && !strncmp(g_vfs[i].path, path, pl) && (g_vfs[i].path[pl] == '/' || path[pl - 1] == '/')) {
            st->st_mode = S_IFDIR | 0755;
            return 0;
        }
    }
    errno = ENOENT;
    return -1;
}
int lstat(const char *path, struct stat *st) { return stat(path, st); }
int fstat(int fd, struct stat *st) { (void)fd; memset(st, 0, sizeof(*st)); return 0; }
int mkdir(const char *path, mode_t mode) {
    (void)mode;
    for (int i = 0; i < VFS_MAX; i++) {
        if (!g_vfs[i].used) {
            g_vfs[i].used = 1;
            g_vfs[i].is_dir = 1;
            strncpy(g_vfs[i].path, path, VFS_PATH_MAX - 1);
            g_vfs[i].path[VFS_PATH_MAX - 1] = 0;
            return 0;
        }
    }
    return -1;
}
int chmod(const char *path, mode_t mode) { (void)path; (void)mode; return 0; }

/* -------------------------------------------------------------------- dirent */

struct _shim_DIR {
    int idx;
    char prefix[VFS_PATH_MAX];
    struct dirent ent;
};
DIR *opendir(const char *path) {
    DIR *d = (DIR *)xmalloc(sizeof(DIR));
    if (!d) return NULL;
    d->idx = 0;
    strncpy(d->prefix, path, VFS_PATH_MAX - 1);
    d->prefix[VFS_PATH_MAX - 1] = 0;
    return d;
}
struct dirent *readdir(DIR *d) {
    if (!d) return NULL;
    size_t pl = strlen(d->prefix);
    for (; d->idx < VFS_MAX; d->idx++) {
        VFile *f = &g_vfs[d->idx];
        if (!f->used) continue;
        if (strncmp(f->path, d->prefix, pl)) continue;
        const char *rest = f->path + pl;
        if (*rest == '/') rest++;
        if (!*rest) continue;
        d->idx++;
        strncpy(d->ent.d_name, rest, sizeof(d->ent.d_name) - 1);
        d->ent.d_name[sizeof(d->ent.d_name) - 1] = 0;
        d->ent.d_type = f->is_dir ? DT_DIR : DT_REG;
        return &d->ent;
    }
    return NULL;
}
int closedir(DIR *d) { if (d) xfree(d); return 0; }

/* ------------------------------------------------------------ socket stubs */

int socket(int d, int t, int p) { (void)d; (void)t; (void)p; errno = ENOSYS; return -1; }
int connect(int fd, const struct sockaddr *a, socklen_t l) { (void)fd; (void)a; (void)l; errno = ENOSYS; return -1; }
int bind(int fd, const struct sockaddr *a, socklen_t l) { (void)fd; (void)a; (void)l; return -1; }
int listen(int fd, int b) { (void)fd; (void)b; return -1; }
int accept(int fd, struct sockaddr *a, socklen_t *l) { (void)fd; (void)a; (void)l; return -1; }
ssize_t send(int fd, const void *b, size_t l, int f) { (void)fd; (void)b; (void)l; (void)f; return -1; }
ssize_t recv(int fd, void *b, size_t l, int f) { (void)fd; (void)b; (void)l; (void)f; return -1; }
int setsockopt(int fd, int lv, int on, const void *v, socklen_t l) { (void)fd; (void)lv; (void)on; (void)v; (void)l; return -1; }
int shutdown(int fd, int how) { (void)fd; (void)how; return -1; }
int getsockname(int fd, struct sockaddr *a, socklen_t *l) { (void)fd; (void)a; (void)l; return -1; }
uint16_t htons(uint16_t x) { return (uint16_t)((x >> 8) | (x << 8)); }
uint16_t ntohs(uint16_t x) { return htons(x); }
uint32_t htonl(uint32_t x) { return ((x & 0xff) << 24) | ((x & 0xff00) << 8) | ((x >> 8) & 0xff00) | ((x >> 24) & 0xff); }
uint32_t ntohl(uint32_t x) { return htonl(x); }
int getaddrinfo(const char *n, const char *s, const struct addrinfo *h, struct addrinfo **r) { (void)n; (void)s; (void)h; (void)r; return -2; }
void freeaddrinfo(struct addrinfo *r) { (void)r; }
const char *gai_strerror(int e) { (void)e; return "not supported"; }

/* ------------------------------------------------------------ C+ runtime ABI */

size_t __cplus_bounds_check(size_t index, size_t length, const char *name) {
    (void)name;
    if (index < length) return index;
    if (length == 0) return 0;
    return length - 1;
}
void cplus_check_bounds(const void *base, size_t count, size_t index, const char *file, int line, const char *expr) {
    (void)base; (void)count; (void)index; (void)file; (void)line; (void)expr;
}
void cplus_check_nonnull(const void *ptr, const char *file, int line, const char *expr) {
    (void)ptr; (void)file; (void)line; (void)expr;
}
void cplus_check_ptr_formation(const void *base, size_t count, long long index, const char *file, int line, const char *expr) {
    (void)base; (void)count; (void)index; (void)file; (void)line; (void)expr;
}
void *cplus_register_allocation(void *p, size_t bytes, const char *file, int line) {
    (void)bytes; (void)file; (void)line; return p;
}
void cplus_free_registered(void *p, const char *file, int line) { (void)file; (void)line; xfree(p); }
void *cplus_realloc_registered(void *oldp, void *newp, size_t bytes, const char *file, int line) {
    (void)oldp; (void)bytes; (void)file; (void)line; return newp;
}
void cplus_set_auto_runtime(int on) { (void)on; }
size_t cplus_alloc_count(const void *ptr, size_t elem_size) { (void)ptr; (void)elem_size; return 0; }
size_t cplus_check_index(size_t index, size_t count, const char *file, int line, const char *expr) {
    (void)file; (void)line; (void)expr;
    return index < count ? index : (count ? count - 1 : 0);
}
void cplus_fatal(int code, const char *kind, const char *file, int line, const char *msg) {
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "fatal %s at %s:%d: %s\n", kind, file, line, msg);
    err_mem(buf, (size_t)n);
    g_exit_code = code;
    g_exited = 1;
    __builtin_trap();
}
void (*cplus_fatal_hook)(int, const char *);
void cplus_stl_fail(int code, const char *message, const char *file, int line) {
    cplus_fatal(code, "stdlib", file, line, message ? message : "stdlib failure");
}
void *cplus_alloc(size_t size) { return malloc(size ? size : 1); }
void *cplus_zalloc(size_t size) {
    void *p = malloc(size ? size : 1);
    if (p) memset(p, 0, size);
    return p;
}
void *cplus_alloc_array(size_t count, size_t element_size) {
    if (element_size && count > (size_t)-1 / element_size) return NULL;
    return cplus_zalloc(count * element_size);
}
void *cplus_realloc(void *ptr, size_t size) { return realloc(ptr, size ? size : 1); }
void cplus_zero(void *p, size_t size) { if (p) memset(p, 0, size); }
void cplus_release(void *ptr) { if (ptr) free(ptr); }
size_t cplus_alloc_bytes(const void *ptr) { (void)ptr; return 0; }
void cplus_check_live(const void *ptr) { (void)ptr; }
uint64_t cplus_allocation_generation(const void *ptr) { (void)ptr; return 0; }
uint64_t cplus_epoch(void) { return 0; }
int cplus_address_retired(const void *ptr) { (void)ptr; return 0; }
int cplus_retired_ledger_full(void) { return 0; }
void cplus_exception_enter(void *frame) { (void)frame; }
void cplus_exception_pop(void) {}
void cplus_exception_raise(int code, const char *message, const char *file, int line) {
    cplus_fatal(code, "exception", file, line, message ? message : "unhandled exception");
}

int64_t __cplus_checked_add_i64(int64_t a, int64_t b, unsigned bits, unsigned is_signed) {
    (void)bits; (void)is_signed;
    return (int64_t)((uint64_t)a + (uint64_t)b);
}
int64_t __cplus_checked_sub_i64(int64_t a, int64_t b, unsigned bits, unsigned is_signed) {
    (void)bits; (void)is_signed;
    return (int64_t)((uint64_t)a - (uint64_t)b);
}
int64_t __cplus_checked_mul_i64(int64_t a, int64_t b, unsigned bits, unsigned is_signed) {
    (void)bits; (void)is_signed;
    return (int64_t)((uint64_t)a * (uint64_t)b);
}
int64_t __cplus_checked_div_i64(int64_t a, int64_t b, unsigned bits, unsigned is_signed) {
    (void)bits; (void)is_signed;
    if (b == 0) return 0;
    return a / b;
}
int64_t __cplus_checked_rem_i64(int64_t a, int64_t b, unsigned bits, unsigned is_signed) {
    (void)bits; (void)is_signed;
    if (b == 0) return 0;
    return a % b;
}
int64_t __cplus_checked_shl_i64(int64_t a, int64_t b, unsigned bits, unsigned is_signed) {
    (void)bits; (void)is_signed;
    return (int64_t)((uint64_t)a << (unsigned)(b & 63));
}
int64_t __cplus_checked_shr_i64(int64_t a, int64_t b, unsigned bits, unsigned is_signed) {
    (void)bits;
    unsigned s = (unsigned)(b & 63);
    if (is_signed) return a >> s;
    return (int64_t)((uint64_t)a >> s);
}
int64_t __cplus_checked_f2i_i64(double v, unsigned bits, unsigned is_signed) {
    (void)bits;
    (void)is_signed;
    if (v != v) return 0;
    if (v >= 9223372036854775807.0) return 9223372036854775807LL;
    if (v <= -9223372036854775808.0) return (-9223372036854775807LL - 1);
    return (int64_t)v;
}
int64_t __cplus_checked_narrow_i64(uint64_t v, unsigned src_bits, unsigned dst_bits, unsigned src_signed, unsigned dst_signed) {
    (void)src_bits; (void)src_signed;
    (void)dst_bits;
    if (dst_signed) return (int64_t)(int32_t)(uint32_t)v;
    return (int64_t)(uint64_t)(uint32_t)v;
}
size_t __cplus_checked_size_mul(size_t a, size_t b) { return a * b; }
size_t __cplus_checked_size_add(size_t a, size_t b) { return a + b; }

__attribute__((weak)) int cp_main(int argc, char **argv) { (void)argc; (void)argv; return -1; }

static char g_scratch[1024 * 1024];
static int g_argc;
static char *g_argv[64];

__attribute__((export_name("shim_scratch"))) void *shim_scratch(void) { return g_scratch; }
__attribute__((export_name("shim_reset"))) void shim_reset(void) {
    g_out_len = 0;
    g_err_len = 0;
    g_out[0] = 0;
    g_err[0] = 0;
    g_exit_code = 0;
    g_exited = 0;
    g_stdin_len = 0;
    g_stdin_pos = 0;
    g_argc = 0;
    for (int i = 0; i < VFS_MAX; i++) { g_vfs[i].used = 0; g_vfs[i].data = NULL; g_vfs[i].len = g_vfs[i].cap = 0; }
    for (int i = 0; i < MAX_STREAMS; i++) { g_streams[i].kind = 4; g_streams[i].vf = NULL; }
    mem_init();
}
__attribute__((export_name("shim_set_argv"))) int shim_set_argv(const char *nul_list, int total_len) {
    g_argc = 0;
    int i = 0;
    while (i < total_len && g_argc < 64) {
        const char *s = nul_list + i;
        g_argv[g_argc++] = (char *)s;
        i += (int)strlen(s) + 1;
    }
    return g_argc;
}
__attribute__((export_name("shim_set_stdin"))) void shim_set_stdin(const char *p, int len) {
    if (len < 0) len = 0;
    if ((size_t)len > STDIN_CAP - 1) len = (int)(STDIN_CAP - 1);
    memcpy(g_stdin, p, (size_t)len);
    g_stdin_len = (size_t)len;
    g_stdin_pos = 0;
}
__attribute__((export_name("shim_run"))) int shim_run(int argc, int argv_ptr) {
    (void)argc; (void)argv_ptr;
    g_stdin_pos = 0;
    int rc = cp_main(g_argc, g_argv);
    return rc;
}
__attribute__((export_name("shim_out_clear"))) void shim_out_clear(void) { g_out_len = 0; g_out[0] = 0; }
__attribute__((export_name("shim_out_ptr"))) int shim_out_ptr(void) { return (int)(uintptr_t)g_out; }
__attribute__((export_name("shim_out_len"))) int shim_out_len(void) { return (int)g_out_len; }
__attribute__((export_name("shim_err_ptr"))) int shim_err_ptr(void) { return (int)(uintptr_t)g_err; }
__attribute__((export_name("shim_err_len"))) int shim_err_len(void) { return (int)g_err_len; }
__attribute__((export_name("shim_exit_code"))) int shim_exit_code(void) { return g_exit_code; }
__attribute__((export_name("shim_vfs_put"))) int shim_vfs_put(const char *path, const char *data, int len) {
    VFile *f = vfs_create(path);
    if (!f) return -1;
    f->len = 0;
    if (len > 0 && !vfs_write_at(f, 0, data, (size_t)len)) return -1;
    return 0;
}
__attribute__((export_name("shim_vfs_ptr"))) const char *shim_vfs_ptr(const char *path) {
    VFile *f = vfs_find(path);
    return f ? (const char *)f->data : NULL;
}
__attribute__((export_name("shim_vfs_len"))) int shim_vfs_len(const char *path) {
    VFile *f = vfs_find(path);
    return f ? (int)f->len : -1;
}
__attribute__((export_name("shim_vfs_count"))) int shim_vfs_count(void) { return VFS_MAX; }
__attribute__((export_name("shim_vfs_name"))) const char *shim_vfs_name(int i) {
    if (i < 0 || i >= VFS_MAX || !g_vfs[i].used || g_vfs[i].is_dir) return NULL;
    return g_vfs[i].path;
}
__attribute__((export_name("shim_vfs_dir_name"))) const char *shim_vfs_dir_name(int i) {
    if (i < 0 || i >= VFS_MAX || !g_vfs[i].used || !g_vfs[i].is_dir) return NULL;
    return g_vfs[i].path;
}

/* ------------------------------------------------- mac_window stub (unused) */
/* Game sources carry a native windowed loop; in wasm the JS harness drives
 * the exported frame entry points instead, so these never run. */
void *mac_window_open(const char *title, int w, int h) { (void)title; (void)w; (void)h; return NULL; }
void mac_window_present(void *win, const uint32_t *pixels) { (void)win; (void)pixels; }
int mac_window_poll(void *win) { (void)win; return 0; }
int mac_window_held(void *win, int key) { (void)win; (void)key; return 0; }
int mac_window_closed(void *win) { (void)win; return 1; }
double mac_window_time(void *win) { (void)win; return env_now_ms() / 1000.0; }
void mac_window_close(void *win) { (void)win; }

long sysconf(int name) {
    (void)name;
    return 4096;
}

static uintptr_t g_vm_next;

/* Released mappings are recycled: the C+ stdlib reserves a 64 MB datastack per
 * string/vector value, and a bump-only mmap would exhaust the 2 GB wasm linear
 * memory address space after a few dozen values. */
#define VM_FREE_MAX 256
typedef struct VmFree { uintptr_t base; size_t span; } VmFree;
static VmFree g_vm_free[VM_FREE_MAX];
static int g_vm_free_n;

static size_t vm_span(size_t len) {
    if (len == 0) len = 1;
    return (len + 65535u) & ~(size_t)65535u;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, long long offset) {
    (void)addr; (void)prot; (void)flags; (void)fd; (void)offset;
    size_t span = vm_span(len);
    int best = -1;
    for (int i = 0; i < g_vm_free_n; i++) {
        if (g_vm_free[i].span >= span && (best < 0 || g_vm_free[i].span < g_vm_free[best].span))
            best = i;
    }
    if (best >= 0) {
        uintptr_t base = g_vm_free[best].base;
        size_t left = g_vm_free[best].span - span;
        if (left >= 65536u) {
            g_vm_free[best].base = base + span;
            g_vm_free[best].span = left;
        } else {
            g_vm_free[best] = g_vm_free[--g_vm_free_n];
        }
        return (void *)base;
    }
    if (g_vm_next == 0) {
        size_t pages = __builtin_wasm_memory_size(0);
        g_vm_next = ((uintptr_t)pages * 65536u + 65535u) & ~(uintptr_t)65535u;
    }
    uintptr_t base = g_vm_next;
    g_vm_next = base + span;
    return (void *)base;
}
int mprotect(void *addr, size_t len, int prot) {
    (void)prot;
    uintptr_t need = (uintptr_t)addr + len;
    size_t have = __builtin_wasm_memory_size(0) * 65536u;
    if (need <= have) return 0;
    size_t pages = (need - have + 65535u) / 65536u;
    long prev = __builtin_wasm_memory_grow(0, pages);
    return prev < 0 ? -1 : 0;
}
int munmap(void *addr, size_t len) {
    if (!addr) return 0;
    size_t span = vm_span(len);
    if (g_vm_free_n >= VM_FREE_MAX) return 0;
    g_vm_free[g_vm_free_n].base = (uintptr_t)addr;
    g_vm_free[g_vm_free_n].span = span;
    g_vm_free_n++;
    return 0;
}

/* ------------------------------------------------------------ POSIX regex */

#include <regex.h>

enum {
    RX_N_CHAR, RX_N_ANY, RX_N_CLASS, RX_N_BOL, RX_N_EOL,
    RX_N_SEQ, RX_N_ALT, RX_N_REPEAT, RX_N_GROUP
};

typedef struct RxNode RxNode;
struct RxNode {
    int type;
    unsigned char ch;
    unsigned char cls[32];
    int min, max;
    int group;
    RxNode *a;
    RxNode *b;
};

enum {
    RX_CHAR, RX_ANY, RX_CLASS, RX_BOL, RX_EOL,
    RX_SPLIT, RX_JMP, RX_SAVE, RX_MATCH
};

typedef struct {
    unsigned char op;
    unsigned char ch;
    int x, y;
    unsigned char cls[32];
} RxInst;

typedef struct {
    RxInst *code;
    int n, cap;
    int err;
} RxProg;

static RxNode *rx_node(int type) {
    RxNode *n = (RxNode *)malloc(sizeof(RxNode));
    if (!n) return NULL;
    memset(n, 0, sizeof(*n));
    n->type = type;
    return n;
}

static void rx_add_branch(RxNode *head, RxNode *branch) {
    RxNode *t = head;
    while (t->b) t = t->b;
    t->b = branch;
}

typedef struct {
    const char *p;
    int ngroup;
    int err;
} RxParse;

static RxNode *rx_parse_alt(RxParse *P);

static RxNode *rx_parse_class(RxParse *P) {
    RxNode *n = rx_node(RX_N_CLASS);
    if (!n) { P->err = 1; return NULL; }
    int neg = 0;
    if (*P->p == '^') { neg = 1; P->p++; }
    int first = 1;
    while (*P->p && (*P->p != ']' || first)) {
        first = 0;
        unsigned char c = (unsigned char)*P->p++;
        if (c == '\\' && *P->p) c = (unsigned char)*P->p++;
        if (*P->p == '-' && P->p[1] && P->p[1] != ']') {
            P->p++;
            unsigned char d = (unsigned char)*P->p++;
            if (d == '\\' && *P->p) d = (unsigned char)*P->p++;
            if (c <= d) for (int k = c; k <= d; k++) n->cls[k >> 3] |= (unsigned char)(1u << (k & 7));
        } else {
            n->cls[c >> 3] |= (unsigned char)(1u << (c & 7));
        }
    }
    if (*P->p == ']') P->p++;
    if (neg) for (int i = 0; i < 32; i++) n->cls[i] = (unsigned char)~n->cls[i];
    return n;
}

static RxNode *rx_parse_atom(RxParse *P) {
    char c = *P->p;
    if (!c) return NULL;
    if (c == '(') {
        P->p++;
        int g = ++P->ngroup;
        RxNode *inner = rx_parse_alt(P);
        if (*P->p == ')') P->p++;
        RxNode *n = rx_node(RX_N_GROUP);
        if (!n) { P->err = 1; return NULL; }
        n->group = g;
        n->a = inner;
        return n;
    }
    if (c == '[') {
        P->p++;
        return rx_parse_class(P);
    }
    P->p++;
    if (c == '.') return rx_node(RX_N_ANY);
    if (c == '^') return rx_node(RX_N_BOL);
    if (c == '$') return rx_node(RX_N_EOL);
    if (c == '\\' && *P->p) c = *P->p++;
    RxNode *n = rx_node(RX_N_CHAR);
    if (!n) { P->err = 1; return NULL; }
    n->ch = (unsigned char)c;
    return n;
}

static RxNode *rx_parse_piece(RxParse *P) {
    RxNode *a = rx_parse_atom(P);
    if (!a) return NULL;
    char c = *P->p;
    if (c == '*' || c == '+' || c == '?' || c == '{') {
        int min = 0, max = -1;
        if (c == '*') { min = 0; max = -1; P->p++; }
        else if (c == '+') { min = 1; max = -1; P->p++; }
        else if (c == '?') { min = 0; max = 1; P->p++; }
        else {
            const char *q = P->p + 1;
            int m = 0, have = 0;
            while (*q >= '0' && *q <= '9') { m = m * 10 + (*q - '0'); q++; have = 1; }
            if (!have) { /* literal brace */
                RxNode *seq = rx_node(RX_N_SEQ); seq->a = a; return seq;
            }
            min = m;
            if (*q == ',') {
                q++;
                int n2 = 0, have2 = 0;
                while (*q >= '0' && *q <= '9') { n2 = n2 * 10 + (*q - '0'); q++; have2 = 1; }
                max = have2 ? n2 : -1;
            } else {
                max = min;
            }
            if (*q == '}') P->p = q + 1;
            else { RxNode *seq = rx_node(RX_N_SEQ); seq->a = a; return seq; }
        }
        RxNode *r = rx_node(RX_N_REPEAT);
        if (!r) { P->err = 1; return NULL; }
        r->min = min; r->max = max; r->a = a;
        return r;
    }
    return a;
}

static RxNode *rx_parse_seq(RxParse *P) {
    RxNode *head = NULL, *tail = NULL;
    while (*P->p && *P->p != '|' && *P->p != ')') {
        RxNode *piece = rx_parse_piece(P);
        if (!piece) break;
        if (!head) head = tail = piece;
        else { tail->b = piece; tail = piece; }
    }
    if (!head) return rx_node(RX_N_SEQ);
    if (!head->b) {
        RxNode *s = rx_node(RX_N_SEQ);
        if (!s) { P->err = 1; return NULL; }
        s->a = head;
        return s;
    }
    RxNode *s = rx_node(RX_N_SEQ);
    if (!s) { P->err = 1; return NULL; }
    s->a = head;
    return s;
}

static RxNode *rx_parse_alt(RxParse *P) {
    RxNode *first = rx_parse_seq(P);
    if (*P->p != '|') return first;
    RxNode *alt = rx_node(RX_N_ALT);
    if (!alt) { P->err = 1; return NULL; }
    alt->a = first;
    while (*P->p == '|') {
        P->p++;
        RxNode *br = rx_parse_seq(P);
        rx_add_branch(alt->a, br);
    }
    return alt;
}

static int rx_emit(RxProg *pg, int op, int x, int y, unsigned char ch) {
    if (pg->n == pg->cap) {
        int ncap = pg->cap ? pg->cap * 2 : 64;
        RxInst *nc = (RxInst *)realloc(pg->code, (size_t)ncap * sizeof(RxInst));
        if (!nc) { pg->err = 1; return 0; }
        pg->code = nc;
        pg->cap = ncap;
    }
    RxInst *in = &pg->code[pg->n];
    memset(in, 0, sizeof(*in));
    in->op = (unsigned char)op;
    in->x = x; in->y = y; in->ch = ch;
    return pg->n++;
}

static void rx_compile_node(RxProg *pg, RxNode *n) {
    if (!n || pg->err) return;
    switch (n->type) {
    case RX_N_CHAR: rx_emit(pg, RX_CHAR, 0, 0, n->ch); break;
    case RX_N_ANY: rx_emit(pg, RX_ANY, 0, 0, 0); break;
    case RX_N_BOL: rx_emit(pg, RX_BOL, 0, 0, 0); break;
    case RX_N_EOL: rx_emit(pg, RX_EOL, 0, 0, 0); break;
    case RX_N_CLASS: {
        int idx = rx_emit(pg, RX_CLASS, 0, 0, 0);
        if (!pg->err) memcpy(pg->code[idx].cls, n->cls, 32);
        break;
    }
    case RX_N_SEQ:
        for (RxNode *c = n->a; c && !pg->err; c = c->b) rx_compile_node(pg, c);
        break;
    case RX_N_GROUP:
        rx_emit(pg, RX_SAVE, 2 * n->group, 0, 0);
        rx_compile_node(pg, n->a);
        rx_emit(pg, RX_SAVE, 2 * n->group + 1, 0, 0);
        break;
    case RX_N_ALT: {
        RxNode *br[128];
        int nb = 0;
        for (RxNode *c = n->a; c && nb < 128; c = c->b) br[nb++] = c;
        int jmps[128], njmp = 0;
        for (int i = 0; i < nb && !pg->err; i++) {
            int split = -1;
            if (i + 1 < nb) {
                split = rx_emit(pg, RX_SPLIT, 0, 0, 0);
                if (pg->err) break;
                pg->code[split].x = pg->n;
            }
            rx_compile_node(pg, br[i]);
            if (i + 1 < nb) {
                jmps[njmp++] = rx_emit(pg, RX_JMP, 0, 0, 0);
                if (pg->err) break;
                pg->code[split].y = pg->n;
            }
        }
        for (int i = 0; i < njmp; i++) pg->code[jmps[i]].x = pg->n;
        break;
    }
    case RX_N_REPEAT: {
        int mn = n->min;
        if (mn > 64) mn = 64;
        for (int i = 0; i < mn && !pg->err; i++) rx_compile_node(pg, n->a);
        if (pg->err) break;
        if (n->max < 0) {
            int loop = pg->n;
            int split = rx_emit(pg, RX_SPLIT, 0, 0, 0);
            if (pg->err) break;
            pg->code[split].x = pg->n;
            rx_compile_node(pg, n->a);
            rx_emit(pg, RX_JMP, loop, 0, 0);
            pg->code[split].y = pg->n;
        } else {
            int extra = n->max - mn;
            if (extra > 64) extra = 64;
            for (int i = 0; i < extra && !pg->err; i++) {
                int split = rx_emit(pg, RX_SPLIT, 0, 0, 0);
                if (pg->err) break;
                pg->code[split].x = pg->n;
                rx_compile_node(pg, n->a);
                pg->code[split].y = pg->n;
            }
        }
        break;
    }
    default: break;
    }
}

int regcomp(regex_t *re, const char *pat, int flags) {
    if (!re || !pat) return REG_BADPAT;
    re->nsub = 0;
    re->ncode = 0;
    re->flags = flags;
    re->code = NULL;
    RxParse P;
    P.p = pat;
    P.ngroup = 0;
    P.err = 0;
    RxNode *root = rx_parse_alt(&P);
    if (P.err || !root) return REG_BADPAT;
    re->nsub = P.ngroup;
    RxProg pg;
    pg.code = NULL; pg.n = 0; pg.cap = 0; pg.err = 0;
    rx_emit(&pg, RX_SAVE, 0, 0, 0);
    rx_compile_node(&pg, root);
    rx_emit(&pg, RX_SAVE, 1, 0, 0);
    rx_emit(&pg, RX_MATCH, 0, 0, 0);
    if (pg.err) {
        free(pg.code);
        re->nsub = 0;
        return REG_ESPACE;
    }
    re->code = pg.code;
    re->ncode = pg.n;
    return 0;
}

void regfree(regex_t *re) {
    if (!re) return;
    if (re->code) free(re->code);
    re->code = NULL;
    re->ncode = 0;
    re->nsub = 0;
}

typedef struct {
    RxInst *code;
    int ncode;
    const char *s;
    size_t len;
    ptrdiff_t *cap;
    int icase;
    long steps;
} RxVm;

static int rx_class_has(const unsigned char *cls, unsigned char c) {
    return (cls[c >> 3] >> (c & 7)) & 1;
}

static int rx_run(RxVm *vm, int pc, size_t pos) {
    if (++vm->steps > 2000000L) return 0;
    RxInst *in = &vm->code[pc];
    switch (in->op) {
    case RX_CHAR: {
        if (pos >= vm->len) return 0;
        unsigned char c = (unsigned char)vm->s[pos];
        int ok = (c == in->ch);
        if (!ok && vm->icase) {
            unsigned char lc = c >= 'A' && c <= 'Z' ? (unsigned char)(c + 32) : c;
            unsigned char lch = in->ch >= 'A' && in->ch <= 'Z' ? (unsigned char)(in->ch + 32) : in->ch;
            ok = (lc == lch);
        }
        return ok ? rx_run(vm, pc + 1, pos + 1) : 0;
    }
    case RX_ANY:
        if (pos >= vm->len || vm->s[pos] == '\n') return 0;
        return rx_run(vm, pc + 1, pos + 1);
    case RX_CLASS: {
        if (pos >= vm->len) return 0;
        unsigned char c = (unsigned char)vm->s[pos];
        int ok = rx_class_has(in->cls, c);
        if (!ok && vm->icase) {
            unsigned char lo = c >= 'A' && c <= 'Z' ? (unsigned char)(c + 32) : c;
            unsigned char up = c >= 'a' && c <= 'z' ? (unsigned char)(c - 32) : c;
            ok = rx_class_has(in->cls, lo) || rx_class_has(in->cls, up);
        }
        return ok ? rx_run(vm, pc + 1, pos + 1) : 0;
    }
    case RX_BOL: return pos == 0 ? rx_run(vm, pc + 1, pos) : 0;
    case RX_EOL: return pos == vm->len ? rx_run(vm, pc + 1, pos) : 0;
    case RX_SPLIT:
        if (rx_run(vm, in->x, pos)) return 1;
        return rx_run(vm, in->y, pos);
    case RX_JMP: return rx_run(vm, in->x, pos);
    case RX_SAVE: {
        ptrdiff_t old = vm->cap[in->x];
        vm->cap[in->x] = (ptrdiff_t)pos;
        if (rx_run(vm, pc + 1, pos)) return 1;
        vm->cap[in->x] = old;
        return 0;
    }
    case RX_MATCH: return 1;
    default: return 0;
    }
}

int regexec(const regex_t *re, const char *s, size_t nmatch, regmatch_t pmatch[], int eflags) {
    (void)eflags;
    if (!re || !re->code || !s) return REG_NOMATCH;
    int ncap = 2 * (re->nsub + 1);
    ptrdiff_t *cap = (ptrdiff_t *)malloc((size_t)ncap * sizeof(ptrdiff_t));
    if (!cap) return REG_ESPACE;
    size_t len = strlen(s);
    for (size_t start = 0; start <= len; start++) {
        for (int i = 0; i < ncap; i++) cap[i] = -1;
        RxVm vm;
        vm.code = (RxInst *)re->code;
        vm.ncode = re->ncode;
        vm.s = s; vm.len = len; vm.cap = cap;
        vm.icase = (re->flags & REG_ICASE) != 0;
        vm.steps = 0;
        if (rx_run(&vm, 0, start)) {
            if (pmatch && nmatch > 0) {
                for (size_t i = 0; i < nmatch; i++) {
                    if ((int)(2 * i + 1) < ncap) {
                        pmatch[i].rm_so = cap[2 * i];
                        pmatch[i].rm_eo = cap[2 * i + 1];
                    } else {
                        pmatch[i].rm_so = -1;
                        pmatch[i].rm_eo = -1;
                    }
                }
            }
            free(cap);
            return 0;
        }
    }
    free(cap);
    return REG_NOMATCH;
}

size_t regerror(int err, const regex_t *re, char *buf, size_t size) {
    (void)re;
    const char *msg = err == REG_NOMATCH ? "no match" : "bad pattern";
    size_t n = strlen(msg);
    if (buf && size > 0) {
        size_t k = n < size - 1 ? n : size - 1;
        memcpy(buf, msg, k);
        buf[k] = 0;
    }
    return n + 1;
}

/* ------------------------------------------------------------- JS harness API */
