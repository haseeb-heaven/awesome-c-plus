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
#include "stdlib/arena.hp"
#include "stdlib/ctl/vector.hp"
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

class SB {
    char *data;
    size_t len;
    size_t cap;

    SB() {
        this->cap = 256;
        this->len = 0;
        this->data = (char *)malloc(this->cap);
        if (this->data != NULL) this->data[0] = '\0';
    }

    void drop(void) {
        free(this->data);
        this->data = NULL;
        this->len = 0;
        this->cap = 0;
    }

    void reserve(size_t extra) {
        if (this->data == NULL) {
            this->cap = 256;
            this->data = (char *)malloc(this->cap);
            if (this->data == NULL) {
                this->cap = 0;
                return;
            }
            this->data[0] = '\0';
        }
        if (this->len + extra + 1 > this->cap) {
            size_t nc = this->cap ? this->cap : 256;
            while (nc < this->len + extra + 1) nc *= 2;
            char *nd = (char *)realloc(this->data, nc);
            if (nd == NULL) return;
            this->data = nd;
            this->cap = nc;
        }
    }

    void append_n(const char *s, size_t n) {
        this->reserve(n);
        if (this->data == NULL) return;
        memcpy(this->data + this->len, s, n);
        this->len += n;
        this->data[this->len] = '\0';
    }

    void append(CPLUS_NULLABLE const char *s) {
        if (s != NULL) this->append_n(s, strlen(s));
    }

    void push(char c) {
        this->append_n(&c, 1);
    }

    void put_u8(unsigned byte) {
        this->reserve(1);
        if (this->data == NULL) return;
        int sv = (int)(byte & 0xFFu);
        if (sv >= 128) sv -= 256;
        this->data[this->len] = (char)sv;
        this->len++;
        this->data[this->len] = '\0';
    }

    void utf8(unsigned cp) {
        if (cp <= 0x7F) {
            this->put_u8(cp);
        } else if (cp <= 0x7FF) {
            this->put_u8(0xC0u | (cp >> 6));
            this->put_u8(0x80u | (cp & 0x3Fu));
        } else if (cp <= 0xFFFF) {
            this->put_u8(0xE0u | (cp >> 12));
            this->put_u8(0x80u | ((cp >> 6) & 0x3Fu));
            this->put_u8(0x80u | (cp & 0x3Fu));
        } else {
            this->put_u8(0xF0u | (cp >> 18));
            this->put_u8(0x80u | ((cp >> 12) & 0x3Fu));
            this->put_u8(0x80u | ((cp >> 6) & 0x3Fu));
            this->put_u8(0x80u | (cp & 0x3Fu));
        }
    }

    void printf(const char *fmt, ...) {
        char tmp[1024];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
        va_end(ap);
        if (n <= 0) return;
        if ((size_t)n < sizeof tmp) {
            this->append_n(tmp, (size_t)n);
            return;
        }
        char *big = (char *)malloc((size_t)n + 1);
        if (big == NULL) return;
        va_start(ap, fmt);
        vsnprintf(big, (size_t)n + 1, fmt, ap);
        va_end(ap);
        this->append_n(big, (size_t)n);
        free(big);
    }

    const char *cstr(void) {
        return this->data == NULL ? "" : this->data;
    }

    size_t size(void) {
        return this->len;
    }

    char *take(void) {
        char *r = this->data;
        this->data = NULL;
        this->len = 0;
        this->cap = 0;
        return r;
    }
};

static void sb_append_ptr(SB *b, const char *s) {
    b->append(s);
}

static void sb_printf_ptr(SB *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n < sizeof tmp) {
        b->append_n(tmp, (size_t)n);
        return;
    }
    char *big = (char *)malloc((size_t)n + 1);
    if (big == NULL) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->append_n(big, (size_t)n);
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

class JVal {
public:
    int type;
    double num;
    int bval;
    char *str;
    struct JVal **items;
    int nitems;
    int cap;
    char **keys;
    struct JVal **vals;
    int nmembers;
    int mcap;

    void clear(void) {
        if (this->type == J_STR) {
            free(this->str);
            this->str = NULL;
        } else if (this->type == J_ARR) {
            for (int i = 0; i < this->nitems; i++) {
                if (this->items[i] != NULL) {
                    this->items[i]->clear();
                    free(this->items[i]);
                }
            }
            free(this->items);
            this->items = NULL;
            this->nitems = 0;
            this->cap = 0;
        } else if (this->type == J_OBJ) {
            for (int i = 0; i < this->nmembers; i++) {
                free(this->keys[i]);
                if (this->vals[i] != NULL) {
                    this->vals[i]->clear();
                    free(this->vals[i]);
                }
            }
            free(this->keys);
            free(this->vals);
            this->keys = NULL;
            this->vals = NULL;
            this->nmembers = 0;
            this->mcap = 0;
        }
        this->type = J_NULL;
    }

    void init(int t) {
        this->type = t;
        this->num = 0.0;
        this->bval = 0;
        this->str = NULL;
        this->items = NULL;
        this->nitems = 0;
        this->cap = 0;
        this->keys = NULL;
        this->vals = NULL;
        this->nmembers = 0;
        this->mcap = 0;
    }

    void drop(void) {
        this->clear();
    }

    void arr_push(struct JVal *item) {
        if (this->type != J_ARR) {
            if (item != NULL) free(item);
            return;
        }
        if (this->nitems == this->cap) {
            int nc = this->cap ? this->cap * 2 : 4;
            struct JVal **ni = (struct JVal **)realloc(this->items, sizeof(struct JVal *) * (size_t)nc);
            if (ni == NULL) {
                if (item != NULL) free(item);
                return;
            }
            this->items = ni;
            this->cap = nc;
        }
        this->items[this->nitems] = item;
        this->nitems++;
    }

    void arr_prepend(struct JVal *item, int max_items) {
        if (this->type != J_ARR) {
            if (item != NULL) free(item);
            return;
        }
        if (max_items > 0 && this->nitems >= max_items) {
            if (this->items[this->nitems - 1] != NULL) {
                this->items[this->nitems - 1]->clear();
                free(this->items[this->nitems - 1]);
            }
            this->nitems--;
        }
        if (this->nitems + 1 > this->cap) {
            int nc = this->cap ? this->cap * 2 : 4;
            struct JVal **ni = (struct JVal **)realloc(this->items, sizeof(struct JVal *) * (size_t)nc);
            if (ni == NULL) {
                if (item != NULL) free(item);
                return;
            }
            this->items = ni;
            this->cap = nc;
        }
        for (int i = this->nitems; i > 0; i--) this->items[i] = this->items[i - 1];
        this->items[0] = item;
        this->nitems++;
    }

    void obj_set(const char *key, struct JVal *val) {
        if (this->type != J_OBJ) {
            if (val != NULL) free(val);
            return;
        }
        for (int i = 0; i < this->nmembers; i++) {
            if (strcmp(this->keys[i], key) == 0) {
                if (this->vals[i] != NULL) { this->vals[i]->clear(); free(this->vals[i]); }
                this->vals[i] = val;
                return;
            }
        }
        if (this->nmembers == this->mcap) {
            int nc = this->mcap ? this->mcap * 2 : 4;
            char **nk = (char **)realloc(this->keys, sizeof(char *) * (size_t)nc);
            if (nk == NULL) {
                if (val != NULL) free(val);
                return;
            }
            this->keys = nk;
            struct JVal **nv = (struct JVal **)realloc(this->vals, sizeof(struct JVal *) * (size_t)nc);
            if (nv == NULL) {
                if (val != NULL) free(val);
                return;
            }
            this->vals = nv;
            this->mcap = nc;
        }
        this->keys[this->nmembers] = cp_strdup(key);
        this->vals[this->nmembers] = val;
        this->nmembers++;
    }

    struct JVal * CPLUS_NULLABLE obj_get(const char *key) {
        if (this->type != J_OBJ) return NULL;
        for (int i = 0; i < this->nmembers; i++) {
            if (strcmp(this->keys[i], key) == 0) return this->vals[i];
        }
        return NULL;
    }

    const char *get_str(const char *key, const char *def) {
        struct JVal *v = this->obj_get(key);
        return (v != NULL && v->type == J_STR) ? v->str : def;
    }

    int get_bool(const char *key, int def) {
        struct JVal *v = this->obj_get(key);
        if (v == NULL) return def;
        if (v->type == J_BOOL) return v->bval;
        if (v->type == J_NUM) return v->num != 0.0;
        return def;
    }

    int get_int(const char *key, int def) {
        struct JVal *v = this->obj_get(key);
        return (v != NULL && v->type == J_NUM) ? (int)v->num : def;
    }
};

static CPLUS_NULLABLE JVal *jv_new(int type) {
    JVal *v = (JVal *)calloc(1, sizeof(JVal));
    if (v != NULL) v->init(type);
    return v;
}

