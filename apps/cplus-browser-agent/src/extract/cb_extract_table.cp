/* cb_extract_table.cp — tabular data extraction (JSON matrix or CSV).
 * The table walker and cell containers are classes in cb_extract.hp.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

/* compatibility wrapper: delegates to the extractor method */
int cb_extract_tables(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                      const char *format, CbBuf *out) {
    CbExtractor ex;
    ex.bind(dom, styles, opts, out);
    return ex.tables(format);
}
