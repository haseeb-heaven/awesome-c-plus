/* cb_extract_text.cp — visible text, options, readability main-content node.
 * The walker (CbxPlain), scoring record (CbxScore) and readability search
 * live in CbExtractor in cb_extract.hp.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

void cb_extract_opts_init(CbExtractOpts *opts) {
    if (!opts) return;
    opts->root = CB_EXTRACT_ALL;
    opts->base_url = NULL;
    opts->main_only = 0;
    opts->links = 1;
    opts->images = 1;
    opts->prefer_markdown = 0;
}

int cbx_visible_text(const CbDom *dom, const CbStyleTable *styles, uint32_t top, int prune, int alt,
                     CbBuf *out) {
    CbBuf tmp;
    CbxPlain p;
    if (!dom || !out) return -1;
    out->clear();
    if (top == CB_NODE_NONE || top >= dom->node_count) return 0;
    tmp.init();
    p.init(&tmp);
    {
        const CbNode *n = dom->node_const(top);
        if (n && n->type == CB_NT_TEXT) {
            const char *t = dom->text(top);
            p.run(t, strlen(t), 0);
        } else {
            p.walk(dom, styles, top, prune, alt, 0);
        }
    }
    if (tmp.data) out->append(tmp.data, tmp.len);
    return 0;
}

/* compatibility wrappers: delegate to the extractor methods */
uint32_t cb_extract_main_node(const CbDom *dom, const CbStyleTable *styles) {
    CbExtractor ex;
    ex.bind(dom, styles, NULL, NULL);
    return ex.main_node();
}

int cb_extract_text(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                    CbBuf *out) {
    CbExtractor ex;
    ex.bind(dom, styles, opts, out);
    return ex.text();
}
