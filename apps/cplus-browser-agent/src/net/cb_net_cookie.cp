/* cb_net_cookie.cp — in-memory cookie jar: -b pairs, cookie files
 * (Netscape / name=value / JSON), cookie header generation and Set-Cookie.
 *
 * Wave 1, stream W1-9 (net + cli). The CbCookie / CbCookieJar classes in
 * cb_net.hp own the state and behaviour; this file keeps the pure parsing
 * helpers and the cb_cookie_jar_* compatibility wrappers.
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
#include "cb_net_internal.hp"

char * CPLUS_NULLABLE ck_strndup(const char *s, size_t n) {
    char *p;
    if (!s) return NULL;
    p = (char *)malloc(n + 1);
    if (!p) return NULL;
    if (n > 0) memcpy(p, s, n);
    memcpy(p + n, "", 1);
    return p;
}

char * CPLUS_NULLABLE ck_strdup(const char *s) {
    if (!s) return NULL;
    return ck_strndup(s, strlen(s));
}

char * CPLUS_NULLABLE ck_strdup_lower(const char *s) {
    char *p = ck_strdup(s);
    size_t i;
    if (!p) return NULL;
    for (i = 0; p[i]; i++) p[i] = (char)tolower((unsigned char)p[i]);
    return p;
}

void ck_trim_span(const char **s, size_t *len) {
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

int64_t ck_parse_http_date(const char *s) {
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

/* ---------------- Minimal JSON reader for cookie files ---------------- */

