/* cb_extract_meta.cp — document metadata as a JSON object. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

typedef struct CbxMetaLink {
    char *url;
    char *rel;
    char *mime;
    char *lang;
    char *title;
    char *sizes;
} CbxMetaLink;

typedef struct CbxMetaPair {
    char *key;
    char **values;
    size_t count;
    size_t cap;
} CbxMetaPair;

typedef struct CbxMeta {
    char *title;
    char *description;
    char *canonical;
    char *language;
    char *author;
    char *published;
    char *modified;
    char *robots;
    CbxMetaPair *og;
    size_t og_count, og_cap;
    CbxMetaPair *tw;
    size_t tw_count, tw_cap;
    CbxMetaLink *icons;
    size_t icons_count, icons_cap;
    CbxMetaLink *feeds;
    size_t feeds_count, feeds_cap;
    CbxMetaLink *alternates;
    size_t alternates_count, alternates_cap;
    CbxJsonSlot *json_ld;
    size_t json_ld_count, json_ld_cap;
    CbxJsonSlot *micro;
    size_t micro_count, micro_cap;
    int has_refs;
} CbxMeta;

static CPLUS_NULLABLE char *dup_str(const char *s) {
    size_t n;
    char *copy;
    if (!s) s = "";
    n = strlen(s);
    copy = (char *)malloc(n + 1);
    if (!copy) return NULL;
    memcpy(copy, s, n + 1);
    return copy;
}

static CPLUS_NULLABLE char *dup_trimmed(const char *s) {
    size_t a = 0, n;
    char *copy;
    if (!s) s = "";
    n = strlen(s);
    while (n > a && cbx_is_ws((unsigned char)s[n - 1])) n--;
    while (a < n && cbx_is_ws((unsigned char)s[a])) a++;
    copy = (char *)malloc(n - a + 1);
    if (!copy) return NULL;
    memcpy(copy, s + a, n - a);
    copy[n - a] = 0;
    return copy;
}

static CPLUS_NULLABLE char *dup_lower(const char *s) {
    char *copy = dup_str(s);
    size_t i;
    if (!copy) return NULL;
    for (i = 0; copy[i]; i++) {
        if (copy[i] >= 'A' && copy[i] <= 'Z') copy[i] = (char)(copy[i] + 32);
    }
    return copy;
}

static void meta_init(CbxMeta *m) {
    memset(m, 0, sizeof(*m));
    m->title = dup_str("");
    m->description = dup_str("");
    m->canonical = dup_str("");
    m->language = dup_str("");
    m->author = dup_str("");
    m->published = dup_str("");
    m->modified = dup_str("");
    m->robots = dup_str("");
}

static char *replace_str(char *slot, const char *val) {
    char *n = dup_str(val);
    free(slot);
    return n;
}

static void meta_append(char **slot, const char *val, const char *sep) {
    size_t a = *slot ? strlen(*slot) : 0;
    size_t b = strlen(val);
    size_t sl = sep ? strlen(sep) : 0;
    char *n = (char *)malloc(a + sl + b + 1);
    if (!n) return;
    if (a) memcpy(n, *slot, a);
    if (sl && a) memcpy(n + a, sep, sl);
    memcpy(n + a + (a ? sl : 0), val, b);
    n[a + (a ? sl : 0) + b] = 0;
    {
        char *old = *slot;
        *slot = n;
        if (old) free(old);
    }
}

static void meta_link_free(CbxMetaLink *l) {
    free(l->url);
    free(l->rel);
    free(l->mime);
    free(l->lang);
    free(l->title);
    free(l->sizes);
}

static CbxMetaLink meta_link_copy(const CbxMetaLink *l) {
    CbxMetaLink c;
    c.url = dup_str(l->url);
    c.rel = dup_str(l->rel);
    c.mime = dup_str(l->mime);
    c.lang = dup_str(l->lang);
    c.title = dup_str(l->title);
    c.sizes = dup_str(l->sizes);
    return c;
}

static CbxMetaLink meta_link_make(const char *url, const char *rel, const char *mime, const char *lang,
                                  const char *title, const char *sizes) {
    CbxMetaLink l;
    l.url = dup_str(url);
    l.rel = dup_str(rel);
    l.mime = dup_str(mime);
    l.lang = dup_str(lang);
    l.title = dup_str(title);
    l.sizes = dup_str(sizes);
    return l;
}

static void meta_push_link(CbxMetaLink **arr, size_t *count, size_t *cap, const CbxMetaLink *l) {
    if (*count == *cap) {
        size_t nc = *cap ? *cap * 2 : 4;
        CbxMetaLink *na = (CbxMetaLink *)malloc(nc * sizeof(CbxMetaLink));
        if (!na) return;
        if (*count > 0 && *arr) memcpy(na, *arr, *count * sizeof(CbxMetaLink));
        if (*arr) free(*arr);
        *arr = na;
        *cap = nc;
    }
    (*arr)[(*count)++] = meta_link_copy(l);
}

static CPLUS_NULLABLE CbxMetaPair *meta_pair_get(CbxMetaPair **arr, size_t *count, size_t *cap, const char *key) {
    size_t i;
    CbxMetaPair *pair;
    for (i = 0; i < *count; i++) {
        if (strcmp((*arr)[i].key, key) == 0) return &(*arr)[i];
    }
    if (*count == *cap) {
        size_t nc = *cap ? *cap * 2 : 4;
        CbxMetaPair *na = (CbxMetaPair *)malloc(nc * sizeof(CbxMetaPair));
        if (!na) return NULL;
        if (*count > 0 && *arr) memcpy(na, *arr, *count * sizeof(CbxMetaPair));
        if (*arr) free(*arr);
        *arr = na;
        *cap = nc;
    }
    pair = &(*arr)[(*count)++];
    memset(pair, 0, sizeof(*pair));
    pair->key = dup_str(key);
    return pair;
}

static void meta_pair_push(CbxMetaPair **arr, size_t *count, size_t *cap, const char *key, const char *val) {
    CbxMetaPair *p = meta_pair_get(arr, count, cap, key);
    if (!p) return;
    if (p->count == p->cap) {
        size_t nc = p->cap ? p->cap * 2 : 2;
        char **nv = (char **)malloc(nc * sizeof(char *));
        if (!nv) return;
        if (p->count > 0 && p->values) memcpy(nv, p->values, p->count * sizeof(char *));
        if (p->values) free(p->values);
        p->values = nv;
        p->cap = nc;
    }
    p->values[p->count++] = dup_str(val);
}

static CPLUS_NULLABLE const char *pair_first_value(CbxMetaPair *arr, size_t count, const char *key) {
    size_t i;
    for (i = 0; i < count; i++) {
        if (strcmp(arr[i].key, key) == 0 && arr[i].count > 0) return arr[i].values[0];
    }
    return NULL;
}

static void meta_field(CbxMeta *m, const CbDom *dom, uint32_t node) {
    char *v = dup_trimmed(cbx_attr(dom, node, "content"));
    const char *raw = cbx_attr(dom, node, "property");
    char *key;
    if (!v) return;
    if (!v[0]) {
        free(v);
        return;
    }
    if (!raw[0]) raw = cbx_attr(dom, node, "name");
    if (!raw[0]) raw = cbx_attr(dom, node, "itemprop");
    key = dup_trimmed(raw);
    if (!key) {
        free(v);
        return;
    }
    for (char *p = key; *p; p++) {
        if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + 32);
    }
    if (strcmp(key, "og:updated_time") == 0) m->modified = replace_str(m->modified, v);
    if (cbx_prefix_ci(key, "og:")) {
        meta_pair_push(&m->og, &m->og_count, &m->og_cap, key + 3, v);
        free(key);
        free(v);
        return;
    }
    if (cbx_prefix_ci(key, "twitter:")) {
        meta_pair_push(&m->tw, &m->tw_count, &m->tw_cap, key + 8, v);
        free(key);
        free(v);
        return;
    }
    if (strcmp(key, "description") == 0 && !m->description[0]) {
        m->description = replace_str(m->description, v);
    } else if (strcmp(key, "robots") == 0) {
        meta_append(&m->robots, v, ", ");
    } else if (strcmp(key, "author") == 0 || strcmp(key, "article:author") == 0) {
        m->author = replace_str(m->author, v);
    } else if (strcmp(key, "language") == 0 && !m->language[0]) {
        m->language = replace_str(m->language, v);
    } else if (strcmp(key, "article:published_time") == 0 || strcmp(key, "datepublished") == 0 ||
               strcmp(key, "date") == 0 || strcmp(key, "pubdate") == 0 || strcmp(key, "dc.date") == 0) {
        m->published = replace_str(m->published, v);
    } else if (strcmp(key, "article:modified_time") == 0 || strcmp(key, "datemodified") == 0 ||
               strcmp(key, "last-modified") == 0) {
        m->modified = replace_str(m->modified, v);
    }
    free(key);
    free(v);
}

static void meta_link_tag(CbxMeta *m, const CbDom *dom, uint32_t node, const CbxBase *b) {
    CbBuf url;
    char *rel;
    CbxMetaLink info;
    size_t i = 0, n;
    int push_icon = 0, push_feed = 0, push_alt = 0;
    cb_buf_init(&url);
    cbx_url_value(b, cbx_attr(dom, node, "href"), &url);
    if (url.len == 0) {
        cb_buf_drop(&url);
        return;
    }
    rel = dup_lower(cbx_attr(dom, node, "rel"));
    info = meta_link_make(url.data, rel, cbx_attr(dom, node, "type"), cbx_attr(dom, node, "hreflang"),
                          cbx_attr(dom, node, "title"), cbx_attr(dom, node, "sizes"));
    n = strlen(rel);
    while (i < n) {
        size_t start, len;
        while (i < n && cbx_is_ws((unsigned char)rel[i])) i++;
        start = i;
        while (i < n && !cbx_is_ws((unsigned char)rel[i])) i++;
        len = i - start;
        if (len == 0) continue;
        if (len == 9 && strncmp(rel + start, "canonical", 9) == 0 && !m->canonical[0]) {
            m->canonical = replace_str(m->canonical, info.url);
        }
        if ((len == 4 && strncmp(rel + start, "icon", 4) == 0) ||
            (len == 16 && strncmp(rel + start, "apple-touch-icon", 16) == 0) ||
            (len == 10 && strncmp(rel + start, "mask-icon", 10) == 0) ||
            (len == 28 && strncmp(rel + start, "apple-touch-icon-precomposed", 28) == 0)) {
            push_icon = 1;
        }
        if (len == 9 && strncmp(rel + start, "alternate", 9) == 0) {
            push_alt = 1;
        }
    }
    if (push_icon) meta_push_link(&m->icons, &m->icons_count, &m->icons_cap, &info);
    if (push_alt) {
        if (strcmp(info.mime, "application/rss+xml") == 0 || strcmp(info.mime, "application/atom+xml") == 0 ||
            strcmp(info.mime, "application/feed+json") == 0) {
            push_feed = 1;
        } else {
            push_alt = 2;
        }
        if (push_feed) meta_push_link(&m->feeds, &m->feeds_count, &m->feeds_cap, &info);
        else if (push_alt == 2) meta_push_link(&m->alternates, &m->alternates_count, &m->alternates_cap, &info);
    }
    meta_link_free(&info);
    free(rel);
    cb_buf_drop(&url);
}

static int json_ld_type(const char *s) {
    static const char *mime = "application/ld+json";
    size_t i = 0, m = strlen(mime), k;
    while (s[i] && cbx_is_ws((unsigned char)s[i])) i++;
    for (k = 0; k < m; k++) {
        char c = s[i + k];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != mime[k]) return 0;
    }
    i += m;
    while (s[i] && cbx_is_ws((unsigned char)s[i])) i++;
    return s[i] == 0 || s[i] == ';';
}

static void title_collapse(const CbDom *dom, uint32_t node, CbBuf *out) {
    CbBuf raw;
    cb_buf_init(&raw);
    cb_dom_text_content(dom, node, &raw);
    cbx_collapse(raw.data ? raw.data : "", raw.len, out);
    cb_buf_drop(&raw);
}

static void json_ld_push(CbxMeta *m, const char *text) {
    size_t len = strlen(text);
    CbxJson *v = cbx_json_parse(text, len);
    if (!v) return;
    if (m->json_ld_count == m->json_ld_cap) {
        size_t nc = m->json_ld_cap ? m->json_ld_cap * 2 : 4;
        CbxJsonSlot *nv = (CbxJsonSlot *)realloc(m->json_ld, nc * sizeof(CbxJsonSlot));
        if (!nv) {
            cbx_json_free(v);
            return;
        }
        m->json_ld = nv;
        m->json_ld_cap = nc;
    }
    m->json_ld[m->json_ld_count++].v = v;
}

static void micro_push(CbxMeta *m, CbxJson *v) {
    if (!v) return;
    if (m->micro_count == m->micro_cap) {
        size_t nc = m->micro_cap ? m->micro_cap * 2 : 4;
        CbxJsonSlot *nv = (CbxJsonSlot *)realloc(m->micro, nc * sizeof(CbxJsonSlot));
        if (!nv) {
            cbx_json_free(v);
            return;
        }
        m->micro = nv;
        m->micro_cap = nc;
    }
    m->micro[m->micro_count++].v = v;
}

static CbxJson *micro_value(const CbDom *dom, uint32_t node, const CbxBase *b) {
    const char *name = cbx_tag_name(dom, node);
    CbBuf buf;
    CbxJson *v;
    cb_buf_init(&buf);
    if (strcmp(name, "meta") == 0) {
        cb_buf_puts(&buf, cbx_attr(dom, node, "content"));
    } else if (strcmp(name, "a") == 0 || strcmp(name, "link") == 0 || strcmp(name, "area") == 0) {
        cbx_url_value(b, cbx_attr(dom, node, "href"), &buf);
    } else if (strcmp(name, "img") == 0 || strcmp(name, "video") == 0 || strcmp(name, "source") == 0 ||
               strcmp(name, "audio") == 0 || strcmp(name, "embed") == 0 || strcmp(name, "iframe") == 0 ||
               strcmp(name, "track") == 0) {
        cbx_url_value(b, cbx_attr(dom, node, "src"), &buf);
    } else if (strcmp(name, "object") == 0) {
        cbx_url_value(b, cbx_attr(dom, node, "data"), &buf);
    } else if (strcmp(name, "data") == 0 || strcmp(name, "meter") == 0) {
        cb_buf_puts(&buf, cbx_attr(dom, node, "value"));
    } else if (strcmp(name, "time") == 0 && cb_dom_has_attr(dom, node, "datetime")) {
        cb_buf_puts(&buf, cbx_attr(dom, node, "datetime"));
    } else {
        CbBuf raw;
        cb_buf_init(&raw);
        cb_dom_text_content(dom, node, &raw);
        cbx_collapse(raw.data ? raw.data : "", raw.len, &buf);
        cb_buf_drop(&raw);
    }
    v = (CbxJson *)calloc(1, sizeof(CbxJson));
    if (v) {
        v->type = CBX_JSON_STR;
        v->str = (char *)malloc(buf.len + 1);
        if (v->str) {
            char *sp = v->str;
            memcpy(sp, buf.data ? buf.data : "", buf.len);
            sp[buf.len] = 0;
            v->slen = buf.len;
        }
    }
    cb_buf_drop(&buf);
    return v;
}

typedef struct MicroProp {
    char *key;
    CbxJson *arr;
    struct MicroProp *next;
} MicroProp;

static CbxJson *micro_build(const CbDom *dom, uint32_t scope, const CbxBase *b, int depth);

static CbxJson *micro_clone(const CbxJson *v) {
    CbBuf b;
    CbxJson *copy;
    cb_buf_init(&b);
    cbx_json_encode(v, &b);
    copy = cbx_json_parse(b.data ? b.data : "", b.len);
    cb_buf_drop(&b);
    return copy;
}

static void micro_arr_push(CbxJson *arr, CbxJson *v) {
    size_t c = arr->count;
    CbxJson **items = (CbxJson **)malloc((c + 1) * sizeof(CbxJson *));
    if (!items) return;
    for (size_t k = 0; k < c; k++) items[k] = arr->items[k];
    items[c] = v;
    if (arr->items) free(arr->items);
    arr->items = items;
    arr->count = c + 1;
    arr->cap = c + 1;
}

static void micro_prop_add(MicroProp **head, const char *key, const CbxJson *val) {
    MicroProp *p = *head;
    while (p) {
        if (strcmp(p->key, key) == 0) {
            CbxJson *copy = micro_clone(val);
            if (copy) micro_arr_push(p->arr, copy);
            return;
        }
        p = p->next;
    }
    p = (MicroProp *)calloc(1, sizeof(MicroProp));
    if (!p) return;
    p->key = dup_str(key);
    p->arr = (CbxJson *)calloc(1, sizeof(CbxJson));
    if (p->arr) {
        CbxJson *copy = micro_clone(val);
        p->arr->type = CBX_JSON_ARR;
        if (copy) micro_arr_push(p->arr, copy);
    }
    p->next = *head;
    *head = p;
}

static void micro_props_walk(const CbDom *dom, uint32_t node, const CbxBase *b, int depth, MicroProp **props) {
    uint32_t c = cb_dom_first_child(dom, node);
    while (c != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, c);
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            int nested = cb_dom_has_attr(dom, c, "itemscope");
            const char *ip = cbx_attr(dom, c, "itemprop");
            if (ip[0]) {
                CbxJson *v = nested ? micro_build(dom, c, b, depth + 1) : micro_value(dom, c, b);
                if (v) {
                    size_t i = 0, len = strlen(ip);
                    while (i < len) {
                        size_t s0;
                        while (i < len && cbx_is_ws((unsigned char)ip[i])) i++;
                        s0 = i;
                        while (i < len && !cbx_is_ws((unsigned char)ip[i])) i++;
                        if (i > s0) {
                            char key[128];
                            size_t kl = i - s0;
                            if (kl >= sizeof(key)) kl = sizeof(key) - 1;
                            memcpy(key, ip + s0, kl);
                            key[kl] = 0;
                            micro_prop_add(props, key, v);
                        }
                    }
                    cbx_json_free(v);
                }
            }
            if (!nested) micro_props_walk(dom, c, b, depth, props);
        }
        c = cb_dom_next_sibling(dom, c);
    }
}

static void micro_prop_free(MicroProp *p) {
    while (p) {
        MicroProp *next = p->next;
        if (p->key) free(p->key);
        if (p->arr) cbx_json_free(p->arr);
        free(p);
        p = next;
    }
}

static CbxJson *micro_build(const CbDom *dom, uint32_t scope, const CbxBase *b, int depth) {
    CbBuf tb;
    CbBuf id;
    const char *type_str;
    CPLUS_NULLABLE MicroProp *props = NULL;
    CbxJson *parsed;
    if (depth > 8) return NULL;
    cb_buf_init(&tb);
    cb_buf_init(&id);
    cb_buf_puts(&tb, "{\"types\":[");
    type_str = cbx_attr(dom, scope, "itemtype");
    {
        size_t i = 0, n = strlen(type_str);
        int first = 1;
        while (i < n) {
            size_t start, len;
            while (i < n && cbx_is_ws((unsigned char)type_str[i])) i++;
            start = i;
            while (i < n && !cbx_is_ws((unsigned char)type_str[i])) i++;
            len = i - start;
            if (len > 0) {
                if (!first) cb_buf_putc(&tb, ',');
                cb_buf_append_json_string(&tb, type_str + start, len);
                first = 0;
            }
        }
    }
    cbx_url_value(b, cbx_attr(dom, scope, "itemid"), &id);
    cb_buf_puts(&tb, "],\"id\":");
    cbx_json_append(&tb, id.data ? id.data : "");
    cb_buf_puts(&tb, ",\"properties\":{");
    micro_props_walk(dom, scope, b, depth, &props);
    {
        /* reverse list to document order */
        CPLUS_NULLABLE MicroProp *rev = NULL;
        CPLUS_NULLABLE MicroProp *cur = props;
        while (cur) {
            MicroProp *next = cur->next;
            cur->next = rev;
            rev = cur;
            cur = next;
        }
        props = rev;
    }
    {
        MicroProp *p = props;
        int firstp = 1;
        while (p) {
            if (!firstp) cb_buf_putc(&tb, ',');
            firstp = 0;
            cbx_json_append(&tb, p->key);
            cb_buf_putc(&tb, ':');
            cbx_json_encode(p->arr, &tb);
            p = p->next;
        }
    }
    cb_buf_puts(&tb, "}}");
    cb_buf_drop(&id);
    micro_prop_free(props);
    parsed = cbx_json_parse(tb.data ? tb.data : "", tb.len);
    cb_buf_drop(&tb);
    return parsed;
}

