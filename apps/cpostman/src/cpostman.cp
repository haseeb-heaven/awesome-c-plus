/* cpostman — API development studio in C+
 *
 * A Postman-style HTTP client: request builder (method/URL/headers/query/body,
 * auth helpers, {{variable}} environments), collections and environments saved
 * to a JSON workspace, response viewer (status, headers, pretty body, timing),
 * request history, curl code-snippet export and TLS certificate skip.
 *
 *   cpostman                      open the SDL3 studio window
 *   cpostman send -X POST URL    send a request headlessly
 *   cpostman snippet URL         print the curl code snippet
 *   cpostman --selftest          run built-in checks
 *
 * Transport: libcurl (the same HTTP/TLS engine behind the C+ showroom's
 * ccurl layer); single-file Modern C+ build with the C+ compiler.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <curl/curl.h>
#include "cplus/cplus.h"
#include "stdlib/gfx_sdl3.hp"

#define CPOSTMAN_VERSION "1.0.0"
#define MAX_KV 24
#define KV_KEY 128
#define KV_VAL 1024
#define URL_CAP 2048
#define BODY_CAP 8192
#define MAX_REQS 256
#define HIST_CAP 50

/* ------------------------------------------------------------------ */
/* String builder                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} SB;

static void sb_init(SB *b) {
    b->cap = 256;
    b->len = 0;
    b->data = (char *)malloc(b->cap);
    if (b->data) b->data[0] = '\0';
}

static void sb_free(SB *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static char *sb_take(SB *b) {
    char *r = b->data;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return r;
}

static void sb_reserve(SB *b, size_t extra) {
    if (b->data == NULL) sb_init(b);
    if (b->data == NULL) return;
    if (b->len + extra + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 256;
        while (nc < b->len + extra + 1) nc *= 2;
        char *nd = (char *)realloc(b->data, nc);
        if (nd == NULL) return;
        b->data = nd;
        b->cap = nc;
    }
}

static void sb_putn(SB *b, const char *s, size_t n) {
    sb_reserve(b, n);
    if (b->data == NULL) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_puts(SB *b, const char *s) {
    if (s != NULL) sb_putn(b, s, strlen(s));
}

static void sb_putc(SB *b, char c) {
    sb_putn(b, &c, 1);
}

static void sb_printf(SB *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n < sizeof tmp) {
        sb_putn(b, tmp, (size_t)n);
        return;
    }
    char *big = (char *)malloc((size_t)n + 1);
    if (big == NULL) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb_putn(b, big, (size_t)n);
    free(big);
}

static CPLUS_NULLABLE char *cp_strdup(const char *s) {
    if (s == NULL) s = "";
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p != NULL) memcpy(p, s, n);
    return p;
}

static void cp_strlcpy(char *dst, const char *src, size_t cap) {
    if (cap == 0) return;
    if (src == NULL) src = "";
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* ------------------------------------------------------------------ */
/* JSON DOM (parse, serialize, pretty-print)                           */
/* ------------------------------------------------------------------ */

enum { J_NULL = 0, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

typedef struct JVal JVal;
struct JVal {
    int type;
    double num;
    int bval;
    char *str;
    JVal **items;
    int nitems;
    int cap;
    char **keys;
    JVal **vals;
    int nmembers;
    int mcap;
};

static CPLUS_NULLABLE JVal *jv_new(int type) {
    JVal *v = (JVal *)calloc(1, sizeof(JVal));
    if (v != NULL) v->type = type;
    return v;
}

static void jv_free(JVal *v) {
    if (v == NULL) return;
    if (v->type == J_STR) {
        free(v->str);
    } else if (v->type == J_ARR) {
        for (int i = 0; i < v->nitems; i++) jv_free(v->items[i]);
        free(v->items);
    } else if (v->type == J_OBJ) {
        for (int i = 0; i < v->nmembers; i++) {
            free(v->keys[i]);
            jv_free(v->vals[i]);
        }
        free(v->keys);
        free(v->vals);
    }
    free(v);
}

static CPLUS_NULLABLE JVal *jv_str_new(const char *s) {
    JVal *v = jv_new(J_STR);
    if (v != NULL) v->str = cp_strdup(s == NULL ? "" : s);
    return v;
}

static CPLUS_NULLABLE JVal *jv_num_new(double d) {
    JVal *v = jv_new(J_NUM);
    if (v != NULL) v->num = d;
    return v;
}

static CPLUS_NULLABLE JVal *jv_bool_new(int b) {
    JVal *v = jv_new(J_BOOL);
    if (v != NULL) v->bval = b ? 1 : 0;
    return v;
}

static JVal *jv_arr_new(void) {
    return jv_new(J_ARR);
}

static JVal *jv_obj_new(void) {
    return jv_new(J_OBJ);
}

static void jv_arr_push(JVal *a, JVal *item) {
    if (a == NULL || a->type != J_ARR) {
        jv_free(item);
        return;
    }
    if (a->nitems == a->cap) {
        int nc = a->cap ? a->cap * 2 : 4;
        JVal **ni = (JVal **)realloc(a->items, sizeof(JVal *) * (size_t)nc);
        if (ni == NULL) {
            jv_free(item);
            return;
        }
        a->items = ni;
        a->cap = nc;
    }
    a->items[a->nitems++] = item;
}

static CPLUS_NULLABLE JVal *jv_obj_set(JVal *o, const char *key, JVal *val) {
    if (o == NULL || o->type != J_OBJ) {
        jv_free(val);
        return NULL;
    }
    for (int i = 0; i < o->nmembers; i++) {
        if (strcmp(o->keys[i], key) == 0) {
            jv_free(o->vals[i]);
            o->vals[i] = val;
            return val;
        }
    }
    if (o->nmembers == o->mcap) {
        int nc = o->mcap ? o->mcap * 2 : 4;
        char **nk = (char **)realloc(o->keys, sizeof(char *) * (size_t)nc);
        if (nk == NULL) {
            jv_free(val);
            return NULL;
        }
        o->keys = nk;
        JVal **nv = (JVal **)realloc(o->vals, sizeof(JVal *) * (size_t)nc);
        if (nv == NULL) {
            jv_free(val);
            return NULL;
        }
        o->vals = nv;
        o->mcap = nc;
    }
    o->keys[o->nmembers] = cp_strdup(key);
    o->vals[o->nmembers] = val;
    o->nmembers++;
    return val;
}

static CPLUS_NULLABLE JVal *jv_obj_get(const JVal *o, const char *key) {
    if (o == NULL || o->type != J_OBJ) return NULL;
    for (int i = 0; i < o->nmembers; i++) {
        if (strcmp(o->keys[i], key) == 0) return o->vals[i];
    }
    return NULL;
}

static const char *jv_get_str(const JVal *o, const char *key, const char *def) {
    JVal *v = jv_obj_get(o, key);
    return (v != NULL && v->type == J_STR) ? v->str : def;
}

static int jv_get_bool(const JVal *o, const char *key, int def) {
    JVal *v = jv_obj_get(o, key);
    if (v == NULL) return def;
    if (v->type == J_BOOL) return v->bval;
    if (v->type == J_NUM) return v->num != 0.0;
    return def;
}

static int jv_get_int(const JVal *o, const char *key, int def) {
    JVal *v = jv_obj_get(o, key);
    return (v != NULL && v->type == J_NUM) ? (int)v->num : def;
}

typedef struct {
    const char *p;
    char err[192];
    int failed;
} JParser;

static void jp_set(JParser *jp, const char *msg) {
    if (!jp->failed) cp_strlcpy(jp->err, msg, sizeof jp->err);
    jp->failed = 1;
}

static void jp_ws(JParser *jp) {
    while (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\n' || *jp->p == '\r') jp->p++;
}

static int jp_hex4(const char *p, unsigned *out) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return 0;
        v = v * 16 + (unsigned)d;
    }
    *out = v;
    return 1;
}

static void sb_put_u8(SB *b, unsigned byte) {
    sb_reserve(b, 1);
    if (b->data == NULL) return;
    int sv = (int)(byte & 0xFFu);
    if (sv >= 128) sv -= 256;
    b->data[b->len] = (char)sv;
    b->len++;
    b->data[b->len] = '\0';
}

static void sb_utf8(SB *b, unsigned cp) {
    if (cp <= 0x7F) {
        sb_put_u8(b, cp);
    } else if (cp <= 0x7FF) {
        sb_put_u8(b, 0xC0u | (cp >> 6));
        sb_put_u8(b, 0x80u | (cp & 0x3Fu));
    } else if (cp <= 0xFFFF) {
        sb_put_u8(b, 0xE0u | (cp >> 12));
        sb_put_u8(b, 0x80u | ((cp >> 6) & 0x3Fu));
        sb_put_u8(b, 0x80u | (cp & 0x3Fu));
    } else {
        sb_put_u8(b, 0xF0u | (cp >> 18));
        sb_put_u8(b, 0x80u | ((cp >> 12) & 0x3Fu));
        sb_put_u8(b, 0x80u | ((cp >> 6) & 0x3Fu));
        sb_put_u8(b, 0x80u | (cp & 0x3Fu));
    }
}

static CPLUS_NULLABLE char *jp_string_raw(JParser *jp) {
    if (*jp->p != '"') {
        jp_set(jp, "expected string");
        return NULL;
    }
    jp->p++;
    SB b;
    sb_init(&b);
    while (*jp->p != '\0' && *jp->p != '"') {
        unsigned char c = (unsigned char)*jp->p++;
        if (c == '\\') {
            char e = *jp->p++;
            switch (e) {
                case '"': sb_putc(&b, '"'); break;
                case '\\': sb_putc(&b, '\\'); break;
                case '/': sb_putc(&b, '/'); break;
                case 'b': sb_putc(&b, '\b'); break;
                case 'f': sb_putc(&b, '\f'); break;
                case 'n': sb_putc(&b, '\n'); break;
                case 'r': sb_putc(&b, '\r'); break;
                case 't': sb_putc(&b, '\t'); break;
                case 'u': {
                    unsigned cp = 0;
                    if (!jp_hex4(jp->p, &cp)) {
                        jp_set(jp, "bad \\u escape");
                        sb_free(&b);
                        return NULL;
                    }
                    jp->p += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && jp->p[0] == '\\' && jp->p[1] == 'u') {
                        unsigned lo = 0;
                        if (jp_hex4(jp->p + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            jp->p += 6;
                        }
                    }
                    sb_utf8(&b, cp);
                    break;
                }
                default:
                    jp_set(jp, "bad string escape");
                    sb_free(&b);
                    return NULL;
            }
        } else if (c < 0x20) {
            jp_set(jp, "control character in string");
            sb_free(&b);
            return NULL;
        } else {
            sb_putc(&b, (char)c);
        }
    }
    if (*jp->p != '"') {
        jp_set(jp, "unterminated string");
        sb_free(&b);
        return NULL;
    }
    jp->p++;
    if (b.data == NULL) return cp_strdup("");
    return sb_take(&b);
}

static CPLUS_NULLABLE JVal *jp_value(JParser *jp, int depth);

static CPLUS_NULLABLE JVal *jp_array(JParser *jp, int depth) {
    jp->p++;
    JVal *a = jv_arr_new();
    if (a == NULL) {
        jp_set(jp, "out of memory");
        return NULL;
    }
    jp_ws(jp);
    if (*jp->p == ']') {
        jp->p++;
        return a;
    }
    for (;;) {
        JVal *v = jp_value(jp, depth + 1);
        if (v == NULL) {
            jv_free(a);
            return NULL;
        }
        jv_arr_push(a, v);
        jp_ws(jp);
        if (*jp->p == ',') {
            jp->p++;
            continue;
        }
        if (*jp->p == ']') {
            jp->p++;
            return a;
        }
        jp_set(jp, "expected ',' or ']' in array");
        jv_free(a);
        return NULL;
    }
}

static CPLUS_NULLABLE JVal *jp_object(JParser *jp, int depth) {
    jp->p++;
    JVal *o = jv_obj_new();
    if (o == NULL) {
        jp_set(jp, "out of memory");
        return NULL;
    }
    jp_ws(jp);
    if (*jp->p == '}') {
        jp->p++;
        return o;
    }
    for (;;) {
        jp_ws(jp);
        char *key = jp_string_raw(jp);
        if (key == NULL) {
            jv_free(o);
            return NULL;
        }
        jp_ws(jp);
        if (*jp->p != ':') {
            jp_set(jp, "expected ':' after object key");
            free(key);
            jv_free(o);
            return NULL;
        }
        jp->p++;
        JVal *v = jp_value(jp, depth + 1);
        if (v == NULL) {
            free(key);
            jv_free(o);
            return NULL;
        }
        jv_obj_set(o, key, v);
        free(key);
        jp_ws(jp);
        if (*jp->p == ',') {
            jp->p++;
            continue;
        }
        if (*jp->p == '}') {
            jp->p++;
            return o;
        }
        jp_set(jp, "expected ',' or '}' in object");
        jv_free(o);
        return NULL;
    }
}

static CPLUS_NULLABLE JVal *jp_value(JParser *jp, int depth) {
    if (depth > 64) {
        jp_set(jp, "nesting too deep");
        return NULL;
    }
    jp_ws(jp);
    char c = *jp->p;
    if (c == '{') return jp_object(jp, depth);
    if (c == '[') return jp_array(jp, depth);
    if (c == '"') {
        char *s = jp_string_raw(jp);
        if (s == NULL) return NULL;
        JVal *v = jv_new(J_STR);
        if (v == NULL) {
            free(s);
            return NULL;
        }
        v->str = s;
        return v;
    }
    if (strncmp(jp->p, "true", 4) == 0) {
        jp->p += 4;
        return jv_bool_new(1);
    }
    if (strncmp(jp->p, "false", 5) == 0) {
        jp->p += 5;
        return jv_bool_new(0);
    }
    if (strncmp(jp->p, "null", 4) == 0) {
        jp->p += 4;
        return jv_new(J_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        CPLUS_NULLABLE char *end = NULL;
        double d = strtod(jp->p, &end);
        if (end == jp->p) {
            jp_set(jp, "bad number");
            return NULL;
        }
        jp->p = end;
        return jv_num_new(d);
    }
    jp_set(jp, "unexpected token");
    return NULL;
}

static CPLUS_NULLABLE JVal *json_parse(const char *text, CPLUS_NULLABLE char *err, size_t errcap) {
    JParser jp;
    jp.p = text == NULL ? "" : text;
    jp.err[0] = '\0';
    jp.failed = 0;
    JVal *v = jp_value(&jp, 0);
    if (v != NULL) {
        jp_ws(&jp);
        if (*jp.p != '\0') {
            jp_set(&jp, "trailing characters after JSON value");
            jv_free(v);
            v = NULL;
        }
    }
    if (v == NULL && err != NULL && errcap > 0) {
        cp_strlcpy(err, jp.err[0] ? jp.err : "invalid JSON", errcap);
    }
    return v;
}

static void json_escape_into(SB *b, const char *s) {
    sb_putc(b, '"');
    if (s != NULL) {
        for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
            unsigned char c = *p;
            switch (c) {
                case '"': sb_puts(b, "\\\""); break;
                case '\\': sb_puts(b, "\\\\"); break;
                case '\b': sb_puts(b, "\\b"); break;
                case '\f': sb_puts(b, "\\f"); break;
                case '\n': sb_puts(b, "\\n"); break;
                case '\r': sb_puts(b, "\\r"); break;
                case '\t': sb_puts(b, "\\t"); break;
                default:
                    if (c < 0x20) sb_printf(b, "\\u%04x", (unsigned)c);
                    else sb_putc(b, (char)c);
            }
        }
    }
    sb_putc(b, '"');
}

static void json_indent(SB *b, int level) {
    for (int i = 0; i < level * 2; i++) sb_putc(b, ' ');
}

static void json_write_into(SB *b, const JVal *v, int pretty, int level) {
    if (v == NULL) {
        sb_puts(b, "null");
        return;
    }
    switch (v->type) {
        case J_NULL: sb_puts(b, "null"); break;
        case J_BOOL: sb_puts(b, v->bval ? "true" : "false"); break;
        case J_NUM: {
            long long ll = (long long)v->num;
            if (v->num == (double)ll && v->num > -9e15 && v->num < 9e15)
                sb_printf(b, "%lld", ll);
            else
                sb_printf(b, "%.15g", v->num);
            break;
        }
        case J_STR: json_escape_into(b, v->str); break;
        case J_ARR: {
            if (v->nitems == 0) {
                sb_puts(b, "[]");
                break;
            }
            sb_putc(b, '[');
            for (int i = 0; i < v->nitems; i++) {
                if (i > 0) sb_putc(b, ',');
                if (pretty) {
                    sb_putc(b, '\n');
                    json_indent(b, level + 1);
                }
                json_write_into(b, v->items[i], pretty, level + 1);
            }
            if (pretty) {
                sb_putc(b, '\n');
                json_indent(b, level);
            }
            sb_putc(b, ']');
            break;
        }
        case J_OBJ: {
            if (v->nmembers == 0) {
                sb_puts(b, "{}");
                break;
            }
            sb_putc(b, '{');
            for (int i = 0; i < v->nmembers; i++) {
                if (i > 0) sb_putc(b, ',');
                if (pretty) {
                    sb_putc(b, '\n');
                    json_indent(b, level + 1);
                }
                json_escape_into(b, v->keys[i]);
                sb_putc(b, ':');
                if (pretty) sb_putc(b, ' ');
                json_write_into(b, v->vals[i], pretty, level + 1);
            }
            if (pretty) {
                sb_putc(b, '\n');
                json_indent(b, level);
            }
            sb_putc(b, '}');
            break;
        }
        default: sb_puts(b, "null"); break;
    }
}

static CPLUS_NULLABLE char *json_to_text(const JVal *v, int pretty) {
    SB b;
    sb_init(&b);
    json_write_into(&b, v, pretty, 0);
    return sb_take(&b);
}

static int pretty_json_text(const char *in, SB *out) {
    char err[128];
    JVal *v = json_parse(in, err, sizeof err);
    if (v == NULL) return 0;
    json_write_into(out, v, 1, 0);
    jv_free(v);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Base64 + percent encoding                                           */
/* ------------------------------------------------------------------ */

static void base64_encode(const unsigned char *in, size_t len, SB *out) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0;
    while (i + 2 < len) {
        unsigned v = ((unsigned)in[i] << 16) | ((unsigned)in[i + 1] << 8) | in[i + 2];
        sb_putc(out, tbl[(v >> 18) & 63]);
        sb_putc(out, tbl[(v >> 12) & 63]);
        sb_putc(out, tbl[(v >> 6) & 63]);
        sb_putc(out, tbl[v & 63]);
        i += 3;
    }
    if (i + 1 == len) {
        unsigned v = (unsigned)in[i] << 16;
        sb_putc(out, tbl[(v >> 18) & 63]);
        sb_putc(out, tbl[(v >> 12) & 63]);
        sb_puts(out, "==");
    } else if (i + 2 == len) {
        unsigned v = ((unsigned)in[i] << 16) | ((unsigned)in[i + 1] << 8);
        sb_putc(out, tbl[(v >> 18) & 63]);
        sb_putc(out, tbl[(v >> 12) & 63]);
        sb_putc(out, tbl[(v >> 6) & 63]);
        sb_putc(out, '=');
    }
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Unreserved RFC 3986 characters are kept; everything else is %XX. */
static void url_encode_into(SB *out, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            sb_putc(out, (char)c);
        } else {
            sb_printf(out, "%%%02X", (unsigned)c);
        }
    }
}

