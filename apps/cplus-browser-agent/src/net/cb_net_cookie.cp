/* cb_net_cookie.cp — in-memory cookie jar: -b pairs, cookie files
 * (Netscape / name=value / JSON), cookie header generation and Set-Cookie.
 *
 * Wave 1, stream W1-9 (net + cli). Implements the cookie API in cb_net.hp.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdint.h>
#include <time.h>

#include "../include/cb_base.hp"
#include "../include/cb_net.hp"

static char * CPLUS_NULLABLE ck_strndup(const char *s, size_t n) {
    char *p;
    if (!s) return NULL;
    p = (char *)malloc(n + 1);
    if (!p) return NULL;
    if (n > 0) memcpy(p, s, n);
    memcpy(p + n, "", 1);
    return p;
}

static char * CPLUS_NULLABLE ck_strdup(const char *s) {
    if (!s) return NULL;
    return ck_strndup(s, strlen(s));
}

static char * CPLUS_NULLABLE ck_strdup_lower(const char *s) {
    char *p = ck_strdup(s);
    size_t i;
    if (!p) return NULL;
    for (i = 0; p[i]; i++) p[i] = (char)tolower((unsigned char)p[i]);
    return p;
}

static void ck_trim_span(const char **s, size_t *len) {
    const char *p = *s;
    size_t n = *len;
    while (n > 0 && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        p++;
        n--;
    }
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t' || p[n - 1] == '\r' || p[n - 1] == '\n')) n--;
    *s = p;
    *len = n;
}

void cb_cookie_jar_init(CbCookieJar *jar) {
    if (!jar) return;
    jar->cookies = NULL;
    jar->count = 0;
    jar->capacity = 0;
}

void cb_cookie_jar_drop(CbCookieJar *jar) {
    uint32_t i;
    if (!jar) return;
    for (i = 0; i < jar->count; i++) {
        free(jar->cookies[i].name);
        free(jar->cookies[i].value);
        free(jar->cookies[i].domain);
        free(jar->cookies[i].path);
    }
    free(jar->cookies);
    jar->cookies = NULL;
    jar->count = 0;
    jar->capacity = 0;
}

static CbNetError ck_append(CbCookieJar *jar, const char *name, const char *value, const char *domain,
                            const char *path, int secure, int64_t expires_unix, int http_only) {
    uint32_t i;
    CbCookie *slot;
    char *ndom = ck_strdup_lower(domain && domain[0] ? domain : "");
    char *ndef = (path && path[0]) ? ck_strdup(path) : ck_strdup("/");
    if (!ndom || !ndef) {
        free(ndom);
        free(ndef);
        return CB_NET_ERR_OOM;
    }
    for (i = 0; i < jar->count; i++) {
        CbCookie *c = &jar->cookies[i];
        if (strcmp(c->name, name) == 0 && strcasecmp(c->domain, ndom) == 0 &&
            strcmp(c->path, ndef) == 0) {
            char *nv = ck_strdup(value ? value : "");
            if (!nv) {
                free(ndom);
                free(ndef);
                return CB_NET_ERR_OOM;
            }
            free(c->value);
            c->value = nv;
            c->secure = secure;
            c->expires_unix = expires_unix;
            c->http_only = http_only;
            free(ndom);
            free(ndef);
            return CB_NET_OK;
        }
    }
    if (jar->count == jar->capacity) {
        uint32_t ncap = jar->capacity ? jar->capacity * 2u : 8u;
        CbCookie *grown = (CbCookie *)realloc(jar->cookies, (size_t)ncap * sizeof(CbCookie));
        if (!grown) {
            free(ndom);
            free(ndef);
            return CB_NET_ERR_OOM;
        }
        jar->cookies = grown;
        jar->capacity = ncap;
    }
    slot = &jar->cookies[jar->count];
    slot->name = ck_strdup(name);
    slot->value = ck_strdup(value ? value : "");
    slot->domain = ndom;
    slot->path = ndef;
    slot->secure = secure;
    slot->expires_unix = expires_unix;
    slot->http_only = http_only;
    if (!slot->name || !slot->value) {
        free(slot->name);
        free(slot->value);
        free(slot->domain);
        free(slot->path);
        return CB_NET_ERR_OOM;
    }
    jar->count++;
    return CB_NET_OK;
}

/* ---------------- Date parsing (HTTP dates) ---------------- */