static void meta_walk(const CbxMeta *cm, const CbDom *dom, uint32_t node, const CbxBase *b, int depth);

static void meta_walk(const CbxMeta *cm, const CbDom *dom, uint32_t node, const CbxBase *b, int depth) {
    CbxMeta *m = (CbxMeta *)cm;
    uint32_t child;
    if (depth > 400) return;
    child = cb_dom_first_child(dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, child);
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            const char *name = cbx_tag_name(dom, child);
            if (strcmp(name, "template") == 0) {
                child = cb_dom_next_sibling(dom, child);
                continue;
            }
            if (cb_dom_has_attr(dom, child, "itemref")) m->has_refs = 1;
            if (cb_dom_has_attr(dom, child, "itemscope") && !cb_dom_has_attr(dom, child, "itemprop")) {
                micro_push(m, micro_build(dom, child, b, 0));
            }
            if (strcmp(name, "html") == 0) {
                m->language = replace_str(m->language, cbx_attr(dom, child, "lang"));
            } else if (strcmp(name, "title") == 0 && !m->title[0]) {
                CbBuf t;
                cb_buf_init(&t);
                title_collapse(dom, child, &t);
                m->title = replace_str(m->title, t.data ? t.data : "");
                cb_buf_drop(&t);
            } else if (strcmp(name, "meta") == 0) {
                meta_field(m, dom, child);
            } else if (strcmp(name, "link") == 0) {
                meta_link_tag(m, dom, child, b);
            } else if (strcmp(name, "script") == 0 && json_ld_type(cbx_attr(dom, child, "type"))) {
                CbBuf raw;
                cb_buf_init(&raw);
                cb_dom_text_content(dom, child, &raw);
                json_ld_push(m, raw.data ? raw.data : "");
                cb_buf_drop(&raw);
            } else if (strcmp(name, "time") == 0) {
                if (strcmp(cbx_attr(dom, child, "itemprop"), "dateModified") == 0) {
                    CbBuf t;
                    CbxJson *v;
                    cb_buf_init(&t);
                    v = micro_value(dom, child, b);
                    if (v && v->type == CBX_JSON_STR) m->modified = replace_str(m->modified, v->str ? v->str : "");
                    cbx_json_free(v);
                    cb_buf_drop(&t);
                } else if (!m->published[0]) {
                    CbxJson *v = micro_value(dom, child, b);
                    if (v && v->type == CBX_JSON_STR) m->published = replace_str(m->published, v->str ? v->str : "");
                    cbx_json_free(v);
                }
            }
            meta_walk(cm, dom, child, b, depth + 1);
        }
        child = cb_dom_next_sibling(dom, child);
    }
}