/* Decode %XX and '+' (form style) into out. Returns 1 on success. */
static int url_decode_into(SB *out, const char *s) {
    for (const char *p = s; *p != '\0'; p++) {
        if (*p == '%') {
            int hi = hexval((unsigned char)p[1]);
            int lo = hi >= 0 ? hexval((unsigned char)p[2]) : -1;
            if (hi < 0 || lo < 0) return 0;
            sb_putc(out, (char)((hi << 4) | lo));
            p += 2;
        } else if (*p == '+') {
            sb_putc(out, ' ');
        } else {
            sb_putc(out, *p);
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Key/value list + environments                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    char key[KV_KEY];
    char value[KV_VAL];
    int enabled;
} KV;

static void kv_set(KV *kv, const char *key, const char *value, int enabled) {
    cp_strlcpy(kv->key, key == NULL ? "" : key, sizeof kv->key);
    cp_strlcpy(kv->value, value == NULL ? "" : value, sizeof kv->value);
    kv->enabled = enabled;
}

static void kv_trim_copy(char *dst, size_t cap, const char *src, size_t len) {
    while (len > 0 && isspace((unsigned char)*src)) {
        src++;
        len--;
    }
    while (len > 0 && isspace((unsigned char)src[len - 1])) len--;
    if (len >= cap) len = cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static CPLUS_NULLABLE const char *kv_lookup(const KV *vars, int nvars, const char *name) {
    for (int i = 0; i < nvars; i++) {
        if (vars[i].enabled && strcmp(vars[i].key, name) == 0) return vars[i].value;
    }
    return NULL;
}

/* Replace every {{name}} with the environment variable's value. A missing
 * variable is an error rather than silently sending a broken URL. */
static int apply_vars(const char *in, const KV *vars, int nvars, SB *out, char *err, size_t errcap) {
    const char *p = in == NULL ? "" : in;
    while (*p != '\0') {
        if (p[0] == '{' && p[1] == '{') {
            const char *end = strstr(p + 2, "}}");
            if (end == NULL) {
                snprintf(err, errcap, "unterminated {{ variable");
                return 0;
            }
            char name[KV_KEY];
            kv_trim_copy(name, sizeof name, p + 2, (size_t)(end - (p + 2)));
            if (name[0] == '\0') {
                snprintf(err, errcap, "empty variable name");
                return 0;
            }
            const char *val = kv_lookup(vars, nvars, name);
            if (val == NULL) {
                snprintf(err, errcap, "undefined variable: %s", name);
                return 0;
            }
            sb_puts(out, val);
            p = end + 2;
        } else {
            sb_putc(out, *p);
            p++;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* URL parsing and query handling                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    char scheme[16];
    char host[256];
    int port;
    char path[URL_CAP];
    char query[URL_CAP];
    int valid;
    char error[160];
} Url;

static int url_parse(const char *in, Url *u) {
    memset(u, 0, sizeof *u);
    cp_strlcpy(u->path, "/", sizeof u->path);
    if (in == NULL) {
        cp_strlcpy(u->error, "empty URL", sizeof u->error);
        return 0;
    }
    while (isspace((unsigned char)*in)) in++;
    size_t len = strlen(in);
    while (len > 0 && isspace((unsigned char)in[len - 1])) len--;
    if (len == 0) {
        cp_strlcpy(u->error, "empty URL", sizeof u->error);
        return 0;
    }
    char buf[URL_CAP * 2];
    if (len >= sizeof buf) {
        cp_strlcpy(u->error, "URL too long", sizeof u->error);
        return 0;
    }
    memcpy(buf, in, len);
    buf[len] = '\0';

    char *rest = buf;
    char *sep = strstr(buf, "://");
    if (sep != NULL) {
        size_t sl = (size_t)(sep - buf);
        if (sl == 0 || sl >= sizeof u->scheme) {
            cp_strlcpy(u->error, "invalid scheme", sizeof u->error);
            return 0;
        }
        for (size_t i = 0; i < sl; i++) {
            char c = (char)tolower((unsigned char)buf[i]);
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.')) {
                cp_strlcpy(u->error, "invalid scheme", sizeof u->error);
                return 0;
            }
            u->scheme[i] = c;
        }
        u->scheme[sl] = '\0';
        rest = sep + 3;
    } else {
        cp_strlcpy(u->scheme, "http", sizeof u->scheme);
    }
    if (strcmp(u->scheme, "http") != 0 && strcmp(u->scheme, "https") != 0) {
        snprintf(u->error, sizeof u->error, "unsupported scheme: %s", u->scheme);
        return 0;
    }

    /* drop any userinfo@ prefix */
    char *at = strchr(rest, '@');
    char *slash_chk = strpbrk(rest, "/?#");
    if (at != NULL && (slash_chk == NULL || at < slash_chk)) rest = at + 1;

    char *p = rest;
    char *authority_end = p + strcspn(p, "/?#");
    char saved = *authority_end;
    *authority_end = '\0';

    char *host = p;
    CPLUS_NULLABLE char *port_str = NULL;
    if (p[0] == '[') {
        char *rb = strchr(p, ']');
        if (rb == NULL) {
            cp_strlcpy(u->error, "unterminated IPv6 host", sizeof u->error);
            return 0;
        }
        size_t hl = (size_t)(rb - (p + 1));
        if (hl >= sizeof u->host) {
            cp_strlcpy(u->error, "host too long", sizeof u->error);
            return 0;
        }
        memcpy(u->host, p + 1, hl);
        u->host[hl] = '\0';
        if (rb[1] == ':') port_str = rb + 2;
        else if (rb[1] != '\0') {
            cp_strlcpy(u->error, "invalid IPv6 host", sizeof u->error);
            return 0;
        }
    } else {
        char *colon = strrchr(p, ':');
        if (colon != NULL) {
            *colon = '\0';
            port_str = colon + 1;
        }
        if (p[0] == '\0') {
            cp_strlcpy(u->error, "missing host", sizeof u->error);
            return 0;
        }
        if (strlen(p) >= sizeof u->host) {
            cp_strlcpy(u->error, "host too long", sizeof u->error);
            return 0;
        }
        cp_strlcpy(u->host, p, sizeof u->host);
        /* lower-case the host for canonical output */
        for (size_t hi = 0; u->host[hi] != '\0'; hi++) u->host[hi] = (char)tolower((unsigned char)u->host[hi]);
    }
    if (port_str != NULL) {
        if (port_str[0] == '\0') {
            cp_strlcpy(u->error, "empty port", sizeof u->error);
            return 0;
        }
        long port = 0;
        for (char *q = port_str; *q != '\0'; q++) {
            if (!isdigit((unsigned char)*q)) {
                cp_strlcpy(u->error, "port is not a number", sizeof u->error);
                return 0;
            }
            port = port * 10 + (*q - '0');
            if (port > 65535) break;
        }
        if (port < 1 || port > 65535) {
            cp_strlcpy(u->error, "port out of range (1-65535)", sizeof u->error);
            return 0;
        }
        u->port = (int)port;
    }
    *authority_end = saved;
    p = authority_end;

    /* fragment is ignored (never sent to the server) */
    char *hash = strchr(p, '#');
    if (hash != NULL) *hash = '\0';
    char *qmark = strchr(p, '?');
    if (qmark != NULL) {
        *qmark = '\0';
        cp_strlcpy(u->query, qmark + 1, sizeof u->query);
    }
    if (*p == '\0') {
        cp_strlcpy(u->path, "/", sizeof u->path);
    } else if (p[0] == '/') {
        cp_strlcpy(u->path, p, sizeof u->path);
    } else {
        /* e.g. "http://host?x=1" leaves p at '\0'; anything else is malformed */
        cp_strlcpy(u->error, "invalid path", sizeof u->error);
        return 0;
    }
    /* reject raw spaces/control characters in the request target */
    for (const char *c = u->path; *c != '\0'; c++) {
        if ((unsigned char)*c <= 0x20 || (unsigned char)*c == 0x7F) {
            cp_strlcpy(u->error, "invalid character in URL path", sizeof u->error);
            return 0;
        }
    }
    u->valid = 1;
    return 1;
}

static int url_default_port(const Url *u) {
    if (strcmp(u->scheme, "https") == 0) return 443;
    return 80;
}

static void url_origin(const Url *u, SB *out) {
    sb_printf(out, "%s://%s", u->scheme, u->host);
    if (u->port != 0 && u->port != url_default_port(u)) sb_printf(out, ":%d", u->port);
}

static void url_port_explicit(const Url *u, char *buf, size_t cap) {
    if (u->port != 0) snprintf(buf, cap, "%d", u->port);
    else buf[0] = '\0';
}

static void decode_slice(SB *out, const char *a, const char *b) {
    for (const char *c = a; c < b; c++) {
        if (*c == '+') {
            sb_putc(out, ' ');
        } else if (*c == '%' && c + 2 < b && hexval((unsigned char)c[1]) >= 0 && hexval((unsigned char)c[2]) >= 0) {
            sb_putc(out, (char)((hexval((unsigned char)c[1]) << 4) | hexval((unsigned char)c[2])));
            c += 2;
        } else {
            sb_putc(out, *c);
        }
    }
}

/* Parse "a=1&b=2" into decoded KV entries. Malformed escapes are kept raw. */
static int parse_query_string(const char *qs, KV *out, int max, int start) {
    int n = start;
    if (qs == NULL || qs[0] == '\0') return n;
    const char *p = qs;
    while (*p != '\0' && n < max) {
        const char *amp = strchr(p, '&');
        const char *seg_end = amp != NULL ? amp : p + strlen(p);
        if (seg_end > p) {
            const char *eq = memchr(p, '=', (size_t)(seg_end - p));
            SB k, v;
            sb_init(&k);
            sb_init(&v);
            if (eq != NULL) {
                decode_slice(&k, p, eq);
                decode_slice(&v, eq + 1, seg_end);
            } else {
                decode_slice(&k, p, seg_end);
            }
            kv_set(&out[n], k.data ? k.data : "", v.data ? v.data : "", 1);
            n++;
            sb_free(&k);
            sb_free(&v);
        }
        if (amp == NULL) break;
        p = amp + 1;
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* Request model and resolution                                        */
/* ------------------------------------------------------------------ */

enum { BODY_NONE = 0, BODY_JSON, BODY_FORM, BODY_RAW };
enum { AUTH_NONE = 0, AUTH_BEARER, AUTH_BASIC, AUTH_APIKEY };

typedef struct {
    char name[128];
    char method[12];
    char url[URL_CAP];
    KV headers[MAX_KV];
    int nheaders;
    KV query[MAX_KV];
    int nquery;
    int body_mode;
    char body[BODY_CAP];
    int auth_mode;
    char auth_token[1024];
    char auth_user[128];
    char auth_pass[128];
    char auth_key[128];
    char auth_value[1024];
    int auth_in_query;
    int insecure;
    int timeout_s;
} Request;

typedef struct {
    char method[12];
    char url[URL_CAP * 2];
    char headers[MAX_KV * 2][1200];
    int nheaders;
    char body[BODY_CAP * 2];
    int has_body;
    int insecure;
    int timeout_s;
    char content_type[128];
} ResolvedReq;

static const char *body_mode_name(int m) {
    switch (m) {
        case BODY_JSON: return "json";
        case BODY_FORM: return "form";
        case BODY_RAW: return "raw";
        default: return "none";
    }
}

static int body_mode_from_name(const char *s) {
    if (s == NULL) return BODY_NONE;
    if (strcasecmp(s, "json") == 0) return BODY_JSON;
    if (strcasecmp(s, "form") == 0) return BODY_FORM;
    if (strcasecmp(s, "raw") == 0) return BODY_RAW;
    if (strcasecmp(s, "none") == 0) return BODY_NONE;
    return -1;
}

static const char *auth_mode_name(int m) {
    switch (m) {
        case AUTH_BEARER: return "bearer";
        case AUTH_BASIC: return "basic";
        case AUTH_APIKEY: return "apikey";
        default: return "none";
    }
}

static int auth_mode_from_name(const char *s) {
    if (s == NULL) return AUTH_NONE;
    if (strcasecmp(s, "none") == 0) return AUTH_NONE;
    if (strcasecmp(s, "bearer") == 0) return AUTH_BEARER;
    if (strcasecmp(s, "basic") == 0) return AUTH_BASIC;
    if (strcasecmp(s, "apikey") == 0) return AUTH_APIKEY;
    return -1;
}

static int method_valid(const char *m) {
    static const char *ok[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS", NULL};
    for (int i = 0; ok[i] != NULL; i++) if (strcmp(m, ok[i]) == 0) return 1;
    return 0;
}

static void normalize_method(char *dst, size_t cap, const char *src) {
    size_t n = 0;
    while (src != NULL && src[n] != '\0' && n + 1 < cap) {
        dst[n] = (char)toupper((unsigned char)src[n]);
        n++;
    }
    dst[n] = '\0';
}

static void request_init(Request *r) {
    memset(r, 0, sizeof *r);
    cp_strlcpy(r->method, "GET", sizeof r->method);
    r->timeout_s = 30;
}

static void resolved_add_header(ResolvedReq *rr, const char *name, const char *value) {
    if (rr->nheaders >= MAX_KV * 2) return;
    snprintf(rr->headers[rr->nheaders], sizeof rr->headers[0], "%s: %s", name, value);
    rr->nheaders++;
}

static int resolved_has_line(const ResolvedReq *rr, const char *line) {
    for (int i = 0; i < rr->nheaders; i++) {
        if (strcmp(rr->headers[i], line) == 0) return 1;
    }
    return 0;
}

static int resolved_has_header(const ResolvedReq *rr, const char *name) {
    size_t nl = strlen(name);
    for (int i = 0; i < rr->nheaders; i++) {
        if (strncasecmp(rr->headers[i], name, nl) == 0 && rr->headers[i][nl] == ':') return 1;
    }
    return 0;
}

/* Resolve a request against an environment: substitute {{vars}}, fold query
 * parameters into the URL, add auth + content-type headers. On any error
 * (bad URL, undefined variable, bad method) returns 0 with a message. */
static int request_resolve(const Request *req, const KV *vars, int nvars, ResolvedReq *out, char *err, size_t errcap) {
    memset(out, 0, sizeof *out);
    normalize_method(out->method, sizeof out->method, req->method);
    if (!method_valid(out->method)) {
        snprintf(err, errcap, "unsupported HTTP method: %s", out->method);
        return 0;
    }
    out->insecure = req->insecure;
    out->timeout_s = req->timeout_s > 0 ? req->timeout_s : 30;

    SB url_sb;
    sb_init(&url_sb);
    if (!apply_vars(req->url, vars, nvars, &url_sb, err, errcap)) {
        sb_free(&url_sb);
        return 0;
    }
    Url u;
    if (!url_parse(url_sb.data ? url_sb.data : "", &u)) {
        snprintf(err, errcap, "invalid URL: %s", u.error);
        sb_free(&url_sb);
        return 0;
    }
    sb_free(&url_sb);

    KV qs[MAX_KV * 2];
    int nqs = parse_query_string(u.query, qs, MAX_KV * 2, 0);

    for (int i = 0; i < req->nquery && nqs < MAX_KV * 2; i++) {
        if (!req->query[i].enabled || req->query[i].key[0] == '\0') continue;
        SB val;
        sb_init(&val);
        if (!apply_vars(req->query[i].value, vars, nvars, &val, err, errcap)) {
            sb_free(&val);
            return 0;
        }
        kv_set(&qs[nqs], req->query[i].key, val.data ? val.data : "", 1);
        nqs++;
        sb_free(&val);
    }

    /* auth helpers */
    SB auth_val;
    sb_init(&auth_val);
    int auth_ok = 1;
    if (req->auth_mode == AUTH_BEARER) {
        SB tok;
        sb_init(&tok);
        if (!apply_vars(req->auth_token, vars, nvars, &tok, err, errcap)) {
            sb_free(&tok);
            sb_free(&auth_val);
            return 0;
        }
        char hdr[1200];
        snprintf(hdr, sizeof hdr, "Bearer %s", tok.data ? tok.data : "");
        resolved_add_header(out, "Authorization", hdr);
        sb_free(&tok);
    } else if (req->auth_mode == AUTH_BASIC) {
        SB up;
        sb_init(&up);
        sb_puts(&up, req->auth_user);
        sb_putc(&up, ':');
        sb_puts(&up, req->auth_pass);
        base64_encode((const unsigned char *)(up.data ? up.data : ""), up.len, &auth_val);
        char hdr[1200];
        snprintf(hdr, sizeof hdr, "Basic %s", auth_val.data ? auth_val.data : "");
        resolved_add_header(out, "Authorization", hdr);
        sb_free(&up);
    } else if (req->auth_mode == AUTH_APIKEY) {
        SB kval, vval;
        sb_init(&kval);
        sb_init(&vval);
        if (!apply_vars(req->auth_key, vars, nvars, &kval, err, errcap) ||
            !apply_vars(req->auth_value, vars, nvars, &vval, err, errcap)) {
            sb_free(&kval);
            sb_free(&vval);
            sb_free(&auth_val);
            return 0;
        }
        if (req->auth_in_query) {
            if (nqs < MAX_KV * 2) {
                kv_set(&qs[nqs], kval.data ? kval.data : "", vval.data ? vval.data : "", 1);
                nqs++;
            }
        } else if (kval.data != NULL && kval.data[0] != '\0') {
            resolved_add_header(out, kval.data, vval.data ? vval.data : "");
        }
        sb_free(&kval);
        sb_free(&vval);
    }
    sb_free(&auth_val);
    (void)auth_ok;

    /* rebuild the URL with the merged, encoded query */
    SB final;
    sb_init(&final);
    url_origin(&u, &final);
    sb_puts(&final, u.path[0] ? u.path : "/");
    if (nqs > 0) {
        sb_putc(&final, '?');
        for (int i = 0; i < nqs; i++) {
            if (i > 0) sb_putc(&final, '&');
            url_encode_into(&final, qs[i].key);
            sb_putc(&final, '=');
            url_encode_into(&final, qs[i].value);
        }
    }
    if (final.data == NULL || strlen(final.data) >= sizeof out->url) {
        snprintf(err, errcap, "URL too long");
        sb_free(&final);
        return 0;
    }
    cp_strlcpy(out->url, final.data, sizeof out->url);
    sb_free(&final);

    /* user headers */
    for (int i = 0; i < req->nheaders; i++) {
        if (!req->headers[i].enabled || req->headers[i].key[0] == '\0') continue;
        SB val;
        sb_init(&val);
        if (!apply_vars(req->headers[i].value, vars, nvars, &val, err, errcap)) {
            sb_free(&val);
            return 0;
        }
        resolved_add_header(out, req->headers[i].key, val.data ? val.data : "");
        sb_free(&val);
    }

    /* body */
    out->has_body = req->body_mode != BODY_NONE;
    if (out->has_body) {
        SB body;
        sb_init(&body);
        if (!apply_vars(req->body, vars, nvars, &body, err, errcap)) {
            sb_free(&body);
            return 0;
        }
        if (body.len >= sizeof out->body) {
            snprintf(err, errcap, "request body too large (max %d bytes)", (int)sizeof out->body - 1);
            sb_free(&body);
            return 0;
        }
        cp_strlcpy(out->body, body.data ? body.data : "", sizeof out->body);
        sb_free(&body);
        if (req->body_mode == BODY_JSON) cp_strlcpy(out->content_type, "application/json", sizeof out->content_type);
        else if (req->body_mode == BODY_FORM) cp_strlcpy(out->content_type, "application/x-www-form-urlencoded", sizeof out->content_type);
        else cp_strlcpy(out->content_type, "text/plain", sizeof out->content_type);
        if (!resolved_has_header(out, "Content-Type")) resolved_add_header(out, "Content-Type", out->content_type);
    }
    if (!resolved_has_header(out, "Accept")) resolved_add_header(out, "Accept", "*/*");
    return 1;
}

/* Shell-quote a string for a curl command line. */
static void curl_quote(SB *out, const char *s) {
    sb_putc(out, '\'');
    for (const char *p = s == NULL ? "" : s; *p != '\0'; p++) {
        if (*p == '\'') sb_puts(out, "'\\''");
        else sb_putc(out, *p);
    }
    sb_putc(out, '\'');
}

static void curl_snippet(const ResolvedReq *rr, SB *out) {
    sb_printf(out, "curl -X %s ", rr->method);
    curl_quote(out, rr->url);
    for (int i = 0; i < rr->nheaders; i++) {
        sb_puts(out, " \\\n  -H ");
        curl_quote(out, rr->headers[i]);
    }
    if (rr->has_body && rr->body[0] != '\0') {
        sb_puts(out, " \\\n  --data ");
        curl_quote(out, rr->body);
    }
    if (rr->insecure) sb_puts(out, " \\\n  --insecure");
    sb_printf(out, " \\\n  --max-time %d", rr->timeout_s > 0 ? rr->timeout_s : 30);
}

/* ------------------------------------------------------------------ */
/* HTTP transport (libcurl)                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    int ok;
    long status;
    char reason[64];
    char headers[16384];
    size_t headers_len;
    char *body;
    size_t body_len;
    char content_type[160];
    double total_ms;
    size_t sent;
    size_t recv;
    int redirects;
    char effective_url[URL_CAP * 2];
    char error[256];
} Response;

static size_t curl_body_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    size_t n = size * nmemb;
    sb_putn((SB *)ud, ptr, n);
    return n;
}

static size_t curl_header_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    size_t n = size * nmemb;
    sb_putn((SB *)ud, ptr, n);
    return n;
}

static void response_init(Response *r) {
    memset(r, 0, sizeof *r);
}

static void response_free(Response *r) {
    free(r->body);
    r->body = NULL;
    r->body_len = 0;
}

static int http_execute(const ResolvedReq *rr, Response *res) {
    response_init(res);
    CURL *curl = curl_easy_init();
    if (curl == NULL) {
        cp_strlcpy(res->error, "curl_easy_init failed", sizeof res->error);
        return 0;
    }
    SB body, hdrs;
    sb_init(&body);
    sb_init(&hdrs);

    typedef struct curl_slist CurlList;
    CPLUS_NULLABLE CurlList *slist = NULL;
    for (int i = 0; i < rr->nheaders; i++) slist = curl_slist_append(slist, rr->headers[i]);

    curl_easy_setopt(curl, CURLOPT_URL, rr->url);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, rr->method);
    if (strcmp(rr->method, "HEAD") == 0) curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    if (rr->has_body) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, rr->body);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)strlen(rr->body));
    }
    if (slist != NULL) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, slist);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_body_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curl_header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hdrs);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)(rr->timeout_s > 0 ? rr->timeout_s : 30));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, (long)(rr->timeout_s > 0 ? rr->timeout_s : 30));
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "cpostman/" CPOSTMAN_VERSION);
    if (rr->insecure) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    }

    CURLcode rc = curl_easy_perform(curl);
    res->ok = rc == CURLE_OK;
    if (!res->ok) cp_strlcpy(res->error, curl_easy_strerror(rc), sizeof res->error);

    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    res->status = code;
    curl_off_t tt = 0;
    curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME_T, &tt);
    res->total_ms = (double)tt / 1000.0;
    long redirs = 0;
    curl_easy_getinfo(curl, CURLINFO_REDIRECT_COUNT, &redirs);
    res->redirects = (int)redirs;
    curl_off_t sz = 0;
    curl_easy_getinfo(curl, CURLINFO_SIZE_UPLOAD_T, &sz);
    res->sent = (size_t)sz;
    curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &sz);
    res->recv = (size_t)sz;
    CPLUS_NULLABLE char *eff = NULL;
    curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &eff);
    if (eff != NULL) cp_strlcpy(res->effective_url, eff, sizeof res->effective_url);
    CPLUS_NULLABLE char *ct = NULL;
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct);
    if (ct != NULL) cp_strlcpy(res->content_type, ct, sizeof res->content_type);

    if (hdrs.data != NULL) {
        cp_strlcpy(res->headers, hdrs.data, sizeof res->headers);
        res->headers_len = strlen(res->headers);
        /* last status line wins (redirects/proxy CONNECT emit several) */
        const char *p = res->headers;
        res->reason[0] = '\0';
        while (p != NULL && *p != '\0') {
            const char *eol = strchr(p, '\n');
            if (strncasecmp(p, "HTTP/", 5) == 0) {
                char line[256];
                size_t ll = eol != NULL ? (size_t)(eol - p) : strlen(p);
                if (ll >= sizeof line) ll = sizeof line - 1;
                memcpy(line, p, ll);
                line[ll] = '\0';
                char *sp = strchr(line, ' ');
                if (sp != NULL) {
                    while (*sp == ' ') sp++;
                    while (*sp >= '0' && *sp <= '9') sp++;
                    while (*sp == ' ') sp++;
                    cp_strlcpy(res->reason, sp, sizeof res->reason);
                    size_t rl = strlen(res->reason);
                    while (rl > 0 && (res->reason[rl - 1] == '\r' || res->reason[rl - 1] == '\n' || res->reason[rl - 1] == ' ')) res->reason[--rl] = '\0';
                }
                long scode = 0;
                if (sscanf(line, "HTTP/%*s %ld", &scode) == 1) res->status = scode;
            }
            p = eol != NULL ? eol + 1 : NULL;
        }
        /* content-type fallback from the header block */
        if (res->content_type[0] == '\0') {
            CPLUS_NULLABLE const char *ctp = NULL;
            const char *q = res->headers;
            while (q != NULL && *q != '\0') {
                const char *eol = strchr(q, '\n');
                if (strncasecmp(q, "content-type:", 13) == 0) ctp = q + 13;
                q = eol != NULL ? eol + 1 : NULL;
            }
            if (ctp != NULL) {
                const char *eol = strpbrk(ctp, "\r\n");
                size_t ll = eol != NULL ? (size_t)(eol - ctp) : strlen(ctp);
                while (ll > 0 && *ctp == ' ') {
                    ctp++;
                    ll--;
                }
                if (ll >= sizeof res->content_type) ll = sizeof res->content_type - 1;
                memcpy(res->content_type, ctp, ll);
                res->content_type[ll] = '\0';
            }
        }
    }
    res->body = body.data;
    res->body_len = body.len;
    body.data = NULL;
    sb_free(&body);
    sb_free(&hdrs);
    if (slist != NULL) curl_slist_free_all(slist);
    curl_easy_cleanup(curl);
    return res->ok ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* Workspace: collections, environments, history in one JSON file      */
/* ------------------------------------------------------------------ */

static void ws_path_default(char *buf, size_t cap, const char *explicit_path) {
    if (explicit_path != NULL && explicit_path[0] != '\0') {
        cp_strlcpy(buf, explicit_path, cap);
        return;
    }
    const char *envp = getenv("CPOSTMAN_WORKSPACE");
    if (envp != NULL && envp[0] != '\0') {
        cp_strlcpy(buf, envp, cap);
        return;
    }
    const char *home = getenv("HOME");
    snprintf(buf, cap, "%s/.cpostman/workspace.json", home != NULL ? home : ".");
}

static void ws_ensure_parent(const char *path) {
    char dir[1024];
    cp_strlcpy(dir, path, sizeof dir);
    char *slash = strrchr(dir, '/');
    if (slash == NULL) return;
    *slash = '\0';
    for (char *p = dir + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(dir, 0755);
            *p = '/';
        }
    }
    mkdir(dir, 0755);
}

static JVal *ws_kv_array(const KV *kv, int n) {
    JVal *a = jv_arr_new();
    for (int i = 0; i < n; i++) {
        JVal *o = jv_obj_new();
        jv_obj_set(o, "key", jv_str_new(kv[i].key));
        jv_obj_set(o, "value", jv_str_new(kv[i].value));
        jv_obj_set(o, "enabled", jv_bool_new(kv[i].enabled));
        jv_arr_push(a, o);
    }
    return a;
}

static void ws_kv_array_read(const JVal *arr, KV *out, int *n, int max) {
    *n = 0;
    if (arr == NULL || arr->type != J_ARR) return;
    for (int i = 0; i < arr->nitems && *n < max; i++) {
        JVal *o = arr->items[i];
        if (o == NULL || o->type != J_OBJ) continue;
        kv_set(&out[*n], jv_get_str(o, "key", ""), jv_get_str(o, "value", ""), jv_get_bool(o, "enabled", 1));
        (*n)++;
    }
}

static JVal *request_to_json(const Request *r) {
    JVal *o = jv_obj_new();
    jv_obj_set(o, "name", jv_str_new(r->name));
    jv_obj_set(o, "method", jv_str_new(r->method));
    jv_obj_set(o, "url", jv_str_new(r->url));
    jv_obj_set(o, "headers", ws_kv_array(r->headers, r->nheaders));
    jv_obj_set(o, "query", ws_kv_array(r->query, r->nquery));
    jv_obj_set(o, "bodyMode", jv_str_new(body_mode_name(r->body_mode)));
    jv_obj_set(o, "body", jv_str_new(r->body));
    JVal *auth = jv_obj_new();
    jv_obj_set(auth, "type", jv_str_new(auth_mode_name(r->auth_mode)));
    if (r->auth_mode == AUTH_BEARER) jv_obj_set(auth, "token", jv_str_new(r->auth_token));
    if (r->auth_mode == AUTH_BASIC) {
        jv_obj_set(auth, "user", jv_str_new(r->auth_user));
        jv_obj_set(auth, "pass", jv_str_new(r->auth_pass));
    }
    if (r->auth_mode == AUTH_APIKEY) {
        jv_obj_set(auth, "key", jv_str_new(r->auth_key));
        jv_obj_set(auth, "value", jv_str_new(r->auth_value));
        jv_obj_set(auth, "in", jv_str_new(r->auth_in_query ? "query" : "header"));
    }
    jv_obj_set(o, "auth", auth);
    jv_obj_set(o, "insecure", jv_bool_new(r->insecure));
    jv_obj_set(o, "timeout", jv_num_new(r->timeout_s > 0 ? r->timeout_s : 30));
    return o;
}

static void request_from_json(const JVal *o, Request *r) {
    request_init(r);
    if (o == NULL || o->type != J_OBJ) return;
    cp_strlcpy(r->name, jv_get_str(o, "name", ""), sizeof r->name);
    const char *m = jv_get_str(o, "method", "GET");
    normalize_method(r->method, sizeof r->method, m);
    if (!method_valid(r->method)) cp_strlcpy(r->method, "GET", sizeof r->method);
    cp_strlcpy(r->url, jv_get_str(o, "url", ""), sizeof r->url);
    ws_kv_array_read(jv_obj_get(o, "headers"), r->headers, &r->nheaders, MAX_KV);
    ws_kv_array_read(jv_obj_get(o, "query"), r->query, &r->nquery, MAX_KV);
    int bm = body_mode_from_name(jv_get_str(o, "bodyMode", "none"));
    r->body_mode = bm >= 0 ? bm : BODY_NONE;
    cp_strlcpy(r->body, jv_get_str(o, "body", ""), sizeof r->body);
    const JVal *auth = jv_obj_get(o, "auth");
    int am = auth_mode_from_name(auth != NULL ? jv_get_str(auth, "type", "none") : "none");
    r->auth_mode = am >= 0 ? am : AUTH_NONE;
    cp_strlcpy(r->auth_token, jv_get_str(auth, "token", ""), sizeof r->auth_token);
    cp_strlcpy(r->auth_user, jv_get_str(auth, "user", ""), sizeof r->auth_user);
    cp_strlcpy(r->auth_pass, jv_get_str(auth, "pass", ""), sizeof r->auth_pass);
    cp_strlcpy(r->auth_key, jv_get_str(auth, "key", ""), sizeof r->auth_key);
    cp_strlcpy(r->auth_value, jv_get_str(auth, "value", ""), sizeof r->auth_value);
    r->auth_in_query = strcmp(jv_get_str(auth, "in", "header"), "query") == 0;
    r->insecure = jv_get_bool(o, "insecure", 0);
    r->timeout_s = jv_get_int(o, "timeout", 30);
    if (r->timeout_s <= 0) r->timeout_s = 30;
}

static JVal *env_to_json(const char *name, const KV *vars, int nvars, int active) {
    JVal *e = jv_obj_new();
    jv_obj_set(e, "name", jv_str_new(name));
    jv_obj_set(e, "active", jv_bool_new(active));
    jv_obj_set(e, "vars", ws_kv_array(vars, nvars));
    return e;
}

static JVal *ws_default(void) {
    JVal *root = jv_obj_new();
    jv_obj_set(root, "version", jv_num_new(1));

    JVal *cols = jv_arr_new();
    JVal *col = jv_obj_new();
    jv_obj_set(col, "name", jv_str_new("Sample API"));
    JVal *reqs = jv_arr_new();

    Request r;
    request_init(&r);
    cp_strlcpy(r.name, "List users", sizeof r.name);
    cp_strlcpy(r.url, "{{baseUrl}}/users", sizeof r.url);
    kv_set(&r.headers[0], "Accept", "application/json", 1);
    r.nheaders = 1;
    jv_arr_push(reqs, request_to_json(&r));

    request_init(&r);
    cp_strlcpy(r.name, "Create user", sizeof r.name);
    cp_strlcpy(r.method, "POST", sizeof r.method);
    cp_strlcpy(r.url, "{{baseUrl}}/users", sizeof r.url);
    r.body_mode = BODY_JSON;
    cp_strlcpy(r.body, "{\n  \"name\": \"Ada Lovelace\",\n  \"role\": \"engineer\"\n}", sizeof r.body);
    r.auth_mode = AUTH_BEARER;
    cp_strlcpy(r.auth_token, "{{token}}", sizeof r.auth_token);
    jv_arr_push(reqs, request_to_json(&r));

    request_init(&r);
    cp_strlcpy(r.name, "Health check", sizeof r.name);
    cp_strlcpy(r.url, "{{baseUrl}}/health", sizeof r.url);
    jv_arr_push(reqs, request_to_json(&r));

    jv_obj_set(col, "requests", reqs);
    jv_arr_push(cols, col);
    jv_obj_set(root, "collections", cols);

    JVal *envs = jv_arr_new();
    KV ev[2];
    kv_set(&ev[0], "baseUrl", "http://127.0.0.1:8080", 1);
    kv_set(&ev[1], "token", "demo-token", 1);
    jv_arr_push(envs, env_to_json("local", ev, 2, 1));
    kv_set(&ev[0], "baseUrl", "https://httpbin.org", 1);
    kv_set(&ev[1], "token", "demo-token", 1);
    jv_arr_push(envs, env_to_json("httpbin", ev, 2, 0));
    jv_obj_set(root, "environments", envs);
    jv_obj_set(root, "history", jv_arr_new());
    return root;
}

static CPLUS_NULLABLE char *read_file_all(const char *path, size_t *out_len, char *err, size_t errcap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        snprintf(err, errcap, "cannot open %s (errno %d)", path, (int)errno);
        return NULL;
    }
    off_t sz = lseek(fd, 0, SEEK_END);
    if (sz < 0 || sz > 32 * 1024 * 1024) {
        close(fd);
        snprintf(err, errcap, "workspace file is invalid or too large");
        return NULL;
    }
    if (lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        snprintf(err, errcap, "cannot read %s (errno %d)", path, (int)errno);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (buf == NULL) {
        close(fd);
        snprintf(err, errcap, "out of memory");
        return NULL;
    }
    size_t got = 0;
    while (got < (size_t)sz) {
        ssize_t n = read(fd, buf + got, (size_t)sz - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    buf[got] = '\0';
    *out_len = got;
    return buf;
}

static CPLUS_NULLABLE JVal *ws_load(const char *path, int create_default, CPLUS_NULLABLE int *created, char *err, size_t errcap) {
    if (created != NULL) *created = 0;
    if (access(path, F_OK) != 0) {
        if (!create_default) {
            snprintf(err, errcap, "cannot open workspace: %s", path);
            return NULL;
        }
        JVal *root = ws_default();
        if (created != NULL) *created = 1;
        return root;
    }
    size_t len = 0;
    char rerr[256];
    CPLUS_NULLABLE char *buf = read_file_all(path, &len, rerr, sizeof rerr);
    if (buf == NULL) {
        snprintf(err, errcap, "%s", rerr);
        return NULL;
    }
    char jerr[128];
    CPLUS_NULLABLE JVal *root = json_parse(buf, jerr, sizeof jerr);
    free(buf);
    if (root == NULL || root->type != J_OBJ) {
        snprintf(err, errcap, "workspace %s is not valid JSON (%s)", path, root == NULL ? jerr : "root must be an object");
        jv_free(root);
        return NULL;
    }
    if (jv_obj_get(root, "collections") == NULL) jv_obj_set(root, "collections", jv_arr_new());
    if (jv_obj_get(root, "environments") == NULL) jv_obj_set(root, "environments", jv_arr_new());
    if (jv_obj_get(root, "history") == NULL) jv_obj_set(root, "history", jv_arr_new());
    return root;
}

static int ws_save(const char *path, JVal *root, char *err, size_t errcap) {
    ws_ensure_parent(path);
    char *text = json_to_text(root, 1);
    if (text == NULL) {
        cp_strlcpy(err, "out of memory", errcap);
        return 0;
    }
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid());
    FILE *f = fopen(tmp, "wb");
    if (f == NULL) {
        snprintf(err, errcap, "cannot write %s (errno %d)", path, (int)errno);
        free(text);
        return 0;
    }
    size_t tl = strlen(text);
    size_t wr = fwrite(text, 1, tl, f);
    int bad = wr != tl;
    if (fputc('\n', f) == EOF) bad = 1;
    if (fclose(f) != 0) bad = 1;
    free(text);
    if (bad || rename(tmp, path) != 0) {
        remove(tmp);
        snprintf(err, errcap, "cannot write %s (errno %d)", path, (int)errno);
        return 0;
    }
    return 1;
}

/* Pick the environment to use: an explicit name (error if absent), else the
 * active one, else the first. Copies the variables into vars. */
static int ws_pick_env(const JVal *root, const char *want, KV *vars, int *nvars, CPLUS_NULLABLE char *name_out, size_t namecap, char *err, size_t errcap) {
    *nvars = 0;
    if (name_out != NULL && namecap > 0) name_out[0] = '\0';
    const JVal *envs = jv_obj_get(root, "environments");
    if (envs == NULL || envs->type != J_ARR || envs->nitems == 0) {
        if (want != NULL && want[0] != '\0') {
            snprintf(err, errcap, "unknown environment: %s", want);
            return 0;
        }
        return 1;
    }
    CPLUS_NULLABLE const JVal *chosen = NULL;
    if (want != NULL && want[0] != '\0') {
        for (int i = 0; i < envs->nitems; i++) {
            if (strcmp(jv_get_str(envs->items[i], "name", ""), want) == 0) {
                chosen = envs->items[i];
                break;
            }
        }
        if (chosen == NULL) {
            snprintf(err, errcap, "unknown environment: %s", want);
            return 0;
        }
    } else {
        for (int i = 0; i < envs->nitems; i++) {
            if (jv_get_bool(envs->items[i], "active", 0)) {
                chosen = envs->items[i];
                break;
            }
        }
        if (chosen == NULL) chosen = envs->items[0];
    }
    const char *nm = jv_get_str(chosen, "name", "");
    if (name_out != NULL && namecap > 0) cp_strlcpy(name_out, nm, namecap);
    ws_kv_array_read(jv_obj_get(chosen, "vars"), vars, nvars, MAX_KV);
    return 1;
}

static void ws_push_history(JVal *root, const Request *req, CPLUS_NULLABLE const ResolvedReq *rr, const Response *res) {
    JVal *hist = jv_obj_get(root, "history");
    if (hist == NULL || hist->type != J_ARR) {
        hist = jv_arr_new();
        jv_obj_set(root, "history", hist);
    }
    JVal *h = jv_obj_new();
    jv_obj_set(h, "ts", jv_num_new((double)time(NULL)));
    jv_obj_set(h, "method", jv_str_new(rr != NULL ? rr->method : req->method));
    jv_obj_set(h, "url", jv_str_new(rr != NULL ? rr->url : req->url));
    jv_obj_set(h, "status", jv_num_new((double)res->status));
    jv_obj_set(h, "ok", jv_bool_new(res->ok));
    jv_obj_set(h, "ms", jv_num_new(res->total_ms));
    jv_obj_set(h, "size", jv_num_new((double)res->body_len));
    /* prepend the new entry, keeping at most HIST_CAP items */
    if (hist->nitems >= HIST_CAP) {
        jv_free(hist->items[hist->nitems - 1]);
        hist->nitems--;
    }
    if (hist->nitems + 1 > hist->cap) {
        int nc = hist->cap ? hist->cap * 2 : 4;
        JVal **ni = (JVal **)realloc(hist->items, sizeof(JVal *) * (size_t)nc);
        if (ni == NULL) {
            jv_free(h);
            return;
        }
        hist->items = ni;
        hist->cap = nc;
    }
    for (int i = hist->nitems; i > 0; i--) hist->items[i] = hist->items[i - 1];
    hist->items[0] = h;
    hist->nitems++;
}

/* ------------------------------------------------------------------ */
/* Headless CLI                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
    char method[12];
    char url[URL_CAP];
    KV headers[MAX_KV];
    int nheaders;
    KV query[MAX_KV];
    int nquery;
    char body[BODY_CAP];
    int has_body_flag;
    int body_mode;
    int auth_mode;
    char auth_token[1024];
    char auth_user[128];
    char auth_pass[128];
    char auth_key[128];
    char auth_value[1024];
    int auth_in_query;
    int insecure;
    int timeout_s;
    char env[128];
    char workspace[768];
    int raw;
    int as_json;
    int no_history;
} CliOpts;

static CliOpts g_opt;

static void cli_opts_reset(void) {
    memset(&g_opt, 0, sizeof g_opt);
    cp_strlcpy(g_opt.method, "GET", sizeof g_opt.method);
    g_opt.body_mode = -1;
    g_opt.timeout_s = 30;
}

static int parse_auth_spec(const char *spec, CliOpts *o, char *err, size_t errcap) {
    if (spec == NULL) return 0;
    if (strncasecmp(spec, "bearer:", 7) == 0) {
        o->auth_mode = AUTH_BEARER;
        cp_strlcpy(o->auth_token, spec + 7, sizeof o->auth_token);
        return 1;
    }
    if (strncasecmp(spec, "basic:", 6) == 0) {
        const char *rest = spec + 6;
        const char *colon = strchr(rest, ':');
        if (colon == NULL) {
            snprintf(err, errcap, "basic auth expects basic:USER:PASS");
            return 0;
        }
        o->auth_mode = AUTH_BASIC;
        size_t ul = (size_t)(colon - rest);
        if (ul >= sizeof o->auth_user) ul = sizeof o->auth_user - 1;
        memcpy(o->auth_user, rest, ul);
        o->auth_user[ul] = '\0';
        cp_strlcpy(o->auth_pass, colon + 1, sizeof o->auth_pass);
        return 1;
    }
    if (strncasecmp(spec, "apikey-query:", 13) == 0 || strncasecmp(spec, "apikey:", 7) == 0) {
        int inq = strncasecmp(spec, "apikey-query:", 13) == 0;
        const char *rest = spec + (inq ? 13 : 7);
        const char *colon = strchr(rest, ':');
        if (colon == NULL) {
            snprintf(err, errcap, "api key auth expects apikey:NAME:VALUE");
            return 0;
        }
        o->auth_mode = AUTH_APIKEY;
        o->auth_in_query = inq;
        size_t kl = (size_t)(colon - rest);
        if (kl >= sizeof o->auth_key) kl = sizeof o->auth_key - 1;
        memcpy(o->auth_key, rest, kl);
        o->auth_key[kl] = '\0';
        cp_strlcpy(o->auth_value, colon + 1, sizeof o->auth_value);
        return 1;
    }
    if (strcasecmp(spec, "none") == 0) {
        o->auth_mode = AUTH_NONE;
        return 1;
    }
    snprintf(err, errcap, "unknown auth spec: %s", spec);
    return 0;
}

static int split_header_arg(const char *arg, KV *out) {
    const char *colon = strchr(arg, ':');
    if (colon == NULL || colon == arg) return 0;
    char key[KV_KEY], val[KV_VAL];
    kv_trim_copy(key, sizeof key, arg, (size_t)(colon - arg));
    kv_trim_copy(val, sizeof val, colon + 1, strlen(colon + 1));
    if (key[0] == '\0') return 0;
    kv_set(out, key, val, 1);
    return 1;
}

static int split_query_arg(const char *arg, KV *out) {
    const char *eq = strchr(arg, '=');
    if (eq == NULL || eq == arg) return 0;
    char key[KV_KEY], val[KV_VAL];
    kv_trim_copy(key, sizeof key, arg, (size_t)(eq - arg));
    cp_strlcpy(val, eq + 1, sizeof val);
    if (key[0] == '\0') return 0;
    kv_set(out, key, val, 1);
    return 1;
}

/* Returns 1 to continue, 0 on parse error, 2 when --help was printed. */
static int parse_request_args(int argc, char **argv, int start, CliOpts *o, int want_url, char *err, size_t errcap) {
    int have_url = 0;
    for (int i = start; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            return 2;
        } else if (strcmp(a, "-X") == 0 || strcmp(a, "--method") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, errcap, "%s needs a value", a);
                return 0;
            }
            normalize_method(o->method, sizeof o->method, argv[++i]);
            if (!method_valid(o->method)) {
                snprintf(err, errcap, "unsupported HTTP method: %s", o->method);
                return 0;
            }
        } else if (strcmp(a, "-H") == 0 || strcmp(a, "--header") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, errcap, "%s needs a value", a);
                return 0;
            }
            if (o->nheaders >= MAX_KV || !split_header_arg(argv[++i], &o->headers[o->nheaders])) {
                snprintf(err, errcap, "invalid header (expected 'Name: value'): %s", argv[i]);
                return 0;
            }
            o->nheaders++;
        } else if (strcmp(a, "-q") == 0 || strcmp(a, "--query") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, errcap, "%s needs a value", a);
                return 0;
            }
            if (o->nquery >= MAX_KV || !split_query_arg(argv[++i], &o->query[o->nquery])) {
                snprintf(err, errcap, "invalid query (expected 'key=value'): %s", argv[i]);
                return 0;
            }
            o->nquery++;
        } else if (strcmp(a, "-d") == 0 || strcmp(a, "--data") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, errcap, "%s needs a value", a);
                return 0;
            }
            cp_strlcpy(o->body, argv[++i], sizeof o->body);
            o->has_body_flag = 1;
        } else if (strcmp(a, "--body-mode") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, errcap, "--body-mode needs a value");
                return 0;
            }
            int bm = body_mode_from_name(argv[++i]);
            if (bm < 0) {
                snprintf(err, errcap, "unknown body mode: %s (use json, form, raw or none)", argv[i]);
                return 0;
            }
            o->body_mode = bm;
        } else if (strcmp(a, "--auth") == 0) {
            if (i + 1 >= argc || !parse_auth_spec(argv[++i], o, err, errcap)) {
                if (i + 1 >= argc) snprintf(err, errcap, "--auth needs a value");
                return 0;
            }
        } else if (strcmp(a, "-k") == 0 || strcmp(a, "--insecure") == 0) {
            o->insecure = 1;
        } else if (strcmp(a, "--timeout") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, errcap, "--timeout needs a value");
                return 0;
            }
            long t = strtol(argv[++i], NULL, 10);
            if (t < 1 || t > 600) {
                snprintf(err, errcap, "timeout must be between 1 and 600 seconds");
                return 0;
            }
            o->timeout_s = (int)t;
        } else if (strcmp(a, "--env") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, errcap, "--env needs a value");
                return 0;
            }
            cp_strlcpy(o->env, argv[++i], sizeof o->env);
        } else if (strcmp(a, "--workspace") == 0) {
            if (i + 1 >= argc) {
                snprintf(err, errcap, "--workspace needs a value");
                return 0;
            }
            cp_strlcpy(o->workspace, argv[++i], sizeof o->workspace);
        } else if (strcmp(a, "--raw") == 0) {
            o->raw = 1;
        } else if (strcmp(a, "--pretty") == 0) {
            o->raw = 0;
        } else if (strcmp(a, "--json") == 0) {
            o->as_json = 1;
        } else if (strcmp(a, "--no-history") == 0) {
            o->no_history = 1;
        } else if (a[0] == '-' && a[1] != '\0') {
            snprintf(err, errcap, "unknown option: %s", a);
            return 0;
        } else if (want_url && !have_url) {
            cp_strlcpy(o->url, a, sizeof o->url);
            have_url = 1;
        } else {
            snprintf(err, errcap, "unexpected argument: %s", a);
            return 0;
        }
    }
    if (want_url && !have_url) {
        snprintf(err, errcap, "a URL is required");
        return 0;
    }
    return 1;
}