static void jv_free(CPLUS_NULLABLE JVal *v) {
    if (v == NULL) return;
    v->clear();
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

class JParser {
public:
    const char *p;
    char err[192];
    int failed;

    JParser(CPLUS_NULLABLE const char *text) {
        this->p = text == NULL ? "" : text;
        this->err[0] = '\0';
        this->failed = 0;
    }

    void set_err(const char *msg) {
        if (!this->failed) cp_strlcpy(this->err, msg, sizeof this->err);
        this->failed = 1;
    }

    void ws(void) {
        while (*this->p == ' ' || *this->p == '\t' || *this->p == '\n' || *this->p == '\r') this->p++;
    }

    CPLUS_NULLABLE char *string_raw(void) {
        if (*this->p != '"') {
            this->set_err("expected string");
            return NULL;
        }
        this->p++;
        SB b = SB();
        while (*this->p != '\0' && *this->p != '"') {
            unsigned char c = (unsigned char)*this->p++;
            if (c == '\\') {
                char e = *this->p++;
                switch (e) {
                    case '"': b.push('"'); break;
                    case '\\': b.push('\\'); break;
                    case '/': b.push('/'); break;
                    case 'b': b.push('\b'); break;
                    case 'f': b.push('\f'); break;
                    case 'n': b.push('\n'); break;
                    case 'r': b.push('\r'); break;
                    case 't': b.push('\t'); break;
                    case 'u': {
                        unsigned cp = 0;
                        if (!jp_hex4(this->p, &cp)) {
                            this->set_err("bad \\u escape");
                            b.drop();
                            return NULL;
                        }
                        this->p += 4;
                        if (cp >= 0xD800 && cp <= 0xDBFF && this->p[0] == '\\' && this->p[1] == 'u') {
                            unsigned lo = 0;
                            if (jp_hex4(this->p + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                                this->p += 6;
                            }
                        }
                        b.utf8(cp);
                        break;
                    }
                    default:
                        this->set_err("bad string escape");
                        b.drop();
                        return NULL;
                }
            } else if (c < 0x20) {
                this->set_err("control character in string");
                b.drop();
                return NULL;
            } else {
                b.push((char)c);
            }
        }
        if (*this->p != '"') {
            this->set_err("unterminated string");
            b.drop();
            return NULL;
        }
        this->p++;
        return b.take();
    }

    CPLUS_NULLABLE JVal *array(int depth) {
        this->p++;
        JVal *a = jv_arr_new();
        if (a == NULL) {
            this->set_err("out of memory");
            return NULL;
        }
        this->ws();
        if (*this->p == ']') {
            this->p++;
            return a;
        }
        for (;;) {
            JVal *v = this->value(depth + 1);
            if (v == NULL) {
                jv_free(a);
                return NULL;
            }
            a->arr_push(v);
            this->ws();
            if (*this->p == ',') {
                this->p++;
                continue;
            }
            if (*this->p == ']') {
                this->p++;
                return a;
            }
            this->set_err("expected ',' or ']' in array");
            jv_free(a);
            return NULL;
        }
    }

    CPLUS_NULLABLE JVal *object(int depth) {
        this->p++;
        JVal *o = jv_obj_new();
        if (o == NULL) {
            this->set_err("out of memory");
            return NULL;
        }
        this->ws();
        if (*this->p == '}') {
            this->p++;
            return o;
        }
        for (;;) {
            this->ws();
            char *key = this->string_raw();
            if (key == NULL) {
                jv_free(o);
                return NULL;
            }
            this->ws();
            if (*this->p != ':') {
                this->set_err("expected ':' after object key");
                free(key);
                jv_free(o);
                return NULL;
            }
            this->p++;
            JVal *v = this->value(depth + 1);
            if (v == NULL) {
                free(key);
                jv_free(o);
                return NULL;
            }
            o->obj_set(key, v);
            free(key);
            this->ws();
            if (*this->p == ',') {
                this->p++;
                continue;
            }
            if (*this->p == '}') {
                this->p++;
                return o;
            }
            this->set_err("expected ',' or '}' in object");
            jv_free(o);
            return NULL;
        }
    }

    CPLUS_NULLABLE JVal *value(int depth) {
        if (depth > 64) {
            this->set_err("nesting too deep");
            return NULL;
        }
        this->ws();
        char c = *this->p;
        if (c == '{') return this->object(depth);
        if (c == '[') return this->array(depth);
        if (c == '"') {
            char *s = this->string_raw();
            if (s == NULL) return NULL;
            JVal *v = jv_new(J_STR);
            if (v == NULL) {
                free(s);
                return NULL;
            }
            v->str = s;
            return v;
        }
        if (strncmp(this->p, "true", 4) == 0) {
            this->p += 4;
            return jv_bool_new(1);
        }
        if (strncmp(this->p, "false", 5) == 0) {
            this->p += 5;
            return jv_bool_new(0);
        }
        if (strncmp(this->p, "null", 4) == 0) {
            this->p += 4;
            return jv_new(J_NULL);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            CPLUS_NULLABLE char *end = NULL;
            double d = strtod(this->p, &end);
            if (end == this->p) {
                this->set_err("bad number");
                return NULL;
            }
            this->p = end;
            return jv_num_new(d);
        }
        this->set_err("unexpected token");
        return NULL;
    }
};

static CPLUS_NULLABLE JVal *json_parse(const char *text, CPLUS_NULLABLE char *err, size_t errcap) {
    JParser jp = JParser(text);
    JVal *v = jp.value(0);
    if (v != NULL) {
        jp.ws();
        if (*jp.p != '\0') {
            jp.set_err("trailing characters after JSON value");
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
    b->push('"');
    if (s != NULL) {
        for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
            unsigned char c = *p;
            switch (c) {
                case '"': b->append("\\\""); break;
                case '\\': b->append("\\\\"); break;
                case '\b': b->append("\\b"); break;
                case '\f': b->append("\\f"); break;
                case '\n': b->append("\\n"); break;
                case '\r': b->append("\\r"); break;
                case '\t': b->append("\\t"); break;
                default:
                    if (c < 0x20) b->printf("\\u%04x", (unsigned)c);
                    else b->push((char)c);
            }
        }
    }
    b->push('"');
}

static void json_indent(SB *b, int level) {
    for (int i = 0; i < level * 2; i++) b->push(' ');
}

static void json_write_into(SB *b, const JVal *v, int pretty, int level) {
    if (v == NULL) {
        b->append("null");
        return;
    }
    switch (v->type) {
        case J_NULL: b->append("null"); break;
        case J_BOOL: b->append(v->bval ? "true" : "false"); break;
        case J_NUM: {
            long long ll = (long long)v->num;
            if (v->num == (double)ll && v->num > -9e15 && v->num < 9e15)
                b->printf("%lld", ll);
            else
                b->printf("%.15g", v->num);
            break;
        }
        case J_STR: json_escape_into(b, v->str); break;
        case J_ARR: {
            if (v->nitems == 0) {
                b->append("[]");
                break;
            }
            b->push('[');
            for (int i = 0; i < v->nitems; i++) {
                if (i > 0) b->push(',');
                if (pretty) {
                    b->push('\n');
                    json_indent(b, level + 1);
                }
                json_write_into(b, v->items[i], pretty, level + 1);
            }
            if (pretty) {
                b->push('\n');
                json_indent(b, level);
            }
            b->push(']');
            break;
        }
        case J_OBJ: {
            if (v->nmembers == 0) {
                b->append("{}");
                break;
            }
            b->push('{');
            for (int i = 0; i < v->nmembers; i++) {
                if (i > 0) b->push(',');
                if (pretty) {
                    b->push('\n');
                    json_indent(b, level + 1);
                }
                json_escape_into(b, v->keys[i]);
                b->push(':');
                if (pretty) b->push(' ');
                json_write_into(b, v->vals[i], pretty, level + 1);
            }
            if (pretty) {
                b->push('\n');
                json_indent(b, level);
            }
            b->push('}');
            break;
        }
        default: b->append("null"); break;
    }
}

static CPLUS_NULLABLE char *json_to_text(const JVal *v, int pretty) {
    SB b = SB();
    json_write_into(&b, v, pretty, 0);
    return b.take();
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
        out->push(tbl[(v >> 18) & 63]);
        out->push(tbl[(v >> 12) & 63]);
        out->push(tbl[(v >> 6) & 63]);
        out->push(tbl[v & 63]);
        i += 3;
    }
    if (i + 1 == len) {
        unsigned v = (unsigned)in[i] << 16;
        out->push(tbl[(v >> 18) & 63]);
        out->push(tbl[(v >> 12) & 63]);
        out->append("==");
    } else if (i + 2 == len) {
        unsigned v = ((unsigned)in[i] << 16) | ((unsigned)in[i + 1] << 8);
        out->push(tbl[(v >> 18) & 63]);
        out->push(tbl[(v >> 12) & 63]);
        out->push(tbl[(v >> 6) & 63]);
        out->push('=');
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
            out->push((char)c);
        } else {
            out->printf("%%%02X", (unsigned)c);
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
            out->push((char)((hi << 4) | lo));
            p += 2;
        } else if (*p == '+') {
            out->push(' ');
        } else {
            out->push(*p);
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Key/value list + environments                                       */
/* ------------------------------------------------------------------ */

class KV {
public:
    char key[KV_KEY];
    char value[KV_VAL];
    int enabled;

    KV() {
        this->key[0] = '\0';
        this->value[0] = '\0';
        this->enabled = 0;
    }

    void set(CPLUS_NULLABLE const char *key, CPLUS_NULLABLE const char *value, int enabled) {
        cp_strlcpy(this->key, key == NULL ? "" : key, sizeof this->key);
        cp_strlcpy(this->value, value == NULL ? "" : value, sizeof this->value);
        this->enabled = enabled;
    }
};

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
            out->append(val);
            p = end + 2;
        } else {
            out->push(*p);
            p++;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* URL parsing and query handling                                      */
/* ------------------------------------------------------------------ */

class Url {
public:
    char scheme[16];
    char host[256];
    int port;
    char path[URL_CAP];
    char query[URL_CAP];
    int valid;
    char error[160];

    Url() {
        this->scheme[0] = '\0';
        this->host[0] = '\0';
        this->port = 0;
        this->path[0] = '\0';
        this->query[0] = '\0';
        this->valid = 0;
        this->error[0] = '\0';
    }

    int parse(const char *in) {
            this->scheme[0] = '\0';
            this->host[0] = '\0';
            this->port = 0;
            this->path[0] = '\0';
            this->query[0] = '\0';
            this->valid = 0;
            this->error[0] = '\0';
            cp_strlcpy(this->path, "/", sizeof this->path);
        if (in == NULL) {
            cp_strlcpy(this->error, "empty URL", sizeof this->error);
            return 0;
        }
        while (isspace((unsigned char)*in)) in++;
        size_t len = strlen(in);
        while (len > 0 && isspace((unsigned char)in[len - 1])) len--;
        if (len == 0) {
            cp_strlcpy(this->error, "empty URL", sizeof this->error);
            return 0;
        }
        char buf[URL_CAP * 2];
        if (len >= sizeof buf) {
            cp_strlcpy(this->error, "URL too long", sizeof this->error);
            return 0;
        }
        memcpy(buf, in, len);
        buf[len] = '\0';

        char *rest = buf;
        char *sep = strstr(buf, "://");
        if (sep != NULL) {
            size_t sl = (size_t)(sep - buf);
            if (sl == 0 || sl >= sizeof this->scheme) {
                cp_strlcpy(this->error, "invalid scheme", sizeof this->error);
                return 0;
            }
            for (size_t i = 0; i < sl; i++) {
                char c = (char)tolower((unsigned char)buf[i]);
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.')) {
                    cp_strlcpy(this->error, "invalid scheme", sizeof this->error);
                    return 0;
                }
                this->scheme[i] = c;
            }
            this->scheme[sl] = '\0';
            rest = sep + 3;
        } else {
            cp_strlcpy(this->scheme, "http", sizeof this->scheme);
        }
        if (strcmp(this->scheme, "http") != 0 && strcmp(this->scheme, "https") != 0) {
            snprintf(this->error, sizeof this->error, "unsupported scheme: %s", this->scheme);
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
                cp_strlcpy(this->error, "unterminated IPv6 host", sizeof this->error);
                return 0;
            }
            size_t hl = (size_t)(rb - (p + 1));
            if (hl >= sizeof this->host) {
                cp_strlcpy(this->error, "host too long", sizeof this->error);
                return 0;
            }
            memcpy(this->host, p + 1, hl);
            this->host[hl] = '\0';
            if (rb[1] == ':') port_str = rb + 2;
            else if (rb[1] != '\0') {
                cp_strlcpy(this->error, "invalid IPv6 host", sizeof this->error);
                return 0;
            }
        } else {
            char *colon = strrchr(p, ':');
            if (colon != NULL) {
                *colon = '\0';
                port_str = colon + 1;
            }
            if (p[0] == '\0') {
                cp_strlcpy(this->error, "missing host", sizeof this->error);
                return 0;
            }
            if (strlen(p) >= sizeof this->host) {
                cp_strlcpy(this->error, "host too long", sizeof this->error);
                return 0;
            }
            cp_strlcpy(this->host, p, sizeof this->host);
            /* lower-case the host for canonical output */
            for (size_t hi = 0; this->host[hi] != '\0'; hi++) this->host[hi] = (char)tolower((unsigned char)this->host[hi]);
        }
        if (port_str != NULL) {
            if (port_str[0] == '\0') {
                cp_strlcpy(this->error, "empty port", sizeof this->error);
                return 0;
            }
            long port = 0;
            for (char *q = port_str; *q != '\0'; q++) {
                if (!isdigit((unsigned char)*q)) {
                    cp_strlcpy(this->error, "port is not a number", sizeof this->error);
                    return 0;
                }
                port = port * 10 + (*q - '0');
                if (port > 65535) break;
            }
            if (port < 1 || port > 65535) {
                cp_strlcpy(this->error, "port out of range (1-65535)", sizeof this->error);
                return 0;
            }
            this->port = (int)port;
        }
        *authority_end = saved;
        p = authority_end;

        /* fragment is ignored (never sent to the server) */
        char *hash = strchr(p, '#');
        if (hash != NULL) *hash = '\0';
        char *qmark = strchr(p, '?');
        if (qmark != NULL) {
            *qmark = '\0';
            cp_strlcpy(this->query, qmark + 1, sizeof this->query);
        }
        if (*p == '\0') {
            cp_strlcpy(this->path, "/", sizeof this->path);
        } else if (p[0] == '/') {
            cp_strlcpy(this->path, p, sizeof this->path);
        } else {
            /* e.g. "http://host?x=1" leaves p at '\0'; anything else is malformed */
            cp_strlcpy(this->error, "invalid path", sizeof this->error);
            return 0;
        }
        /* reject raw spaces/control characters in the request target */
        for (const char *c = this->path; *c != '\0'; c++) {
            if ((unsigned char)*c <= 0x20 || (unsigned char)*c == 0x7F) {
                cp_strlcpy(this->error, "invalid character in URL path", sizeof this->error);
                return 0;
            }
        }
        this->valid = 1;
        return 1;
    }

    int default_port(void) {
        if (strcmp(this->scheme, "https") == 0) return 443;
        return 80;
    }

    void origin(SB *out) {
        sb_printf_ptr(out, "%s://%s", this->scheme, this->host);
        if (this->port != 0 && this->port != this->default_port()) sb_printf_ptr(out, ":%d", this->port);
    }

    void port_explicit(char *buf, size_t cap) {
        if (this->port != 0) snprintf(buf, cap, "%d", this->port);
        else buf[0] = '\0';
    }

};

static void decode_slice(SB *out, const char *a, const char *b) {
    for (const char *c = a; c < b; c++) {
        if (*c == '+') {
            out->push(' ');
        } else if (*c == '%' && c + 2 < b && hexval((unsigned char)c[1]) >= 0 && hexval((unsigned char)c[2]) >= 0) {
            out->push((char)((hexval((unsigned char)c[1]) << 4) | hexval((unsigned char)c[2])));
            c += 2;
        } else {
            out->push(*c);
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
            SB k = SB();
    SB v = SB();
            if (eq != NULL) {
                decode_slice(&k, p, eq);
                decode_slice(&v, eq + 1, seg_end);
            } else {
                decode_slice(&k, p, seg_end);
            }
            out[n].set(k.cstr(), v.cstr(), 1);
            n++;
            k.drop();
            v.drop();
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

static JVal *ws_kv_array(const KV *kv, int n) {
    JVal *a = jv_arr_new();
    for (int i = 0; i < n; i++) {
        JVal *o = jv_obj_new();
        o->obj_set("key", jv_str_new(kv[i].key));
        o->obj_set("value", jv_str_new(kv[i].value));
        o->obj_set("enabled", jv_bool_new(kv[i].enabled));
        a->arr_push(o);
    }
    return a;
}

static void ws_kv_array_read(const JVal *arr, KV *out, int *n, int max) {
    *n = 0;
    if (arr == NULL || arr->type != J_ARR) return;
    for (int i = 0; i < arr->nitems && *n < max; i++) {
        JVal *o = arr->items[i];
        if (o == NULL || o->type != J_OBJ) continue;
        out[*n].set(o->get_str("key", ""), o->get_str("value", ""), o->get_bool("enabled", 1));
        (*n)++;
    }
}

/* Shell-quote a string for a curl command line. */
static void curl_quote(SB *out, const char *s) {
    out->push('\'');
    for (const char *p = s == NULL ? "" : s; *p != '\0'; p++) {
        if (*p == '\'') out->append("'\\''");
        else out->push(*p);
    }
    out->push('\'');
}


class ResolvedReq {
public:
    char method[12];
    char url[URL_CAP * 2];
    char headers[MAX_KV * 2][1200];
    int nheaders;
    char body[BODY_CAP * 2];
    int has_body;
    int insecure;
    int timeout_s;
    char content_type[128];

    ResolvedReq() {
        this->method[0] = '\0';
        this->url[0] = '\0';
        this->nheaders = 0;
        this->body[0] = '\0';
        this->has_body = 0;
        this->insecure = 0;
        this->timeout_s = 0;
        this->content_type[0] = '\0';
    }

    void reset_state(void) {
        this->method[0] = '\0';
        this->url[0] = '\0';
        this->nheaders = 0;
        this->body[0] = '\0';
        this->has_body = 0;
        this->insecure = 0;
        this->timeout_s = 0;
        this->content_type[0] = '\0';
    }

    void add_header(const char *name, const char *value) {
        if (this->nheaders >= MAX_KV * 2) return;
        snprintf(this->headers[this->nheaders], sizeof this->headers[0], "%s: %s", name, value);
        this->nheaders++;
    }

    int has_line(const char *line) {
        for (int i = 0; i < this->nheaders; i++) {
            if (strcmp(this->headers[i], line) == 0) return 1;
        }
        return 0;
    }

    int has_header(const char *name) {
        size_t nl = strlen(name);
        for (int i = 0; i < this->nheaders; i++) {
            if (strncasecmp(this->headers[i], name, nl) == 0 && this->headers[i][nl] == ':') return 1;
        }
        return 0;
    }

    void snippet(SB *out) {
        sb_printf_ptr(out, "curl -X %s ", this->method);
        curl_quote(out, this->url);
        for (int i = 0; i < this->nheaders; i++) {
            sb_append_ptr(out, " \\\n  -H ");
            curl_quote(out, this->headers[i]);
        }
        if (this->has_body && this->body[0] != '\0') {
            sb_append_ptr(out, " \\\n  --data ");
            curl_quote(out, this->body);
        }
        if (this->insecure) sb_append_ptr(out, " \\\n  --insecure");
        sb_printf_ptr(out, " \\\n  --max-time %d", this->timeout_s > 0 ? this->timeout_s : 30);
    }
};

static void resolved_reset_state(ResolvedReq *rr) {
    rr->reset_state();
}

static void resolved_add_header(ResolvedReq *rr, const char *name, const char *value) {
    rr->add_header(name, value);
}

static int resolved_has_header(ResolvedReq *rr, const char *name) {
    return rr->has_header(name);
}

class Request {
public:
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

    Request() {
        this->name[0] = '\0';
        cp_strlcpy(this->method, "GET", sizeof this->method);
        this->url[0] = '\0';
        this->nheaders = 0;
        this->nquery = 0;
        this->body_mode = BODY_NONE;
        this->body[0] = '\0';
        this->auth_mode = AUTH_NONE;
        this->auth_token[0] = '\0';
        this->auth_user[0] = '\0';
        this->auth_pass[0] = '\0';
        this->auth_key[0] = '\0';
        this->auth_value[0] = '\0';
        this->auth_in_query = 0;
        this->insecure = 0;
        this->timeout_s = 30;
    }

    void init(void) {
        this->name[0] = '\0';
        cp_strlcpy(this->method, "GET", sizeof this->method);
        this->url[0] = '\0';
        this->nheaders = 0;
        this->nquery = 0;
        this->body_mode = BODY_NONE;
        this->body[0] = '\0';
        this->auth_mode = AUTH_NONE;
        this->auth_token[0] = '\0';
        this->auth_user[0] = '\0';
        this->auth_pass[0] = '\0';
        this->auth_key[0] = '\0';
        this->auth_value[0] = '\0';
        this->auth_in_query = 0;
        this->insecure = 0;
        this->timeout_s = 30;
    }

    int resolve(const KV *vars, int nvars, ResolvedReq *out, char *err, size_t errcap) {
        resolved_reset_state(out);
        normalize_method(out->method, sizeof out->method, this->method);
        if (!method_valid(out->method)) {
            snprintf(err, errcap, "unsupported HTTP method: %s", out->method);
            return 0;
        }
        out->insecure = this->insecure;
        out->timeout_s = this->timeout_s > 0 ? this->timeout_s : 30;

        SB url_sb = SB();
        if (!apply_vars(this->url, vars, nvars, &url_sb, err, errcap)) {
            url_sb.drop();
            return 0;
        }
        Url u = Url();
        if (!u.parse(url_sb.cstr())) {
            snprintf(err, errcap, "invalid URL: %s", u.error);
            url_sb.drop();
            return 0;
        }
        url_sb.drop();

        KV qs[MAX_KV * 2];
        int nqs = parse_query_string(u.query, qs, MAX_KV * 2, 0);

        for (int i = 0; i < this->nquery && nqs < MAX_KV * 2; i++) {
            if (!this->query[i].enabled || this->query[i].key[0] == '\0') continue;
            SB val = SB();
            if (!apply_vars(this->query[i].value, vars, nvars, &val, err, errcap)) {
                val.drop();
                return 0;
            }
            qs[nqs].set(this->query[i].key, val.cstr(), 1);
            nqs++;
            val.drop();
        }

        /* auth helpers */
        SB auth_val = SB();
        int auth_ok = 1;
        if (this->auth_mode == AUTH_BEARER) {
            SB tok = SB();
            if (!apply_vars(this->auth_token, vars, nvars, &tok, err, errcap)) {
                tok.drop();
                auth_val.drop();
                return 0;
            }
            char hdr[1200];
            snprintf(hdr, sizeof hdr, "Bearer %s", tok.cstr());
            resolved_add_header(out, "Authorization", hdr);
            tok.drop();
        } else if (this->auth_mode == AUTH_BASIC) {
            SB up = SB();
            up.append(this->auth_user);
            up.push(':');
            up.append(this->auth_pass);
            base64_encode((const unsigned char *)(up.cstr()), up.size(), &auth_val);
            char hdr[1200];
            snprintf(hdr, sizeof hdr, "Basic %s", auth_val.cstr());
            resolved_add_header(out, "Authorization", hdr);
            up.drop();
        } else if (this->auth_mode == AUTH_APIKEY) {
            SB kval = SB();
        SB vval = SB();
            if (!apply_vars(this->auth_key, vars, nvars, &kval, err, errcap) ||
                !apply_vars(this->auth_value, vars, nvars, &vval, err, errcap)) {
                kval.drop();
                vval.drop();
                auth_val.drop();
                return 0;
            }
            if (this->auth_in_query) {
                if (nqs < MAX_KV * 2) {
                    qs[nqs].set(kval.cstr(), vval.cstr(), 1);
                    nqs++;
                }
            } else if (kval.cstr()[0] != '\0') {
                resolved_add_header(out, kval.cstr(), vval.cstr());
            }
            kval.drop();
            vval.drop();
        }
        auth_val.drop();
        (void)auth_ok;

        /* rebuild the URL with the merged, encoded query */
        SB final = SB();
        u.origin(&final);
        final.append(u.path[0] ? u.path : "/");
        if (nqs > 0) {
            final.push('?');
            for (int i = 0; i < nqs; i++) {
                if (i > 0) final.push('&');
                url_encode_into(&final, qs[i].key);
                final.push('=');
                url_encode_into(&final, qs[i].value);
            }
        }
        if (strlen(final.cstr()) >= sizeof out->url) {
            snprintf(err, errcap, "URL too long");
            final.drop();
            return 0;
        }
        cp_strlcpy(out->url, final.cstr(), sizeof out->url);
        final.drop();

        /* user headers */
        for (int i = 0; i < this->nheaders; i++) {
            if (!this->headers[i].enabled || this->headers[i].key[0] == '\0') continue;
            SB val = SB();
            if (!apply_vars(this->headers[i].value, vars, nvars, &val, err, errcap)) {
                val.drop();
                return 0;
            }
            resolved_add_header(out, this->headers[i].key, val.cstr());
            val.drop();
        }

        /* body */
        out->has_body = this->body_mode != BODY_NONE;
        if (out->has_body) {
            SB body = SB();
            if (!apply_vars(this->body, vars, nvars, &body, err, errcap)) {
                body.drop();
                return 0;
            }
            if (body.size() >= sizeof out->body) {
                snprintf(err, errcap, "request body too large (max %d bytes)", (int)sizeof out->body - 1);
                body.drop();
                return 0;
            }
            cp_strlcpy(out->body, body.cstr(), sizeof out->body);
            body.drop();
            if (this->body_mode == BODY_JSON) cp_strlcpy(out->content_type, "application/json", sizeof out->content_type);
            else if (this->body_mode == BODY_FORM) cp_strlcpy(out->content_type, "application/x-www-form-urlencoded", sizeof out->content_type);
            else cp_strlcpy(out->content_type, "text/plain", sizeof out->content_type);
            if (!resolved_has_header(out, "Content-Type")) resolved_add_header(out, "Content-Type", out->content_type);
        }
        if (!resolved_has_header(out, "Accept")) resolved_add_header(out, "Accept", "*/*");
        return 1;
    }

    JVal *to_json(void) {
        JVal *o = jv_obj_new();
        o->obj_set("name", jv_str_new(this->name));
        o->obj_set("method", jv_str_new(this->method));
        o->obj_set("url", jv_str_new(this->url));
        o->obj_set("headers", ws_kv_array(this->headers, this->nheaders));
        o->obj_set("query", ws_kv_array(this->query, this->nquery));
        o->obj_set("bodyMode", jv_str_new(body_mode_name(this->body_mode)));
        o->obj_set("body", jv_str_new(this->body));
        JVal *auth = jv_obj_new();
        auth->obj_set("type", jv_str_new(auth_mode_name(this->auth_mode)));
        if (this->auth_mode == AUTH_BEARER) auth->obj_set("token", jv_str_new(this->auth_token));
        if (this->auth_mode == AUTH_BASIC) {
            auth->obj_set("user", jv_str_new(this->auth_user));
            auth->obj_set("pass", jv_str_new(this->auth_pass));
        }
        if (this->auth_mode == AUTH_APIKEY) {
            auth->obj_set("key", jv_str_new(this->auth_key));
            auth->obj_set("value", jv_str_new(this->auth_value));
            auth->obj_set("in", jv_str_new(this->auth_in_query ? "query" : "header"));
        }
        o->obj_set("auth", auth);
        o->obj_set("insecure", jv_bool_new(this->insecure));
        o->obj_set("timeout", jv_num_new(this->timeout_s > 0 ? this->timeout_s : 30));
        return o;
    }

    void from_json(JVal *o) {
        this->init();
        if (o == NULL || o->type != J_OBJ) return;
        cp_strlcpy(this->name, o->get_str("name", ""), sizeof this->name);
        const char *m = o->get_str("method", "GET");
        normalize_method(this->method, sizeof this->method, m);
        if (!method_valid(this->method)) cp_strlcpy(this->method, "GET", sizeof this->method);
        cp_strlcpy(this->url, o->get_str("url", ""), sizeof this->url);
        ws_kv_array_read(o->obj_get("headers"), this->headers, &this->nheaders, MAX_KV);
        ws_kv_array_read(o->obj_get("query"), this->query, &this->nquery, MAX_KV);
        int bm = body_mode_from_name(o->get_str("bodyMode", "none"));
        this->body_mode = bm >= 0 ? bm : BODY_NONE;
        cp_strlcpy(this->body, o->get_str("body", ""), sizeof this->body);
        const JVal *auth = o->obj_get("auth");
        int am = auth_mode_from_name(auth != NULL ? auth->get_str("type", "none") : "none");
        this->auth_mode = am >= 0 ? am : AUTH_NONE;
        cp_strlcpy(this->auth_token, auth != NULL ? auth->get_str("token", "") : "", sizeof this->auth_token);
        cp_strlcpy(this->auth_user, auth != NULL ? auth->get_str("user", "") : "", sizeof this->auth_user);
        cp_strlcpy(this->auth_pass, auth != NULL ? auth->get_str("pass", "") : "", sizeof this->auth_pass);
        cp_strlcpy(this->auth_key, auth != NULL ? auth->get_str("key", "") : "", sizeof this->auth_key);
        cp_strlcpy(this->auth_value, auth != NULL ? auth->get_str("value", "") : "", sizeof this->auth_value);
        this->auth_in_query = strcmp(auth != NULL ? auth->get_str("in", "header") : "header", "query") == 0;
        this->insecure = o->get_bool("insecure", 0);
        this->timeout_s = o->get_int("timeout", 30);
        if (this->timeout_s <= 0) this->timeout_s = 30;
    }
};

static size_t curl_body_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    size_t n = size * nmemb;
    SB *b = (SB *)ud;
    b->append_n(ptr, n);
    return n;
}

static size_t curl_header_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    size_t n = size * nmemb;
    SB *b = (SB *)ud;
    b->append_n(ptr, n);
    return n;
}

class Response {
public:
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

    Response() {
        this->ok = 0;
        this->status = 0;
        this->reason[0] = '\0';
        this->headers[0] = '\0';
        this->headers_len = 0;
        this->body = NULL;
        this->body_len = 0;
        this->content_type[0] = '\0';
        this->total_ms = 0.0;
        this->sent = 0;
        this->recv = 0;
        this->redirects = 0;
        this->effective_url[0] = '\0';
        this->error[0] = '\0';
    }

    void init(void) {
        this->ok = 0;
        this->status = 0;
        this->reason[0] = '\0';
        this->headers[0] = '\0';
        this->headers_len = 0;
        this->body = NULL;
        this->body_len = 0;
        this->content_type[0] = '\0';
        this->total_ms = 0.0;
        this->sent = 0;
        this->recv = 0;
        this->redirects = 0;
        this->effective_url[0] = '\0';
        this->error[0] = '\0';
    }

    void clear(void) {
        free(this->body);
        this->body = NULL;
        this->body_len = 0;
    }

    void drop(void) {
        this->clear();
    }

    int execute(ResolvedReq *rr) {
        this->init();
        CURL *curl = curl_easy_init();
        if (curl == NULL) {
            cp_strlcpy(this->error, "curl_easy_init failed", sizeof this->error);
            return 0;
        }
        SB body = SB();
        SB hdrs = SB();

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
        this->ok = rc == CURLE_OK;
        if (!this->ok) cp_strlcpy(this->error, curl_easy_strerror(rc), sizeof this->error);

        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        this->status = code;
        curl_off_t tt = 0;
        curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME_T, &tt);
        this->total_ms = (double)tt / 1000.0;
        long redirs = 0;
        curl_easy_getinfo(curl, CURLINFO_REDIRECT_COUNT, &redirs);
        this->redirects = (int)redirs;
        curl_off_t sz = 0;
        curl_easy_getinfo(curl, CURLINFO_SIZE_UPLOAD_T, &sz);
        this->sent = (size_t)sz;
        curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &sz);
        this->recv = (size_t)sz;
        CPLUS_NULLABLE char *eff = NULL;
        curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &eff);
        if (eff != NULL) cp_strlcpy(this->effective_url, eff, sizeof this->effective_url);
        CPLUS_NULLABLE char *ct = NULL;
        curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &ct);
        if (ct != NULL) cp_strlcpy(this->content_type, ct, sizeof this->content_type);

        if (hdrs.size() > 0) {
            cp_strlcpy(this->headers, hdrs.cstr(), sizeof this->headers);
            this->headers_len = strlen(this->headers);
            /* last status line wins (redirects/proxy CONNECT emit several) */
            const char *p = this->headers;
            this->reason[0] = '\0';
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
                        cp_strlcpy(this->reason, sp, sizeof this->reason);
                        size_t rl = strlen(this->reason);
                        while (rl > 0 && (this->reason[rl - 1] == '\r' || this->reason[rl - 1] == '\n' || this->reason[rl - 1] == ' ')) this->reason[--rl] = '\0';
                    }
                    long scode = 0;
                    if (sscanf(line, "HTTP/%*s %ld", &scode) == 1) this->status = scode;
                }
                p = eol != NULL ? eol + 1 : NULL;
            }
            /* content-type fallback from the header block */
            if (this->content_type[0] == '\0') {
                CPLUS_NULLABLE const char *ctp = NULL;
                const char *q = this->headers;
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
                    if (ll >= sizeof this->content_type) ll = sizeof this->content_type - 1;
                    memcpy(this->content_type, ctp, ll);
                    this->content_type[ll] = '\0';
                }
            }
        }
        size_t blen = body.size();
        this->body = body.take();
        this->body_len = blen;
        body.drop();
        hdrs.drop();
        if (slist != NULL) curl_slist_free_all(slist);
        curl_easy_cleanup(curl);
        return this->ok ? 1 : 0;
    }
};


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