static void emit_meta_links(CbBuf *out, const CbxMetaLink *arr, size_t count) {
    size_t i;
    for (i = 0; i < count; i++) {
        if (i > 0) cb_buf_putc(out, ',');
        cb_buf_putc(out, '{');
        cb_buf_puts(out, "\"url\":");
        cbx_json_append(out, arr[i].url);
        cb_buf_puts(out, ",\"rel\":");
        cbx_json_append(out, arr[i].rel);
        cb_buf_puts(out, ",\"mime\":");
        cbx_json_append(out, arr[i].mime);
        cb_buf_puts(out, ",\"lang\":");
        cbx_json_append(out, arr[i].lang);
        cb_buf_puts(out, ",\"title\":");
        cbx_json_append(out, arr[i].title);
        cb_buf_puts(out, ",\"sizes\":");
        cbx_json_append(out, arr[i].sizes);
        cb_buf_putc(out, '}');
    }
}

static void emit_meta_map(CbBuf *out, const CbxMetaPair *arr, size_t count) {
    size_t i, j;
    cb_buf_putc(out, '{');
    for (i = 0; i < count; i++) {
        if (i > 0) cb_buf_putc(out, ',');
        cbx_json_append(out, arr[i].key);
        cb_buf_putc(out, ':');
        cb_buf_putc(out, '[');
        for (j = 0; j < arr[i].count; j++) {
            if (j > 0) cb_buf_putc(out, ',');
            cbx_json_append(out, arr[i].values[j]);
        }
        cb_buf_putc(out, ']');
    }
    cb_buf_putc(out, '}');
}