static void cli_build_request(const CliOpts *o, Request *r) {
    request_init(r);
    cp_strlcpy(r->method, o->method, sizeof r->method);
    cp_strlcpy(r->url, o->url, sizeof r->url);
    r->nheaders = o->nheaders;
    for (int i = 0; i < o->nheaders && i < MAX_KV; i++) r->headers[i] = o->headers[i];
    r->nquery = o->nquery;
    for (int i = 0; i < o->nquery && i < MAX_KV; i++) r->query[i] = o->query[i];
    if (o->body_mode >= 0) {
        r->body_mode = o->body_mode;
    } else if (o->has_body_flag) {
        const char *p = o->body;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        r->body_mode = (*p == '{' || *p == '[') ? BODY_JSON : BODY_RAW;
    } else {
        r->body_mode = BODY_NONE;
    }
    cp_strlcpy(r->body, o->body, sizeof r->body);
    r->auth_mode = o->auth_mode;
    cp_strlcpy(r->auth_token, o->auth_token, sizeof r->auth_token);
    cp_strlcpy(r->auth_user, o->auth_user, sizeof r->auth_user);
    cp_strlcpy(r->auth_pass, o->auth_pass, sizeof r->auth_pass);
    cp_strlcpy(r->auth_key, o->auth_key, sizeof r->auth_key);
    cp_strlcpy(r->auth_value, o->auth_value, sizeof r->auth_value);
    r->auth_in_query = o->auth_in_query;
    r->insecure = o->insecure;
    r->timeout_s = o->timeout_s;
}