static int ck_month_index(const char *m) {
    static const char *months[12] = {"jan", "feb", "mar", "apr", "may", "jun",
                                     "jul", "aug", "sep", "oct", "nov", "dec"};
    int i;
    for (i = 0; i < 12; i++) {
        if (strncasecmp(m, months[i], 3) == 0) return i;
    }
    return -1;
}

static int64_t ck_days_from_civil(int y, int m, int d) {
    int64_t era;
    unsigned yoe, doy, doe;
    y -= (m <= 2);
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - (int)era * 400);
    doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static int64_t ck_parse_http_date(const char *s) {
    char mon[16];
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    int monidx;
    int64_t days;
    if (!s) return 0;
    if (sscanf(s, "%*[^ ] %d %15[^ ] %d %d:%d:%d", &day, mon, &year, &hh, &mm, &ss) != 6) {
        if (sscanf(s, "%*[^ ] %d-%15[^-]-%d %d:%d:%d", &day, mon, &year, &hh, &mm, &ss) != 6) {
            if (sscanf(s, "%15s %d %d:%d:%d %d", mon, &day, &hh, &mm, &ss, &year) != 6) return 0;
        }
    }
    monidx = ck_month_index(mon);
    if (monidx < 0 || day < 1 || day > 31 || year < 70) return 0;
    if (year < 100) year += (year < 70) ? 2000 : 1900;
    days = ck_days_from_civil(year, monidx + 1, day);
    return days * 86400 + (int64_t)hh * 3600 + (int64_t)mm * 60 + (int64_t)ss;
}

/* ---------------- -b / Set-Cookie parsing ---------------- */

static CbNetError ck_add_text(CbCookieJar *jar, const char *text, size_t len, int64_t now_unix) {
    const char *part;
    const char *end;
    char * CPLUS_NULLABLE name = NULL;
    char * CPLUS_NULLABLE value = NULL;
    char * CPLUS_NULLABLE domain = NULL;
    char * CPLUS_NULLABLE path = NULL;
    int64_t expires = 0;
    int secure = 0, http_only = 0;
    CbNetError rc = CB_NET_OK;

    part = text;
    end = text + len;
    while (part <= end) {
        const char *semi = part;
        const char *pstart;
        size_t plen;
        while (semi < end && *semi != ';') semi++;
        pstart = part;
        plen = (size_t)(semi - part);
        ck_trim_span(&pstart, &plen);
        part = semi + 1;

        if (plen == 0) {
            if (semi >= end) break;
            continue;
        }
        if (!name) {
            const char *eq = (const char *)memchr(pstart, '=', plen);
            size_t nlen;
            if (!eq) {
                rc = CB_NET_ERR_URL;
                goto done;
            }
            nlen = (size_t)(eq - pstart);
            {
                const char *ns = pstart;
                ck_trim_span(&ns, &nlen);
                name = ck_strndup(ns, nlen);
            }
            {
                const char *vs = eq + 1;
                size_t vlen = (size_t)((pstart + plen) - vs);
                ck_trim_span(&vs, &vlen);
                value = ck_strndup(vs, vlen);
            }
            if (!name || !value) {
                rc = CB_NET_ERR_OOM;
                goto done;
            }
        } else {
            const char *eq = (const char *)memchr(pstart, '=', plen);
            size_t klen = eq ? (size_t)(eq - pstart) : plen;
            const char *ks = pstart;
            ck_trim_span(&ks, &klen);
            if (eq && klen == 4 && strncasecmp(ks, "path", 4) == 0) {
                const char *vs = eq + 1;
                size_t vlen = (size_t)((pstart + plen) - vs);
                ck_trim_span(&vs, &vlen);
                free(path);
                path = ck_strndup(vs, vlen);
            } else if (eq && klen == 6 && strncasecmp(ks, "domain", 6) == 0) {
                const char *vs = eq + 1;
                size_t vlen = (size_t)((pstart + plen) - vs);
                ck_trim_span(&vs, &vlen);
                free(domain);
                domain = ck_strndup(vs, vlen);
            } else if (eq && klen == 7 && strncasecmp(ks, "max-age", 7) == 0) {
                const char *vs = eq + 1;
                size_t vlen = (size_t)((pstart + plen) - vs);
                ck_trim_span(&vs, &vlen);
                expires = now_unix + (int64_t)strtoll(vs, NULL, 10);
            } else if (eq && klen == 7 && strncasecmp(ks, "expires", 7) == 0) {
                const char *vs = eq + 1;
                size_t vlen = (size_t)((pstart + plen) - vs);
                char tmp[128];
                ck_trim_span(&vs, &vlen);
                if (vlen >= sizeof(tmp)) vlen = sizeof(tmp) - 1;
                memcpy(tmp, vs, vlen);
                tmp[vlen] = '\0';
                expires = ck_parse_http_date(tmp);
            } else if (klen == 6 && strncasecmp(ks, "secure", 6) == 0) {
                secure = 1;
            } else if (klen == 8 && strncasecmp(ks, "httponly", 8) == 0) {
                http_only = 1;
            } else if (klen == 8 && strncasecmp(ks, "samesite", 8) == 0) {
                /* accepted and ignored */
            } else if (eq) {
                /* Another name=value pair in a -b argument: flush the
                 * previous cookie (with its attributes) first. */
                const char *vs = eq + 1;
                size_t vlen = (size_t)((pstart + plen) - vs);
                rc = ck_append(jar, name, value, domain ? domain : "", path ? path : "/", secure,
                               expires, http_only);
                if (rc != CB_NET_OK) goto done;
                free(name);
                free(value);
                free(domain);
                free(path);
                name = NULL;
                value = NULL;
                domain = NULL;
                path = NULL;
                secure = 0;
                http_only = 0;
                expires = 0;
                ck_trim_span(&vs, &vlen);
                name = ck_strndup(ks, klen);
                value = ck_strndup(vs, vlen);
                if (!name || !value) {
                    rc = CB_NET_ERR_OOM;
                    goto done;
                }
            }
        }
        if (semi >= end) break;
    }

    if (!name) {
        rc = CB_NET_ERR_URL;
        goto done;
    }
    rc = ck_append(jar, name, value, domain ? domain : "", path ? path : "/", secure, expires,
                   http_only);

done:
    free(name);
    free(value);
    free(domain);
    free(path);
    return rc;
}