static CPLUS_NULLABLE const char *fallback_meta(const CbxMeta *m, const char *key) {
    const char *v = pair_first_value(m->og, m->og_count, key);
    if (v) return v;
    v = pair_first_value(m->tw, m->tw_count, key);
    if (v) return v;
    return NULL;
}

static void meta_free(CbxMeta *m) {
    size_t i, j;
    free(m->title);
    free(m->description);
    free(m->canonical);
    free(m->language);
    free(m->author);
    free(m->published);
    free(m->modified);
    free(m->robots);
    for (i = 0; i < m->og_count; i++) {
        free(m->og[i].key);
        for (j = 0; j < m->og[i].count; j++) free(m->og[i].values[j]);
        free(m->og[i].values);
    }
    free(m->og);
    for (i = 0; i < m->tw_count; i++) {
        free(m->tw[i].key);
        for (j = 0; j < m->tw[i].count; j++) free(m->tw[i].values[j]);
        free(m->tw[i].values);
    }
    free(m->tw);
    for (i = 0; i < m->icons_count; i++) meta_link_free(&m->icons[i]);
    free(m->icons);
    for (i = 0; i < m->feeds_count; i++) meta_link_free(&m->feeds[i]);
    free(m->feeds);
    for (i = 0; i < m->alternates_count; i++) meta_link_free(&m->alternates[i]);
    free(m->alternates);
    for (i = 0; i < m->json_ld_count; i++) cbx_json_free(m->json_ld[i].v);
    free(m->json_ld);
    for (i = 0; i < m->micro_count; i++) cbx_json_free(m->micro[i].v);
    free(m->micro);
}