static void print_response_text(const ResolvedReq *rr, const Response *res, int raw) {
    if (!res->ok) {
        printf("ERROR %s\n", res->error[0] ? res->error : "request failed");
        return;
    }
    printf("HTTP %ld %s (%.1f ms, %zu bytes)\n", res->status, res->reason, res->total_ms, res->body_len);
    /* echo response headers (skip status lines and blank separators) */
    const char *p = res->headers;
    while (p != NULL && *p != '\0') {
        const char *eol = strchr(p, '\n');
        size_t ll = eol != NULL ? (size_t)(eol - p) : strlen(p);
        while (ll > 0 && (p[ll - 1] == '\r' || p[ll - 1] == '\n')) ll--;
        if (ll > 0 && strncasecmp(p, "HTTP/", 5) != 0) {
            if (fwrite(p, 1, ll, stdout) != ll) { /* partial write ignored */ }
            fputc('\n', stdout);
        }
        p = eol != NULL ? eol + 1 : NULL;
    }
    putchar('\n');
    if (res->body == NULL || res->body_len == 0) return;
    SB pretty;
    sb_init(&pretty);
    int is_json = 0;
    if (!raw) {
        const char *ct = res->content_type;
        int looks_json = (ct != NULL && strstr(ct, "json") != NULL);
        if (!looks_json && res->body[0] != '\0') {
            const char *q = res->body;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            looks_json = (*q == '{' || *q == '[');
        }
        if (looks_json) is_json = pretty_json_text(res->body, &pretty);
    }
    if (is_json) {
        if (pretty.data != NULL && fwrite(pretty.data, 1, pretty.len, stdout) != pretty.len) { /* partial write ignored */ }
        fputc('\n', stdout);
    } else {
        if (fwrite(res->body, 1, res->body_len, stdout) != res->body_len) { /* partial write ignored */ }
        if (res->body[res->body_len - 1] != '\n') fputc('\n', stdout);
    }
    sb_free(&pretty);
    (void)rr;
}

static void print_response_json(CPLUS_NULLABLE const ResolvedReq *rr, const Response *res) {
    JVal *o = jv_obj_new();
    jv_obj_set(o, "ok", jv_bool_new(res->ok));
    if (!res->ok) {
        jv_obj_set(o, "error", jv_str_new(res->error));
        char *t = json_to_text(o, 0);
        if (t != NULL) printf("%s\n", t);
        free(t);
        jv_free(o);
        return;
    }
    jv_obj_set(o, "status", jv_num_new((double)res->status));
    jv_obj_set(o, "reason", jv_str_new(res->reason));
    jv_obj_set(o, "ms", jv_num_new(res->total_ms));
    jv_obj_set(o, "bytes", jv_num_new((double)res->body_len));
    jv_obj_set(o, "contentType", jv_str_new(res->content_type));
    jv_obj_set(o, "method", jv_str_new(rr != NULL ? rr->method : ""));
    jv_obj_set(o, "url", jv_str_new(rr != NULL ? rr->url : res->effective_url));
    JVal *ha = jv_arr_new();
    const char *p = res->headers;
    while (p != NULL && *p != '\0') {
        const char *eol = strchr(p, '\n');
        size_t ll = eol != NULL ? (size_t)(eol - p) : strlen(p);
        while (ll > 0 && (p[ll - 1] == '\r' || p[ll - 1] == '\n')) ll--;
        if (ll > 0 && strncasecmp(p, "HTTP/", 5) != 0) {
            const char *colon = memchr(p, ':', ll);
            if (colon != NULL) {
                char k[128];
                size_t kl = (size_t)(colon - p);
                if (kl >= sizeof k) kl = sizeof k - 1;
                memcpy(k, p, kl);
                k[kl] = '\0';
                char v[1024];
                const char *vs = colon + 1;
                size_t vl = ll - kl - 1;
                while (vl > 0 && (*vs == ' ' || *vs == '\t')) {
                    vs++;
                    vl--;
                }
                if (vl >= sizeof v) vl = sizeof v - 1;
                memcpy(v, vs, vl);
                v[vl] = '\0';
                JVal *h = jv_obj_new();
                jv_obj_set(h, "key", jv_str_new(k));
                jv_obj_set(h, "value", jv_str_new(v));
                jv_arr_push(ha, h);
            }
        }
        p = eol != NULL ? eol + 1 : NULL;
    }
    jv_obj_set(o, "headers", ha);
    jv_obj_set(o, "body", jv_str_new(res->body != NULL ? res->body : ""));
    char *t = json_to_text(o, 0);
    if (t != NULL) printf("%s\n", t);
    free(t);
    jv_free(o);
}

/* Load the workspace when it exists, was named explicitly, or is required. */
static CPLUS_NULLABLE JVal *cli_load_workspace(const CliOpts *o, int *have, char *err, size_t errcap) {
    *have = 0;
    char path[768];
    int explicit_path = o->workspace[0] != '\0';
    ws_path_default(path, sizeof path, o->workspace);
    if (!explicit_path && access(path, R_OK) != 0) {
        if (o->env[0] != '\0') {
            snprintf(err, errcap, "no workspace found at %s for --env %s", path, o->env);
            return NULL;
        }
        return NULL;
    }
    CPLUS_NULLABLE JVal *root = ws_load(path, explicit_path, NULL, err, errcap);
    if (root != NULL) *have = 1;
    return root;
}

static int cli_execute_request(const CliOpts *o, Request *req, JVal *root, int have_ws, const char *ws_path, int print_snippet) {
    KV vars[MAX_KV];
    int nvars = 0;
    char env_name[128];
    char err[512];
    err[0] = '\0';
    err[0] = '\0';
    if (have_ws && root != NULL) {
        if (!ws_pick_env(root, o->env, vars, &nvars, env_name, sizeof env_name, err, sizeof err)) {
            fprintf(stderr, "cpostman: %s\n", err);
            return 2;
        }
    } else if (o->env[0] != '\0') {
        fprintf(stderr, "cpostman: no workspace found for --env %s\n", o->env);
        return 2;
    }
    ResolvedReq *rr = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
    if (rr == NULL) {
        fprintf(stderr, "cpostman: out of memory\n");
        return 2;
    }
    if (!request_resolve(req, vars, nvars, rr, err, sizeof err)) {
        fprintf(stderr, "cpostman: %s\n", err);
        free(rr);
        return 2;
    }
    if (print_snippet) {
        SB snip;
        sb_init(&snip);
        curl_snippet(rr, &snip);
        if (snip.data != NULL) printf("%s\n", snip.data);
        sb_free(&snip);
        free(rr);
        return 0;
    }
    Response *res = (Response *)calloc(1, sizeof(Response));
    if (res == NULL) {
        fprintf(stderr, "cpostman: out of memory\n");
        free(rr);
        return 2;
    }
    http_execute(rr, res);
    int rc = res->ok ? 0 : 2;
    if (o->as_json) {
        print_response_json(rr, res);
    } else if (!res->ok) {
        fprintf(stderr, "ERROR %s\n", res->error[0] ? res->error : "request failed");
    } else {
        print_response_text(rr, res, o->raw);
    }
    if (have_ws && root != NULL && !o->no_history && !print_snippet) {
        ws_push_history(root, req, rr, res);
        char werr[256];
        werr[0] = '\0';
    werr[0] = '\0';
        if (!ws_save(ws_path, root, werr, sizeof werr)) {
            fprintf(stderr, "cpostman: warning: could not save history: %s\n", werr);
        }
    }
    response_free(res);
    free(res);
    free(rr);
    return rc;
}

static int cmd_send(int argc, char **argv, int start, int snippet_only) {
    cli_opts_reset();
    char err[512];
    err[0] = '\0';
    int pr = parse_request_args(argc, argv, start, &g_opt, 1, err, sizeof err);
    if (pr == 2) {
        printf("usage: cpostman %s [options] <url>\n", snippet_only ? "snippet" : "send");
        return 0;
    }
    if (pr == 0) {
        fprintf(stderr, "cpostman: %s\n", err);
        return 2;
    }
    Request *req = (Request *)calloc(1, sizeof(Request));
    if (req == NULL) {
        fprintf(stderr, "cpostman: out of memory\n");
        return 2;
    }
    cli_build_request(&g_opt, req);
    CPLUS_NULLABLE JVal *root = NULL;
    int have_ws = 0;
    root = cli_load_workspace(&g_opt, &have_ws, err, sizeof err);
    if (root == NULL && err[0] != '\0') {
        fprintf(stderr, "cpostman: %s\n", err);
        free(req);
        return 2;
    }
    char ws_path[768];
    ws_path_default(ws_path, sizeof ws_path, g_opt.workspace);
    int rc = cli_execute_request(&g_opt, req, root, have_ws, ws_path, snippet_only);
    jv_free(root);
    free(req);
    return rc;
}

static CPLUS_NULLABLE JVal *find_collection(JVal *root, const char *name) {
    JVal *cols = jv_obj_get(root, "collections");
    if (cols == NULL || cols->type != J_ARR) return NULL;
    for (int i = 0; i < cols->nitems; i++) {
        if (strcmp(jv_get_str(cols->items[i], "name", ""), name) == 0) return cols->items[i];
    }
    return NULL;
}