static JVal *env_to_json(const char *name, const KV *vars, int nvars, int active) {
    JVal *e = jv_obj_new();
    e->obj_set("name", jv_str_new(name));
    e->obj_set("active", jv_bool_new(active));
    e->obj_set("vars", ws_kv_array(vars, nvars));
    return e;
}

static JVal *ws_default(void) {
    JVal *root = jv_obj_new();
    root->obj_set("version", jv_num_new(1));

    JVal *cols = jv_arr_new();
    JVal *col = jv_obj_new();
    col->obj_set("name", jv_str_new("Sample API"));
    JVal *reqs = jv_arr_new();

    Request r = Request();
    r.init();
    cp_strlcpy(r.name, "List users", sizeof r.name);
    cp_strlcpy(r.url, "{{baseUrl}}/users", sizeof r.url);
    KV *r_h0 = &r.headers[0];
    r_h0->set("Accept", "application/json", 1);
    r.nheaders = 1;
    reqs->arr_push(r.to_json());

    r.init();
    cp_strlcpy(r.name, "Create user", sizeof r.name);
    cp_strlcpy(r.method, "POST", sizeof r.method);
    cp_strlcpy(r.url, "{{baseUrl}}/users", sizeof r.url);
    r.body_mode = BODY_JSON;
    cp_strlcpy(r.body, "{\n  \"name\": \"Ada Lovelace\",\n  \"role\": \"engineer\"\n}", sizeof r.body);
    r.auth_mode = AUTH_BEARER;
    cp_strlcpy(r.auth_token, "{{token}}", sizeof r.auth_token);
    reqs->arr_push(r.to_json());

    r.init();
    cp_strlcpy(r.name, "Health check", sizeof r.name);
    cp_strlcpy(r.url, "{{baseUrl}}/health", sizeof r.url);
    reqs->arr_push(r.to_json());

    col->obj_set("requests", reqs);
    cols->arr_push(col);
    root->obj_set("collections", cols);

    JVal *envs = jv_arr_new();
    KV ev[2];
    ev[0].set("baseUrl", "http://127.0.0.1:8080", 1);
    ev[1].set("token", "demo-token", 1);
    envs->arr_push(env_to_json("local", ev, 2, 1));
    ev[0].set("baseUrl", "https://httpbin.org", 1);
    ev[1].set("token", "demo-token", 1);
    envs->arr_push(env_to_json("httpbin", ev, 2, 0));
    root->obj_set("environments", envs);
    root->obj_set("history", jv_arr_new());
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
    if (root->obj_get("collections") == NULL) root->obj_set("collections", jv_arr_new());
    if (root->obj_get("environments") == NULL) root->obj_set("environments", jv_arr_new());
    if (root->obj_get("history") == NULL) root->obj_set("history", jv_arr_new());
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
    const JVal *envs = root->obj_get("environments");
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
            if (strcmp(envs->items[i]->get_str("name", ""), want) == 0) {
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
            if (envs->items[i]->get_bool("active", 0)) {
                chosen = envs->items[i];
                break;
            }
        }
        if (chosen == NULL) chosen = envs->items[0];
    }
    const char *nm = chosen->get_str("name", "");
    if (name_out != NULL && namecap > 0) cp_strlcpy(name_out, nm, namecap);
    ws_kv_array_read(chosen->obj_get("vars"), vars, nvars, MAX_KV);
    return 1;
}

