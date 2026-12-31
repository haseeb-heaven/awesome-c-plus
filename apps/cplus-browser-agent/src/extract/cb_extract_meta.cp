/* cb_extract_meta.cp — document metadata as a JSON object.
 * The metadata collector is the CbxMeta class in cb_extract.hp; the record
 * list helpers and microdata builder stay here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

CPLUS_NULLABLE CbxJson *cbx_micro_value(const CbDom *dom, uint32_t node, const CbxBase *b) {
    const char *name = cbx_tag_name(dom, node);
    CbBuf buf;
    CbxJson *v;
    CbxBase *bm = (CbxBase *)b;
    buf.init();
    if (strcmp(name, "meta") == 0) {
        buf.puts(cbx_attr(dom, node, "content"));
    } else if (strcmp(name, "a") == 0 || strcmp(name, "link") == 0 || strcmp(name, "area") == 0) {
        bm->value(cbx_attr(dom, node, "href"), &buf);
    } else if (strcmp(name, "img") == 0 || strcmp(name, "video") == 0 || strcmp(name, "source") == 0 ||
               strcmp(name, "audio") == 0 || strcmp(name, "embed") == 0 || strcmp(name, "iframe") == 0 ||
               strcmp(name, "track") == 0) {
        bm->value(cbx_attr(dom, node, "src"), &buf);
    } else if (strcmp(name, "object") == 0) {
        bm->value(cbx_attr(dom, node, "data"), &buf);
    } else if (strcmp(name, "data") == 0 || strcmp(name, "meter") == 0) {
        buf.puts(cbx_attr(dom, node, "value"));
    } else if (strcmp(name, "time") == 0 && dom->has_attr(node, "datetime")) {
        buf.puts(cbx_attr(dom, node, "datetime"));
    } else {
        CbBuf raw;
        raw.init();
        dom->text_content(node, &raw);
        cbx_collapse(raw.data ? raw.data : "", raw.len, &buf);
    }
    v = cbx_json_new(CBX_JSON_STR);
    if (v) {
        v->str = (char *)malloc(buf.len + 1);
        if (v->str) {
            char *sp = v->str;
            if (buf.len > 0 && buf.data) memcpy(sp, buf.data, buf.len);
            sp[buf.len] = 0;
            v->slen = buf.len;
        }
    }
    return v;
}

CPLUS_NULLABLE CbxJson *cbx_micro_build(const CbDom *dom, uint32_t scope, const CbxBase *b, int depth);

void cbx_micro_props_walk(const CbDom *dom, uint32_t node, const CbxBase *b, int depth, MicroProp *props) {
    uint32_t c = dom->first_child(node);
    while (c != CB_NODE_NONE) {
        const CbNode *n = dom->node_const(c);
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            int nested = dom->has_attr(c, "itemscope");
            const char *ip = cbx_attr(dom, c, "itemprop");
            if (ip[0]) {
                CbxJson *v = nested ? cbx_micro_build(dom, c, b, depth + 1) : cbx_micro_value(dom, c, b);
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
                            props->add(key, v);
                        }
                    }
                    cbx_json_free(v);
                }
            }
            if (!nested) cbx_micro_props_walk(dom, c, b, depth, props);
        }
        c = dom->next_sibling(c);
    }
}

CPLUS_NULLABLE CbxJson *cbx_micro_build(const CbDom *dom, uint32_t scope, const CbxBase *b, int depth) {
    CbBuf tb;
    CbBuf id;
    const char *type_str;
    MicroProp props;
    CbxJson *parsed;
    CbxBase *bm = (CbxBase *)b;
    if (depth > 8) return NULL;
    tb.init();
    id.init();
    props.init();
    tb.puts("{\"types\":[");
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
                if (!first) tb.putc(',');
                tb.append_json_string(type_str + start, len);
                first = 0;
            }
        }
    }
    bm->value(cbx_attr(dom, scope, "itemid"), &id);
    tb.puts("],\"id\":");
    cbx_json_append(&tb, id.data ? id.data : "");
    tb.puts(",\"properties\":{");
    cbx_micro_props_walk(dom, scope, b, depth, &props);
    {
        MicroProp *p = props.next;
        int firstp = 1;
        while (p) {
            if (!firstp) tb.putc(',');
            firstp = 0;
            cbx_json_append(&tb, p->key);
            tb.putc(':');
            cbx_json_encode(p->arr, &tb);
            p = p->next;
        }
    }
    tb.puts("}}");
    parsed = cbx_json_parse(tb.data ? tb.data : "", tb.len);
    return parsed;
}

/* compatibility wrapper: delegates to the extractor method */
int cb_extract_metadata(const CbDom *dom, CbBuf *out) {
    CbExtractor ex;
    ex.bind(dom, NULL, NULL, out);
    return ex.metadata();
}