static int cmd_collection(int argc, char **argv, int start) {
    cli_opts_reset();
    if (start >= argc) {
        fprintf(stderr, "cpostman: collection needs a subcommand (list, show, run)\n");
        return 2;
    }
    const char *sub = argv[start++];
    /* collect shared options */
    char err[512];
    err[0] = '\0';
    int pos_start = start;
    /* parse --workspace/--env/--json/--raw among args; keep positional args */
    char *pos[8];
    int npos = 0;
    for (int i = start; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--workspace") == 0 && i + 1 < argc) {
            cp_strlcpy(g_opt.workspace, argv[++i], sizeof g_opt.workspace);
        } else if (strcmp(a, "--env") == 0 && i + 1 < argc) {
            cp_strlcpy(g_opt.env, argv[++i], sizeof g_opt.env);
        } else if (strcmp(a, "--json") == 0) {
            g_opt.as_json = 1;
        } else if (strcmp(a, "--raw") == 0) {
            g_opt.raw = 1;
        } else if (strcmp(a, "--no-history") == 0) {
            g_opt.no_history = 1;
        } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            printf("usage: cpostman collection list|show <name>|run <collection>/<request> [--workspace FILE] [--env NAME] [--json]\n");
            return 0;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "cpostman: unknown option: %s\n", a);
            return 2;
        } else if (npos < 8) {
            pos[npos++] = argv[i];
        }
    }
    (void)pos_start;
    char path[768];
    int explicit_path = g_opt.workspace[0] != '\0';
    ws_path_default(path, sizeof path, g_opt.workspace);
    if (!explicit_path && access(path, R_OK) != 0 && strcmp(sub, "list") != 0 && strcmp(sub, "show") != 0) {
        fprintf(stderr, "cpostman: no workspace at %s (use --workspace FILE)\n", path);
        return 2;
    }
    if (strcmp(sub, "list") != 0 && strcmp(sub, "show") != 0 && access(path, R_OK) != 0 && explicit_path) {
        /* collection run against a missing file is an error, not an empty file */
        fprintf(stderr, "cpostman: no workspace at %s\n", path);
        return 2;
    }
    CPLUS_NULLABLE JVal *root = ws_load(path, explicit_path && (strcmp(sub, "list") == 0 || strcmp(sub, "show") == 0), NULL, err, sizeof err);
    if (root == NULL) {
        fprintf(stderr, "cpostman: %s\n", err);
        return 2;
    }
    int rc = 0;
    if (strcmp(sub, "list") == 0) {
        JVal *cols = jv_obj_get(root, "collections");
        if (g_opt.as_json) {
            char *t = json_to_text(cols, 1);
            if (t != NULL) printf("%s\n", t);
            free(t);
        } else {
            for (int i = 0; cols != NULL && i < cols->nitems; i++) {
                JVal *c = cols->items[i];
                JVal *reqs = jv_obj_get(c, "requests");
                printf("%s (%d requests)\n", jv_get_str(c, "name", ""), reqs != NULL ? reqs->nitems : 0);
                for (int j = 0; reqs != NULL && j < reqs->nitems; j++) {
                    JVal *rq = reqs->items[j];
                    printf("  %-7s %-22s %s\n", jv_get_str(rq, "method", "GET"), jv_get_str(rq, "name", ""), jv_get_str(rq, "url", ""));
                }
            }
        }
    } else if (strcmp(sub, "show") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cpostman: collection show needs a collection name\n");
            rc = 2;
        } else {
            JVal *c = find_collection(root, pos[0]);
            if (c == NULL) {
                fprintf(stderr, "cpostman: unknown collection: %s\n", pos[0]);
                rc = 2;
            } else {
                char *t = json_to_text(c, 1);
                if (t != NULL) printf("%s\n", t);
                free(t);
            }
        }
    } else if (strcmp(sub, "run") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cpostman: collection run needs <collection>/<request>\n");
            rc = 2;
        } else {
            char spec[512];
            cp_strlcpy(spec, pos[0], sizeof spec);
            char *slash = strchr(spec, '/');
            if (slash == NULL) {
                fprintf(stderr, "cpostman: expected <collection>/<request>\n");
                rc = 2;
            } else {
                *slash = '\0';
                JVal *c = find_collection(root, spec);
                JVal *reqs = c != NULL ? jv_obj_get(c, "requests") : NULL;
                CPLUS_NULLABLE JVal *found = NULL;
                for (int j = 0; reqs != NULL && j < reqs->nitems; j++) {
                    if (strcmp(jv_get_str(reqs->items[j], "name", ""), slash + 1) == 0) {
                        found = reqs->items[j];
                        break;
                    }
                }
                if (found == NULL) {
                    fprintf(stderr, "cpostman: request not found: %s/%s\n", spec, slash + 1);
                    rc = 2;
                } else {
                    Request *req = (Request *)calloc(1, sizeof(Request));
                    if (req == NULL) {
                        fprintf(stderr, "cpostman: out of memory\n");
                        rc = 2;
                    } else {
                        request_from_json(found, req);
                        rc = cli_execute_request(&g_opt, req, root, 1, path, 0);
                        free(req);
                    }
                }
            }
        }
    } else {
        fprintf(stderr, "cpostman: unknown collection subcommand: %s\n", sub);
        rc = 2;
    }
    jv_free(root);
    return rc;
}

static int cmd_env(int argc, char **argv, int start) {
    cli_opts_reset();
    if (start >= argc) {
        fprintf(stderr, "cpostman: env needs a subcommand (list, use, set)\n");
        return 2;
    }
    const char *sub = argv[start++];
    char *pos[8];
    int npos = 0;
    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], "--workspace") == 0 && i + 1 < argc) {
            cp_strlcpy(g_opt.workspace, argv[++i], sizeof g_opt.workspace);
        } else if (strcmp(argv[i], "--json") == 0) {
            g_opt.as_json = 1;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "cpostman: unknown option: %s\n", argv[i]);
            return 2;
        } else if (npos < 8) {
            pos[npos++] = argv[i];
        }
    }
    char path[768];
    ws_path_default(path, sizeof path, g_opt.workspace);
    if (g_opt.workspace[0] == '\0' && access(path, R_OK) != 0) {
        fprintf(stderr, "cpostman: no workspace at %s\n", path);
        return 2;
    }
    char err[512];
    err[0] = '\0';
    CPLUS_NULLABLE JVal *root = ws_load(path, 1, NULL, err, sizeof err);
    if (root == NULL) {
        fprintf(stderr, "cpostman: %s\n", err);
        return 2;
    }
    int rc = 0;
    JVal *envs = jv_obj_get(root, "environments");
    if (strcmp(sub, "list") == 0) {
        if (g_opt.as_json) {
            char *t = json_to_text(envs, 1);
            if (t != NULL) printf("%s\n", t);
            free(t);
        } else {
            for (int i = 0; envs != NULL && i < envs->nitems; i++) {
                JVal *e = envs->items[i];
                printf("%s %s\n", jv_get_bool(e, "active", 0) ? "*" : " ", jv_get_str(e, "name", ""));
                JVal *vars = jv_obj_get(e, "vars");
                for (int j = 0; vars != NULL && j < vars->nitems; j++) {
                    JVal *v = vars->items[j];
                    printf("    %s%s = %s\n", jv_get_bool(v, "enabled", 1) ? "" : "(disabled) ", jv_get_str(v, "key", ""), jv_get_str(v, "value", ""));
                }
            }
        }
    } else if (strcmp(sub, "use") == 0) {
        if (npos < 1) {
            fprintf(stderr, "cpostman: env use needs a name\n");
            rc = 2;
        } else {
            int found = 0;
            for (int i = 0; envs != NULL && i < envs->nitems; i++) {
                int is = strcmp(jv_get_str(envs->items[i], "name", ""), pos[0]) == 0;
                jv_obj_set(envs->items[i], "active", jv_bool_new(is));
                if (is) found = 1;
            }
            if (!found) {
                fprintf(stderr, "cpostman: unknown environment: %s\n", pos[0]);
                rc = 2;
            } else if (!ws_save(path, root, err, sizeof err)) {
                fprintf(stderr, "cpostman: %s\n", err);
                rc = 2;
            }
        }
    } else if (strcmp(sub, "set") == 0) {
        if (npos < 3) {
            fprintf(stderr, "cpostman: env set needs <environment> <key> <value>\n");
            rc = 2;
        } else {
            CPLUS_NULLABLE JVal *e = NULL;
            for (int i = 0; envs != NULL && i < envs->nitems; i++) {
                if (strcmp(jv_get_str(envs->items[i], "name", ""), pos[0]) == 0) e = envs->items[i];
            }
            if (e == NULL) {
                fprintf(stderr, "cpostman: unknown environment: %s\n", pos[0]);
                rc = 2;
            } else {
                JVal *vars = jv_obj_get(e, "vars");
                if (vars == NULL || vars->type != J_ARR) {
                    vars = jv_arr_new();
                    jv_obj_set(e, "vars", vars);
                }
                int updated = 0;
                for (int j = 0; j < vars->nitems; j++) {
                    if (strcmp(jv_get_str(vars->items[j], "key", ""), pos[1]) == 0) {
                        jv_obj_set(vars->items[j], "value", jv_str_new(pos[2]));
                        jv_obj_set(vars->items[j], "enabled", jv_bool_new(1));
                        updated = 1;
                        break;
                    }
                }
                if (!updated) {
                    JVal *v = jv_obj_new();
                    jv_obj_set(v, "key", jv_str_new(pos[1]));
                    jv_obj_set(v, "value", jv_str_new(pos[2]));
                    jv_obj_set(v, "enabled", jv_bool_new(1));
                    jv_arr_push(vars, v);
                }
                if (!ws_save(path, root, err, sizeof err)) {
                    fprintf(stderr, "cpostman: %s\n", err);
                    rc = 2;
                }
            }
        }
    } else {
        fprintf(stderr, "cpostman: unknown env subcommand: %s\n", sub);
        rc = 2;
    }
    jv_free(root);
    return rc;
}

static int cmd_history(int argc, char **argv, int start) {
    cli_opts_reset();
    if (start >= argc) {
        fprintf(stderr, "cpostman: history needs a subcommand (list, clear)\n");
        return 2;
    }
    const char *sub = argv[start++];
    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], "--workspace") == 0 && i + 1 < argc) cp_strlcpy(g_opt.workspace, argv[++i], sizeof g_opt.workspace);
        else if (strcmp(argv[i], "--json") == 0) g_opt.as_json = 1;
        else {
            fprintf(stderr, "cpostman: unknown option: %s\n", argv[i]);
            return 2;
        }
    }
    char path[768];
    ws_path_default(path, sizeof path, g_opt.workspace);
    if (g_opt.workspace[0] == '\0' && access(path, R_OK) != 0) {
        fprintf(stderr, "cpostman: no workspace at %s\n", path);
        return 2;
    }
    char err[512];
    err[0] = '\0';
    CPLUS_NULLABLE JVal *root = ws_load(path, 1, NULL, err, sizeof err);
    if (root == NULL) {
        fprintf(stderr, "cpostman: %s\n", err);
        return 2;
    }
    int rc = 0;
    JVal *hist = jv_obj_get(root, "history");
    if (strcmp(sub, "list") == 0) {
        if (g_opt.as_json) {
            char *t = json_to_text(hist, 1);
            if (t != NULL) printf("%s\n", t);
            free(t);
        } else {
            for (int i = 0; hist != NULL && i < hist->nitems; i++) {
                JVal *h = hist->items[i];
                time_t ts = (time_t)jv_get_int(h, "ts", 0);
                struct tm tmv;
                localtime_r(&ts, &tmv);
                char tbuf[32];
                strftime(tbuf, sizeof tbuf, "%Y-%m-%d %H:%M:%S", &tmv);
                int st = jv_get_int(h, "status", 0);
                JVal *ms = jv_obj_get(h, "ms");
                printf("%s  %-7s %ld  %6.1f ms  %s\n", tbuf, jv_get_str(h, "method", ""), (long)st, ms != NULL ? ms->num : 0.0, jv_get_str(h, "url", ""));
            }
        }
    } else if (strcmp(sub, "clear") == 0) {
        jv_obj_set(root, "history", jv_arr_new());
        if (!ws_save(path, root, err, sizeof err)) {
            fprintf(stderr, "cpostman: %s\n", err);
            rc = 2;
        }
    } else {
        fprintf(stderr, "cpostman: unknown history subcommand: %s\n", sub);
        rc = 2;
    }
    jv_free(root);
    return rc;
}

static int cmd_url(int argc, char **argv, int start) {
    if (start + 1 < argc && strcmp(argv[start], "parse") == 0) {
        Url u;
        if (!url_parse(argv[start + 1], &u)) {
            fprintf(stderr, "cpostman: %s\n", u.error);
            return 2;
        }
        JVal *o = jv_obj_new();
        jv_obj_set(o, "scheme", jv_str_new(u.scheme));
        jv_obj_set(o, "host", jv_str_new(u.host));
        jv_obj_set(o, "port", jv_num_new(u.port != 0 ? u.port : url_default_port(&u)));
        jv_obj_set(o, "portExplicit", jv_bool_new(u.port != 0));
        jv_obj_set(o, "path", jv_str_new(u.path));
        SB org;
        sb_init(&org);
        url_origin(&u, &org);
        jv_obj_set(o, "origin", jv_str_new(org.data ? org.data : ""));
        sb_free(&org);
        KV qs[MAX_KV];
        int nq = parse_query_string(u.query, qs, MAX_KV, 0);
        JVal *qa = jv_arr_new();
        for (int i = 0; i < nq; i++) {
            JVal *q = jv_obj_new();
            jv_obj_set(q, "key", jv_str_new(qs[i].key));
            jv_obj_set(q, "value", jv_str_new(qs[i].value));
            jv_arr_push(qa, q);
        }
        jv_obj_set(o, "query", qa);
        char *t = json_to_text(o, 1);
        if (t != NULL) printf("%s\n", t);
        free(t);
        jv_free(o);
        return 0;
    }
    fprintf(stderr, "usage: cpostman url parse <url>\n");
    return 2;
}

/* ------------------------------------------------------------------ */
/* Built-in selftest + micro benchmark                                 */
/* ------------------------------------------------------------------ */

static int st_total = 0;
static int st_failed = 0;

static void st_check(const char *name, int cond) {
    st_total++;
    if (!cond) {
        st_failed++;
        printf("  FAIL %s\n", name);
    }
}

static int selftest(void) {
    st_total = 0;
    st_failed = 0;
    printf("cpostman selftest\n");

    /* URL parsing */
    Url u;
    st_check("url: scheme/host/port/path", url_parse("https://api.example.com:8443/v1/users?page=2&q=ada%20l", &u) &&
             strcmp(u.scheme, "https") == 0 && strcmp(u.host, "api.example.com") == 0 && u.port == 8443 &&
             strcmp(u.path, "/v1/users") == 0 && strcmp(u.query, "page=2&q=ada%20l") == 0);
    st_check("url: default scheme/port/path", url_parse("example.com", &u) && strcmp(u.scheme, "http") == 0 &&
             strcmp(u.host, "example.com") == 0 && u.port == 0 && strcmp(u.path, "/") == 0);
    st_check("url: fragment stripped", url_parse("http://h.local/a#frag", &u) && strcmp(u.path, "/a") == 0 && u.query[0] == '\0');
    st_check("url: ipv6 host", url_parse("http://[::1]:8080/x", &u) && strcmp(u.host, "::1") == 0 && u.port == 8080);
    st_check("url: rejects ftp scheme", !url_parse("ftp://example.com/file", &u));
    st_check("url: rejects bad port", !url_parse("http://example.com:99999/", &u));
    st_check("url: rejects non-numeric port", !url_parse("http://example.com:abc/", &u));
    st_check("url: rejects empty", !url_parse("   ", &u));

    KV qs[MAX_KV];
    int nq = parse_query_string("page=2&q=ada%20l+ove&flag", qs, MAX_KV, 0);
    st_check("query: decode", nq == 3 && strcmp(qs[1].key, "q") == 0 && strcmp(qs[1].value, "ada l ove") == 0 &&
             strcmp(qs[2].key, "flag") == 0 && strcmp(qs[2].value, "") == 0);
    SB enc;
    sb_init(&enc);
    url_encode_into(&enc, "a b&c=d/e");
    st_check("query: encode", enc.data != NULL && strcmp(enc.data, "a%20b%26c%3Dd%2Fe") == 0);
    sb_free(&enc);

    /* base64 */
    SB b64;
    sb_init(&b64);
    base64_encode((const unsigned char *)"user:pass", 9, &b64);
    st_check("base64: user:pass", b64.data != NULL && strcmp(b64.data, "dXNlcjpwYXNz") == 0);
    sb_free(&b64);

    /* JSON */
    char jerr[128];
    JVal *jv = json_parse("{\"name\":\"Ada\",\"tags\":[\"a\",\"b\"],\"n\":3,\"ok\":true,\"x\":null,\"s\":\"line\\n\\u00e9\"}", jerr, sizeof jerr);
    st_check("json: parse object", jv != NULL && strcmp(jv_get_str(jv, "name", ""), "Ada") == 0 && jv_get_int(jv, "n", 0) == 3 &&
             jv_get_bool(jv, "ok", 0) == 1);
    JVal *tags = jv_obj_get(jv, "tags");
    st_check("json: parse array", tags != NULL && tags->type == J_ARR && tags->nitems == 2 && strcmp(tags->items[1]->str, "b") == 0);
    char *jt = json_to_text(jv, 1);
    st_check("json: pretty output", jt != NULL && strstr(jt, "\"name\": \"Ada\"") != NULL && strchr(jt, '\n') != NULL);
    char jerr2[128];
    JVal *round = json_parse(jt, jerr2, sizeof jerr2);
    st_check("json: roundtrip", round != NULL && strcmp(jv_get_str(round, "s", ""), "line\né") == 0);
    jv_free(round);
    free(jt);
    jv_free(jv);
    st_check("json: rejects trailing garbage", json_parse("{\"a\":1} xyz", jerr, sizeof jerr) == NULL);
    st_check("json: rejects unterminated", json_parse("{\"a\":[1,2", jerr, sizeof jerr) == NULL);
    st_check("json: rejects bad escape", json_parse("\"a\\q\"", jerr, sizeof jerr) == NULL);
    SB pj;
    sb_init(&pj);
    st_check("pretty: non-json untouched", !pretty_json_text("plain text", &pj));
    sb_free(&pj);

    /* template substitution */
    KV evars[2];
    kv_set(&evars[0], "baseUrl", "http://127.0.0.1:9000", 1);
    kv_set(&evars[1], "token", "s3cret", 1);
    SB sub;
    sb_init(&sub);
    char terr[128];
    st_check("vars: substitute", apply_vars("{{ baseUrl }}/users?t={{token}}", evars, 2, &sub, terr, sizeof terr) &&
             strcmp(sub.data, "http://127.0.0.1:9000/users?t=s3cret") == 0);
    sb_free(&sub);
    SB sub2;
    sb_init(&sub2);
    st_check("vars: undefined is an error", !apply_vars("{{nope}}", evars, 2, &sub2, terr, sizeof terr) && strstr(terr, "undefined") != NULL);
    sb_free(&sub2);

    /* request resolution + curl snippet */
    Request req;
    request_init(&req);
    cp_strlcpy(req.method, "post", sizeof req.method);
    cp_strlcpy(req.url, "{{baseUrl}}/users?page=2", sizeof req.url);
    kv_set(&req.headers[0], "X-Trace", "t-{{token}}", 1);
    req.nheaders = 1;
    kv_set(&req.query[0], "q", "ada lovelace", 1);
    kv_set(&req.query[1], "off", "x", 0);
    req.nquery = 2;
    req.body_mode = BODY_JSON;
    cp_strlcpy(req.body, "{\"name\":\"{{token}}\"}", sizeof req.body);
    req.auth_mode = AUTH_BEARER;
    cp_strlcpy(req.auth_token, "{{token}}", sizeof req.auth_token);
    req.insecure = 1;
    ResolvedReq *rr = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
    st_check("resolve: POST with template/query/body/auth", rr != NULL && request_resolve(&req, evars, 2, rr, terr, sizeof terr));
    if (rr != NULL && rr->url[0] != '\0') {
        st_check("resolve: URL merges query and encodes", strcmp(rr->url, "http://127.0.0.1:9000/users?page=2&q=ada%20lovelace") == 0);
        st_check("resolve: bearer auth header", resolved_has_header(rr, "Authorization"));
        st_check("resolve: substituted header", resolved_has_line(rr, "X-Trace: t-s3cret"));
        st_check("resolve: json content type + body", strcmp(rr->method, "POST") == 0 && strcmp(rr->content_type, "application/json") == 0 &&
                 strcmp(rr->body, "{\"name\":\"s3cret\"}") == 0);
        SB snip;
        sb_init(&snip);
        curl_snippet(rr, &snip);
        st_check("snippet: curl command", snip.data != NULL && strstr(snip.data, "curl -X POST 'http://127.0.0.1:9000/users?page=2&q=ada%20lovelace'") != NULL &&
                 strstr(snip.data, "-H 'Authorization: Bearer s3cret'") != NULL && strstr(snip.data, "--insecure") != NULL &&
                 strstr(snip.data, "--data '{\"name\":\"s3cret\"}'") != NULL);
        sb_free(&snip);
    } else {
        st_check("resolve: URL merges query and encodes", 0);
        st_check("resolve: bearer auth header", 0);
        st_check("resolve: substituted header", 0);
        st_check("resolve: json content type + body", 0);
        st_check("snippet: curl command", 0);
    }
    free(rr);

    Request bad;
    request_init(&bad);
    cp_strlcpy(bad.method, "FETCH", sizeof bad.method);
    cp_strlcpy(bad.url, "http://x.local/", sizeof bad.url);
    ResolvedReq *rr2 = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
    Request bad2;
    request_init(&bad2);
    cp_strlcpy(bad2.url, "{{missing}}/x", sizeof bad2.url);
    st_check("resolve: rejects bad method", rr2 != NULL && !request_resolve(&bad, evars, 2, rr2, terr, sizeof terr));
    st_check("resolve: rejects bad URL", rr2 != NULL && !request_resolve(&bad2, evars, 2, rr2, terr, sizeof terr));

    /* basic auth + form body */
    Request br;
    request_init(&br);
    cp_strlcpy(br.url, "http://x.local/login", sizeof br.url);
    br.body_mode = BODY_FORM;
    cp_strlcpy(br.body, "user=ada&pw=pw", sizeof br.body);
    br.auth_mode = AUTH_BASIC;
    cp_strlcpy(br.auth_user, "ada", sizeof br.auth_user);
    cp_strlcpy(br.auth_pass, "pw", sizeof br.auth_pass);
    if (rr2 != NULL && request_resolve(&br, evars, 2, rr2, terr, sizeof terr)) {
        int found = 0;
        for (int i = 0; i < rr2->nheaders; i++) {
            if (strcmp(rr2->headers[i], "Authorization: Basic YWRhOnB3") == 0) found = 1;
        }
        st_check("auth: basic header", found);
        st_check("body: form content type", strcmp(rr2->content_type, "application/x-www-form-urlencoded") == 0 && rr2->has_body);
    } else {
        st_check("auth: basic header", 0);
        st_check("body: form content type", 0);
    }
    free(rr2);

    /* workspace roundtrip */
    char tmp[256];
    snprintf(tmp, sizeof tmp, "/tmp/cpostman_selftest_%ld.json", (long)getpid());
    remove(tmp);
    JVal *root = ws_default();
    char werr[256];
    werr[0] = '\0';
    int saved = ws_save(tmp, root, werr, sizeof werr);
    st_check("workspace: default builds request model", root != NULL && find_collection(root, "Sample API") != NULL);
    jv_free(root);
    CPLUS_NULLABLE JVal *re = saved ? ws_load(tmp, 0, NULL, werr, sizeof werr) : NULL;
    KV vars[MAX_KV];
    int nv = 0;
    char ename[64];
    st_check("workspace: save + reload + env", re != NULL && ws_pick_env(re, "local", vars, &nv, ename, sizeof ename, werr, sizeof werr) &&
             nv == 2 && strcmp(ename, "local") == 0 && kv_lookup(vars, nv, "baseUrl") != NULL);
    if (re != NULL) {
        JVal *col = find_collection(re, "Sample API");
        JVal *reqs = jv_obj_get(col, "requests");
        st_check("workspace: collection requests survive", reqs != NULL && reqs->nitems == 3);
        /* history cap */
        Response *fake = (Response *)calloc(1, sizeof(Response));
        fake->ok = 1;
        fake->status = 200;
        fake->total_ms = 1.5;
        for (int i = 0; i < HIST_CAP + 5; i++) ws_push_history(re, &req, NULL, fake);
        JVal *h = jv_obj_get(re, "history");
        st_check("workspace: history capped at 50", h != NULL && h->nitems == HIST_CAP);
        free(fake);
    }
    jv_free(re);
    remove(tmp);
    CPLUS_NULLABLE JVal *broken = ws_load("/tmp/definitely_missing_cpostman_ws.json", 0, NULL, werr, sizeof werr);
    st_check("workspace: missing file is an error", broken == NULL);
    jv_free(broken);

    printf("SELFTEST %s %d/%d\n", st_failed == 0 ? "PASS" : "FAIL", st_total - st_failed, st_total);
    return st_failed == 0 ? 0 : 1;
}

