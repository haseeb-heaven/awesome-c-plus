/* cb_extract_json.cp — small JSON value tree for --spec and json_ld.
 * The tree is the CbxJson class in cb_extract.hp; parsing stays here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

CbxJson *cbx_json_new(CbxJsonType t) {
    CbxJson *json_v = (CbxJson *)cb_alloc0(1, sizeof(CbxJson));
    if (json_v) json_v->type = t;
    return json_v;
}

void cbx_json_free(CbxJson *json_v) {
    if (!json_v) return;
    json_v->free_tree();
    cb_free_mem(json_v);
}

CPLUS_NULLABLE const CbxJson *cbx_json_get(const CbxJson *obj, const char *key) {
    CbxJson *json_mut = (CbxJson *)obj;
    if (!json_mut) return NULL;
    return json_mut->lookup(key);
}

int cbx_json_encode_tree(const CbxJson *v, CbBuf *out) {
    size_t i;
    char num[64];
    if (!v) {
        out->append("null", 4);
        return 0;
    }
    if (v->type == CBX_JSON_NULL) {
        out->append("null", 4);
        return 0;
    }
    if (v->type == CBX_JSON_BOOL) {
        out->append(v->boolean ? "true" : "false", v->boolean ? 4 : 5);
        return 0;
    }
    if (v->type == CBX_JSON_NUM) {
        double d = v->number;
        if (d == floor(d) && d >= -9007199254740992.0 && d <= 9007199254740992.0) {
            snprintf(num, sizeof(num), "%.0f", d);
        } else {
            snprintf(num, sizeof(num), "%.15g", d);
        }
        out->puts(num);
        return 0;
    }
    if (v->type == CBX_JSON_STR) {
        return out->append_json_string(v->str ? v->str : "", v->slen);
    }
    if (v->type == CBX_JSON_ARR) {
        out->putc('[');
        for (i = 0; i < v->count; i++) {
            if (i > 0) out->putc(',');
            if (cbx_json_encode_tree(v->items[i], out) != 0) return -1;
        }
        out->putc(']');
        return 0;
    }
    if (v->type == CBX_JSON_OBJ) {
        out->putc('{');
        for (i = 0; i < v->count; i++) {
            if (i > 0) out->putc(',');
            if (out->append_json_string(v->keys[i], v->key_lens[i]) != 0) return -1;
            out->putc(':');
            if (cbx_json_encode_tree(v->items[i], out) != 0) return -1;
        }
        out->putc('}');
        return 0;
    }
    return 0;
}

int cbx_json_encode(const CbxJson *v, CbBuf *out) {
    CbxJson *json_mut = (CbxJson *)v;
    if (!json_mut) {
        out->append("null", 4);
        return 0;
    }
    return json_mut->write_json(out);
}

CbxJson *cbx_json_clone(const CbxJson *json_src) {
    CbBuf buf_clone;
    CbxJson *copy;
    if (!json_src) return NULL;
    buf_clone.init();
    cbx_json_encode(json_src, &buf_clone);
    copy = cbx_json_parse(buf_clone.data ? buf_clone.data : "", buf_clone.len);
    return copy;
}

void cbx_json_array_append(CbxJson *json_arr, CbxJson *json_v) {
    size_t c = json_arr->count;
    CbxJson **items = (CbxJson **)cb_alloc((c + 1) * sizeof(CbxJson *));
    size_t k;
    if (!items) return;
    for (k = 0; k < c; k++) items[k] = json_arr->items[k];
    items[c] = json_v;
    if (json_arr->items) cb_free_mem(json_arr->items);
    json_arr->items = items;
    json_arr->count = c + 1;
    json_arr->cap = c + 1;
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
        b->putc((char)cp);
    } else if (cp < 0x800) {
        b->putc((char)(0xC0 | (cp >> 6)));
        b->putc((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        b->putc((char)(0xE0 | (cp >> 12)));
        b->putc((char)(0x80 | ((cp >> 6) & 0x3F)));
        b->putc((char)(0x80 | (cp & 0x3F)));
    } else {
        b->putc((char)(0xF0 | (cp >> 18)));
        b->putc((char)(0x80 | ((cp >> 12) & 0x3F)));
        b->putc((char)(0x80 | ((cp >> 6) & 0x3F)));
        b->putc((char)(0x80 | (cp & 0x3F)));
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
    b.init();
    while (*i < len) {
        unsigned char c = (unsigned char)s[*i];
        if (c == '"') {
            (*i)++;
            char *res = (char *)cb_alloc(b.len + 1);
            size_t rl = b.len;
            if (!res) return NULL;
            if (rl > 0) memcpy(res, b.data, rl);
            res[rl] = 0;
            *out_len = rl;
            return res;
        }
        if (c == '\\') {
            (*i)++;
            if (*i >= len) break;
            c = (unsigned char)s[*i];
            (*i)++;
            switch (c) {
                case '"': b.putc('"'); break;
                case '\\': b.putc('\\'); break;
                case '/': b.putc('/'); break;
                case 'b': b.putc('\b'); break;
                case 'f': b.putc('\f'); break;
                case 'n': b.putc('\n'); break;
                case 'r': b.putc('\r'); break;
                case 't': b.putc('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    int k;
                    if (*i + 4 > len) return NULL;
                    for (k = 0; k < 4; k++) {
                        int h = hex_val(s[*i + k]);
                        if (h < 0) return NULL;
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
                    b.putc((char)c);
                    break;
            }
            continue;
        }
        b.putc((char)c);
        (*i)++;
    }
    return NULL;
}

static CPLUS_NULLABLE CbxJson *json_parse_value(const char *s, size_t len, size_t *i, int depth);

static CPLUS_NULLABLE CbxJson *json_parse_array(const char *s, size_t len, size_t *i, int depth) {
    CbxJson *json_arr = cbx_json_new(CBX_JSON_ARR);
    if (!json_arr) return NULL;
    (*i)++;
    json_skip_ws(s, len, i);
    if (*i < len && s[*i] == ']') {
        (*i)++;
        return json_arr;
    }
    for (;;) {
        CbxJson *json_item;
        json_skip_ws(s, len, i);
        json_item = json_parse_value(s, len, i, depth + 1);
        if (!json_item) {
            cbx_json_free(json_arr);
            return NULL;
        }
        if (json_arr->push(NULL, 0, json_item) != 0) {
            cbx_json_free(json_item);
            cbx_json_free(json_arr);
            return NULL;
        }
        json_skip_ws(s, len, i);
        if (*i >= len) {
            cbx_json_free(json_arr);
            return NULL;
        }
        if (s[*i] == ',') {
            (*i)++;
            continue;
        }
        if (s[*i] == ']') {
            (*i)++;
            return json_arr;
        }
        cbx_json_free(json_arr);
        return NULL;
    }
}

static CPLUS_NULLABLE CbxJson *json_parse_object(const char *s, size_t len, size_t *i, int depth) {
    CbxJson *json_obj = cbx_json_new(CBX_JSON_OBJ);
    if (!json_obj) return NULL;
    (*i)++;
    json_skip_ws(s, len, i);
    if (*i < len && s[*i] == '}') {
        (*i)++;
        return json_obj;
    }
    for (;;) {
        char *key;
        size_t klen = 0;
        CbxJson *json_val;
        json_skip_ws(s, len, i);
        key = json_parse_string(s, len, i, &klen);
        if (!key) {
            cbx_json_free(json_obj);
            return NULL;
        }
        json_skip_ws(s, len, i);
        if (*i >= len || s[*i] != ':') {
            cb_free_mem(key);
            cbx_json_free(json_obj);
            return NULL;
        }
        (*i)++;
        json_skip_ws(s, len, i);
        json_val = json_parse_value(s, len, i, depth + 1);
        if (!json_val) {
            cb_free_mem(key);
            cbx_json_free(json_obj);
            return NULL;
        }
        if (json_obj->push(key, klen, json_val) != 0) {
            cb_free_mem(key);
            cbx_json_free(json_val);
            cbx_json_free(json_obj);
            return NULL;
        }
        json_skip_ws(s, len, i);
        if (*i >= len) {
            cbx_json_free(json_obj);
            return NULL;
        }
        if (s[*i] == ',') {
            (*i)++;
            continue;
        }
        if (s[*i] == '}') {
            (*i)++;
            return json_obj;
        }
        cbx_json_free(json_obj);
        return NULL;
    }
}

static CPLUS_NULLABLE CbxJson *json_parse_value(const char *s, size_t len, size_t *i, int depth) {
    CbxJson *json_v;
    if (depth > 64) return NULL;
    json_skip_ws(s, len, i);
    if (*i >= len) return NULL;
    if (s[*i] == '"') {
        size_t slen = 0;
        char *str = json_parse_string(s, len, i, &slen);
        if (!str) return NULL;
        json_v = cbx_json_new(CBX_JSON_STR);
        if (!json_v) {
            cb_free_mem(str);
            return NULL;
        }
        json_v->str = str;
        json_v->slen = slen;
        return json_v;
    }
    if (s[*i] == '{') return json_parse_object(s, len, i, depth);
    if (s[*i] == '[') return json_parse_array(s, len, i, depth);
    if (*i + 4 <= len && strncmp(s + *i, "true", 4) == 0) {
        *i += 4;
        json_v = cbx_json_new(CBX_JSON_BOOL);
        if (json_v) json_v->boolean = 1;
        return json_v;
    }
    if (*i + 5 <= len && strncmp(s + *i, "false", 5) == 0) {
        *i += 5;
        json_v = cbx_json_new(CBX_JSON_BOOL);
        return json_v;
    }
    if (*i + 4 <= len && strncmp(s + *i, "null", 4) == 0) {
        *i += 4;
        return cbx_json_new(CBX_JSON_NULL);
    }
    if (s[*i] == '-' || (s[*i] >= '0' && s[*i] <= '9')) {
        char *end = (char *)(s + *i);
        double d = strtod(s + *i, &end);
        size_t consumed;
        if (!end || end == s + *i) return NULL;
        consumed = (size_t)(end - (s + *i));
        *i += consumed;
        json_v = cbx_json_new(CBX_JSON_NUM);
        if (json_v) json_v->number = d;
        return json_v;
    }
    return NULL;
}

CbxJson *cbx_json_parse(const char *s, size_t len) {
    size_t i = 0;
    CbxJson *json_v;
    if (!s) return NULL;
    json_v = json_parse_value(s, len, &i, 0);
    if (!json_v) return NULL;
    json_skip_ws(s, len, &i);
    if (i != len) {
        cbx_json_free(json_v);
        return NULL;
    }
    return json_v;
}
