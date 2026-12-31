/* cb_extract_links.cp — anchor extraction as a JSON array. The walker and
 * dedup set are classes (CbxLinkCtx, CbxStrSet) in cb_extract.hp.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

/* compatibility wrapper: delegates to the extractor method */
int cb_extract_links(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                     CbBuf *out) {
    CbExtractor ex;
    ex.bind(dom, styles, opts, out);
    return ex.links();
}