static void ws_push_history(JVal *root, const Request *req, CPLUS_NULLABLE const ResolvedReq *rr, const Response *res) {
    JVal *hist = root->obj_get("history");
    if (hist == NULL || hist->type != J_ARR) {
        hist = jv_arr_new();
        root->obj_set("history", hist);
    }
    JVal *h = jv_obj_new();
    h->obj_set("ts", jv_num_new((double)time(NULL)));
    h->obj_set("method", jv_str_new(rr != NULL ? rr->method : req->method));
    h->obj_set("url", jv_str_new(rr != NULL ? rr->url : req->url));
    h->obj_set("status", jv_num_new((double)res->status));
    h->obj_set("ok", jv_bool_new(res->ok));
    h->obj_set("ms", jv_num_new(res->total_ms));
    h->obj_set("size", jv_num_new((double)res->body_len));
    /* prepend the new entry, keeping at most HIST_CAP items */
    hist->arr_prepend(h, HIST_CAP);
}

/* ------------------------------------------------------------------ */
/* Headless CLI                                                        */
/* ------------------------------------------------------------------ */

static int split_header_arg(const char *arg, KV *out) {
    const char *colon = strchr(arg, ':');
    if (colon == NULL || colon == arg) return 0;
    char key[KV_KEY], val[KV_VAL];
    kv_trim_copy(key, sizeof key, arg, (size_t)(colon - arg));
    kv_trim_copy(val, sizeof val, colon + 1, strlen(colon + 1));
    if (key[0] == '\0') return 0;
    out->set(key, val, 1);
    return 1;
}

static int split_query_arg(const char *arg, KV *out) {
    const char *eq = strchr(arg, '=');
    if (eq == NULL || eq == arg) return 0;
    char key[KV_KEY], val[KV_VAL];
    kv_trim_copy(key, sizeof key, arg, (size_t)(eq - arg));
    cp_strlcpy(val, eq + 1, sizeof val);
    if (key[0] == '\0') return 0;
    out->set(key, val, 1);
    return 1;
}

class CliOpts {
public:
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

    CliOpts() {
        this->method[0] = '\0';
        cp_strlcpy(this->method, "GET", sizeof this->method);
        this->url[0] = '\0';
        this->nheaders = 0;
        this->nquery = 0;
        this->body[0] = '\0';
        this->has_body_flag = 0;
        this->body_mode = -1;
        this->auth_mode = AUTH_NONE;
        this->auth_token[0] = '\0';
        this->auth_user[0] = '\0';
        this->auth_pass[0] = '\0';
        this->auth_key[0] = '\0';
        this->auth_value[0] = '\0';
        this->auth_in_query = 0;
        this->insecure = 0;
        this->timeout_s = 30;
        this->env[0] = '\0';
        this->workspace[0] = '\0';
        this->raw = 0;
        this->as_json = 0;
        this->no_history = 0;
    }

    void reset(void) {
        this->method[0] = '\0';
        cp_strlcpy(this->method, "GET", sizeof this->method);
        this->url[0] = '\0';
        this->nheaders = 0;
        this->nquery = 0;
        this->body[0] = '\0';
        this->has_body_flag = 0;
        this->body_mode = -1;
        this->auth_mode = AUTH_NONE;
        this->auth_token[0] = '\0';
        this->auth_user[0] = '\0';
        this->auth_pass[0] = '\0';
        this->auth_key[0] = '\0';
        this->auth_value[0] = '\0';
        this->auth_in_query = 0;
        this->insecure = 0;
        this->timeout_s = 30;
        this->env[0] = '\0';
        this->workspace[0] = '\0';
        this->raw = 0;
        this->as_json = 0;
        this->no_history = 0;
    }

    int parse_auth_spec(const char *spec, char *err, size_t errcap) {
        if (spec == NULL) return 0;
        if (strncasecmp(spec, "bearer:", 7) == 0) {
            this->auth_mode = AUTH_BEARER;
            cp_strlcpy(this->auth_token, spec + 7, sizeof this->auth_token);
            return 1;
        }
        if (strncasecmp(spec, "basic:", 6) == 0) {
            const char *rest = spec + 6;
            const char *colon = strchr(rest, ':');
            if (colon == NULL) {
                snprintf(err, errcap, "basic auth expects basic:USER:PASS");
                return 0;
            }
            this->auth_mode = AUTH_BASIC;
            size_t ul = (size_t)(colon - rest);
            if (ul >= sizeof this->auth_user) ul = sizeof this->auth_user - 1;
            memcpy(this->auth_user, rest, ul);
            this->auth_user[ul] = '\0';
            cp_strlcpy(this->auth_pass, colon + 1, sizeof this->auth_pass);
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
            this->auth_mode = AUTH_APIKEY;
            this->auth_in_query = inq;
            size_t kl = (size_t)(colon - rest);
            if (kl >= sizeof this->auth_key) kl = sizeof this->auth_key - 1;
            memcpy(this->auth_key, rest, kl);
            this->auth_key[kl] = '\0';
            cp_strlcpy(this->auth_value, colon + 1, sizeof this->auth_value);
            return 1;
        }
        if (strcasecmp(spec, "none") == 0) {
            this->auth_mode = AUTH_NONE;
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
        out->set(key, val, 1);
        return 1;
    }

    static int split_query_arg(const char *arg, KV *out) {
        const char *eq = strchr(arg, '=');
        if (eq == NULL || eq == arg) return 0;
        char key[KV_KEY], val[KV_VAL];
        kv_trim_copy(key, sizeof key, arg, (size_t)(eq - arg));
        cp_strlcpy(val, eq + 1, sizeof val);
        if (key[0] == '\0') return 0;
        out->set(key, val, 1);
        return 1;
    }

    int parse_request_args(int argc, char **argv, int start, int want_url, char *err, size_t errcap) {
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
                normalize_method(this->method, sizeof this->method, argv[++i]);
                if (!method_valid(this->method)) {
                    snprintf(err, errcap, "unsupported HTTP method: %s", this->method);
                    return 0;
                }
            } else if (strcmp(a, "-H") == 0 || strcmp(a, "--header") == 0) {
                if (i + 1 >= argc) {
                    snprintf(err, errcap, "%s needs a value", a);
                    return 0;
                }
                if (this->nheaders >= MAX_KV || !split_header_arg(argv[++i], &this->headers[this->nheaders])) {
                    snprintf(err, errcap, "invalid header (expected 'Name: value'): %s", argv[i]);
                    return 0;
                }
                this->nheaders++;
            } else if (strcmp(a, "-q") == 0 || strcmp(a, "--query") == 0) {
                if (i + 1 >= argc) {
                    snprintf(err, errcap, "%s needs a value", a);
                    return 0;
                }
                if (this->nquery >= MAX_KV || !split_query_arg(argv[++i], &this->query[this->nquery])) {
                    snprintf(err, errcap, "invalid query (expected 'key=value'): %s", argv[i]);
                    return 0;
                }
                this->nquery++;
            } else if (strcmp(a, "-d") == 0 || strcmp(a, "--data") == 0) {
                if (i + 1 >= argc) {
                    snprintf(err, errcap, "%s needs a value", a);
                    return 0;
                }
                cp_strlcpy(this->body, argv[++i], sizeof this->body);
                this->has_body_flag = 1;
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
                this->body_mode = bm;
            } else if (strcmp(a, "--auth") == 0) {
                if (i + 1 >= argc || !this->parse_auth_spec(argv[++i], err, errcap)) {
                    if (i + 1 >= argc) snprintf(err, errcap, "--auth needs a value");
                    return 0;
                }
            } else if (strcmp(a, "-k") == 0 || strcmp(a, "--insecure") == 0) {
                this->insecure = 1;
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
                this->timeout_s = (int)t;
            } else if (strcmp(a, "--env") == 0) {
                if (i + 1 >= argc) {
                    snprintf(err, errcap, "--env needs a value");
                    return 0;
                }
                cp_strlcpy(this->env, argv[++i], sizeof this->env);
            } else if (strcmp(a, "--workspace") == 0) {
                if (i + 1 >= argc) {
                    snprintf(err, errcap, "--workspace needs a value");
                    return 0;
                }
                cp_strlcpy(this->workspace, argv[++i], sizeof this->workspace);
            } else if (strcmp(a, "--raw") == 0) {
                this->raw = 1;
            } else if (strcmp(a, "--pretty") == 0) {
                this->raw = 0;
            } else if (strcmp(a, "--json") == 0) {
                this->as_json = 1;
            } else if (strcmp(a, "--no-history") == 0) {
                this->no_history = 1;
            } else if (a[0] == '-' && a[1] != '\0') {
                snprintf(err, errcap, "unknown option: %s", a);
                return 0;
            } else if (want_url && !have_url) {
                cp_strlcpy(this->url, a, sizeof this->url);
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

    void build_request(Request *r) {
        r->init();
        cp_strlcpy(r->method, this->method, sizeof r->method);
        cp_strlcpy(r->url, this->url, sizeof r->url);
        r->nheaders = this->nheaders;
        for (int i = 0; i < this->nheaders && i < MAX_KV; i++) r->headers[i] = this->headers[i];
        r->nquery = this->nquery;
        for (int i = 0; i < this->nquery && i < MAX_KV; i++) r->query[i] = this->query[i];
        if (this->body_mode >= 0) {
            r->body_mode = this->body_mode;
        } else if (this->has_body_flag) {
            const char *p = this->body;
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            r->body_mode = (*p == '{' || *p == '[') ? BODY_JSON : BODY_RAW;
        } else {
            r->body_mode = BODY_NONE;
        }
        cp_strlcpy(r->body, this->body, sizeof r->body);
        r->auth_mode = this->auth_mode;
        cp_strlcpy(r->auth_token, this->auth_token, sizeof r->auth_token);
        cp_strlcpy(r->auth_user, this->auth_user, sizeof r->auth_user);
        cp_strlcpy(r->auth_pass, this->auth_pass, sizeof r->auth_pass);
        cp_strlcpy(r->auth_key, this->auth_key, sizeof r->auth_key);
        cp_strlcpy(r->auth_value, this->auth_value, sizeof r->auth_value);
        r->auth_in_query = this->auth_in_query;
        r->insecure = this->insecure;
        r->timeout_s = this->timeout_s;
    }
};

static CliOpts g_opt;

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
    SB pretty = SB();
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
        if (pretty.size() > 0 && fwrite(pretty.cstr(), 1, pretty.size(), stdout) != pretty.size()) { /* partial write ignored */ }
        fputc('\n', stdout);
    } else {
        if (fwrite(res->body, 1, res->body_len, stdout) != res->body_len) { /* partial write ignored */ }
        if (res->body[res->body_len - 1] != '\n') fputc('\n', stdout);
    }
    pretty.drop();
    (void)rr;
}

static void print_response_json(CPLUS_NULLABLE const ResolvedReq *rr, const Response *res) {
    JVal *o = jv_obj_new();
    o->obj_set("ok", jv_bool_new(res->ok));
    if (!res->ok) {
        o->obj_set("error", jv_str_new(res->error));
        char *t = json_to_text(o, 0);
        if (t != NULL) printf("%s\n", t);
        free(t);
        jv_free(o);
        return;
    }
    o->obj_set("status", jv_num_new((double)res->status));
    o->obj_set("reason", jv_str_new(res->reason));
    o->obj_set("ms", jv_num_new(res->total_ms));
    o->obj_set("bytes", jv_num_new((double)res->body_len));
    o->obj_set("contentType", jv_str_new(res->content_type));
    o->obj_set("method", jv_str_new(rr != NULL ? rr->method : ""));
    o->obj_set("url", jv_str_new(rr != NULL ? rr->url : res->effective_url));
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
                h->obj_set("key", jv_str_new(k));
                h->obj_set("value", jv_str_new(v));
                ha->arr_push(h);
            }
        }
        p = eol != NULL ? eol + 1 : NULL;
    }
    o->obj_set("headers", ha);
    o->obj_set("body", jv_str_new(res->body != NULL ? res->body : ""));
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
    if (!req->resolve(vars, nvars, rr, err, sizeof err)) {
        fprintf(stderr, "cpostman: %s\n", err);
        free(rr);
        return 2;
    }
    if (print_snippet) {
        SB snip = SB();
        rr->snippet(&snip);
        if (snip.size() > 0) printf("%s\n", snip.cstr());
        snip.drop();
        free(rr);
        return 0;
    }
    Response *res = (Response *)calloc(1, sizeof(Response));
    if (res == NULL) {
        fprintf(stderr, "cpostman: out of memory\n");
        free(rr);
        return 2;
    }
    res->execute(rr);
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
    res->clear();
    free(res);
    free(rr);
    return rc;
}

