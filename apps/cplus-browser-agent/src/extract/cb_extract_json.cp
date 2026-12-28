/* cb_extract_json.cp — small JSON value tree for --spec and json_ld. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

static CPLUS_NULLABLE CbxJson *json_new(CbxJsonType t) {
    CbxJson *v = (CbxJson *)calloc(1, sizeof(CbxJson));
    if (v) v->type = t;
    return v;
}

void cbx_json_free(CbxJson *v) {
    size_t i;
    if (!v) return;
    free(v->str);
    for (i = 0; i < v->count; i++) {
        cbx_json_free(v->items[i]);
        if (v->keys) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->key_lens);
    free(v);
}

static int json_push(CbxJson *v, CPLUS_NULLABLE char *key, size_t klen, CbxJson *item) {
    if (v->count == v->cap) {
        size_t nc = v->cap ? v->cap * 2 : 8;
        CbxJson **ni = (CbxJson **)realloc(v->items, nc * sizeof(CbxJson *));
        if (!ni) return -1;
        v->items = ni;
        if (v->type == CBX_JSON_OBJ) {
            char **nk = (char **)realloc(v->keys, nc * sizeof(char *));
            size_t *nl = (size_t *)realloc(v->key_lens, nc * sizeof(size_t));
            if (!nk || !nl) {
                free(nk);
                free(nl);
                return -1;
            }
            v->keys = nk;
            v->key_lens = nl;
        }
        v->cap = nc;
    }
    if (v->type == CBX_JSON_OBJ) {
        v->keys[v->count] = key;
        v->key_lens[v->count] = klen;
    }
    v->items[v->count] = item;
    v->count++;
    return 0;
}

static void json_skip_ws(const char *s, size_t len, size_t *i) {
    while (*i < len) {
        unsigned char c = (unsigned char)s[*i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            (*i)++;
        } else {
            break;
        }
    }
}

static void utf8_push(CbBuf *b, uint32_t cp) {
    if (cp < 0x80) {
        cb_buf_putc(b, (char)cp);
    } else if (cp < 0x800) {
        cb_buf_putc(b, (char)(0xC0 | (cp >> 6)));
        cb_buf_putc(b, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        cb_buf_putc(b, (char)(0xE0 | (cp >> 12)));
        cb_buf_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        cb_buf_putc(b, (char)(0x80 | (cp & 0x3F)));
    } else {
        cb_buf_putc(b, (char)(0xF0 | (cp >> 18)));
        cb_buf_putc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
        cb_buf_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        cb_buf_putc(b, (char)(0x80 | (cp & 0x3F)));
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static CPLUS_NULLABLE char *json_parse_string(const char *s, size_t len, size_t *i, size_t *out_len) {
    CbBuf b;
    if (*i >= len || s[*i] != '"') return NULL;
    (*i)++;
    cb_buf_init(&b);
    while (*i < len) {
        unsigned char c = (unsigned char)s[*i];
        if (c == '"') {
            (*i)++;
            char *res = (char *)malloc(b.len + 1);
            size_t rl = b.len;
            if (!res) {
                cb_buf_drop(&b);
                return NULL;
            }
            if (rl > 0) memcpy(res, b.data, rl);
            res[rl] = 0;
            *out_len = rl;
            cb_buf_drop(&b);
            return res;
        }
        if (c == '\\') {
            (*i)++;
            if (*i >= len) break;
            c = (unsigned char)s[*i];
            (*i)++;
            switch (c) {
                case '"': cb_buf_putc(&b, '"'); break;
                case '\\': cb_buf_putc(&b, '\\'); break;
                case '/': cb_buf_putc(&b, '/'); break;
                case 'b': cb_buf_putc(&b, '\b'); break;
                case 'f': cb_buf_putc(&b, '\f'); break;
                case 'n': cb_buf_putc(&b, '\n'); break;
                case 'r': cb_buf_putc(&b, '\r'); break;
                case 't': cb_buf_putc(&b, '\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    int k;
                    if (*i + 4 > len) {
                        cb_buf_drop(&b);
                        return NULL;
                    }
                    for (k = 0; k < 4; k++) {
                        int h = hex_val(s[*i + k]);
                        if (h < 0) {
                            cb_buf_drop(&b);
                            return NULL;
                        }
                        cp = (cp << 4) | (uint32_t)h;
                    }
                    *i += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && *i + 6 <= len && s[*i] == '\\' && s[*i + 1] == 'u') {
                        uint32_t low = 0;
                        int ok = 1;
                        for (k = 0; k < 4; k++) {
                            int h = hex_val(s[*i + 2 + k]);
                            if (h < 0) {
                                ok = 0;
                                break;
                            }
                            low = (low << 4) | (uint32_t)h;
                        }
                        if (ok && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                            *i += 6;
                        }
                    }
                    utf8_push(&b, cp);
                    break;
                }
                default:
                    cb_buf_putc(&b, (char)c);
                    break;
            }
            continue;
        }
        cb_buf_putc(&b, (char)c);
        (*i)++;
    }
    cb_buf_drop(&b);
    return NULL;
}

static CPLUS_NULLABLE CbxJson *json_parse_value(const char *s, size_t len, size_t *i, int depth);

static CPLUS_NULLABLE CbxJson *json_parse_array(const char *s, size_t len, size_t *i, int depth) {
    CbxJson *arr = json_new(CBX_JSON_ARR);
    if (!arr) return NULL;
    (*i)++;
    json_skip_ws(s, len, i);
    if (*i < len && s[*i] == ']') {
        (*i)++;
        return arr;
    }
    for (;;) {
        CbxJson *item;
        json_skip_ws(s, len, i);
        item = json_parse_value(s, len, i, depth + 1);
        if (!item) {
            cbx_json_free(arr);
            return NULL;
        }
        if (json_push(arr, NULL, 0, item) != 0) {
            cbx_json_free(item);
            cbx_json_free(arr);
            return NULL;
        }
        json_skip_ws(s, len, i);
        if (*i >= len) {
            cbx_json_free(arr);
            return NULL;
        }
        if (s[*i] == ',') {
            (*i)++;
            continue;
        }
        if (s[*i] == ']') {
            (*i)++;
            return arr;
        }
        cbx_json_free(arr);
        return NULL;
    }
}

static CPLUS_NULLABLE CbxJson *json_parse_object(const char *s, size_t len, size_t *i, int depth) {
    CbxJson *obj = json_new(CBX_JSON_OBJ);
    if (!obj) return NULL;
    (*i)++;
    json_skip_ws(s, len, i);
    if (*i < len && s[*i] == '}') {
        (*i)++;
        return obj;
    }
    for (;;) {
        char *key;
        size_t klen = 0;
        CbxJson *val;
        json_skip_ws(s, len, i);
        key = json_parse_string(s, len, i, &klen);
        if (!key) {
            cbx_json_free(obj);
            return NULL;
        }
        json_skip_ws(s, len, i);
        if (*i >= len || s[*i] != ':') {
            free(key);
            cbx_json_free(obj);
            return NULL;
        }
        (*i)++;
        json_skip_ws(s, len, i);
        val = json_parse_value(s, len, i, depth + 1);
        if (!val) {
            free(key);
            cbx_json_free(obj);
            return NULL;
        }
        if (json_push(obj, key, klen, val) != 0) {
            free(key);
            cbx_json_free(val);
            cbx_json_free(obj);
            return NULL;
        }
        json_skip_ws(s, len, i);
        if (*i >= len) {
            cbx_json_free(obj);
            return NULL;
        }
        if (s[*i] == ',') {
            (*i)++;
            continue;
        }
        if (s[*i] == '}') {
            (*i)++;
            return obj;
        }
        cbx_json_free(obj);
        return NULL;
    }
}

static CPLUS_NULLABLE CbxJson *json_parse_value(const char *s, size_t len, size_t *i, int depth) {
    CbxJson *v;
    if (depth > 64) return NULL;
    json_skip_ws(s, len, i);
    if (*i >= len) return NULL;
    if (s[*i] == '"') {
        size_t slen = 0;
        char *str = json_parse_string(s, len, i, &slen);
        if (!str) return NULL;
        v = json_new(CBX_JSON_STR);
        if (!v) {
            free(str);
            return NULL;
        }
        v->str = str;
        v->slen = slen;
        return v;
    }
    if (s[*i] == '{') return json_parse_object(s, len, i, depth);
    if (s[*i] == '[') return json_parse_array(s, len, i, depth);
    if (*i + 4 <= len && strncmp(s + *i, "true", 4) == 0) {
        *i += 4;
        v = json_new(CBX_JSON_BOOL);
        if (v) v->boolean = 1;
        return v;
    }
    if (*i + 5 <= len && strncmp(s + *i, "false", 5) == 0) {
        *i += 5;
        v = json_new(CBX_JSON_BOOL);
        return v;
    }
    if (*i + 4 <= len && strncmp(s + *i, "null", 4) == 0) {
        *i += 4;
        return json_new(CBX_JSON_NULL);
    }
    if (s[*i] == '-' || (s[*i] >= '0' && s[*i] <= '9')) {
        char *end = (char *)(s + *i);
        double d = strtod(s + *i, &end);
        size_t consumed;
        if (!end || end == s + *i) return NULL;
        consumed = (size_t)(end - (s + *i));
        *i += consumed;
        v = json_new(CBX_JSON_NUM);
        if (v) v->number = d;
        return v;
    }
    return NULL;
}

CPLUS_NULLABLE CbxJson *cbx_json_parse(const char *s, size_t len) {
    size_t i = 0;
    CbxJson *v;
    if (!s) return NULL;
    v = json_parse_value(s, len, &i, 0);
    if (!v) return NULL;
    json_skip_ws(s, len, &i);
    if (i != len) {
        cbx_json_free(v);
        return NULL;
    }
    return v;
}

CPLUS_NULLABLE const CbxJson *cbx_json_get(const CbxJson *obj, const char *key) {
    size_t i, klen;
    if (!obj || obj->type != CBX_JSON_OBJ || !key) return NULL;
    klen = strlen(key);
    for (i = 0; i < obj->count; i++) {
        if (obj->key_lens[i] == klen && strncmp(obj->keys[i], key, klen) == 0) return obj->items[i];
    }
    return NULL;
}

int cbx_json_encode(const CbxJson *v, CbBuf *out) {
    size_t i;
    char num[64];
    if (!v) {
        cb_buf_append(out, "null", 4);
        return 0;
    }
    switch (v->type) {
        case CBX_JSON_NULL:
            cb_buf_append(out, "null", 4);
            return 0;
        case CBX_JSON_BOOL:
            cb_buf_append(out, v->boolean ? "true" : "false", v->boolean ? 4 : 5);
            return 0;
        case CBX_JSON_NUM: {
            double d = v->number;
            if (d == floor(d) && d >= -9007199254740992.0 && d <= 9007199254740992.0) {
                snprintf(num, sizeof(num), "%.0f", d);
            } else {
                snprintf(num, sizeof(num), "%.15g", d);
            }
            cb_buf_puts(out, num);
            return 0;
        }
        case CBX_JSON_STR:
            return cb_buf_append_json_string(out, v->str ? v->str : "", v->slen);
        case CBX_JSON_ARR:
            cb_buf_putc(out, '[');
            for (i = 0; i < v->count; i++) {
                if (i > 0) cb_buf_putc(out, ',');
                if (cbx_json_encode(v->items[i], out) != 0) return -1;
            }
            cb_buf_putc(out, ']');
            return 0;
        case CBX_JSON_OBJ:
            cb_buf_putc(out, '{');
            for (i = 0; i < v->count; i++) {
                if (i > 0) cb_buf_putc(out, ',');
                if (cb_buf_append_json_string(out, v->keys[i], v->key_lens[i]) != 0) return -1;
                cb_buf_putc(out, ':');
                if (cbx_json_encode(v->items[i], out) != 0) return -1;
            }
            cb_buf_putc(out, '}');
            return 0;
    }
    return 0;
}