CbNetError cb_cookie_jar_add_pair(CbCookieJar *jar, const char *text) {
    int64_t now;
    if (!jar || !text) return CB_NET_ERR_URL;
    now = (int64_t)time(NULL);
    /* Support several semicolon-separated name=value pairs: each name=value
     * group (attributes attach to the preceding pair). */
    {
        const char *p = text;
        size_t len = strlen(text);
        const char *start = p;
        CbNetError rc;
        /* Split at semicolons where the next token looks like name=value and
         * not an attribute of the preceding cookie. Simpler: hand the whole
         * text to ck_add_text; it already handles attributes and extra pairs
         * by adding extra name=value pairs as separate cookies. */
        rc = ck_add_text(jar, start, len, now);
        return rc;
    }
}

/* ---------------- Minimal JSON reader for cookie files ---------------- */

typedef struct CkJson {
    const char *p;
} CkJson;

static void ck_js_ws(CkJson *j) {
    while (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n') j->p++;
}

static int ck_hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int ck_js_string(CkJson *j, CbBuf *out) {
    if (*j->p != '"') return -1;
    j->p++;
    cb_buf_clear(out);
    while (*j->p && *j->p != '"') {
        unsigned char ch = (unsigned char)*j->p++;
        if (ch == '\\') {
            char e = *j->p++;
            switch (e) {
                case '"': cb_buf_putc(out, '"'); break;
                case '\\': cb_buf_putc(out, '\\'); break;
                case '/': cb_buf_putc(out, '/'); break;
                case 'b': cb_buf_putc(out, '\b'); break;
                case 'f': cb_buf_putc(out, '\f'); break;
                case 'n': cb_buf_putc(out, '\n'); break;
                case 'r': cb_buf_putc(out, '\r'); break;
                case 't': cb_buf_putc(out, '\t'); break;
                case 'u': {
                    int h0 = ck_hexval(j->p[0]), h1 = ck_hexval(j->p[1]), h2 = ck_hexval(j->p[2]),
                        h3 = ck_hexval(j->p[3]);
                    unsigned cp;
                    if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return -1;
                    cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                    j->p += 4;
                    if (cp < 0x80) {
                        cb_buf_putc(out, (char)cp);
                    } else if (cp < 0x800) {
                        cb_buf_putc(out, (char)(0xC0 | (cp >> 6)));
                        cb_buf_putc(out, (char)(0x80 | (cp & 0x3F)));
                    } else {
                        cb_buf_putc(out, (char)(0xE0 | (cp >> 12)));
                        cb_buf_putc(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
                        cb_buf_putc(out, (char)(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default: return -1;
            }
        } else {
            cb_buf_putc(out, (char)ch);
        }
    }
    if (*j->p != '"') return -1;
    j->p++;
    return 0;
}

static void ck_js_skip_value(CkJson *j);

static void ck_js_skip_value(CkJson *j) {
    CbBuf tmp;
    ck_js_ws(j);
    if (*j->p == '"') {
        cb_buf_init(&tmp);
        ck_js_string(j, &tmp);
        cb_buf_drop(&tmp);
    } else if (*j->p == '{' || *j->p == '[') {
        char open = *j->p;
        char close = open == '{' ? '}' : ']';
        int depth = 0;
        while (*j->p) {
            if (*j->p == '"') {
                cb_buf_init(&tmp);
                ck_js_string(j, &tmp);
                cb_buf_drop(&tmp);
                continue;
            }
            if (*j->p == open) depth++;
            if (*j->p == close) {
                depth--;
                j->p++;
                if (depth <= 0) break;
                continue;
            }
            j->p++;
        }
    } else {
        while (*j->p && *j->p != ',' && *j->p != '}' && *j->p != ']' && *j->p != ' ' &&
               *j->p != '\n' && *j->p != '\r' && *j->p != '\t')
            j->p++;
    }
}

static void ck_js_skip_number_or_bool(CkJson *j, double * CPLUS_NULLABLE num_out) {
    char tmp[64];
    size_t n = 0;
    ck_js_ws(j);
    while (*j->p && *j->p != ',' && *j->p != '}' && *j->p != ']' && *j->p != ' ' && *j->p != '\n' &&
           *j->p != '\r' && *j->p != '\t' && n + 1 < sizeof(tmp)) {
        tmp[n++] = *j->p++;
    }
    tmp[n] = '\0';
    if (num_out) *num_out = strtod(tmp, NULL);
}

static CbNetError ck_json_object(CbCookieJar *jar, CkJson *j, int default_secure) {
    char * CPLUS_NULLABLE name = NULL;
    char * CPLUS_NULLABLE value = NULL;
    char * CPLUS_NULLABLE domain = NULL;
    char * CPLUS_NULLABLE path = NULL;
    int64_t expires = 0;
    int secure = default_secure, http_only = 0;
    CbBuf key, str;
    CbNetError rc = CB_NET_OK;

    cb_buf_init(&key);
    cb_buf_init(&str);
    ck_js_ws(j);
    if (*j->p != '{') {
        cb_buf_drop(&key);
        cb_buf_drop(&str);
        return CB_NET_ERR_URL;
    }
    j->p++;
    ck_js_ws(j);
    while (*j->p && *j->p != '}') {
        ck_js_ws(j);
        if (ck_js_string(j, &key) != 0) {
            rc = CB_NET_ERR_URL;
            goto done;
        }
        ck_js_ws(j);
        if (*j->p != ':') {
            rc = CB_NET_ERR_URL;
            goto done;
        }
        j->p++;
        ck_js_ws(j);
        if (strcmp(cb_buf_cstr(&key), "name") == 0 || strcmp(cb_buf_cstr(&key), "value") == 0 ||
            strcmp(cb_buf_cstr(&key), "domain") == 0 || strcmp(cb_buf_cstr(&key), "path") == 0) {
            if (ck_js_string(j, &str) != 0) {
                rc = CB_NET_ERR_URL;
                goto done;
            }
            if (strcmp(cb_buf_cstr(&key), "name") == 0) {
                free(name);
                name = ck_strdup(cb_buf_cstr(&str));
            } else if (strcmp(cb_buf_cstr(&key), "value") == 0) {
                free(value);
                value = ck_strdup(cb_buf_cstr(&str));
            } else if (strcmp(cb_buf_cstr(&key), "domain") == 0) {
                free(domain);
                domain = ck_strdup(cb_buf_cstr(&str));
            } else {
                free(path);
                path = ck_strdup(cb_buf_cstr(&str));
            }
        } else if (strcmp(cb_buf_cstr(&key), "expires") == 0 ||
                   strcmp(cb_buf_cstr(&key), "expires_unix") == 0 ||
                   strcmp(cb_buf_cstr(&key), "max_age") == 0) {
            double num = 0;
            if (*j->p == '"') {
                if (ck_js_string(j, &str) == 0) num = strtod(cb_buf_cstr(&str), NULL);
            } else {
                ck_js_skip_number_or_bool(j, &num);
            }
            if (strcmp(cb_buf_cstr(&key), "max_age") == 0) {
                expires = (int64_t)time(NULL) + (int64_t)num;
            } else {
                expires = (int64_t)num;
            }
        } else if (strcmp(cb_buf_cstr(&key), "secure") == 0) {
            if (*j->p == 't') {
                secure = 1;
                j->p += 4;
            } else {
                ck_js_skip_number_or_bool(j, NULL);
            }
        } else if (strcmp(cb_buf_cstr(&key), "http_only") == 0 ||
                   strcmp(cb_buf_cstr(&key), "httpOnly") == 0) {
            if (*j->p == 't') {
                http_only = 1;
                j->p += 4;
            } else {
                ck_js_skip_number_or_bool(j, NULL);
            }
        } else {
            ck_js_skip_value(j);
        }
        ck_js_ws(j);
        if (*j->p == ',') {
            j->p++;
            ck_js_ws(j);
            continue;
        }
        break;
    }
    if (*j->p != '}') {
        rc = CB_NET_ERR_URL;
        goto done;
    }
    j->p++;
    if (!name) {
        rc = CB_NET_ERR_URL;
        goto done;
    }
    rc = ck_append(jar, name, value ? value : "", domain ? domain : "", path ? path : "/", secure,
                   expires, http_only);

done:
    free(name);
    free(value);
    free(domain);
    free(path);
    cb_buf_drop(&key);
    cb_buf_drop(&str);
    return rc;
}

static CbNetError ck_json_load(CbCookieJar *jar, const char *text) {
    CkJson j;
    CbNetError rc = CB_NET_OK;
    j.p = text;
    ck_js_ws(&j);
    if (*j.p == '[') {
        j.p++;
        ck_js_ws(&j);
        while (*j.p && *j.p != ']') {
            rc = ck_json_object(jar, &j, 0);
            if (rc != CB_NET_OK) return rc;
            ck_js_ws(&j);
            if (*j.p == ',') {
                j.p++;
                ck_js_ws(&j);
            } else {
                break;
            }
        }
        if (*j.p != ']') return CB_NET_ERR_URL;
        return CB_NET_OK;
    }
    if (*j.p == '{') {
        /* Look ahead to tell a cookie object from a name->value mapping. */
        CkJson probe = j;
        CbBuf key;
        int is_cookie_obj = 0;
        probe.p++;
        cb_buf_init(&key);
        ck_js_ws(&probe);
        if (*probe.p == '"' && ck_js_string(&probe, &key) == 0) {
            if (strcmp(cb_buf_cstr(&key), "name") == 0 || strcmp(cb_buf_cstr(&key), "value") == 0 ||
                strcmp(cb_buf_cstr(&key), "domain") == 0 || strcmp(cb_buf_cstr(&key), "path") == 0 ||
                strcmp(cb_buf_cstr(&key), "secure") == 0 || strcmp(cb_buf_cstr(&key), "expires") == 0 ||
                strcmp(cb_buf_cstr(&key), "http_only") == 0 || strcmp(cb_buf_cstr(&key), "httpOnly") == 0)
                is_cookie_obj = 1;
        }
        cb_buf_drop(&key);
        if (is_cookie_obj) return ck_json_object(jar, &j, 0);
        /* Mapping of name -> value string or cookie object. */
        j.p++;
        ck_js_ws(&j);
        while (*j.p && *j.p != '}') {
            CbBuf keybuf, valbuf;
            cb_buf_init(&keybuf);
            cb_buf_init(&valbuf);
            ck_js_ws(&j);
            if (ck_js_string(&j, &keybuf) != 0) {
                cb_buf_drop(&keybuf);
                cb_buf_drop(&valbuf);
                return CB_NET_ERR_URL;
            }
            ck_js_ws(&j);
            if (*j.p != ':') {
                cb_buf_drop(&keybuf);
                cb_buf_drop(&valbuf);
                return CB_NET_ERR_URL;
            }
            j.p++;
            ck_js_ws(&j);
            if (*j.p == '{') {
                /* Nested object: parse with the mapping key as name fallback. */
                size_t start_pos = (size_t)(j.p - text);
                CkJson sub = j;
                rc = ck_json_object(jar, &sub, 0);
                if (rc != CB_NET_OK) {
                    cb_buf_drop(&keybuf);
                    cb_buf_drop(&valbuf);
                    return rc;
                }
                j.p = text + (sub.p - text);
                (void)start_pos;
            } else if (*j.p == '"') {
                if (ck_js_string(&j, &valbuf) != 0) {
                    cb_buf_drop(&keybuf);
                    cb_buf_drop(&valbuf);
                    return CB_NET_ERR_URL;
                }
                rc = ck_append(jar, cb_buf_cstr(&keybuf), cb_buf_cstr(&valbuf), "", "/", 0, 0, 0);
                if (rc != CB_NET_OK) {
                    cb_buf_drop(&keybuf);
                    cb_buf_drop(&valbuf);
                    return rc;
                }
            } else {
                ck_js_skip_value(&j);
            }
            cb_buf_drop(&keybuf);
            cb_buf_drop(&valbuf);
            ck_js_ws(&j);
            if (*j.p == ',') {
                j.p++;
                ck_js_ws(&j);
            } else {
                break;
            }
        }
        if (*j.p != '}') return CB_NET_ERR_URL;
        return CB_NET_OK;
    }
    return CB_NET_ERR_URL;
}

/* ---------------- File load / save ---------------- */

CbNetError cb_cookie_jar_load_file(CbCookieJar *jar, const char *path) {
    FILE *f;
    char * CPLUS_NULLABLE data = NULL;
    size_t len = 0, cap = 0;
    CbNetError rc = CB_NET_OK;
    char linebuf[4096];
    int json_mode = 0;

    if (!jar || !path) return CB_NET_ERR_URL;
    f = fopen(path, "rb");
    if (!f) return CB_NET_ERR_IO;
    /* Peek at the first non-space byte to decide JSON vs line file. */
    {
        int ch;
        do {
            ch = fgetc(f);
        } while (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\xef' || ch == '\xbb' ||
                 ch == '\xbf');
        if (ch == '{' || ch == '[') json_mode = 1;
        if (json_mode) {
            cap = 1024;
            data = (char *)malloc(cap);
            if (!data) {
                rc = CB_NET_ERR_OOM;
                goto close_ret;
            }
            data[len++] = (char)ch;
            while (!feof(f)) {
                size_t n;
                if (len + 512 > cap) {
                    char *grown;
                    cap *= 2;
                    grown = (char *)realloc(data, cap);
                    if (!grown) {
                        rc = CB_NET_ERR_OOM;
                        goto close_ret;
                    }
                    data = grown;
                }
                n = fread(data + len, 1, 512, f);
                len += n;
                if (n == 0) break;
            }
            memcpy(data + len, "", 1);
            rc = ck_json_load(jar, data);
            goto close_ret;
        }
        rewind(f);
    }
    /* Line-oriented file: Netscape or name=value lines. */
    while (fgets(linebuf, (int)sizeof(linebuf), f)) {
        char *line = linebuf;
        size_t ll = strlen(line);
        while (ll > 0 && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) line[--ll] = '\0';
        if (ll == 0) continue;
        {
            int http_only = 0;
            const char *work = line;
            char *fields[7];
            int field_count = 0;
            char *scan;
            if (strncmp(work, "#HttpOnly_", 10) == 0) {
                http_only = 1;
                work += 10;
            } else if (work[0] == '#') {
                continue;
            }
            scan = (char *)work;
            while (field_count < 7) {
                char *tab = strchr(scan, '\t');
                fields[field_count++] = scan;
                if (!tab) break;
                *tab = '\0';
                scan = tab + 1;
            }
            if (field_count == 7) {
                char *host = fields[0];
                int tailmatch = strcmp(fields[1], "TRUE") == 0;
                char * CPLUS_NULLABLE dom;
                if (tailmatch && host[0] != '.') {
                    dom = (char *)malloc(strlen(host) + 2);
                    if (!dom) {
                        rc = CB_NET_ERR_OOM;
                        break;
                    }
                    dom[0] = '.';
                    strcpy(dom + 1, host);
                } else {
                    dom = ck_strdup(host);
                }
                rc = ck_append(jar, fields[5], fields[6], dom ? dom : "", fields[2],
                               strcmp(fields[3], "TRUE") == 0, (int64_t)strtoll(fields[4], NULL, 10),
                               http_only);
                free(dom);
                if (rc != CB_NET_OK) break;
            } else {
                rc = ck_add_text(jar, line, strlen(line), (int64_t)time(NULL));
                if (rc != CB_NET_OK) break;
            }
        }
    }
close_ret:
    fclose(f);
    free(data);
    return rc;
}

static int ck_write_json_string(FILE *f, const char *s) {
    const char *p = s ? s : "";
    if (fputc('"', f) == EOF) return -1;
    while (*p) {
        unsigned char ch = (unsigned char)*p++;
        switch (ch) {
            case '"': fputs("\\\"", f); break;
            case '\\': fputs("\\\\", f); break;
            case '\n': fputs("\\n", f); break;
            case '\r': fputs("\\r", f); break;
            case '\t': fputs("\\t", f); break;
            default:
                if (ch < 0x20) {
                    fprintf(f, "\\u%04x", (unsigned)ch);
                } else {
                    fputc((int)ch, f);
                }
                break;
        }
    }
    return fputc('"', f) == EOF ? -1 : 0;
}

CbNetError cb_cookie_jar_save_file(const CbCookieJar *jar, const char *path, int json) {
    FILE *f;
    uint32_t i;
    if (!jar || !path) return CB_NET_ERR_URL;
    f = fopen(path, "wb");
    if (!f) return CB_NET_ERR_IO;
    if (json) {
        fputc('[', f);
        for (i = 0; i < jar->count; i++) {
            const CbCookie *c = &jar->cookies[i];
            if (i > 0) fputc(',', f);
            fputs("{\"name\":", f);
            ck_write_json_string(f, c->name);
            fputs(",\"value\":", f);
            ck_write_json_string(f, c->value);
            fputs(",\"domain\":", f);
            ck_write_json_string(f, c->domain);
            fputs(",\"path\":", f);
            ck_write_json_string(f, c->path);
            fputs(",\"secure\":", f);
            fputs(c->secure ? "true" : "false", f);
            fprintf(f, ",\"expires\":%lld,\"http_only\":%s}", (long long)c->expires_unix,
                    c->http_only ? "true" : "false");
        }
        fputs("]\n", f);
    } else {
        fputs("# Netscape HTTP Cookie File\n", f);
        for (i = 0; i < jar->count; i++) {
            const CbCookie *c = &jar->cookies[i];
            const char *dom = (c->domain && c->domain[0]) ? c->domain : "";
            if (c->http_only) fputs("#HttpOnly_", f);
            fprintf(f, "%s\t%s\t%s\t%s\t%lld\t%s\t%s\n", dom,
                    (dom[0] == '.') ? "TRUE" : "FALSE", c->path && c->path[0] ? c->path : "/",
                    c->secure ? "TRUE" : "FALSE", (long long)c->expires_unix, c->name, c->value);
        }
    }
    if (ferror(f)) {
        fclose(f);
        return CB_NET_ERR_IO;
    }
    fclose(f);
    return CB_NET_OK;
}

/* ---------------- Header generation ---------------- */

static int ck_domain_matches(const char *cookie_domain, const char *host) {
    const char *d = cookie_domain;
    size_t dlen, hlen;
    if (!cookie_domain || !cookie_domain[0]) return 1;
    if (d[0] == '.') d++;
    dlen = strlen(d);
    hlen = host ? strlen(host) : 0;
    if (dlen == 0) return 1;
    if (hlen == dlen && strcasecmp(host, d) == 0) return 1;
    if (hlen > dlen && host[hlen - dlen - 1] == '.' && strcasecmp(host + hlen - dlen, d) == 0) return 1;
    return 0;
}

static int ck_path_matches(const char *cookie_path, const char *path) {
    size_t clen;
    if (!cookie_path || !cookie_path[0] || strcmp(cookie_path, "/") == 0) return 1;
    clen = strlen(cookie_path);
    if (!path) return 0;
    if (strncmp(path, cookie_path, clen) != 0) return 0;
    return path[clen] == '\0' || path[clen] == '/' || cookie_path[clen - 1] == '/';
}

int cb_cookie_jar_header(const CbCookieJar *jar, const CbUrl *url, CbBuf *out) {
    uint32_t i;
    int count = 0;
    int64_t now;
    int is_https;
    if (out) cb_buf_clear(out);
    if (!jar || !url || !out) return 0;
    now = (int64_t)time(NULL);
    is_https = url->scheme && strcmp(url->scheme, "https") == 0;
    for (i = 0; i < jar->count; i++) {
        const CbCookie *c = &jar->cookies[i];
        if (c->expires_unix > 0 && c->expires_unix <= now) continue;
        if (c->secure && !is_https) continue;
        if (!ck_domain_matches(c->domain, url->host)) continue;
        if (!ck_path_matches(c->path, url->path)) continue;
        if (count > 0) cb_buf_puts(out, "; ");
        cb_buf_puts(out, c->name);
        cb_buf_putc(out, '=');
        cb_buf_puts(out, c->value);
        count++;
    }
    return count;
}

/* Internal helper used by the HTTP client when a Set-Cookie header arrives. */
void cb_cookie_jar_add_set_cookie(CbCookieJar *jar, const CbUrl *url, const char *header_value) {
    const char *p;
    const char *semi;
    char * CPLUS_NULLABLE name = NULL;
    char * CPLUS_NULLABLE value = NULL;
    char * CPLUS_NULLABLE domain = NULL;
    char * CPLUS_NULLABLE path = NULL;
    int secure = 0, http_only = 0;
    int64_t expires = 0;
    int64_t now = (int64_t)time(NULL);
    int saw_domain = 0;
    size_t len;

    if (!jar || !url || !header_value) return;
    semi = strchr(header_value, ';');
    len = semi ? (size_t)(semi - header_value) : strlen(header_value);
    {
        const char *eq = (const char *)memchr(header_value, '=', len);
        if (!eq) return;
        {
            const char *ns = header_value;
            size_t nlen = (size_t)(eq - header_value);
            const char *vs = eq + 1;
            size_t vlen = len - nlen - 1;
            ck_trim_span(&ns, &nlen);
            ck_trim_span(&vs, &vlen);
            name = ck_strndup(ns, nlen);
            value = ck_strndup(vs, vlen);
        }
    }
    if (!name || !value) {
        goto done;
    }
    p = semi;
    while (p && *p == ';') {
        const char *start = p + 1;
        const char *next = strchr(start, ';');
        size_t plen = next ? (size_t)(next - start) : strlen(start);
        const char *ps = start;
        const char *eq;
        ck_trim_span(&ps, &plen);
        eq = (const char *)memchr(ps, '=', plen);
        if (eq) {
            const char *ks = ps;
            size_t klen = (size_t)(eq - ps);
            const char *vs = eq + 1;
            size_t vlen = (size_t)((ps + plen) - vs);
            ck_trim_span(&ks, &klen);
            ck_trim_span(&vs, &vlen);
            if (klen == 6 && strncasecmp(ks, "domain", 6) == 0) {
                free(domain);
                domain = ck_strndup(vs, vlen);
                saw_domain = 1;
            } else if (klen == 4 && strncasecmp(ks, "path", 4) == 0) {
                free(path);
                path = ck_strndup(vs, vlen);
            } else if (klen == 7 && strncasecmp(ks, "max-age", 7) == 0) {
                char tmp[32];
                size_t cl = vlen < sizeof(tmp) - 1 ? vlen : sizeof(tmp) - 1;
                memcpy(tmp, vs, cl);
                tmp[cl] = '\0';
                expires = now + (int64_t)strtoll(tmp, NULL, 10);
            } else if (klen == 7 && strncasecmp(ks, "expires", 7) == 0) {
                char tmp[128];
                size_t cl = vlen < sizeof(tmp) - 1 ? vlen : sizeof(tmp) - 1;
                memcpy(tmp, vs, cl);
                tmp[cl] = '\0';
                expires = ck_parse_http_date(tmp);
            }
        } else {
            if (plen == 6 && strncasecmp(ps, "secure", 6) == 0) secure = 1;
            if (plen == 8 && strncasecmp(ps, "httponly", 8) == 0) http_only = 1;
        }
        p = next;
    }
    if (!saw_domain) {
        free(domain);
        domain = ck_strdup(url->host ? url->host : "");
    }
    if (!path || path[0] == '\0') {
        free(path);
        path = ck_strdup("/");
        if (path && url->path && url->path[0] == '/' && strcmp(url->path, "/") != 0) {
            const char *last = strrchr(url->path, '/');
            if (last && last != url->path) {
                size_t dl = (size_t)(last - url->path);
                char *dir = ck_strndup(url->path, dl);
                if (dir) {
                    free(path);
                    path = dir;
                }
            }
        }
    }
    ck_append(jar, name, value, domain ? domain : "", path ? path : "/", secure, expires, http_only);
done:
    free(name);
    free(value);
    free(domain);
    free(path);
}