int ck_hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static CbNetError ck_json_object(CbCookieJar *jar, CkJson *j, int default_secure) {
    char * CPLUS_NULLABLE name = NULL;
    char * CPLUS_NULLABLE value = NULL;
    char * CPLUS_NULLABLE domain = NULL;
    char * CPLUS_NULLABLE path = NULL;
    int64_t expires = 0;
    int secure = default_secure, http_only = 0;
    CbBuf key;
    CbBuf str;
    CbNetError rc = CB_NET_OK;

    key.init();
    str.init();
    j->ws();
    if (*j->p != '{') {
        return CB_NET_ERR_URL;
    }
    j->p++;
    j->ws();
    while (*j->p && *j->p != '}') {
        j->ws();
        if (j->string(&key) != 0) {
            rc = CB_NET_ERR_URL;
            goto done;
        }
        j->ws();
        if (*j->p != ':') {
            rc = CB_NET_ERR_URL;
            goto done;
        }
        j->p++;
        j->ws();
        if (strcmp(key.cstr(), "name") == 0 || strcmp(key.cstr(), "value") == 0 ||
            strcmp(key.cstr(), "domain") == 0 || strcmp(key.cstr(), "path") == 0) {
            if (j->string(&str) != 0) {
                rc = CB_NET_ERR_URL;
                goto done;
            }
            if (strcmp(key.cstr(), "name") == 0) {
                free(name);
                name = ck_strdup(str.cstr());
            } else if (strcmp(key.cstr(), "value") == 0) {
                free(value);
                value = ck_strdup(str.cstr());
            } else if (strcmp(key.cstr(), "domain") == 0) {
                free(domain);
                domain = ck_strdup(str.cstr());
            } else {
                free(path);
                path = ck_strdup(str.cstr());
            }
        } else if (strcmp(key.cstr(), "expires") == 0 ||
                   strcmp(key.cstr(), "expires_unix") == 0 ||
                   strcmp(key.cstr(), "max_age") == 0) {
            double num = 0;
            if (*j->p == '"') {
                if (j->string(&str) == 0) num = strtod(str.cstr(), NULL);
            } else {
                j->skip_number_or_bool(&num);
            }
            if (strcmp(key.cstr(), "max_age") == 0) {
                expires = (int64_t)time(NULL) + (int64_t)num;
            } else {
                expires = (int64_t)num;
            }
        } else if (strcmp(key.cstr(), "secure") == 0) {
            if (*j->p == 't') {
                secure = 1;
                j->p += 4;
            } else {
                j->skip_number_or_bool(NULL);
            }
        } else if (strcmp(key.cstr(), "http_only") == 0 ||
                   strcmp(key.cstr(), "httpOnly") == 0) {
            if (*j->p == 't') {
                http_only = 1;
                j->p += 4;
            } else {
                j->skip_number_or_bool(NULL);
            }
        } else {
            j->skip_value();
        }
        j->ws();
        if (*j->p == ',') {
            j->p++;
            j->ws();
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
    rc = jar->append(name, value ? value : "", domain ? domain : "", path ? path : "/", secure,
                     expires, http_only);

done:
    free(name);
    free(value);
    free(domain);
    free(path);
    return rc;
}

CbNetError ck_json_load(CbCookieJar *jar, const char *text) {
    CkJson j;
    CbNetError rc = CB_NET_OK;
    j.p = text;
    j.ws();
    if (*j.p == '[') {
        j.p++;
        j.ws();
        while (*j.p && *j.p != ']') {
            rc = ck_json_object(jar, &j, 0);
            if (rc != CB_NET_OK) return rc;
            j.ws();
            if (*j.p == ',') {
                j.p++;
                j.ws();
            } else {
                break;
            }
        }
        if (*j.p != ']') return CB_NET_ERR_URL;
        return CB_NET_OK;
    }
    if (*j.p == '{') {
        /* Look ahead to tell a cookie object from a name->value mapping. */
        CkJson probe;
        CbBuf key;
        int is_cookie_obj = 0;
        probe.p = j.p;
        probe.p++;
        key.init();
        probe.ws();
        if (*probe.p == '"' && probe.string(&key) == 0) {
            if (strcmp(key.cstr(), "name") == 0 || strcmp(key.cstr(), "value") == 0 ||
                strcmp(key.cstr(), "domain") == 0 || strcmp(key.cstr(), "path") == 0 ||
                strcmp(key.cstr(), "secure") == 0 || strcmp(key.cstr(), "expires") == 0 ||
                strcmp(key.cstr(), "http_only") == 0 || strcmp(key.cstr(), "httpOnly") == 0)
                is_cookie_obj = 1;
        }
        if (is_cookie_obj) return ck_json_object(jar, &j, 0);
        /* Mapping of name -> value string or cookie object. */
        j.p++;
        j.ws();
        while (*j.p && *j.p != '}') {
            CbBuf keybuf;
            CbBuf valbuf;
            keybuf.init();
            valbuf.init();
            j.ws();
            if (j.string(&keybuf) != 0) {
                return CB_NET_ERR_URL;
            }
            j.ws();
            if (*j.p != ':') {
                return CB_NET_ERR_URL;
            }
            j.p++;
            j.ws();
            if (*j.p == '{') {
                /* Nested object: parse with the mapping key as name fallback. */
                size_t start_pos = (size_t)(j.p - text);
                CkJson sub;
                sub.p = j.p;
                rc = ck_json_object(jar, &sub, 0);
                if (rc != CB_NET_OK) {
                    return rc;
                }
                j.p = text + (sub.p - text);
                (void)start_pos;
            } else if (*j.p == '"') {
                if (j.string(&valbuf) != 0) {
                    return CB_NET_ERR_URL;
                }
                rc = jar->append(keybuf.cstr(), valbuf.cstr(), "", "/", 0, 0, 0);
                if (rc != CB_NET_OK) {
                    return rc;
                }
            } else {
                j.skip_value();
            }
            j.ws();
            if (*j.p == ',') {
                j.p++;
                j.ws();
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

int ck_write_json_string(FILE *f, const char *s) {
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

/* ---------------- Header generation ---------------- */

int ck_domain_matches(const char *cookie_domain, const char *host) {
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

int ck_path_matches(const char *cookie_path, const char *path) {
    size_t clen;
    if (!cookie_path || !cookie_path[0] || strcmp(cookie_path, "/") == 0) return 1;
    clen = strlen(cookie_path);
    if (!path) return 0;
    if (strncmp(path, cookie_path, clen) != 0) return 0;
    return path[clen] == '\0' || path[clen] == '/' || cookie_path[clen - 1] == '/';
}

/* compatibility wrappers: delegate to the CbCookieJar class methods */
void cb_cookie_jar_init(CbCookieJar *jar) {
    if (!jar) return;
    jar->init();
}

void cb_cookie_jar_drop(CbCookieJar *jar) {
    if (!jar) return;
    jar->drop();
}

CbNetError cb_cookie_jar_add_pair(CbCookieJar *jar, const char *text) {
    if (!jar || !text) return CB_NET_ERR_URL;
    /* Support several semicolon-separated name=value pairs: each name=value
     * group (attributes attach to the preceding pair). */
    return jar->add_text(text, strlen(text), (int64_t)time(NULL));
}

CbNetError cb_cookie_jar_load_file(CbCookieJar *jar, const char *path) {
    if (!jar) return CB_NET_ERR_URL;
    return jar->load_file(path);
}

CbNetError cb_cookie_jar_save_file(const CbCookieJar *jar, const char *path, int json) {
    CbCookieJar *m = (CbCookieJar *)jar;
    if (!m) return CB_NET_ERR_URL;
    return m->save_file(path, json);
}

int cb_cookie_jar_header(const CbCookieJar *jar, const CbUrl *url, CbBuf *out) {
    CbCookieJar *m = (CbCookieJar *)jar;
    if (!m) return 0;
    return m->header(url, out);
}

void cb_cookie_jar_add_set_cookie(CbCookieJar *jar, const CbUrl *url, const char *header_value) {
    if (!jar) return;
    jar->add_set_cookie(url, header_value);
}