static double now_ns(void) {
    /* process CPU time: other jobs on the machine cannot inflate the result */
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static int cmd_bench(int argc, char **argv, int start) {
    int iters = 20000;
    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) iters = atoi(argv[++i]);
    }
    if (iters < 1) iters = 1;
    const int REPS = 5;
    int sink = 0;

    /* url parse: best of REPS batches (noise only ever adds time) */
    Url u;
    double url_ns = 1e30;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            if (url_parse("https://api.example.com:8443/v1/users/42?page=2&q=ada%20lovelace", &u)) sink += (int)strlen(u.path);
        }
        double ns = (now_ns() - t0) / iters;
        if (ns < url_ns) url_ns = ns;
    }

    /* json parse + pretty */
    const char *doc = "{\"users\":[{\"id\":1,\"name\":\"Ada\",\"roles\":[\"admin\",\"dev\"]},{\"id\":2,\"name\":\"Grace\",\"roles\":[\"dev\"]}],\"page\":2,\"total\":2}";
    double json_ns = 1e30;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            SB out;
            sb_init(&out);
            if (pretty_json_text(doc, &out)) sink += (int)out.len;
            sb_free(&out);
        }
        double ns = (now_ns() - t0) / iters;
        if (ns < json_ns) json_ns = ns;
    }

    /* request resolve + snippet */
    Request r;
    request_init(&r);
    cp_strlcpy(r.method, "POST", sizeof r.method);
    cp_strlcpy(r.url, "{{baseUrl}}/users?page=2", sizeof r.url);
    kv_set(&r.headers[0], "Accept", "application/json", 1);
    r.nheaders = 1;
    r.body_mode = BODY_JSON;
    cp_strlcpy(r.body, "{\"name\":\"Ada\",\"role\":\"engineer\"}", sizeof r.body);
    r.auth_mode = AUTH_BEARER;
    cp_strlcpy(r.auth_token, "{{token}}", sizeof r.auth_token);
    KV vars[2];
    kv_set(&vars[0], "baseUrl", "http://127.0.0.1:8080", 1);
    kv_set(&vars[1], "token", "demo-token", 1);
    ResolvedReq rr;
    char err[128];
    double resolve_ns = 1e30;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            if (request_resolve(&r, vars, 2, &rr, err, sizeof err)) sink += (int)strlen(rr.url);
        }
        double ns = (now_ns() - t0) / iters;
        if (ns < resolve_ns) resolve_ns = ns;
    }
    double snippet_ns = 1e30;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            SB snip;
            sb_init(&snip);
            curl_snippet(&rr, &snip);
            sink += (int)snip.len;
            sb_free(&snip);
        }
        double ns = (now_ns() - t0) / iters;
        if (ns < snippet_ns) snippet_ns = ns;
    }
    printf("{\"iters\":%d,\"reps\":%d,\"url_parse_ns\":%.1f,\"json_pretty_ns\":%.1f,\"request_resolve_ns\":%.1f,\"curl_snippet_ns\":%.1f,\"sink\":%d}\n",
           iters, REPS, url_ns, json_ns, resolve_ns, snippet_ns, sink);
    return 0;
}

/* ------------------------------------------------------------------ */
/* SDL3 studio GUI                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
    cplus_gfx_window g;
    char ws_path[768];
    JVal *ws;
    int win_w, win_h;
    /* request editor buffers */
    char method[12];
    char url[URL_CAP];
    char params_text[4096];
    char headers_text[4096];
    char body_text[BODY_CAP];
    int body_mode;
    int auth_mode;
    char auth_text[512];
    int req_tab;   /* 0 Params, 1 Headers, 2 Body, 3 Auth, 4 Code */
    int resp_tab;  /* 0 Pretty, 1 Raw, 2 Headers */
    int focus;     /* 0 none, 1 URL field, 2 active tab editor */
    /* sidebar */
    int flat_col[MAX_REQS];
    int flat_req[MAX_REQS];
    char flat_label[MAX_REQS][180];
    char flat_method[MAX_REQS][10];
    int nflat;
    int sel_flat;
    int flat_y0;
    int hist_y0;
    int hist_rows;
    /* environment */
    char env_name[128];
    /* response */
    int has_resp;
    Response resp;
    int resp_scroll;
    /* status line */
    char status[320];
    int status_kind;
    /* screenshot mode */
    char shot_path[640];
    int shot_frames;
} Gui;

static Gui g_gui;
static char *g_resp_lines[3000];
static int g_resp_nlines = 0;