int cb_extract_metadata(const CbDom *dom, CbBuf *out) {
    CbxMeta m;
    CbxBase base;
    size_t i;
    if (!dom || !out) return -1;
    cb_buf_clear(out);
    meta_init(&m);
    cbx_base_init(&base);
    if (!cbx_base_of(dom, "", &base)) {
        /* base defaults to empty (not ok) */
    }
    meta_walk(&m, dom, dom->root, &base, 0);
    if (!m.title[0]) {
        const char *f = fallback_meta(&m, "title");
        if (f) m.title = replace_str(m.title, f);
    }
    if (!m.description[0]) {
        const char *f = fallback_meta(&m, "description");
        if (f) m.description = replace_str(m.description, f);
    }
    if (!m.canonical[0]) {
        const char *f = fallback_meta(&m, "url");
        if (f) {
            CbBuf res;
            cb_buf_init(&res);
            cbx_url_value(&base, f, &res);
            m.canonical = replace_str(m.canonical, res.data ? res.data : "");
            cb_buf_drop(&res);
        }
    }
    cb_buf_putc(out, '{');
    cb_buf_puts(out, "\"title\":");
    cbx_json_append(out, m.title);
    cb_buf_puts(out, ",\"description\":");
    cbx_json_append(out, m.description);
    cb_buf_puts(out, ",\"canonical\":");
    cbx_json_append(out, m.canonical);
    cb_buf_puts(out, ",\"language\":");
    cbx_json_append(out, m.language);
    cb_buf_puts(out, ",\"author\":");
    cbx_json_append(out, m.author);
    cb_buf_puts(out, ",\"published\":");
    cbx_json_append(out, m.published);
    cb_buf_puts(out, ",\"modified\":");
    cbx_json_append(out, m.modified);
    cb_buf_puts(out, ",\"robots\":");
    cbx_json_append(out, m.robots);
    cb_buf_puts(out, ",\"open_graph\":");
    emit_meta_map(out, m.og, m.og_count);
    cb_buf_puts(out, ",\"twitter\":");
    emit_meta_map(out, m.tw, m.tw_count);
    cb_buf_puts(out, ",\"icons\":[");
    emit_meta_links(out, m.icons, m.icons_count);
    cb_buf_puts(out, "],\"feeds\":[");
    emit_meta_links(out, m.feeds, m.feeds_count);
    cb_buf_puts(out, "],\"alternates\":[");
    emit_meta_links(out, m.alternates, m.alternates_count);
    cb_buf_puts(out, "],\"json_ld\":[");
    for (i = 0; i < m.json_ld_count; i++) {
        if (i > 0) cb_buf_putc(out, ',');
        cbx_json_encode(m.json_ld[i].v, out);
    }
    cb_buf_puts(out, "],\"microdata\":[");
    for (i = 0; i < m.micro_count; i++) {
        if (i > 0) cb_buf_putc(out, ',');
        cbx_json_encode(m.micro[i].v, out);
    }
    cb_buf_puts(out, "]}");
    meta_free(&m);
    cbx_base_drop(&base);
    return 0;
}
