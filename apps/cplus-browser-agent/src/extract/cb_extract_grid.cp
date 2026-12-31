/* cb_extract_grid.cp — table cell grid layout wrappers and numeric attribute
 * helpers. The cell grid is the CbxGrid class in cb_extract.hp.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

void cbx_grid_drop(CbxGrid *g) {
    if (g) g->drop();
}

uint32_t cbx_grid_entry(const CbxGrid *g, uint32_t row, size_t col) {
    CbxGrid *m = (CbxGrid *)g;
    if (!m) return CBX_NO_CELL;
    return m->entry(row, col);
}

int cbx_grid_lay_out(const CbxCell *cells, size_t cell_count, uint32_t rows, CbxGrid *g) {
    if (!g) return -1;
    return g->lay_out(cells, cell_count, rows);
}

uint32_t cbx_num_attr(const CbDom *dom, uint32_t node, const char *name, uint32_t def) {
    const char *s = cbx_attr(dom, node, name);
    size_t i = 0;
    uint32_t v = 0;
    size_t from;
    while (s[i] && cbx_is_ws((unsigned char)s[i])) i++;
    from = i;
    while (s[i] >= '0' && s[i] <= '9' && i - from < 9) {
        v = v * 10 + (uint32_t)(s[i] - '0');
        i++;
    }
    if (i == from) return def;
    return v;
}