static const char *g_methods[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"};
#define N_METHODS 7

static int method_idx(const char *m) {
    for (int i = 0; i < N_METHODS; i++) if (strcmp(g_methods[i], m) == 0) return i;
    return 0;
}

static void method_rgb(const char *m, int *r, int *g, int *b) {
    if (strcmp(m, "GET") == 0) { *r = 40; *g = 158; *b = 92; }
    else if (strcmp(m, "POST") == 0) { *r = 226; *g = 138; *b = 32; }
    else if (strcmp(m, "PUT") == 0) { *r = 52; *g = 112; *b = 210; }
    else if (strcmp(m, "PATCH") == 0) { *r = 122; *g = 82; *b = 200; }
    else if (strcmp(m, "DELETE") == 0) { *r = 208; *g = 62; *b = 62; }
    else { *r = 110; *g = 120; *b = 138; }
}

static int status_rgb(long st, int *r, int *g, int *b) {
    if (st >= 200 && st < 300) { *r = 40; *g = 158; *b = 92; return 1; }
    if (st >= 300 && st < 400) { *r = 52; *g = 112; *b = 210; return 1; }
    if (st >= 400 && st < 500) { *r = 226; *g = 138; *b = 32; return 1; }
    if (st >= 500) { *r = 208; *g = 62; *b = 62; return 1; }
    *r = 110; *g = 120; *b = 138;
    return 0;
}

static const char *path_basename(const char *p) {
    if (p == NULL) return "";
    const char *s = strrchr(p, '/');
    return s != NULL ? s + 1 : p;
}

static void g_fill(Gui *gu, int x, int y, int w, int h, int r, int g, int b) {
    if (w <= 0 || h <= 0) return;
    cplus_gfx_rect(&gu->g, x, y, w, h, (unsigned char)r, (unsigned char)g, (unsigned char)b);
}

static void g_text(Gui *gu, int x, int y, CPLUS_NULLABLE const char *s, int r, int g, int b) {
    if (s == NULL) return;
    cplus_gfx_color(&gu->g, (unsigned char)r, (unsigned char)g, (unsigned char)b);
    cplus_gfx_text(&gu->g, x, y, s);
}

static void g_clip(Gui *gu, int x, int y, int maxw, const char *s, int r, int g, int b) {
    if (maxw < 8) return;
    int maxc = maxw / 8;
    if (maxc > 240) maxc = 240;
    char tmp[256];
    int nn = 0;
    if (s != NULL) {
        while (nn < maxc && s[nn] != '\0') {
            tmp[nn] = s[nn];
            nn++;
        }
    }
    tmp[nn] = '\0';
    g_text(gu, x, y, tmp, r, g, b);
}

static void g_box(Gui *gu, int x, int y, int w, int h, int fr, int fg, int fb, int br, int bg, int bb) {
    g_fill(gu, x, y, w, h, br, bg, bb);
    g_fill(gu, x + 1, y + 1, w - 2, h - 2, fr, fg, fb);
}

static void gui_set_status(Gui *gu, int kind, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(gu->status, sizeof gu->status, fmt, ap);
    va_end(ap);
    gu->status_kind = kind;
}

/* ---- line buffer for response display ---- */

static void gui_free_lines(Gui *gu) {
    (void)gu;
    for (int i = 0; i < g_resp_nlines && i < 3000; i++) free(g_resp_lines[i]);
    g_resp_nlines = 0;
}

static void gui_add_line(Gui *gu, const char *s, size_t n) {
    (void)gu;
    if (g_resp_nlines >= 3000) return;
    char *ln = (char *)malloc(n + 1);
    if (ln == NULL) return;
    memcpy(ln, s, n);
    ln[n] = '\0';
    g_resp_lines[g_resp_nlines++] = ln;
}

static void gui_wrap_text(Gui *gu, CPLUS_NULLABLE const char *text, size_t len, int maxcols) {
    gui_free_lines(gu);
    if (maxcols < 8) maxcols = 8;
    if (text == NULL || len == 0) {
        gui_add_line(gu, "", 0);
        return;
    }
    size_t i = 0;
    for (;;) {
        size_t start = i;
        while (i < len && text[i] != '\n') i++;
        size_t ll = i - start;
        if (ll == 0) {
            gui_add_line(gu, "", 0);
        } else {
            size_t off = 0;
            while (off < ll) {
                size_t take = ll - off;
                if (take > (size_t)maxcols) take = (size_t)maxcols;
                gui_add_line(gu, text + start + off, take);
                off += take;
            }
        }
        if (i >= len) break;
        i++;
        if (i == len) {
            gui_add_line(gu, "", 0);
            break;
        }
    }
}

static int looks_like_json_body(const Response *r) {
    if (r->content_type[0] != '\0' && strstr(r->content_type, "json") != NULL) return 1;
    if (r->body == NULL) return 0;
    const char *q = r->body;
    while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
    return *q == '{' || *q == '[';
}

static void gui_refresh_response_view(Gui *gu) {
    int maxcols = (gu->win_w - 266 - 16 - 24) / 8;
    if (maxcols < 16) maxcols = 16;
    if (!gu->has_resp) {
        gui_free_lines(gu);
        return;
    }
    if (gu->resp_tab == 2) {
        gui_wrap_text(gu, gu->resp.headers, gu->resp.headers_len, maxcols);
    } else if (gu->resp_tab == 1 || !gu->resp.ok) {
        gui_wrap_text(gu, gu->resp.body != NULL ? gu->resp.body : "", gu->resp.body_len, maxcols);
    } else {
        SB pretty;
        sb_init(&pretty);
        int done = 0;
        if (looks_like_json_body(&gu->resp)) done = pretty_json_text(gu->resp.body != NULL ? gu->resp.body : "", &pretty);
        if (done) gui_wrap_text(gu, pretty.data, pretty.len, maxcols);
        else gui_wrap_text(gu, gu->resp.body != NULL ? gu->resp.body : "", gu->resp.body_len, maxcols);
        sb_free(&pretty);
    }
}

/* ---- sidebar + editor state ---- */

static void gui_refresh_flat(Gui *gu) {
    gu->nflat = 0;
    JVal *cols = jv_obj_get(gu->ws, "collections");
    for (int i = 0; cols != NULL && i < cols->nitems; i++) {
        JVal *c = cols->items[i];
        JVal *reqs = jv_obj_get(c, "requests");
        for (int j = 0; reqs != NULL && j < reqs->nitems; j++) {
            if (gu->nflat >= MAX_REQS) break;
            JVal *rq = reqs->items[j];
            gu->flat_col[gu->nflat] = i;
            gu->flat_req[gu->nflat] = j;
            cp_strlcpy(gu->flat_method[gu->nflat], jv_get_str(rq, "method", "GET"), sizeof gu->flat_method[0]);
            snprintf(gu->flat_label[gu->nflat], sizeof gu->flat_label[0], "%s · %s",
                     jv_get_str(c, "name", ""), jv_get_str(rq, "name", ""));
            gu->nflat++;
        }
    }
}

static void gui_set_auth_text(Gui *gu, const Request *r) {
    gu->auth_text[0] = '\0';
    if (r->auth_mode == AUTH_BEARER) {
        cp_strlcpy(gu->auth_text, r->auth_token, sizeof gu->auth_text);
    } else if (r->auth_mode == AUTH_BASIC) {
        snprintf(gu->auth_text, sizeof gu->auth_text, "%s:%s", r->auth_user, r->auth_pass);
    } else if (r->auth_mode == AUTH_APIKEY) {
        snprintf(gu->auth_text, sizeof gu->auth_text, "%s: %s", r->auth_key, r->auth_value);
    }
}

static void gui_load_request(Gui *gu, const JVal *rq) {
    Request *r = (Request *)calloc(1, sizeof(Request));
    if (r == NULL) return;
    request_from_json(rq, r);
    cp_strlcpy(gu->method, r->method, sizeof gu->method);
    cp_strlcpy(gu->url, r->url, sizeof gu->url);
    gu->headers_text[0] = '\0';
    for (int i = 0; i < r->nheaders; i++) {
        size_t l = strlen(gu->headers_text);
        snprintf(gu->headers_text + l, sizeof gu->headers_text - l, "%s: %s\n", r->headers[i].key, r->headers[i].value);
    }
    gu->params_text[0] = '\0';
    for (int i = 0; i < r->nquery; i++) {
        size_t l = strlen(gu->params_text);
        snprintf(gu->params_text + l, sizeof gu->params_text - l, "%s=%s\n", r->query[i].key, r->query[i].value);
    }
    gu->body_mode = r->body_mode;
    cp_strlcpy(gu->body_text, r->body, sizeof gu->body_text);
    gu->auth_mode = r->auth_mode;
    gui_set_auth_text(gu, r);
    gu->has_resp = 0;
    response_free(&gu->resp);
    gui_free_lines(gu);
    gu->resp_tab = 0;
    gu->resp_scroll = 0;
    gui_set_status(gu, 0, "Loaded %s %s", r->method, r->url);
    free(r);
}

static int parse_kv_lines(const char *text, char sep, KV *out, int *n, int max) {
    *n = 0;
    const char *p = text;
    while (*p != '\0' && *n < max) {
        const char *eol = strchr(p, '\n');
        size_t ll = eol != NULL ? (size_t)(eol - p) : strlen(p);
        while (ll > 0 && (p[ll - 1] == '\r' || p[ll - 1] == ' ' || p[ll - 1] == '\t')) ll--;
        if (ll > 0) {
            const char *sp = memchr(p, sep, ll);
            if (sp != NULL && sp > p) {
                char key[KV_KEY], val[KV_VAL];
                kv_trim_copy(key, sizeof key, p, (size_t)(sp - p));
                kv_trim_copy(val, sizeof val, sp + 1, ll - (size_t)(sp - p) - 1);
                if (key[0] != '\0') {
                    kv_set(&out[*n], key, val, 1);
                    (*n)++;
                }
            }
        }
        if (eol == NULL) break;
        p = eol + 1;
    }
    return 1;
}

static int gui_build_request(Gui *gu, Request *r, char *err, size_t errcap) {
    request_init(r);
    cp_strlcpy(r->method, gu->method, sizeof r->method);
    cp_strlcpy(r->url, gu->url, sizeof r->url);
    parse_kv_lines(gu->headers_text, ':', r->headers, &r->nheaders, MAX_KV);
    parse_kv_lines(gu->params_text, '=', r->query, &r->nquery, MAX_KV);
    r->body_mode = gu->body_mode;
    cp_strlcpy(r->body, gu->body_text, sizeof r->body);
    r->auth_mode = gu->auth_mode;
    if (gu->auth_mode == AUTH_BEARER) {
        char tok[1024];
        kv_trim_copy(tok, sizeof tok, gu->auth_text, strlen(gu->auth_text));
        cp_strlcpy(r->auth_token, tok, sizeof r->auth_token);
    } else if (gu->auth_mode == AUTH_BASIC) {
        const char *colon = strchr(gu->auth_text, ':');
        if (colon != NULL) {
            size_t ul = (size_t)(colon - gu->auth_text);
            if (ul >= sizeof r->auth_user) ul = sizeof r->auth_user - 1;
            memcpy(r->auth_user, gu->auth_text, ul);
            r->auth_user[ul] = '\0';
            cp_strlcpy(r->auth_pass, colon + 1, sizeof r->auth_pass);
        } else {
            cp_strlcpy(r->auth_user, gu->auth_text, sizeof r->auth_user);
        }
    } else if (gu->auth_mode == AUTH_APIKEY) {
        const char *colon = strchr(gu->auth_text, ':');
        if (colon == NULL) {
            snprintf(err, errcap, "API key must be written as Name: value");
            return 0;
        }
        char key[KV_KEY], val[KV_VAL];
        kv_trim_copy(key, sizeof key, gu->auth_text, (size_t)(colon - gu->auth_text));
        kv_trim_copy(val, sizeof val, colon + 1, strlen(colon + 1));
        cp_strlcpy(r->auth_key, key, sizeof r->auth_key);
        cp_strlcpy(r->auth_value, val, sizeof r->auth_value);
    }
    r->timeout_s = 30;
    return 1;
}

static void gui_do_send(Gui *gu) {
    Request *r = (Request *)calloc(1, sizeof(Request));
    ResolvedReq *rr = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
    Response *nr = (Response *)calloc(1, sizeof(Response));
    if (r == NULL || rr == NULL || nr == NULL) {
        free(r);
        free(rr);
        free(nr);
        gui_set_status(gu, 1, "Out of memory");
        return;
    }
    char err[512];
    err[0] = '\0';
    err[0] = '\0';
    if (!gui_build_request(gu, r, err, sizeof err)) {
        gui_set_status(gu, 1, "%s", err);
        free(r);
        free(rr);
        free(nr);
        return;
    }
    KV vars[MAX_KV];
    int nv = 0;
    char en[128];
    if (gu->ws != NULL) ws_pick_env(gu->ws, gu->env_name, vars, &nv, en, sizeof en, err, sizeof err);
    if (!request_resolve(r, vars, nv, rr, err, sizeof err)) {
        gui_set_status(gu, 1, "%s", err);
        free(r);
        free(rr);
        free(nr);
        return;
    }
    http_execute(rr, nr);
    response_free(&gu->resp);
    gu->resp = *nr;
    free(nr);
    gu->has_resp = 1;
    gu->resp_tab = 0;
    gu->resp_scroll = 0;
    if (gu->resp.ok) {
        gui_set_status(gu, 2, "HTTP %ld %s · %.1f ms · %zu bytes", gu->resp.status, gu->resp.reason, gu->resp.total_ms, gu->resp.body_len);
    } else {
        gui_set_status(gu, 1, "Request failed: %s", gu->resp.error);
    }
    gui_refresh_response_view(gu);
    if (gu->ws != NULL) {
        ws_push_history(gu->ws, r, rr, &gu->resp);
        char werr[256];
        werr[0] = '\0';
    werr[0] = '\0';
        if (!ws_save(gu->ws_path, gu->ws, werr, sizeof werr)) fprintf(stderr, "cpostman: warning: %s\n", werr);
    }
    free(r);
    free(rr);
}

static void gui_save_request(Gui *gu) {
    Request *r = (Request *)calloc(1, sizeof(Request));
    if (r == NULL) return;
    char err[256];
    if (!gui_build_request(gu, r, err, sizeof err)) {
        gui_set_status(gu, 1, "%s", err);
        free(r);
        return;
    }
    JVal *cols = jv_obj_get(gu->ws, "collections");
    if (cols == NULL || cols->type != J_ARR) {
        cols = jv_arr_new();
        jv_obj_set(gu->ws, "collections", cols);
    }
    int col_idx = 0;
    if (gu->sel_flat >= 0 && gu->sel_flat < gu->nflat) col_idx = gu->flat_col[gu->sel_flat];
    if (col_idx < 0 || col_idx >= cols->nitems) col_idx = 0;
    if (cols->nitems == 0) {
        JVal *c = jv_obj_new();
        jv_obj_set(c, "name", jv_str_new("My Collection"));
        jv_obj_set(c, "requests", jv_arr_new());
        jv_arr_push(cols, c);
    }
    JVal *col = cols->items[col_idx];
    JVal *reqs = jv_obj_get(col, "requests");
    if (reqs == NULL || reqs->type != J_ARR) {
        reqs = jv_arr_new();
        jv_obj_set(col, "requests", reqs);
    }
    Url u;
    char name[128];
    if (url_parse(r->url, &u)) snprintf(name, sizeof name, "%s %s", r->method, u.path);
    else cp_strlcpy(name, "Saved request", sizeof name);
    cp_strlcpy(r->name, name, sizeof r->name);
    jv_arr_push(reqs, request_to_json(r));
    char werr[256];
    werr[0] = '\0';
    if (ws_save(gu->ws_path, gu->ws, werr, sizeof werr)) {
        gui_set_status(gu, 2, "Saved '%s' to collection '%s'", name, jv_get_str(col, "name", ""));
    } else {
        gui_set_status(gu, 1, "Save failed: %s", werr);
    }
    gui_refresh_flat(gu);
    free(r);
}

static void gui_cycle_env(Gui *gu) {
    if (gu->ws == NULL) return;
    JVal *envs = jv_obj_get(gu->ws, "environments");
    if (envs == NULL || envs->type != J_ARR || envs->nitems == 0) return;
    int cur = -1;
    for (int i = 0; i < envs->nitems; i++) {
        if (strcmp(jv_get_str(envs->items[i], "name", ""), gu->env_name) == 0) cur = i;
    }
    int next = (cur + 1) % envs->nitems;
    for (int i = 0; i < envs->nitems; i++) jv_obj_set(envs->items[i], "active", jv_bool_new(i == next));
    cp_strlcpy(gu->env_name, jv_get_str(envs->items[next], "name", ""), sizeof gu->env_name);
    char werr[256];
    werr[0] = '\0';
    if (ws_save(gu->ws_path, gu->ws, werr, sizeof werr)) gui_set_status(gu, 0, "Environment: %s", gu->env_name);
    else gui_set_status(gu, 1, "Could not save environment: %s", werr);
}

/* ---- layout ---- */

typedef struct {
    int w, h;
    int side_w;
    int mx, mw;
    int method_x, method_y, method_w, method_h;
    int url_x, url_y, url_w, url_h;
    int send_x, send_y, send_w, send_h;
    int tab_y, tab_h, tab_x0, tab_w;
    int ed_x, ed_y, ed_w, ed_h;
    int resp_y, resp_status_h;
    int body_y, body_h;
    int status_y;
    int env_y, save_y;
} Layout;

static void layout_compute(const Gui *gu, Layout *L) {
    int w = gu->win_w, h = gu->win_h;
    memset(L, 0, sizeof *L);
    L->w = w;
    L->h = h;
    L->side_w = 250;
    L->mx = 266;
    L->mw = w - L->mx - 16;
    if (L->mw < 320) L->mw = w - L->mx - 4;
    L->method_x = L->mx;
    L->method_y = 46;
    L->method_w = 86;
    L->method_h = 30;
    L->send_w = 86;
    L->send_h = 30;
    L->send_x = L->mx + L->mw - L->send_w;
    L->send_y = 46;
    L->url_x = L->method_x + L->method_w + 8;
    L->url_y = 46;
    L->url_h = 30;
    L->url_w = L->send_x - 8 - L->url_x;
    L->tab_y = 88;
    L->tab_h = 24;
    L->tab_x0 = L->mx;
    L->tab_w = 80;
    L->ed_x = L->mx;
    L->ed_y = 118;
    L->ed_w = L->mw;
    L->resp_y = 384;
    if (L->resp_y > h - 200) L->resp_y = h - 200;
    if (L->resp_y < 260) L->resp_y = 260;
    L->ed_h = L->resp_y - 8 - L->ed_y;
    L->resp_status_h = 28;
    L->body_y = L->resp_y + L->resp_status_h + 4;
    L->status_y = h - 24;
    L->body_h = L->status_y - 6 - L->body_y;
    L->save_y = h - 24 - 34;
    L->env_y = h - 24 - 68;
}

static const char *g_tabs[] = {"Params", "Headers", "Body", "Auth", "Code"};
static const char *g_resp_tabs[] = {"Pretty", "Raw", "Headers"};

/* Draw a multi-line text block, returning the number of lines drawn. */
static int draw_text_block(Gui *gu, int x, int y, int maxw, int maxlines, const char *text, int r, int g, int b) {
    int row = 0;
    const char *p = text;
    while (p != NULL && *p != '\0' && row < maxlines) {
        const char *eol = strchr(p, '\n');
        size_t ll = eol != NULL ? (size_t)(eol - p) : strlen(p);
        if (ll > 0 && p[ll - 1] == '\r') ll--;
        char tmp[512];
        if (ll >= sizeof tmp) ll = sizeof tmp - 1;
        memcpy(tmp, p, ll);
        tmp[ll] = '\0';
        g_clip(gu, x, y + row * 14, maxw, tmp, r, g, b);
        row++;
        p = eol != NULL ? eol + 1 : NULL;
    }
    return row;
}

static void draw_button(Gui *gu, int x, int y, int w, int h, const char *label, int r, int g, int b) {
    g_box(gu, x, y, w, h, r, g, b, 20, 24, 34);
    int tw = (int)strlen(label) * 8;
    g_text(gu, x + (w - tw) / 2, y + (h - 8) / 2, label, 255, 255, 255);
}

static void draw_field(Gui *gu, int x, int y, int w, int h, const char *text, int focused, const char *placeholder, int show_caret) {
    g_box(gu, x, y, w, h, 255, 255, 255, focused ? 64 : 200, focused ? 120 : 206, focused ? 220 : 218);
    if (focused) {
        g_fill(gu, x, y, w, 2, 64, 120, 220);
        g_fill(gu, x, y + h - 2, w, 2, 64, 120, 220);
        g_fill(gu, x, y, 2, h, 64, 120, 220);
        g_fill(gu, x + w - 2, y, 2, h, 64, 120, 220);
    }
    if (text == NULL || text[0] == '\0') {
        if (placeholder != NULL) g_clip(gu, x + 8, y + (h - 8) / 2, w - 16, placeholder, 150, 156, 168);
    } else {
        g_clip(gu, x + 8, y + (h - 8) / 2, w - 16, text, 28, 32, 40);
    }
    if (show_caret) {
        int tw = (int)strlen(text != NULL ? text : "") * 8;
        if (tw < w - 16) g_fill(gu, x + 8 + tw + 1, y + 6, 2, h - 12, 64, 120, 220);
    }
}

static void gui_draw(Gui *gu) {
    Layout L;
    layout_compute(gu, &L);
    int w = L.w, h = L.h;
    g_fill(gu, 0, 0, w, h, 247, 248, 250);

    /* top bar */
    g_fill(gu, 0, 0, w, 34, 24, 28, 38);
    g_text(gu, 12, 12, "cpostman", 255, 142, 92);
    g_text(gu, 96, 12, "API development studio", 140, 150, 170);
    char right[640];
    snprintf(right, sizeof right, "workspace: %s   env: %s", path_basename(gu->ws_path), gu->env_name[0] ? gu->env_name : "none");
    g_clip(gu, w - (int)strlen(right) * 8 - 14, 12, 640, right, 170, 180, 198);

    /* sidebar */
    int sb_bottom = L.status_y;
    g_fill(gu, 0, 34, L.side_w, sb_bottom - 34, 30, 34, 46);
    g_text(gu, 12, 46, "COLLECTIONS", 255, 142, 92);
    int y = 64;
    gu->flat_y0 = y;
    int max_flat_rows = (L.env_y - 96 - 26) / 22 - 4;
    if (max_flat_rows < 1) max_flat_rows = 1;
    int shown_flat = gu->nflat < max_flat_rows ? gu->nflat : max_flat_rows;
    for (int i = 0; i < shown_flat; i++) {
        int ry = gu->flat_y0 + i * 22;
        if (i == gu->sel_flat) g_fill(gu, 0, ry - 3, L.side_w, 21, 58, 66, 92);
        int mr = 0, mg = 0, mb = 0;
        method_rgb(gu->flat_method[i], &mr, &mg, &mb);
        g_text(gu, 10, ry, gu->flat_method[i], mr, mg, mb);
        g_clip(gu, 70, ry, L.side_w - 78, gu->flat_label[i], 220, 226, 238);
    }
    int hist_hdr_y = gu->flat_y0 + gu->nflat * 22 + 14;
    if (hist_hdr_y > L.env_y - 70) hist_hdr_y = L.env_y - 70;
    gu->hist_y0 = hist_hdr_y + 18;
    g_text(gu, 12, hist_hdr_y, "HISTORY", 255, 142, 92);
    JVal *hist = jv_obj_get(gu->ws, "history");
    int nh = (hist != NULL && hist->type == J_ARR) ? hist->nitems : 0;
    int max_hist = (L.env_y - 8 - gu->hist_y0) / 18;
    if (max_hist < 0) max_hist = 0;
    if (nh > max_hist) nh = max_hist;
    gu->hist_rows = nh;
    for (int i = 0; i < nh; i++) {
        JVal *he = hist->items[i];
        int ry = gu->hist_y0 + i * 18;
        int mr = 0, mg = 0, mb = 0;
        method_rgb(jv_get_str(he, "method", "GET"), &mr, &mg, &mb);
        g_clip(gu, 10, ry, 36, jv_get_str(he, "method", ""), mr, mg, mb);
        int st = jv_get_int(he, "status", 0);
        char tail[180];
        const char *url = jv_get_str(he, "url", "");
        const char *scheme = strstr(url, "://");
        const char *pathp = scheme != NULL ? strchr(scheme + 3, '/') : url;
        snprintf(tail, sizeof tail, "%d %s", st, pathp != NULL ? pathp : "/");
        g_clip(gu, 50, ry, L.side_w - 58, tail, 190, 198, 214);
    }
    if (nh == 0) g_text(gu, 12, gu->hist_y0, "no requests yet", 110, 118, 136);

    /* env + save buttons */
    g_box(gu, 10, L.env_y, L.side_w - 20, 26, 44, 50, 68, 16, 20, 30);
    char envlbl[200];
    snprintf(envlbl, sizeof envlbl, "ENV: %s  (switch)", gu->env_name[0] ? gu->env_name : "none");
    g_clip(gu, 18, L.env_y + 9, L.side_w - 32, envlbl, 190, 220, 255);
    draw_button(gu, 10, L.save_y, L.side_w - 20, 26, "SAVE REQUEST", 62, 76, 108);

    /* request bar */
    int mr = 0, mg = 0, mb = 0;
    method_rgb(gu->method, &mr, &mg, &mb);
    draw_button(gu, L.method_x, L.method_y, L.method_w, L.method_h, gu->method, mr, mg, mb);
    draw_field(gu, L.url_x, L.url_y, L.url_w, L.url_h, gu->url, gu->focus == 1, "Enter request URL  (use {{variables}} from the environment)", gu->focus == 1);
    draw_button(gu, L.send_x, L.send_y, L.send_w, L.send_h, "SEND", 255, 108, 55);

    /* request tabs */
    for (int i = 0; i < 5; i++) {
        int tx = L.tab_x0 + i * L.tab_w;
        int sel = gu->req_tab == i;
        g_text(gu, tx + 10, L.tab_y + 7, g_tabs[i], sel ? 255 : 96, sel ? 108 : 104, sel ? 55 : 118);
        if (sel) g_fill(gu, tx + 4, L.tab_y + L.tab_h - 3, L.tab_w - 8, 3, 255, 108, 55);
    }
    g_clip(gu, L.mx + L.mw - 190, L.tab_y + 7, 190, "Cmd+Enter send · Cmd+S save", 150, 156, 168);

    /* editor panel */
    g_box(gu, L.ed_x, L.ed_y, L.ed_w, L.ed_h, 255, 255, 255, 202, 207, 218);
    int ex = L.ed_x + 12, ey = L.ed_y + 10;
    int ew = L.ed_w - 24, eh = L.ed_h - 20;
    if (gu->req_tab == 0) {
        g_text(gu, ex, ey, "QUERY PARAMS - key=value, one per line", 120, 128, 140);
        draw_text_block(gu, ex, ey + 20, ew, (eh - 28) / 14, gu->params_text, 28, 32, 40);
        if (gu->focus == 2) {
            /* caret */
            int lines = 0;
            for (const char *q = gu->params_text; *q; q++) if (*q == '\n') lines++;
            size_t len = strlen(gu->params_text);
            size_t last = len;
            if (len > 0) {
                const char *nl = strrchr(gu->params_text, '\n');
                last = nl != NULL ? (size_t)(gu->params_text + len - nl - 1) : len;
            }
            if (last < (size_t)(ew / 8)) g_fill(gu, ex + (int)last * 8 + 1, ey + 20 + lines * 14, 2, 11, 64, 120, 220);
        }
    } else if (gu->req_tab == 1) {
        g_text(gu, ex, ey, "REQUEST HEADERS - Name: value, one per line", 120, 128, 140);
        draw_text_block(gu, ex, ey + 20, ew, (eh - 28) / 14, gu->headers_text, 28, 32, 40);
    } else if (gu->req_tab == 2) {
        g_text(gu, ex, ey, "REQUEST BODY - {{variables}} are substituted on send", 120, 128, 140);
        char bm[64];
        snprintf(bm, sizeof bm, "BODY: %s", body_mode_name(gu->body_mode));
        g_box(gu, L.ed_x + L.ed_w - 128, L.ed_y + 6, 116, 18, 238, 241, 246, 202, 207, 218);
        g_text(gu, L.ed_x + L.ed_w - 120, L.ed_y + 11, bm, 60, 66, 82);
        draw_text_block(gu, ex, ey + 20, ew, (eh - 28) / 14, gu->body_text, 28, 32, 40);
    } else if (gu->req_tab == 3) {
        static const char *hints[] = {"No authentication", "Bearer token", "user:password", "Header-Name: value"};
        static const char *names[] = {"NONE", "BEARER", "BASIC", "API KEY"};
        g_text(gu, ex, ey, hints[gu->auth_mode], 120, 128, 140);
        char am[64];
        snprintf(am, sizeof am, "AUTH: %s", names[gu->auth_mode]);
        g_box(gu, L.ed_x + L.ed_w - 128, L.ed_y + 6, 116, 18, 238, 241, 246, 202, 207, 218);
        g_text(gu, L.ed_x + L.ed_w - 120, L.ed_y + 11, am, 60, 66, 82);
        if (gu->auth_mode != AUTH_NONE) {
            g_box(gu, ex, ey + 26, ew, 28, 255, 255, 255, gu->focus == 2 ? 64 : 202, gu->focus == 2 ? 120 : 207, gu->focus == 2 ? 220 : 218);
            if (gu->auth_text[0] == '\0') g_text(gu, ex + 8, ey + 36, hints[gu->auth_mode], 150, 156, 168);
            else g_clip(gu, ex + 8, ey + 36, ew - 16, gu->auth_text, 28, 32, 40);
        }
    } else {
        /* Code tab: curl snippet for the current editor state */
        Request *r = (Request *)calloc(1, sizeof(Request));
        ResolvedReq *rr = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
        char build_err[128];
        if (r != NULL && rr != NULL && gui_build_request(gu, r, build_err, sizeof build_err)) {
            KV vars[MAX_KV];
            int nv = 0;
            char err[128];
            char en[128];
            if (gu->ws != NULL) ws_pick_env(gu->ws, gu->env_name, vars, &nv, en, sizeof en, err, sizeof err);
            if (request_resolve(r, vars, nv, rr, err, sizeof err)) {
                SB snip;
                sb_init(&snip);
                curl_snippet(rr, &snip);
                g_text(gu, ex, ey, "CURL CODE SNIPPET", 120, 128, 140);
                draw_text_block(gu, ex, ey + 20, ew, (eh - 28) / 14, snip.data ? snip.data : "", 28, 32, 40);
                sb_free(&snip);
            } else {
                g_text(gu, ex, ey, "Fix the request to see its curl snippet:", 120, 128, 140);
                draw_text_block(gu, ex, ey + 20, ew, 4, err, 190, 60, 60);
            }
        }
        free(r);
        free(rr);
    }

    /* response panel */
    g_box(gu, L.mx, L.resp_y, L.mw, L.resp_status_h, 236, 239, 245, 202, 207, 218);
    if (!gu->has_resp) {
        g_text(gu, L.mx + 12, L.resp_y + 10, "RESPONSE - press SEND to run the request", 110, 118, 132);
    } else if (!gu->resp.ok) {
        g_fill(gu, L.mx + 4, L.resp_y + 4, 150, L.resp_status_h - 8, 208, 62, 62);
        g_text(gu, L.mx + 14, L.resp_y + 10, "ERROR", 255, 255, 255);
        g_clip(gu, L.mx + 162, L.resp_y + 10, 420, gu->resp.error, 190, 60, 60);
    } else {
        int sr = 0, sg = 0, sb = 0;
        status_rgb(gu->resp.status, &sr, &sg, &sb);
        char badge[20];
        snprintf(badge, sizeof badge, "%ld", gu->resp.status);
        g_fill(gu, L.mx + 4, L.resp_y + 4, 52, L.resp_status_h - 8, sr, sg, sb);
        g_text(gu, L.mx + 14, L.resp_y + 10, badge, 255, 255, 255);
        char meta[512];
        snprintf(meta, sizeof meta, "%s · %.1f ms · %zu bytes · %s", gu->resp.reason, gu->resp.total_ms, gu->resp.body_len,
                 gu->resp.content_type[0] ? gu->resp.content_type : "no content-type");
        g_clip(gu, L.mx + 64, L.resp_y + 10, L.mw - 64 - 190, meta, 40, 44, 54);
    }
    int rx = L.mx + L.mw - 3 * 62;
    for (int i = 0; i < 3; i++) {
        int sel = gu->resp_tab == i;
        g_text(gu, rx + i * 62, L.resp_y + 10, g_resp_tabs[i], sel ? 255 : 96, sel ? 108 : 104, sel ? 55 : 118);
        if (sel) g_fill(gu, rx + i * 62 - 2, L.resp_y + L.resp_status_h - 4, 52, 2, 255, 108, 55);
    }

    g_box(gu, L.mx, L.body_y, L.mw, L.body_h, 255, 255, 255, 202, 207, 218);
    if (gu->has_resp) {
        if (!gu->resp.ok) {
            g_text(gu, L.mx + 12, L.body_y + 10, "The request did not complete.", 190, 60, 60);
            g_clip(gu, L.mx + 12, L.body_y + 28, L.mw - 24, gu->resp.error, 40, 44, 54);
        } else {
            int visible = (L.body_h - 16) / 14;
            if (visible < 1) visible = 1;
            int max_scroll = g_resp_nlines - visible;
            if (max_scroll < 0) max_scroll = 0;
            if (gu->resp_scroll > max_scroll) gu->resp_scroll = max_scroll;
            if (gu->resp_scroll < 0) gu->resp_scroll = 0;
            for (int i = 0; i < visible && gu->resp_scroll + i < g_resp_nlines; i++) {
                CPLUS_NULLABLE const char *ln = g_resp_lines[gu->resp_scroll + i];
                if (ln != NULL) g_text(gu, L.mx + 12, L.body_y + 10 + i * 14, ln, 28, 32, 40);
            }
            if (g_resp_nlines > visible) {
                char sc[64];
                snprintf(sc, sizeof sc, "%d/%d lines", gu->resp_scroll + 1, g_resp_nlines);
                g_text(gu, L.mx + L.mw - 96, L.body_y + L.body_h - 12, sc, 150, 156, 168);
            }
        }
    } else {
        g_text(gu, L.mx + 12, L.body_y + 12, "1. Pick a request on the left or type a URL", 160, 166, 178);
        g_text(gu, L.mx + 12, L.body_y + 30, "2. Edit params / headers / body / auth", 160, 166, 178);
        g_text(gu, L.mx + 12, L.body_y + 48, "3. Press SEND - status, timing and pretty JSON appear here", 160, 166, 178);
    }

    /* status bar */
    g_fill(gu, 0, L.status_y, w, 24, 232, 235, 241);
    g_fill(gu, 0, L.status_y, w, 1, 205, 210, 220);
    int stc[3] = {60, 66, 82};
    if (gu->status_kind == 1) {
        stc[0] = 190;
        stc[1] = 50;
        stc[2] = 50;
    } else if (gu->status_kind == 2) {
        stc[0] = 30;
        stc[1] = 130;
        stc[2] = 76;
    }
    g_clip(gu, 10, L.status_y + 8, w - 360, gu->status[0] ? gu->status : "ready", stc[0], stc[1], stc[2]);
    g_clip(gu, w - 340, L.status_y + 8, 330, gu->ws_path, 130, 138, 152);
}

/* ---- events ---- */

static CPLUS_NULLABLE char *gui_focus_buf(Gui *gu, size_t *cap) {
    *cap = 0;
    if (gu->focus == 1) {
        *cap = sizeof gu->url;
        return gu->url;
    }
    if (gu->focus == 2) {
        if (gu->req_tab == 0) {
            *cap = sizeof gu->params_text;
            return gu->params_text;
        }
        if (gu->req_tab == 1) {
            *cap = sizeof gu->headers_text;
            return gu->headers_text;
        }
        if (gu->req_tab == 2) {
            *cap = sizeof gu->body_text;
            return gu->body_text;
        }
        if (gu->req_tab == 3) {
            *cap = sizeof gu->auth_text;
            return gu->auth_text;
        }
    }
    return NULL;
}

static void buf_backspace(char *s) {
    size_t n = strlen(s);
    if (n == 0) return;
    n--;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    s[n] = '\0';
}

static void gui_handle_click(Gui *gu, int mx, int my) {
    Layout L;
    layout_compute(gu, &L);
    if (mx < L.side_w) {
        /* sidebar */
        if (my >= gu->flat_y0 - 3 && gu->nflat > 0) {
            int row = (my - (gu->flat_y0 - 3)) / 22;
            if (row >= 0 && row < gu->nflat && my < gu->hist_y0 - 22) {
                gu->sel_flat = row;
                JVal *cols = jv_obj_get(gu->ws, "collections");
                JVal *c = cols != NULL ? cols->items[gu->flat_col[row]] : NULL;
                JVal *reqs = c != NULL ? jv_obj_get(c, "requests") : NULL;
                JVal *rq = reqs != NULL ? reqs->items[gu->flat_req[row]] : NULL;
                if (rq != NULL) gui_load_request(gu, rq);
                return;
            }
        }
        if (my >= gu->hist_y0 && gu->hist_rows > 0) {
            int row = (my - gu->hist_y0) / 18;
            JVal *hist = jv_obj_get(gu->ws, "history");
            if (row >= 0 && row < gu->hist_rows && hist != NULL && row < hist->nitems) {
                JVal *he = hist->items[row];
                cp_strlcpy(gu->method, jv_get_str(he, "method", "GET"), sizeof gu->method);
                cp_strlcpy(gu->url, jv_get_str(he, "url", ""), sizeof gu->url);
                gui_set_status(gu, 0, "Loaded history entry: %s %s", gu->method, gu->url);
                return;
            }
        }
        if (my >= L.env_y && my <= L.env_y + 26) {
            gui_cycle_env(gu);
            return;
        }
        if (my >= L.save_y && my <= L.save_y + 26) {
            gui_save_request(gu);
            return;
        }
        return;
    }
    if (my >= L.method_y && my <= L.method_y + L.method_h && mx >= L.method_x && mx <= L.method_x + L.method_w) {
        int idx = method_idx(gu->method);
        cp_strlcpy(gu->method, g_methods[(idx + 1) % N_METHODS], sizeof gu->method);
        return;
    }
    if (mx >= L.url_x && mx <= L.url_x + L.url_w && my >= L.url_y && my <= L.url_y + L.url_h) {
        gu->focus = 1;
        return;
    }
    if (mx >= L.send_x && mx <= L.send_x + L.send_w && my >= L.send_y && my <= L.send_y + L.send_h) {
        gui_do_send(gu);
        return;
    }
    if (my >= L.tab_y - 4 && my <= L.tab_y + L.tab_h + 2 && mx >= L.tab_x0) {
        int idx = (mx - L.tab_x0) / L.tab_w;
        if (idx >= 0 && idx < 5) {
            gu->req_tab = idx;
            if (idx == 4) gu->focus = 0;
            return;
        }
    }
    /* body mode / auth mode selector buttons */
    if (gu->req_tab == 2 && mx >= L.ed_x + L.ed_w - 128 && mx <= L.ed_x + L.ed_w - 12 && my >= L.ed_y + 4 && my <= L.ed_y + 26) {
        gu->body_mode = (gu->body_mode + 1) % 4;
        return;
    }
    if (gu->req_tab == 3 && mx >= L.ed_x + L.ed_w - 128 && mx <= L.ed_x + L.ed_w - 12 && my >= L.ed_y + 4 && my <= L.ed_y + 26) {
        gu->auth_mode = (gu->auth_mode + 1) % 4;
        return;
    }
    /* response tabs */
    int rx = L.mx + L.mw - 3 * 62;
    if (my >= L.resp_y && my <= L.resp_y + L.resp_status_h && mx >= rx) {
        int idx = (mx - rx) / 62;
        if (idx >= 0 && idx < 3) {
            gu->resp_tab = idx;
            gu->resp_scroll = 0;
            gui_refresh_response_view(gu);
            return;
        }
    }
    /* editor area focus */
    if (gu->req_tab <= 3 && mx >= L.ed_x && mx <= L.ed_x + L.ed_w && my >= L.ed_y && my <= L.ed_y + L.ed_h) {
        gu->focus = 2;
        return;
    }
    /* response body: click clears editor focus, lets arrow keys scroll */
    if (my >= L.body_y) {
        gu->focus = 0;
        return;
    }
}

static void gui_handle_text(Gui *gu, const char *t) {
    if (t == NULL || t[0] == '\0') return;
    size_t cap = 0;
    char *buf = gui_focus_buf(gu, &cap);
    if (buf == NULL) return;
    size_t l = strlen(buf);
    /* strip control chars (newlines come from Return) */
    for (const char *p = t; *p != '\0' && l + 1 < cap; p++) {
        if ((unsigned char)*p >= 0x20) buf[l++] = *p;
    }
    buf[l] = '\0';
}

static void gui_handle_key(Gui *gu, SDL_Keycode key, SDL_Keymod mod) {
    int cmd = (mod & SDL_KMOD_GUI) != 0 || (mod & SDL_KMOD_CTRL) != 0;
    if (cmd && (key == SDLK_RETURN || key == SDLK_KP_ENTER)) {
        gui_do_send(gu);
        return;
    }
    if (cmd && key == SDLK_S) {
        gui_save_request(gu);
        return;
    }
    if (key == SDLK_TAB) {
        if (gu->focus == 1) gu->focus = gu->req_tab <= 3 ? 2 : 1;
        else if (gu->focus == 2) gu->focus = 1;
        return;
    }
    if (key == SDLK_BACKSPACE) {
        size_t cap = 0;
        char *buf = gui_focus_buf(gu, &cap);
        if (buf != NULL) buf_backspace(buf);
        return;
    }
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
        if (gu->focus == 2 && (gu->req_tab == 0 || gu->req_tab == 1 || gu->req_tab == 2)) {
            size_t cap = 0;
            char *buf = gui_focus_buf(gu, &cap);
            if (buf != NULL) {
                size_t l = strlen(buf);
                if (l + 2 < cap) {
                    buf[l] = '\n';
                    buf[l + 1] = '\0';
                }
            }
        } else if (gu->focus == 1) {
            gui_do_send(gu);
        }
        return;
    }
    if (key == SDLK_UP) {
        if (gu->has_resp && gu->resp_scroll > 0) gu->resp_scroll--;
        return;
    }
    if (key == SDLK_DOWN) {
        if (gu->has_resp) gu->resp_scroll++;
        return;
    }
    if (key == SDLK_PAGEUP) {
        gu->resp_scroll -= 10;
        if (gu->resp_scroll < 0) gu->resp_scroll = 0;
        return;
    }
    if (key == SDLK_PAGEDOWN) {
        gu->resp_scroll += 10;
        return;
    }
    (void)cmd;
}

