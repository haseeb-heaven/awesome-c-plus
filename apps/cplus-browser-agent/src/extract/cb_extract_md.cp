/* cb_extract_md.cp — Markdown conversion of a document subtree.
 * The markdown writer is the CbxMd class in cb_extract.hp.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

void cbx_md_trim_buf(CbBuf *buf_trim, size_t *start, size_t *len) {
    size_t s = 0, e = buf_trim->len;
    const char *d = buf_trim->data ? buf_trim->data : "";
    while (s < e && cbx_is_ws((unsigned char)d[s])) s++;
    while (e > s && cbx_is_ws((unsigned char)d[e - 1])) e--;
    *start = s;
    *len = e - s;
}

void cbx_collect_raw_text(const CbDom *dom, uint32_t node, CbBuf *out, int depth) {
    uint32_t child;
    if (depth > 200) return;
    child = dom->first_child(node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = dom->node_const(child);
        if (!n) break;
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            const char *t = dom->text(child);
            if (t) out->puts(t);
        } else if (n->type == CB_NT_ELEMENT) {
            const char *nm = cbx_tag_name(dom, child);
            if (strcmp(nm, "br") == 0) {
                out->putc('\n');
            } else if (strcmp(nm, "script") != 0 && strcmp(nm, "style") != 0) {
                cbx_collect_raw_text(dom, child, out, depth + 1);
            }
        }
        child = dom->next_sibling(child);
    }
}

int cbx_markdown_at(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                    uint32_t root, CbBuf *out) {
    CbxMd md_writer;
    CbxBase base;
    CbExtractOpts local;
    if (!dom || !out) return -1;
    cb_extract_opts_init(&local);
    if (opts) local = *opts;
    if (root == CB_NODE_NONE) root = dom->root;
    if (root == CB_NODE_NONE || root >= dom->node_count) return 0;
    base.init();
    base.base_of(dom, local.base_url);
    md_writer.init(out, dom, styles, &local, &base);
    md_writer.node(root, 0);
    return 0;
}

/* compatibility wrapper: delegates to the extractor method */
int cb_extract_markdown(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                        CbBuf *out) {
    CbExtractor ex;
    ex.bind(dom, styles, opts, out);
    return ex.markdown();
}
