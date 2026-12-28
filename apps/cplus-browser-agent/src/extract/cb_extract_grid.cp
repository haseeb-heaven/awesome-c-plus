/* cb_extract_grid.cp — table cell grid layout with colspan/rowspan. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

void cbx_grid_drop(CbxGrid *g) {
    if (!g) return;
    if (g->at) free(g->at);
    if (g->row_start) free(g->row_start);
    if (g->row_end) free(g->row_end);
    memset(g, 0, sizeof(*g));
}

uint32_t cbx_grid_entry(const CbxGrid *g, uint32_t row, size_t col) {
    size_t s, e;
    if (!g || !g->at || !g->row_start || !g->row_end) return CBX_NO_CELL;
    if (row >= g->row_count) return CBX_NO_CELL;
    s = g->row_start[row];
    e = g->row_end[row];
    if (e - s <= col) return CBX_NO_CELL;
    return g->at[s + col];
}

int cbx_grid_lay_out(const CbxCell *cells, size_t cell_count, uint32_t rows, CbxGrid *g) {
    uint32_t *hold_cell;
    uint32_t *hold_left;
    uint32_t *atp;
    size_t *rs;
    size_t *re;
    size_t at_count = 0;
    size_t row_count = 0;
    size_t hold_len = 0, hold_cap;
    size_t i = 0, budget, at_cap;
    uint32_t r;
    int fail = 0;
    if (!g) return -1;
    memset(g, 0, sizeof(*g));
    budget = cell_count * 8 + 20000;
    at_cap = budget + rows + 64;
    hold_cap = budget + 64;
    hold_cell = (uint32_t *)calloc(hold_cap, sizeof(uint32_t));
    hold_left = (uint32_t *)calloc(hold_cap, sizeof(uint32_t));
    atp = (uint32_t *)calloc(at_cap, sizeof(uint32_t));
    rs = (size_t *)calloc((size_t)rows + 1, sizeof(size_t));
    re = (size_t *)calloc((size_t)rows + 1, sizeof(size_t));
    if (!hold_cell || !hold_left || !atp || !rs || !re) fail = 1;
    for (r = 0; r < rows && !fail; r++) {
        size_t from = at_count;
        size_t col = 0;
        size_t busy;
        if (from > budget) hold_len = 0;
        busy = hold_len;
        while (!fail && ((i < cell_count && cells[i].row == r) || col < busy)) {
            if (col < hold_len && hold_left[col] > 0) {
                if (at_count >= at_cap) {
                    fail = 1;
                    break;
                }
                atp[at_count++] = hold_cell[col] | CBX_BY_ROW;
                hold_left[col] -= 1;
                col++;
                continue;
            }
            if (i >= cell_count || cells[i].row != r) {
                if (at_count >= at_cap) {
                    fail = 1;
                    break;
                }
                atp[at_count++] = CBX_NO_CELL;
                col++;
                continue;
            }
            {
                uint32_t span = (at_count > budget) ? 1 : cells[i].cols;
                uint32_t k;
                for (k = 0; k < span; k++) {
                    uint32_t e;
                    if (k > 0 && col < hold_len && hold_left[col] > 0) break;
                    if (at_count >= at_cap) {
                        fail = 1;
                        break;
                    }
                    e = (uint32_t)i | (k > 0 ? CBX_BY_COL : 0);
                    atp[at_count++] = e;
                    if (cells[i].rows > 1 && at_count <= budget && col < hold_cap) {
                        while (hold_len <= col && hold_len < hold_cap) {
                            hold_cell[hold_len] = 0;
                            hold_left[hold_len] = 0;
                            hold_len++;
                        }
                        if (col < hold_cap) {
                            hold_cell[col] = e;
                            hold_left[col] = cells[i].rows - 1;
                        }
                    }
                    col++;
                }
                if (!fail) i++;
            }
        }
        if (fail) break;
        while (at_count > from && atp[at_count - 1] == CBX_NO_CELL) at_count--;
        while (hold_len > 0 && hold_left[hold_len - 1] == 0) hold_len--;
        if (at_count - from > g->width) g->width = at_count - from;
        rs[row_count] = from;
        re[row_count] = at_count;
        row_count++;
    }
    free(hold_cell);
    free(hold_left);
    if (fail) {
        free(atp);
        free(rs);
        free(re);
        return -1;
    }
    g->at = atp;
    g->at_count = at_count;
    g->at_cap = at_cap;
    g->row_start = rs;
    g->row_end = re;
    g->row_count = row_count;
    g->row_cap = (size_t)rows + 1;
    return 0;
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