static int cmd_send(int argc, char **argv, int start, int snippet_only) {
    g_opt.reset();
    char err[512];
    err[0] = '\0';
    int pr = g_opt.parse_request_args(argc, argv, start, 1, err, sizeof err);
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
    g_opt.build_request(req);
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
    JVal *cols = root->obj_get("collections");
    if (cols == NULL || cols->type != J_ARR) return NULL;
    for (int i = 0; i < cols->nitems; i++) {
        if (strcmp(cols->items[i]->get_str("name", ""), name) == 0) return cols->items[i];
    }
    return NULL;
}

static int cmd_collection(int argc, char **argv, int start) {
    g_opt.reset();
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
        JVal *cols = root->obj_get("collections");
        if (g_opt.as_json) {
            char *t = json_to_text(cols, 1);
            if (t != NULL) printf("%s\n", t);
            free(t);
        } else {
            for (int i = 0; cols != NULL && i < cols->nitems; i++) {
                JVal *c = cols->items[i];
                JVal *reqs = c->obj_get("requests");
                printf("%s (%d requests)\n", c->get_str("name", ""), reqs != NULL ? reqs->nitems : 0);
                for (int j = 0; reqs != NULL && j < reqs->nitems; j++) {
                    JVal *rq = reqs->items[j];
                    printf("  %-7s %-22s %s\n", rq->get_str("method", "GET"), rq->get_str("name", ""), rq->get_str("url", ""));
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
                JVal *reqs = c != NULL ? c->obj_get("requests") : NULL;
                CPLUS_NULLABLE JVal *found = NULL;
                for (int j = 0; reqs != NULL && j < reqs->nitems; j++) {
                    if (strcmp(reqs->items[j]->get_str("name", ""), slash + 1) == 0) {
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
                        req->from_json(found);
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
    g_opt.reset();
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
    JVal *envs = root->obj_get("environments");
    if (strcmp(sub, "list") == 0) {
        if (g_opt.as_json) {
            char *t = json_to_text(envs, 1);
            if (t != NULL) printf("%s\n", t);
            free(t);
        } else {
            for (int i = 0; envs != NULL && i < envs->nitems; i++) {
                JVal *e = envs->items[i];
                printf("%s %s\n", e->get_bool("active", 0) ? "*" : " ", e->get_str("name", ""));
                JVal *vars = e->obj_get("vars");
                for (int j = 0; vars != NULL && j < vars->nitems; j++) {
                    JVal *v = vars->items[j];
                    printf("    %s%s = %s\n", v->get_bool("enabled", 1) ? "" : "(disabled) ", v->get_str("key", ""), v->get_str("value", ""));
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
                int is = strcmp(envs->items[i]->get_str("name", ""), pos[0]) == 0;
                envs->items[i]->obj_set("active", jv_bool_new(is));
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
                if (strcmp(envs->items[i]->get_str("name", ""), pos[0]) == 0) e = envs->items[i];
            }
            if (e == NULL) {
                fprintf(stderr, "cpostman: unknown environment: %s\n", pos[0]);
                rc = 2;
            } else {
                JVal *vars = e->obj_get("vars");
                if (vars == NULL || vars->type != J_ARR) {
                    vars = jv_arr_new();
                    e->obj_set("vars", vars);
                }
                int updated = 0;
                for (int j = 0; j < vars->nitems; j++) {
                    if (strcmp(vars->items[j]->get_str("key", ""), pos[1]) == 0) {
                        vars->items[j]->obj_set("value", jv_str_new(pos[2]));
                        vars->items[j]->obj_set("enabled", jv_bool_new(1));
                        updated = 1;
                        break;
                    }
                }
                if (!updated) {
                    JVal *v = jv_obj_new();
                    v->obj_set("key", jv_str_new(pos[1]));
                    v->obj_set("value", jv_str_new(pos[2]));
                    v->obj_set("enabled", jv_bool_new(1));
                    vars->arr_push(v);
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
    g_opt.reset();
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
    JVal *hist = root->obj_get("history");
    if (strcmp(sub, "list") == 0) {
        if (g_opt.as_json) {
            char *t = json_to_text(hist, 1);
            if (t != NULL) printf("%s\n", t);
            free(t);
        } else {
            for (int i = 0; hist != NULL && i < hist->nitems; i++) {
                JVal *h = hist->items[i];
                time_t ts = (time_t)h->get_int("ts", 0);
                struct tm tmv;
                localtime_r(&ts, &tmv);
                char tbuf[32];
                strftime(tbuf, sizeof tbuf, "%Y-%m-%d %H:%M:%S", &tmv);
                int st = h->get_int("status", 0);
                JVal *ms = h->obj_get("ms");
                printf("%s  %-7s %ld  %6.1f ms  %s\n", tbuf, h->get_str("method", ""), (long)st, ms != NULL ? ms->num : 0.0, h->get_str("url", ""));
            }
        }
    } else if (strcmp(sub, "clear") == 0) {
        root->obj_set("history", jv_arr_new());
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
        Url u = Url();
        if (!u.parse(argv[start + 1])) {
            fprintf(stderr, "cpostman: %s\n", u.error);
            return 2;
        }
        JVal *o = jv_obj_new();
        o->obj_set("scheme", jv_str_new(u.scheme));
        o->obj_set("host", jv_str_new(u.host));
        o->obj_set("port", jv_num_new(u.port != 0 ? u.port : u.default_port()));
        o->obj_set("portExplicit", jv_bool_new(u.port != 0));
        o->obj_set("path", jv_str_new(u.path));
        SB org = SB();
        u.origin(&org);
        o->obj_set("origin", jv_str_new(org.cstr()));
        org.drop();
        KV qs[MAX_KV];
        int nq = parse_query_string(u.query, qs, MAX_KV, 0);
        JVal *qa = jv_arr_new();
        for (int i = 0; i < nq; i++) {
            JVal *q = jv_obj_new();
            q->obj_set("key", jv_str_new(qs[i].key));
            q->obj_set("value", jv_str_new(qs[i].value));
            qa->arr_push(q);
        }
        o->obj_set("query", qa);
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
    Url u = Url();
    st_check("url: scheme/host/port/path", u.parse("https://api.example.com:8443/v1/users?page=2&q=ada%20l") &&
             strcmp(u.scheme, "https") == 0 && strcmp(u.host, "api.example.com") == 0 && u.port == 8443 &&
             strcmp(u.path, "/v1/users") == 0 && strcmp(u.query, "page=2&q=ada%20l") == 0);
    st_check("url: default scheme/port/path", u.parse("example.com") && strcmp(u.scheme, "http") == 0 &&
             strcmp(u.host, "example.com") == 0 && u.port == 0 && strcmp(u.path, "/") == 0);
    st_check("url: fragment stripped", u.parse("http://h.local/a#frag") && strcmp(u.path, "/a") == 0 && u.query[0] == '\0');
    st_check("url: ipv6 host", u.parse("http://[::1]:8080/x") && strcmp(u.host, "::1") == 0 && u.port == 8080);
    st_check("url: rejects ftp scheme", !u.parse("ftp://example.com/file"));
    st_check("url: rejects bad port", !u.parse("http://example.com:99999/"));
    st_check("url: rejects non-numeric port", !u.parse("http://example.com:abc/"));
    st_check("url: rejects empty", !u.parse("   "));

    KV qs[MAX_KV];
    int nq = parse_query_string("page=2&q=ada%20l+ove&flag", qs, MAX_KV, 0);
    st_check("query: decode", nq == 3 && strcmp(qs[1].key, "q") == 0 && strcmp(qs[1].value, "ada l ove") == 0 &&
             strcmp(qs[2].key, "flag") == 0 && strcmp(qs[2].value, "") == 0);
    SB enc = SB();
    url_encode_into(&enc, "a b&c=d/e");
    st_check("query: encode", enc.size() > 0 && strcmp(enc.cstr(), "a%20b%26c%3Dd%2Fe") == 0);
    enc.drop();

    /* base64 */
    SB b64 = SB();
    base64_encode((const unsigned char *)"user:pass", 9, &b64);
    st_check("base64: user:pass", b64.size() > 0 && strcmp(b64.cstr(), "dXNlcjpwYXNz") == 0);
    b64.drop();

    /* JSON */
    char jerr[128];
    JVal *jv = json_parse("{\"name\":\"Ada\",\"tags\":[\"a\",\"b\"],\"n\":3,\"ok\":true,\"x\":null,\"s\":\"line\\n\\u00e9\"}", jerr, sizeof jerr);
    st_check("json: parse object", jv != NULL && strcmp(jv->get_str("name", ""), "Ada") == 0 && jv->get_int("n", 0) == 3 &&
             jv->get_bool("ok", 0) == 1);
    JVal *tags = jv->obj_get("tags");
    st_check("json: parse array", tags != NULL && tags->type == J_ARR && tags->nitems == 2 && strcmp(tags->items[1]->str, "b") == 0);
    char *jt = json_to_text(jv, 1);
    st_check("json: pretty output", jt != NULL && strstr(jt, "\"name\": \"Ada\"") != NULL && strchr(jt, '\n') != NULL);
    char jerr2[128];
    JVal *round = json_parse(jt, jerr2, sizeof jerr2);
    st_check("json: roundtrip", round != NULL && strcmp(round->get_str("s", ""), "line\né") == 0);
    jv_free(round);
    free(jt);
    jv_free(jv);
    st_check("json: rejects trailing garbage", json_parse("{\"a\":1} xyz", jerr, sizeof jerr) == NULL);
    st_check("json: rejects unterminated", json_parse("{\"a\":[1,2", jerr, sizeof jerr) == NULL);
    st_check("json: rejects bad escape", json_parse("\"a\\q\"", jerr, sizeof jerr) == NULL);
    SB pj = SB();
    st_check("pretty: non-json untouched", !pretty_json_text("plain text", &pj));
    pj.drop();

    /* template substitution */
    KV evars[2];
    evars[0].set("baseUrl", "http://127.0.0.1:9000", 1);
    evars[1].set("token", "s3cret", 1);
    SB sub = SB();
    char terr[128];
    st_check("vars: substitute", apply_vars("{{ baseUrl }}/users?t={{token}}", evars, 2, &sub, terr, sizeof terr) &&
             strcmp(sub.cstr(), "http://127.0.0.1:9000/users?t=s3cret") == 0);
    sub.drop();
    SB sub2 = SB();
    st_check("vars: undefined is an error", !apply_vars("{{nope}}", evars, 2, &sub2, terr, sizeof terr) && strstr(terr, "undefined") != NULL);
    sub2.drop();

    /* request resolution + curl snippet */
    Request req = Request();
    req.init();
    cp_strlcpy(req.method, "post", sizeof req.method);
    cp_strlcpy(req.url, "{{baseUrl}}/users?page=2", sizeof req.url);
    KV *req_h0 = &req.headers[0];
    req_h0->set("X-Trace", "t-{{token}}", 1);
    req.nheaders = 1;
    KV *req_q0 = &req.query[0];
    KV *req_q1 = &req.query[1];
    req_q0->set("q", "ada lovelace", 1);
    req_q1->set("off", "x", 0);
    req.nquery = 2;
    req.body_mode = BODY_JSON;
    cp_strlcpy(req.body, "{\"name\":\"{{token}}\"}", sizeof req.body);
    req.auth_mode = AUTH_BEARER;
    cp_strlcpy(req.auth_token, "{{token}}", sizeof req.auth_token);
    req.insecure = 1;
    ResolvedReq *rr = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
    st_check("resolve: POST with template/query/body/auth", rr != NULL && req.resolve(evars, 2, rr, terr, sizeof terr));
    if (rr != NULL && rr->url[0] != '\0') {
        st_check("resolve: URL merges query and encodes", strcmp(rr->url, "http://127.0.0.1:9000/users?page=2&q=ada%20lovelace") == 0);
        st_check("resolve: bearer auth header", rr->has_header("Authorization"));
        st_check("resolve: substituted header", rr->has_line("X-Trace: t-s3cret"));
        st_check("resolve: json content type + body", strcmp(rr->method, "POST") == 0 && strcmp(rr->content_type, "application/json") == 0 &&
                 strcmp(rr->body, "{\"name\":\"s3cret\"}") == 0);
        SB snip = SB();
        rr->snippet(&snip);
        st_check("snippet: curl command", snip.size() > 0 && strstr(snip.cstr(), "curl -X POST 'http://127.0.0.1:9000/users?page=2&q=ada%20lovelace'") != NULL &&
                 strstr(snip.cstr(), "-H 'Authorization: Bearer s3cret'") != NULL && strstr(snip.cstr(), "--insecure") != NULL &&
                 strstr(snip.cstr(), "--data '{\"name\":\"s3cret\"}'") != NULL);
        snip.drop();
    } else {
        st_check("resolve: URL merges query and encodes", 0);
        st_check("resolve: bearer auth header", 0);
        st_check("resolve: substituted header", 0);
        st_check("resolve: json content type + body", 0);
        st_check("snippet: curl command", 0);
    }
    free(rr);

    Request bad = Request();
    bad.init();
    cp_strlcpy(bad.method, "FETCH", sizeof bad.method);
    cp_strlcpy(bad.url, "http://x.local/", sizeof bad.url);
    ResolvedReq *rr2 = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
    Request bad2 = Request();
    bad2.init();
    cp_strlcpy(bad2.url, "{{missing}}/x", sizeof bad2.url);
    st_check("resolve: rejects bad method", rr2 != NULL && !bad.resolve(evars, 2, rr2, terr, sizeof terr));
    st_check("resolve: rejects bad URL", rr2 != NULL && !bad2.resolve(evars, 2, rr2, terr, sizeof terr));

    /* basic auth + form body */
    Request br = Request();
    br.init();
    cp_strlcpy(br.url, "http://x.local/login", sizeof br.url);
    br.body_mode = BODY_FORM;
    cp_strlcpy(br.body, "user=ada&pw=pw", sizeof br.body);
    br.auth_mode = AUTH_BASIC;
    cp_strlcpy(br.auth_user, "ada", sizeof br.auth_user);
    cp_strlcpy(br.auth_pass, "pw", sizeof br.auth_pass);
    if (rr2 != NULL && br.resolve(evars, 2, rr2, terr, sizeof terr)) {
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
        JVal *reqs = col->obj_get("requests");
        st_check("workspace: collection requests survive", reqs != NULL && reqs->nitems == 3);
        /* history cap */
        Response *fake = (Response *)calloc(1, sizeof(Response));
        fake->ok = 1;
        fake->status = 200;
        fake->total_ms = 1.5;
        for (int i = 0; i < HIST_CAP + 5; i++) ws_push_history(re, &req, NULL, fake);
        JVal *h = re->obj_get("history");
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
    Url u = Url();
    double url_ns = 1e30;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            if (u.parse("https://api.example.com:8443/v1/users/42?page=2&q=ada%20lovelace")) sink += (int)strlen(u.path);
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
            SB out = SB();
            if (pretty_json_text(doc, &out)) sink += (int)out.size();
            out.drop();
        }
        double ns = (now_ns() - t0) / iters;
        if (ns < json_ns) json_ns = ns;
    }

    /* request resolve + snippet */
    Request r = Request();
    r.init();
    cp_strlcpy(r.method, "POST", sizeof r.method);
    cp_strlcpy(r.url, "{{baseUrl}}/users?page=2", sizeof r.url);
    KV *r_h0 = &r.headers[0];
    r_h0->set("Accept", "application/json", 1);
    r.nheaders = 1;
    r.body_mode = BODY_JSON;
    cp_strlcpy(r.body, "{\"name\":\"Ada\",\"role\":\"engineer\"}", sizeof r.body);
    r.auth_mode = AUTH_BEARER;
    cp_strlcpy(r.auth_token, "{{token}}", sizeof r.auth_token);
    KV vars[2];
    vars[0].set("baseUrl", "http://127.0.0.1:8080", 1);
    vars[1].set("token", "demo-token", 1);
    ResolvedReq rr = ResolvedReq();
    char err[128];
    double resolve_ns = 1e30;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            if (r.resolve(vars, 2, &rr, err, sizeof err)) sink += (int)strlen(rr.url);
        }
        double ns = (now_ns() - t0) / iters;
        if (ns < resolve_ns) resolve_ns = ns;
    }
    double snippet_ns = 1e30;
    for (int rep = 0; rep < REPS; rep++) {
        double t0 = now_ns();
        for (int i = 0; i < iters; i++) {
            SB snip = SB();
            rr.snippet(&snip);
            sink += (int)snip.size();
            snip.drop();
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

class Layout {
public:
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

    void compute(int win_w, int win_h) {
        int w = win_w, h = win_h;
        this->w = w;
        this->h = h;
        this->side_w = 250;
        this->mx = 266;
        this->mw = w - this->mx - 16;
        if (this->mw < 320) this->mw = w - this->mx - 4;
        this->method_x = this->mx;
        this->method_y = 46;
        this->method_w = 86;
        this->method_h = 30;
        this->send_w = 86;
        this->send_h = 30;
        this->send_x = this->mx + this->mw - this->send_w;
        this->send_y = 46;
        this->url_x = this->method_x + this->method_w + 8;
        this->url_y = 46;
        this->url_h = 30;
        this->url_w = this->send_x - 8 - this->url_x;
        this->tab_y = 88;
        this->tab_h = 24;
        this->tab_x0 = this->mx;
        this->tab_w = 80;
        this->ed_x = this->mx;
        this->ed_y = 118;
        this->ed_w = this->mw;
        this->resp_y = 384;
        if (this->resp_y > h - 200) this->resp_y = h - 200;
        if (this->resp_y < 260) this->resp_y = 260;
        this->ed_h = this->resp_y - 8 - this->ed_y;
        this->resp_status_h = 28;
        this->body_y = this->resp_y + this->resp_status_h + 4;
        this->status_y = h - 24;
        this->body_h = this->status_y - 6 - this->body_y;
        this->save_y = h - 24 - 34;
        this->env_y = h - 24 - 68;
    }
};

static const char *g_methods[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"};
#define N_METHODS 7

static void response_drop(Response *r) {
    r->drop();
}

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


static const char *g_tabs[] = {"Params", "Headers", "Body", "Auth", "Code"};
static const char *g_resp_tabs[] = {"Pretty", "Raw", "Headers"};

static int looks_like_json_body(const Response *r) {
    if (r->content_type[0] != '\0' && strstr(r->content_type, "json") != NULL) return 1;
    if (r->body == NULL) return 0;
    const char *q = r->body;
    while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
    return *q == '{' || *q == '[';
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
                    out[*n].set(key, val, 1);
                    (*n)++;
                }
            }
        }
        if (eol == NULL) break;
        p = eol + 1;
    }
    return 1;
}

static void buf_backspace(char *s) {
    size_t n = strlen(s);
    if (n == 0) return;
    n--;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    s[n] = '\0';
}

class Gui {
public:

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
    vector<char*, arena> resp_lines;
    int resp_scroll;
    /* status line */
    char status[320];
    int status_kind;
    /* screenshot mode */
    char shot_path[640];
    int shot_frames;

    void fill(int x, int y, int w, int h, int r, int g, int b) {
        if (w <= 0 || h <= 0) return;
        cplus_gfx_rect(&this->g, x, y, w, h, (unsigned char)r, (unsigned char)g, (unsigned char)b);
    }
    void text(int x, int y, CPLUS_NULLABLE const char *s, int r, int g, int b) {
        if (s == NULL) return;
        cplus_gfx_color(&this->g, (unsigned char)r, (unsigned char)g, (unsigned char)b);
        cplus_gfx_text(&this->g, x, y, s);
    }
    void clip(int x, int y, int maxw, const char *s, int r, int g, int b) {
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
        this->text( x, y, tmp, r, g, b);
    }
    void box(int x, int y, int w, int h, int fr, int fg, int fb, int br, int bg, int bb) {
        this->fill( x, y, w, h, br, bg, bb);
        this->fill( x + 1, y + 1, w - 2, h - 2, fr, fg, fb);
    }
    void set_status(int kind, const char *fmt, ...) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(this->status, sizeof this->status, fmt, ap);
        va_end(ap);
        this->status_kind = kind;
    }
    void free_lines(void) {
        for (size_t i = 0; i < this->resp_lines.size(); i++) free(this->resp_lines.at(i));
        this->resp_lines.clear();
    }
    void add_line(const char *s, size_t n) {
        if (this->resp_lines.size() >= 3000) return;
        char *ln = (char *)malloc(n + 1);
        if (ln == NULL) return;
        memcpy(ln, s, n);
        ln[n] = '\0';
        this->resp_lines.push(ln);
    }
    void wrap_text(CPLUS_NULLABLE const char *text, size_t len, int maxcols) {
        this->free_lines();
        if (maxcols < 8) maxcols = 8;
        if (text == NULL || len == 0) {
            this->add_line( "", 0);
            return;
        }
        size_t i = 0;
        for (;;) {
            size_t start = i;
            while (i < len && text[i] != '\n') i++;
            size_t ll = i - start;
            if (ll == 0) {
                this->add_line( "", 0);
            } else {
                size_t off = 0;
                while (off < ll) {
                    size_t take = ll - off;
                    if (take > (size_t)maxcols) take = (size_t)maxcols;
                    this->add_line( text + start + off, take);
                    off += take;
                }
            }
            if (i >= len) break;
            i++;
            if (i == len) {
                this->add_line( "", 0);
                break;
            }
        }
    }
    void refresh_response_view(void) {
        int maxcols = (this->win_w - 266 - 16 - 24) / 8;
        if (maxcols < 16) maxcols = 16;
        if (!this->has_resp) {
            this->free_lines();
            return;
        }
        if (this->resp_tab == 2) {
            this->wrap_text( this->resp.headers, this->resp.headers_len, maxcols);
        } else if (this->resp_tab == 1 || !this->resp.ok) {
            this->wrap_text( this->resp.body != NULL ? this->resp.body : "", this->resp.body_len, maxcols);
        } else {
            SB pretty = SB();
            int done = 0;
            if (looks_like_json_body(&this->resp)) done = pretty_json_text(this->resp.body != NULL ? this->resp.body : "", &pretty);
            if (done) this->wrap_text( pretty.cstr(), pretty.size(), maxcols);
            else this->wrap_text( this->resp.body != NULL ? this->resp.body : "", this->resp.body_len, maxcols);
            pretty.drop();
        }
    }
    void refresh_flat(void) {
        this->nflat = 0;
        JVal *ws = this->ws;
        JVal *cols = ws->obj_get("collections");
        for (int i = 0; cols != NULL && i < cols->nitems; i++) {
            JVal *c = cols->items[i];
            JVal *reqs = c->obj_get("requests");
            for (int j = 0; reqs != NULL && j < reqs->nitems; j++) {
                if (this->nflat >= MAX_REQS) break;
                JVal *rq = reqs->items[j];
                this->flat_col[this->nflat] = i;
                this->flat_req[this->nflat] = j;
                cp_strlcpy(this->flat_method[this->nflat], rq->get_str("method", "GET"), sizeof this->flat_method[0]);
                snprintf(this->flat_label[this->nflat], sizeof this->flat_label[0], "%s · %s",
                         c->get_str("name", ""), rq->get_str("name", ""));
                this->nflat++;
            }
        }
    }
    void set_auth_text(const Request *r) {
        this->auth_text[0] = '\0';
        if (r->auth_mode == AUTH_BEARER) {
            cp_strlcpy(this->auth_text, r->auth_token, sizeof this->auth_text);
        } else if (r->auth_mode == AUTH_BASIC) {
            snprintf(this->auth_text, sizeof this->auth_text, "%s:%s", r->auth_user, r->auth_pass);
        } else if (r->auth_mode == AUTH_APIKEY) {
            snprintf(this->auth_text, sizeof this->auth_text, "%s: %s", r->auth_key, r->auth_value);
        }
    }
    void load_request(JVal *rq) {
        Request *r = (Request *)calloc(1, sizeof(Request));
        if (r == NULL) return;
        r->from_json(rq);
        cp_strlcpy(this->method, r->method, sizeof this->method);
        cp_strlcpy(this->url, r->url, sizeof this->url);
        this->headers_text[0] = '\0';
        for (int i = 0; i < r->nheaders; i++) {
            size_t l = strlen(this->headers_text);
            snprintf(this->headers_text + l, sizeof this->headers_text - l, "%s: %s\n", r->headers[i].key, r->headers[i].value);
        }
        this->params_text[0] = '\0';
        for (int i = 0; i < r->nquery; i++) {
            size_t l = strlen(this->params_text);
            snprintf(this->params_text + l, sizeof this->params_text - l, "%s=%s\n", r->query[i].key, r->query[i].value);
        }
        this->body_mode = r->body_mode;
        cp_strlcpy(this->body_text, r->body, sizeof this->body_text);
        this->auth_mode = r->auth_mode;
        this->set_auth_text( r);
        this->has_resp = 0;
        response_drop(&this->resp);
        this->free_lines();
        this->resp_tab = 0;
        this->resp_scroll = 0;
        this->set_status( 0, "Loaded %s %s", r->method, r->url);
        free(r);
    }
    int build_request(Request *r, char *err, size_t errcap) {
        r->init();
        cp_strlcpy(r->method, this->method, sizeof r->method);
        cp_strlcpy(r->url, this->url, sizeof r->url);
        parse_kv_lines(this->headers_text, ':', r->headers, &r->nheaders, MAX_KV);
        parse_kv_lines(this->params_text, '=', r->query, &r->nquery, MAX_KV);
        r->body_mode = this->body_mode;
        cp_strlcpy(r->body, this->body_text, sizeof r->body);
        r->auth_mode = this->auth_mode;
        if (this->auth_mode == AUTH_BEARER) {
            char tok[1024];
            kv_trim_copy(tok, sizeof tok, this->auth_text, strlen(this->auth_text));
            cp_strlcpy(r->auth_token, tok, sizeof r->auth_token);
        } else if (this->auth_mode == AUTH_BASIC) {
            const char *colon = strchr(this->auth_text, ':');
            if (colon != NULL) {
                size_t ul = (size_t)(colon - this->auth_text);
                if (ul >= sizeof r->auth_user) ul = sizeof r->auth_user - 1;
                memcpy(r->auth_user, this->auth_text, ul);
                r->auth_user[ul] = '\0';
                cp_strlcpy(r->auth_pass, colon + 1, sizeof r->auth_pass);
            } else {
                cp_strlcpy(r->auth_user, this->auth_text, sizeof r->auth_user);
            }
        } else if (this->auth_mode == AUTH_APIKEY) {
            const char *colon = strchr(this->auth_text, ':');
            if (colon == NULL) {
                snprintf(err, errcap, "API key must be written as Name: value");
                return 0;
            }
            char key[KV_KEY], val[KV_VAL];
            kv_trim_copy(key, sizeof key, this->auth_text, (size_t)(colon - this->auth_text));
            kv_trim_copy(val, sizeof val, colon + 1, strlen(colon + 1));
            cp_strlcpy(r->auth_key, key, sizeof r->auth_key);
            cp_strlcpy(r->auth_value, val, sizeof r->auth_value);
        }
        r->timeout_s = 30;
        return 1;
    }
    void do_send(void) {
        Request *r = (Request *)calloc(1, sizeof(Request));
        ResolvedReq *rr = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
        Response *nr = (Response *)calloc(1, sizeof(Response));
        if (r == NULL || rr == NULL || nr == NULL) {
            free(r);
            free(rr);
            free(nr);
            this->set_status( 1, "Out of memory");
            return;
        }
        char err[512];
        err[0] = '\0';
        err[0] = '\0';
        if (!this->build_request( r, err, sizeof err)) {
            this->set_status( 1, "%s", err);
            free(r);
            free(rr);
            free(nr);
            return;
        }
        KV vars[MAX_KV];
        int nv = 0;
        char en[128];
        if (this->ws != NULL) ws_pick_env(this->ws, this->env_name, vars, &nv, en, sizeof en, err, sizeof err);
        if (!r->resolve(vars, nv, rr, err, sizeof err)) {
            this->set_status( 1, "%s", err);
            free(r);
            free(rr);
            free(nr);
            return;
        }
        nr->execute(rr);
        response_drop(&this->resp);
        this->resp = *nr;
        free(nr);
        this->has_resp = 1;
        this->resp_tab = 0;
        this->resp_scroll = 0;
        if (this->resp.ok) {
            this->set_status( 2, "HTTP %ld %s · %.1f ms · %zu bytes", this->resp.status, this->resp.reason, this->resp.total_ms, this->resp.body_len);
        } else {
            this->set_status( 1, "Request failed: %s", this->resp.error);
        }
        this->refresh_response_view();
        if (this->ws != NULL) {
            ws_push_history(this->ws, r, rr, &this->resp);
            char werr[256];
            werr[0] = '\0';
        werr[0] = '\0';
            if (!ws_save(this->ws_path, this->ws, werr, sizeof werr)) fprintf(stderr, "cpostman: warning: %s\n", werr);
        }
        free(r);
        free(rr);
    }
    void save_request(void) {
        Request *r = (Request *)calloc(1, sizeof(Request));
        if (r == NULL) return;
        char err[256];
        if (!this->build_request( r, err, sizeof err)) {
            this->set_status( 1, "%s", err);
            free(r);
            return;
        }
        JVal *ws = this->ws;
        JVal *cols = ws->obj_get("collections");
        if (cols == NULL || cols->type != J_ARR) {
            cols = jv_arr_new();
            ws->obj_set("collections", cols);
        }
        int col_idx = 0;
        if (this->sel_flat >= 0 && this->sel_flat < this->nflat) col_idx = this->flat_col[this->sel_flat];
        if (col_idx < 0 || col_idx >= cols->nitems) col_idx = 0;
        if (cols->nitems == 0) {
            JVal *c = jv_obj_new();
            c->obj_set("name", jv_str_new("My Collection"));
            c->obj_set("requests", jv_arr_new());
            cols->arr_push(c);
        }
        JVal *col = cols->items[col_idx];
        JVal *reqs = col->obj_get("requests");
        if (reqs == NULL || reqs->type != J_ARR) {
            reqs = jv_arr_new();
            col->obj_set("requests", reqs);
        }
        Url u = Url();
        char name[128];
        if (u.parse(r->url)) snprintf(name, sizeof name, "%s %s", r->method, u.path);
        else cp_strlcpy(name, "Saved request", sizeof name);
        cp_strlcpy(r->name, name, sizeof r->name);
        reqs->arr_push(r->to_json());
        char werr[256];
        werr[0] = '\0';
        if (ws_save(this->ws_path, this->ws, werr, sizeof werr)) {
            this->set_status( 2, "Saved '%s' to collection '%s'", name, col->get_str("name", ""));
        } else {
            this->set_status( 1, "Save failed: %s", werr);
        }
        this->refresh_flat();
        free(r);
    }
    void cycle_env(void) {
        if (this->ws == NULL) return;
        JVal *ws = this->ws;
        JVal *envs = ws->obj_get("environments");
        if (envs == NULL || envs->type != J_ARR || envs->nitems == 0) return;
        int cur = -1;
        for (int i = 0; i < envs->nitems; i++) {
            if (strcmp(envs->items[i]->get_str("name", ""), this->env_name) == 0) cur = i;
        }
        int next = (cur + 1) % envs->nitems;
        for (int i = 0; i < envs->nitems; i++) envs->items[i]->obj_set("active", jv_bool_new(i == next));
        cp_strlcpy(this->env_name, envs->items[next]->get_str("name", ""), sizeof this->env_name);
        char werr[256];
        werr[0] = '\0';
        if (ws_save(this->ws_path, this->ws, werr, sizeof werr)) this->set_status( 0, "Environment: %s", this->env_name);
        else this->set_status( 1, "Could not save environment: %s", werr);
    }
    int draw_text_block(int x, int y, int maxw, int maxlines, const char *text, int r, int g, int b) {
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
            this->clip( x, y + row * 14, maxw, tmp, r, g, b);
            row++;
            p = eol != NULL ? eol + 1 : NULL;
        }
        return row;
    }
    void draw_button(int x, int y, int w, int h, const char *label, int r, int g, int b) {
        this->box( x, y, w, h, r, g, b, 20, 24, 34);
        int tw = (int)strlen(label) * 8;
        this->text( x + (w - tw) / 2, y + (h - 8) / 2, label, 255, 255, 255);
    }
    void draw_field(int x, int y, int w, int h, const char *text, int focused, const char *placeholder, int show_caret) {
        this->box( x, y, w, h, 255, 255, 255, focused ? 64 : 200, focused ? 120 : 206, focused ? 220 : 218);
        if (focused) {
            this->fill( x, y, w, 2, 64, 120, 220);
            this->fill( x, y + h - 2, w, 2, 64, 120, 220);
            this->fill( x, y, 2, h, 64, 120, 220);
            this->fill( x + w - 2, y, 2, h, 64, 120, 220);
        }
        if (text == NULL || text[0] == '\0') {
            if (placeholder != NULL) this->clip( x + 8, y + (h - 8) / 2, w - 16, placeholder, 150, 156, 168);
        } else {
            this->clip( x + 8, y + (h - 8) / 2, w - 16, text, 28, 32, 40);
        }
        if (show_caret) {
            int tw = (int)strlen(text != NULL ? text : "") * 8;
            if (tw < w - 16) this->fill( x + 8 + tw + 1, y + 6, 2, h - 12, 64, 120, 220);
        }
    }
    void draw(void) {
        Layout L = Layout();
        L.compute(this->win_w, this->win_h);
        int w = L.w, h = L.h;
        this->fill( 0, 0, w, h, 247, 248, 250);

        /* top bar */
        this->fill( 0, 0, w, 34, 24, 28, 38);
        this->text( 12, 12, "cpostman", 255, 142, 92);
        this->text( 96, 12, "API development studio", 140, 150, 170);
        char right[640];
        snprintf(right, sizeof right, "workspace: %s   env: %s", path_basename(this->ws_path), this->env_name[0] ? this->env_name : "none");
        this->clip( w - (int)strlen(right) * 8 - 14, 12, 640, right, 170, 180, 198);

        /* sidebar */
        int sb_bottom = L.status_y;
        this->fill( 0, 34, L.side_w, sb_bottom - 34, 30, 34, 46);
        this->text( 12, 46, "COLLECTIONS", 255, 142, 92);
        int y = 64;
        this->flat_y0 = y;
        int max_flat_rows = (L.env_y - 96 - 26) / 22 - 4;
        if (max_flat_rows < 1) max_flat_rows = 1;
        int shown_flat = this->nflat < max_flat_rows ? this->nflat : max_flat_rows;
        for (int i = 0; i < shown_flat; i++) {
            int ry = this->flat_y0 + i * 22;
            if (i == this->sel_flat) this->fill( 0, ry - 3, L.side_w, 21, 58, 66, 92);
            int mr = 0, mg = 0, mb = 0;
            method_rgb(this->flat_method[i], &mr, &mg, &mb);
            this->text( 10, ry, this->flat_method[i], mr, mg, mb);
            this->clip( 70, ry, L.side_w - 78, this->flat_label[i], 220, 226, 238);
        }
        int hist_hdr_y = this->flat_y0 + this->nflat * 22 + 14;
        if (hist_hdr_y > L.env_y - 70) hist_hdr_y = L.env_y - 70;
        this->hist_y0 = hist_hdr_y + 18;
        this->text( 12, hist_hdr_y, "HISTORY", 255, 142, 92);
        JVal *ws = this->ws;
        JVal *hist = ws->obj_get("history");
        int nh = (hist != NULL && hist->type == J_ARR) ? hist->nitems : 0;
        int max_hist = (L.env_y - 8 - this->hist_y0) / 18;
        if (max_hist < 0) max_hist = 0;
        if (nh > max_hist) nh = max_hist;
        this->hist_rows = nh;
        for (int i = 0; i < nh; i++) {
            JVal *he = hist->items[i];
            int ry = this->hist_y0 + i * 18;
            int mr = 0, mg = 0, mb = 0;
            method_rgb(he->get_str("method", "GET"), &mr, &mg, &mb);
            this->clip( 10, ry, 36, he->get_str("method", ""), mr, mg, mb);
            int st = he->get_int("status", 0);
            char tail[180];
            const char *url = he->get_str("url", "");
            const char *scheme = strstr(url, "://");
            const char *pathp = scheme != NULL ? strchr(scheme + 3, '/') : url;
            snprintf(tail, sizeof tail, "%d %s", st, pathp != NULL ? pathp : "/");
            this->clip( 50, ry, L.side_w - 58, tail, 190, 198, 214);
        }
        if (nh == 0) this->text( 12, this->hist_y0, "no requests yet", 110, 118, 136);

        /* env + save buttons */
        this->box( 10, L.env_y, L.side_w - 20, 26, 44, 50, 68, 16, 20, 30);
        char envlbl[200];
        snprintf(envlbl, sizeof envlbl, "ENV: %s  (switch)", this->env_name[0] ? this->env_name : "none");
        this->clip( 18, L.env_y + 9, L.side_w - 32, envlbl, 190, 220, 255);
        this->draw_button( 10, L.save_y, L.side_w - 20, 26, "SAVE REQUEST", 62, 76, 108);

        /* request bar */
        int mr = 0, mg = 0, mb = 0;
        method_rgb(this->method, &mr, &mg, &mb);
        this->draw_button( L.method_x, L.method_y, L.method_w, L.method_h, this->method, mr, mg, mb);
        this->draw_field( L.url_x, L.url_y, L.url_w, L.url_h, this->url, this->focus == 1, "Enter request URL  (use {{variables}} from the environment)", this->focus == 1);
        this->draw_button( L.send_x, L.send_y, L.send_w, L.send_h, "SEND", 255, 108, 55);

        /* request tabs */
        for (int i = 0; i < 5; i++) {
            int tx = L.tab_x0 + i * L.tab_w;
            int sel = this->req_tab == i;
            this->text( tx + 10, L.tab_y + 7, g_tabs[i], sel ? 255 : 96, sel ? 108 : 104, sel ? 55 : 118);
            if (sel) this->fill( tx + 4, L.tab_y + L.tab_h - 3, L.tab_w - 8, 3, 255, 108, 55);
        }
        this->clip( L.mx + L.mw - 190, L.tab_y + 7, 190, "Cmd+Enter send · Cmd+S save", 150, 156, 168);

        /* editor panel */
        this->box( L.ed_x, L.ed_y, L.ed_w, L.ed_h, 255, 255, 255, 202, 207, 218);
        int ex = L.ed_x + 12, ey = L.ed_y + 10;
        int ew = L.ed_w - 24, eh = L.ed_h - 20;
        if (this->req_tab == 0) {
            this->text( ex, ey, "QUERY PARAMS - key=value, one per line", 120, 128, 140);
            this->draw_text_block( ex, ey + 20, ew, (eh - 28) / 14, this->params_text, 28, 32, 40);
            if (this->focus == 2) {
                /* caret */
                int lines = 0;
                for (const char *q = this->params_text; *q; q++) if (*q == '\n') lines++;
                size_t len = strlen(this->params_text);
                size_t last = len;
                if (len > 0) {
                    const char *nl = strrchr(this->params_text, '\n');
                    last = nl != NULL ? (size_t)(this->params_text + len - nl - 1) : len;
                }
                if (last < (size_t)(ew / 8)) this->fill( ex + (int)last * 8 + 1, ey + 20 + lines * 14, 2, 11, 64, 120, 220);
            }
        } else if (this->req_tab == 1) {
            this->text( ex, ey, "REQUEST HEADERS - Name: value, one per line", 120, 128, 140);
            this->draw_text_block( ex, ey + 20, ew, (eh - 28) / 14, this->headers_text, 28, 32, 40);
        } else if (this->req_tab == 2) {
            this->text( ex, ey, "REQUEST BODY - {{variables}} are substituted on send", 120, 128, 140);
            char bm[64];
            snprintf(bm, sizeof bm, "BODY: %s", body_mode_name(this->body_mode));
            this->box( L.ed_x + L.ed_w - 128, L.ed_y + 6, 116, 18, 238, 241, 246, 202, 207, 218);
            this->text( L.ed_x + L.ed_w - 120, L.ed_y + 11, bm, 60, 66, 82);
            this->draw_text_block( ex, ey + 20, ew, (eh - 28) / 14, this->body_text, 28, 32, 40);
        } else if (this->req_tab == 3) {
            static const char *hints[] = {"No authentication", "Bearer token", "user:password", "Header-Name: value"};
            static const char *names[] = {"NONE", "BEARER", "BASIC", "API KEY"};
            this->text( ex, ey, hints[this->auth_mode], 120, 128, 140);
            char am[64];
            snprintf(am, sizeof am, "AUTH: %s", names[this->auth_mode]);
            this->box( L.ed_x + L.ed_w - 128, L.ed_y + 6, 116, 18, 238, 241, 246, 202, 207, 218);
            this->text( L.ed_x + L.ed_w - 120, L.ed_y + 11, am, 60, 66, 82);
            if (this->auth_mode != AUTH_NONE) {
                this->box( ex, ey + 26, ew, 28, 255, 255, 255, this->focus == 2 ? 64 : 202, this->focus == 2 ? 120 : 207, this->focus == 2 ? 220 : 218);
                if (this->auth_text[0] == '\0') this->text( ex + 8, ey + 36, hints[this->auth_mode], 150, 156, 168);
                else this->clip( ex + 8, ey + 36, ew - 16, this->auth_text, 28, 32, 40);
            }
        } else {
            /* Code tab: curl snippet for the current editor state */
            Request *r = (Request *)calloc(1, sizeof(Request));
            ResolvedReq *rr = (ResolvedReq *)calloc(1, sizeof(ResolvedReq));
            char build_err[128];
            if (r != NULL && rr != NULL && this->build_request( r, build_err, sizeof build_err)) {
                KV vars[MAX_KV];
                int nv = 0;
                char err[128];
                char en[128];
                if (this->ws != NULL) ws_pick_env(this->ws, this->env_name, vars, &nv, en, sizeof en, err, sizeof err);
                if (r->resolve(vars, nv, rr, err, sizeof err)) {
                    SB snip = SB();
                    rr->snippet(&snip);
                    this->text( ex, ey, "CURL CODE SNIPPET", 120, 128, 140);
                    this->draw_text_block( ex, ey + 20, ew, (eh - 28) / 14, snip.cstr(), 28, 32, 40);
                    snip.drop();
                } else {
                    this->text( ex, ey, "Fix the request to see its curl snippet:", 120, 128, 140);
                    this->draw_text_block( ex, ey + 20, ew, 4, err, 190, 60, 60);
                }
            }
            free(r);
            free(rr);
        }

        /* response panel */
        this->box( L.mx, L.resp_y, L.mw, L.resp_status_h, 236, 239, 245, 202, 207, 218);
        if (!this->has_resp) {
            this->text( L.mx + 12, L.resp_y + 10, "RESPONSE - press SEND to run the request", 110, 118, 132);
        } else if (!this->resp.ok) {
            this->fill( L.mx + 4, L.resp_y + 4, 150, L.resp_status_h - 8, 208, 62, 62);
            this->text( L.mx + 14, L.resp_y + 10, "ERROR", 255, 255, 255);
            this->clip( L.mx + 162, L.resp_y + 10, 420, this->resp.error, 190, 60, 60);
        } else {
            int sr = 0, sg = 0, sb = 0;
            status_rgb(this->resp.status, &sr, &sg, &sb);
            char badge[20];
            snprintf(badge, sizeof badge, "%ld", this->resp.status);
            this->fill( L.mx + 4, L.resp_y + 4, 52, L.resp_status_h - 8, sr, sg, sb);
            this->text( L.mx + 14, L.resp_y + 10, badge, 255, 255, 255);
            char meta[512];
            snprintf(meta, sizeof meta, "%s · %.1f ms · %zu bytes · %s", this->resp.reason, this->resp.total_ms, this->resp.body_len,
                     this->resp.content_type[0] ? this->resp.content_type : "no content-type");
            this->clip( L.mx + 64, L.resp_y + 10, L.mw - 64 - 190, meta, 40, 44, 54);
        }
        int rx = L.mx + L.mw - 3 * 62;
        for (int i = 0; i < 3; i++) {
            int sel = this->resp_tab == i;
            this->text( rx + i * 62, L.resp_y + 10, g_resp_tabs[i], sel ? 255 : 96, sel ? 108 : 104, sel ? 55 : 118);
            if (sel) this->fill( rx + i * 62 - 2, L.resp_y + L.resp_status_h - 4, 52, 2, 255, 108, 55);
        }

        this->box( L.mx, L.body_y, L.mw, L.body_h, 255, 255, 255, 202, 207, 218);
        if (this->has_resp) {
            if (!this->resp.ok) {
                this->text( L.mx + 12, L.body_y + 10, "The request did not complete.", 190, 60, 60);
                this->clip( L.mx + 12, L.body_y + 28, L.mw - 24, this->resp.error, 40, 44, 54);
            } else {
                int visible = (L.body_h - 16) / 14;
                if (visible < 1) visible = 1;
                int max_scroll = (int)this->resp_lines.size() - visible;
                if (max_scroll < 0) max_scroll = 0;
                if (this->resp_scroll > max_scroll) this->resp_scroll = max_scroll;
                if (this->resp_scroll < 0) this->resp_scroll = 0;
                for (int i = 0; i < visible && this->resp_scroll + i < (int)this->resp_lines.size(); i++) {
                    CPLUS_NULLABLE const char *ln = this->resp_lines.at((size_t)(this->resp_scroll + i));
                    if (ln != NULL) this->text( L.mx + 12, L.body_y + 10 + i * 14, ln, 28, 32, 40);
                }
                if ((int)this->resp_lines.size() > visible) {
                    char sc[64];
                    snprintf(sc, sizeof sc, "%d/%d lines", this->resp_scroll + 1, (int)this->resp_lines.size());
                    this->text( L.mx + L.mw - 96, L.body_y + L.body_h - 12, sc, 150, 156, 168);
                }
            }
        } else {
            this->text( L.mx + 12, L.body_y + 12, "1. Pick a request on the left or type a URL", 160, 166, 178);
            this->text( L.mx + 12, L.body_y + 30, "2. Edit params / headers / body / auth", 160, 166, 178);
            this->text( L.mx + 12, L.body_y + 48, "3. Press SEND - status, timing and pretty JSON appear here", 160, 166, 178);
        }

        /* status bar */
        this->fill( 0, L.status_y, w, 24, 232, 235, 241);
        this->fill( 0, L.status_y, w, 1, 205, 210, 220);
        int stc[3] = {60, 66, 82};
        if (this->status_kind == 1) {
            stc[0] = 190;
            stc[1] = 50;
            stc[2] = 50;
        } else if (this->status_kind == 2) {
            stc[0] = 30;
            stc[1] = 130;
            stc[2] = 76;
        }
        this->clip( 10, L.status_y + 8, w - 360, this->status[0] ? this->status : "ready", stc[0], stc[1], stc[2]);
        this->clip( w - 340, L.status_y + 8, 330, this->ws_path, 130, 138, 152);
    }
    CPLUS_NULLABLE char *focus_buf(size_t *cap) {
        *cap = 0;
        if (this->focus == 1) {
            *cap = sizeof this->url;
            return this->url;
        }
        if (this->focus == 2) {
            if (this->req_tab == 0) {
                *cap = sizeof this->params_text;
                return this->params_text;
            }
            if (this->req_tab == 1) {
                *cap = sizeof this->headers_text;
                return this->headers_text;
            }
            if (this->req_tab == 2) {
                *cap = sizeof this->body_text;
                return this->body_text;
            }
            if (this->req_tab == 3) {
                *cap = sizeof this->auth_text;
                return this->auth_text;
            }
        }
        return NULL;
    }
    void handle_click(int mx, int my) {
        Layout L = Layout();
        L.compute(this->win_w, this->win_h);
        if (mx < L.side_w) {
            /* sidebar */
            if (my >= this->flat_y0 - 3 && this->nflat > 0) {
                int row = (my - (this->flat_y0 - 3)) / 22;
                if (row >= 0 && row < this->nflat && my < this->hist_y0 - 22) {
                    this->sel_flat = row;
                    JVal *ws = this->ws;
                    JVal *cols = ws->obj_get("collections");
                    JVal *c = cols != NULL ? cols->items[this->flat_col[row]] : NULL;
                    JVal *reqs = c != NULL ? c->obj_get("requests") : NULL;
                    JVal *rq = reqs != NULL ? reqs->items[this->flat_req[row]] : NULL;
                    if (rq != NULL) this->load_request( rq);
                    return;
                }
            }
            if (my >= this->hist_y0 && this->hist_rows > 0) {
                int row = (my - this->hist_y0) / 18;
                JVal *ws = this->ws;
                JVal *hist = ws->obj_get("history");
                if (row >= 0 && row < this->hist_rows && hist != NULL && row < hist->nitems) {
                    JVal *he = hist->items[row];
                    cp_strlcpy(this->method, he->get_str("method", "GET"), sizeof this->method);
                    cp_strlcpy(this->url, he->get_str("url", ""), sizeof this->url);
                    this->set_status( 0, "Loaded history entry: %s %s", this->method, this->url);
                    return;
                }
            }
            if (my >= L.env_y && my <= L.env_y + 26) {
                this->cycle_env();
                return;
            }
            if (my >= L.save_y && my <= L.save_y + 26) {
                this->save_request();
                return;
            }
            return;
        }
        if (my >= L.method_y && my <= L.method_y + L.method_h && mx >= L.method_x && mx <= L.method_x + L.method_w) {
            int idx = method_idx(this->method);
            cp_strlcpy(this->method, g_methods[(idx + 1) % N_METHODS], sizeof this->method);
            return;
        }
        if (mx >= L.url_x && mx <= L.url_x + L.url_w && my >= L.url_y && my <= L.url_y + L.url_h) {
            this->focus = 1;
            return;
        }
        if (mx >= L.send_x && mx <= L.send_x + L.send_w && my >= L.send_y && my <= L.send_y + L.send_h) {
            this->do_send();
            return;
        }
        if (my >= L.tab_y - 4 && my <= L.tab_y + L.tab_h + 2 && mx >= L.tab_x0) {
            int idx = (mx - L.tab_x0) / L.tab_w;
            if (idx >= 0 && idx < 5) {
                this->req_tab = idx;
                if (idx == 4) this->focus = 0;
                return;
            }
        }
        /* body mode / auth mode selector buttons */
        if (this->req_tab == 2 && mx >= L.ed_x + L.ed_w - 128 && mx <= L.ed_x + L.ed_w - 12 && my >= L.ed_y + 4 && my <= L.ed_y + 26) {
            this->body_mode = (this->body_mode + 1) % 4;
            return;
        }
        if (this->req_tab == 3 && mx >= L.ed_x + L.ed_w - 128 && mx <= L.ed_x + L.ed_w - 12 && my >= L.ed_y + 4 && my <= L.ed_y + 26) {
            this->auth_mode = (this->auth_mode + 1) % 4;
            return;
        }
        /* response tabs */
        int rx = L.mx + L.mw - 3 * 62;
        if (my >= L.resp_y && my <= L.resp_y + L.resp_status_h && mx >= rx) {
            int idx = (mx - rx) / 62;
            if (idx >= 0 && idx < 3) {
                this->resp_tab = idx;
                this->resp_scroll = 0;
                this->refresh_response_view();
                return;
            }
        }
        /* editor area focus */
        if (this->req_tab <= 3 && mx >= L.ed_x && mx <= L.ed_x + L.ed_w && my >= L.ed_y && my <= L.ed_y + L.ed_h) {
            this->focus = 2;
            return;
        }
        /* response body: click clears editor focus, lets arrow keys scroll */
        if (my >= L.body_y) {
            this->focus = 0;
            return;
        }
    }
    void handle_text(const char *t) {
        if (t == NULL || t[0] == '\0') return;
        size_t cap = 0;
        char *buf = this->focus_buf( &cap);
        if (buf == NULL) return;
        size_t l = strlen(buf);
        /* strip control chars (newlines come from Return) */
        for (const char *p = t; *p != '\0' && l + 1 < cap; p++) {
            if ((unsigned char)*p >= 0x20) buf[l++] = *p;
        }
        buf[l] = '\0';
    }
    void handle_key(SDL_Keycode key, SDL_Keymod mod) {
        int cmd = (mod & SDL_KMOD_GUI) != 0 || (mod & SDL_KMOD_CTRL) != 0;
        if (cmd && (key == SDLK_RETURN || key == SDLK_KP_ENTER)) {
            this->do_send();
            return;
        }
        if (cmd && key == SDLK_S) {
            this->save_request();
            return;
        }
        if (key == SDLK_TAB) {
            if (this->focus == 1) this->focus = this->req_tab <= 3 ? 2 : 1;
            else if (this->focus == 2) this->focus = 1;
            return;
        }
        if (key == SDLK_BACKSPACE) {
            size_t cap = 0;
            char *buf = this->focus_buf( &cap);
            if (buf != NULL) buf_backspace(buf);
            return;
        }
        if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (this->focus == 2 && (this->req_tab == 0 || this->req_tab == 1 || this->req_tab == 2)) {
                size_t cap = 0;
                char *buf = this->focus_buf( &cap);
                if (buf != NULL) {
                    size_t l = strlen(buf);
                    if (l + 2 < cap) {
                        buf[l] = '\n';
                        buf[l + 1] = '\0';
                    }
                }
            } else if (this->focus == 1) {
                this->do_send();
            }
            return;
        }
        if (key == SDLK_UP) {
            if (this->has_resp && this->resp_scroll > 0) this->resp_scroll--;
            return;
        }
        if (key == SDLK_DOWN) {
            if (this->has_resp) this->resp_scroll++;
            return;
        }
        if (key == SDLK_PAGEUP) {
            this->resp_scroll -= 10;
            if (this->resp_scroll < 0) this->resp_scroll = 0;
            return;
        }
        if (key == SDLK_PAGEDOWN) {
            this->resp_scroll += 10;
            return;
        }
        (void)cmd;
    }
    int run(const char *workspace_path, const char *shot_path, int run_on_start) {
        this->ws = NULL;
        this->win_w = 0;
        this->win_h = 0;
        this->nflat = 0;
        this->sel_flat = -1;
        this->has_resp = 0;
        this->resp_scroll = 0;
        this->req_tab = 0;
        this->resp_tab = 0;
        this->focus = 0;
        this->body_mode = 0;
        this->auth_mode = 0;
        this->status_kind = 0;
        this->method[0] = '\0';
        this->url[0] = '\0';
        this->params_text[0] = '\0';
        this->headers_text[0] = '\0';
        this->body_text[0] = '\0';
        this->auth_text[0] = '\0';
        this->env_name[0] = '\0';
        this->status[0] = '\0';
        this->shot_path[0] = '\0';
        this->ws_path[0] = '\0';
        this->resp.init();
        ws_path_default(this->ws_path, sizeof this->ws_path, workspace_path);
        if (shot_path != NULL && shot_path[0] != '\0') cp_strlcpy(this->shot_path, shot_path, sizeof this->shot_path);
        char err[512];
        err[0] = '\0';
        err[0] = '\0';
        this->ws = ws_load(this->ws_path, 1, NULL, err, sizeof err);
        if (this->ws == NULL) {
            fprintf(stderr, "cpostman: %s\n", err);
            return 2;
        }
        if (!ws_save(this->ws_path, this->ws, err, sizeof err)) {
            fprintf(stderr, "cpostman: warning: %s\n", err);
        }
        KV vars[MAX_KV];
        int nv = 0;
        ws_pick_env(this->ws, "", vars, &nv, this->env_name, sizeof this->env_name, err, sizeof err);
        this->refresh_flat();
        if (this->nflat > 0) {
            this->sel_flat = 0;
            JVal *ws = this->ws;
            JVal *cols = ws->obj_get("collections");
            JVal *col = cols->items[this->flat_col[0]];
            JVal *reqs = col->obj_get("requests");
            if (reqs != NULL && reqs->items != NULL && reqs->nitems > 0) this->load_request( reqs->items[this->flat_req[0]]);
        } else {
            cp_strlcpy(this->method, "GET", sizeof this->method);
        }

        if (!cplus_gfx_open(&this->g, "cpostman — API studio", 1280, 800)) {
            fprintf(stderr, "cpostman: could not open an SDL3 window (no display?)\n");
            jv_free(this->ws);
            this->ws = NULL;
            return 1;
        }
        SDL_StartTextInput(this->g.window);
        SDL_GetWindowSize(this->g.window, &this->win_w, &this->win_h);
        this->refresh_response_view();

        if (run_on_start && this->nflat > 0) this->do_send();

        int running = 1;
        int frames = 0;
        int shot_tries = 0;
        SDL_SyncWindow(this->g.window);
        while (running) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) {
                    running = 0;
                } else if (ev.type == SDL_EVENT_WINDOW_RESIZED) {
                    this->win_w = ev.window.data1;
                    this->win_h = ev.window.data2;
                    this->refresh_response_view();
                } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                    this->handle_click( (int)ev.button.x, (int)ev.button.y);
                } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                    if (ev.wheel.y > 0) this->resp_scroll -= 2;
                    else if (ev.wheel.y < 0) this->resp_scroll += 2;
                    if (this->resp_scroll < 0) this->resp_scroll = 0;
                } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                    this->handle_text( ev.text.text);
                } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                    SDL_Keymod mod = SDL_GetModState();
                    int cmd = (mod & SDL_KMOD_GUI) != 0 || (mod & SDL_KMOD_CTRL) != 0;
                    if (ev.key.key == SDLK_ESCAPE) {
                        running = 0;
                    } else if (cmd && ev.key.key == SDLK_Q) {
                        running = 0;
                    } else {
                        this->handle_key( ev.key.key, mod);
                    }
                }
            }
            this->draw();
            cplus_gfx_present(&this->g);
            frames++;
            if (this->shot_path[0] != '\0' && frames >= 8) {
                /* wait until the window is actually on screen; a compositor may
                 * still hand back a blank frame right after mapping the window */
                SDL_Surface *shot = SDL_RenderReadPixels(this->g.renderer, NULL);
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
                        this->draw();
                        cplus_gfx_present(&this->g);
                        SDL_Delay(60);
                        continue;
                    }
                    int ok = SDL_SavePNG(shot, this->shot_path) ? 1 : 0;
                    SDL_DestroySurface(shot);
                    printf("shot: %s (%s)\n", this->shot_path, ok ? "ok" : "failed");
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
        cplus_gfx_close(&this->g);
        this->free_lines();
        response_drop(&this->resp);
        jv_free(this->ws);
        this->ws = NULL;
        return 0;
    }
};

static Gui g_gui;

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
    return g_gui.run(workspace, shot, run_now);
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