static int gui_run(const char *workspace_path, const char *shot_path, int run_on_start) {
    Gui *gu = &g_gui;
    memset(gu, 0, sizeof *gu);
    gu->sel_flat = -1;
    ws_path_default(gu->ws_path, sizeof gu->ws_path, workspace_path);
    if (shot_path != NULL && shot_path[0] != '\0') cp_strlcpy(gu->shot_path, shot_path, sizeof gu->shot_path);
    char err[512];
    err[0] = '\0';
    err[0] = '\0';
    gu->ws = ws_load(gu->ws_path, 1, NULL, err, sizeof err);
    if (gu->ws == NULL) {
        fprintf(stderr, "cpostman: %s\n", err);
        return 2;
    }
    if (!ws_save(gu->ws_path, gu->ws, err, sizeof err)) {
        fprintf(stderr, "cpostman: warning: %s\n", err);
    }
    KV vars[MAX_KV];
    int nv = 0;
    ws_pick_env(gu->ws, "", vars, &nv, gu->env_name, sizeof gu->env_name, err, sizeof err);
    gui_refresh_flat(gu);
    if (gu->nflat > 0) {
        gu->sel_flat = 0;
        JVal *cols = jv_obj_get(gu->ws, "collections");
        JVal *col = cols->items[gu->flat_col[0]];
        JVal *reqs = jv_obj_get(col, "requests");
        if (reqs != NULL && reqs->items != NULL && reqs->nitems > 0) gui_load_request(gu, reqs->items[gu->flat_req[0]]);
    } else {
        cp_strlcpy(gu->method, "GET", sizeof gu->method);
    }

    if (!cplus_gfx_open(&gu->g, "cpostman — API studio", 1280, 800)) {
        fprintf(stderr, "cpostman: could not open an SDL3 window (no display?)\n");
        jv_free(gu->ws);
        gu->ws = NULL;
        return 1;
    }
    SDL_StartTextInput(gu->g.window);
    SDL_GetWindowSize(gu->g.window, &gu->win_w, &gu->win_h);
    gui_refresh_response_view(gu);

    if (run_on_start && gu->nflat > 0) gui_do_send(gu);

    int running = 1;
    int frames = 0;
    int shot_tries = 0;
    SDL_SyncWindow(gu->g.window);
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_WINDOW_RESIZED) {
                gu->win_w = ev.window.data1;
                gu->win_h = ev.window.data2;
                gui_refresh_response_view(gu);
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                gui_handle_click(gu, (int)ev.button.x, (int)ev.button.y);
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                if (ev.wheel.y > 0) gu->resp_scroll -= 2;
                else if (ev.wheel.y < 0) gu->resp_scroll += 2;
                if (gu->resp_scroll < 0) gu->resp_scroll = 0;
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                gui_handle_text(gu, ev.text.text);
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keymod mod = SDL_GetModState();
                int cmd = (mod & SDL_KMOD_GUI) != 0 || (mod & SDL_KMOD_CTRL) != 0;
                if (ev.key.key == SDLK_ESCAPE) {
                    running = 0;
                } else if (cmd && ev.key.key == SDLK_Q) {
                    running = 0;
                } else {
                    gui_handle_key(gu, ev.key.key, mod);
                }
            }
        }
        gui_draw(gu);
        cplus_gfx_present(&gu->g);
        frames++;
        if (gu->shot_path[0] != '\0' && frames >= 8) {
            /* wait until the window is actually on screen; a compositor may
             * still hand back a blank frame right after mapping the window */
            SDL_Surface *shot = SDL_RenderReadPixels(gu->g.renderer, NULL);
            if (shot != NULL && shot_tries < 20) {
                int uniform = 1;
                const Uint8 *px = (const Uint8 *)shot->pixels;
                if (shot->pixels != NULL && shot->pitch > 0 && shot->h > 0) {
                    for (size_t off = 0; off + 4 <= (size_t)shot->pitch * (size_t)shot->h; off += 4096) {
                        if (memcmp(px + off, px, 4) != 0) {
                            uniform = 0;
                            break;
                        }
                    }
                }
                if (uniform && shot_tries < 19) {
                    shot_tries++;
                    SDL_DestroySurface(shot);
                    gui_draw(gu);
                    cplus_gfx_present(&gu->g);
                    SDL_Delay(60);
                    continue;
                }
                int ok = SDL_SavePNG(shot, gu->shot_path) ? 1 : 0;
                SDL_DestroySurface(shot);
                printf("shot: %s (%s)\n", gu->shot_path, ok ? "ok" : "failed");
                running = 0;
            } else if (shot != NULL) {
                SDL_DestroySurface(shot);
                fprintf(stderr, "cpostman: screenshot failed: %s\n", SDL_GetError());
                running = 0;
            } else {
                fprintf(stderr, "cpostman: screenshot failed: %s\n", SDL_GetError());
                running = 0;
            }
        }
        SDL_Delay(16);
    }
    cplus_gfx_close(&gu->g);
    gui_free_lines(gu);
    response_free(&gu->resp);
    jv_free(gu->ws);
    gu->ws = NULL;
    return 0;
}

static int gui_main(int argc, char **argv, int start) {
    char workspace[768];
    char shot[640];
    int run_now = 0;
    workspace[0] = '\0';
    shot[0] = '\0';
    for (int i = start; i < argc; i++) {
        if (strcmp(argv[i], "--workspace") == 0 && i + 1 < argc) {
            cp_strlcpy(workspace, argv[++i], sizeof workspace);
        } else if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            cp_strlcpy(shot, argv[++i], sizeof shot);
        } else if (strcmp(argv[i], "--run") == 0) {
            run_now = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: cpostman [gui] [--workspace FILE] [--shot FILE.png] [--run]\n");
            return 0;
        } else {
            fprintf(stderr, "cpostman: unknown option for gui: %s\n", argv[i]);
            return 2;
        }
    }
    return gui_run(workspace, shot, run_now);
}

/* ------------------------------------------------------------------ */
/* Entry point                                                         */
/* ------------------------------------------------------------------ */

static void print_help(FILE *out) {
    fprintf(out,
        "cpostman %s — API development studio in C+ (SDL3 GUI + libcurl)\n"
        "\n"
        "Usage: cpostman [command] [options]\n"
        "\n"
        "Commands:\n"
        "  gui                          open the studio window (default with no command)\n"
        "  send [options] <url>         send an HTTP request and print the response\n"
        "  snippet [options] <url>      print the curl code snippet without sending\n"
        "  collection list              list collections and their requests\n"
        "  collection show <name>       print one collection as JSON\n"
        "  collection run <col>/<req>   run a saved request\n"
        "  env list                     list environments and variables\n"
        "  env use <name>               make an environment active\n"
        "  env set <env> <key> <value>  set an environment variable\n"
        "  history list                 show recent requests\n"
        "  history clear                clear the request history\n"
        "  url parse <url>              parse a URL into scheme/host/port/path/query\n"
        "  bench [--iters N]            micro-benchmark the request layers (JSON)\n"
        "  selftest                     run the built-in unit checks\n"
        "\n"
        "Request options (send / snippet):\n"
        "  -X, --method METHOD          GET, POST, PUT, PATCH, DELETE, HEAD, OPTIONS\n"
        "  -H, --header 'Name: value'   add a request header (repeatable)\n"
        "  -q, --query 'key=value'      add a query parameter (repeatable)\n"
        "  -d, --data BODY              request body\n"
        "  --body-mode json|form|raw|none   body content type (default: auto)\n"
        "  --auth bearer:TOKEN | basic:USER:PASS | apikey:NAME:VALUE | apikey-query:NAME:VALUE\n"
        "  -k, --insecure               skip TLS certificate verification\n"
        "  --timeout SEC                request timeout in seconds (default 30)\n"
        "  --env NAME                   use a named environment from the workspace\n"
        "  --workspace FILE             workspace JSON file (default ~/.cpostman/workspace.json)\n"
        "  --pretty | --raw             pretty-print a JSON response (default) or print it verbatim\n"
        "  --json                       print the response as a JSON object\n"
        "  --no-history                 do not record the request in history\n"
        "\n"
        "  -h, --help                   show this help\n"
        "  -V, --version                show version\n"
        "  --selftest                   run the built-in checks\n"
        "\n"
        "Environment: CPOSTMAN_WORKSPACE overrides the workspace path.\n",
        CPOSTMAN_VERSION);
}

int main(int argc, char **argv) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    if (argc >= 2) {
        const char *cmd = argv[1];
        if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
            print_help(stdout);
            curl_global_cleanup();
            return 0;
        }
        if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
            printf("cpostman %s (C+ API development studio; SDL3 GUI, libcurl %s)\n", CPOSTMAN_VERSION, curl_version());
            curl_global_cleanup();
            return 0;
        }
        if (strcmp(cmd, "--selftest") == 0 || strcmp(cmd, "selftest") == 0) {
            int rc = selftest();
            curl_global_cleanup();
            return rc;
        }
        if (strcmp(cmd, "bench") == 0) {
            int rc = cmd_bench(argc, argv, 2);
            curl_global_cleanup();
            return rc;
        }
        if (strcmp(cmd, "send") == 0) {
            int rc = cmd_send(argc, argv, 2, 0);
            curl_global_cleanup();
            return rc;
        }
        if (strcmp(cmd, "snippet") == 0) {
            int rc = cmd_send(argc, argv, 2, 1);
            curl_global_cleanup();
            return rc;
        }
        if (strcmp(cmd, "url") == 0) {
            int rc = cmd_url(argc, argv, 2);
            curl_global_cleanup();
            return rc;
        }
        if (strcmp(cmd, "collection") == 0) {
            int rc = cmd_collection(argc, argv, 2);
            curl_global_cleanup();
            return rc;
        }
        if (strcmp(cmd, "env") == 0) {
            int rc = cmd_env(argc, argv, 2);
            curl_global_cleanup();
            return rc;
        }
        if (strcmp(cmd, "history") == 0) {
            int rc = cmd_history(argc, argv, 2);
            curl_global_cleanup();
            return rc;
        }
        if (strcmp(cmd, "gui") == 0 || strcmp(cmd, "studio") == 0) {
            int rc = gui_main(argc, argv, 2);
            return rc;
        }
        if (cmd[0] != '-') {
            fprintf(stderr, "cpostman: unknown command: %s (try --help)\n", cmd);
            curl_global_cleanup();
            return 2;
        }
    }
    int rc = gui_main(argc, argv, 1);
    return rc;
}


