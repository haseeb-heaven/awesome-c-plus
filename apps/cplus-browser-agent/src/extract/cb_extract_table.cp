/* cb_extract_table.cp — tabular data extraction (JSON matrix or CSV). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

typedef struct CbxTableValues {
    char **items;
    size_t count;
    size_t cap;
} CbxTableValues;

static void tvals_drop(CbxTableValues *v) {
    size_t i;
    for (i = 0; i < v->count; i++) free(v->items[i]);
    free(v->items);
    memset(v, 0, sizeof(*v));
}

static int tvals_push(CbxTableValues *v, const char *s) {
    if (v->count == v->cap) {
        size_t nc = v->cap ? v->cap * 2 : 16;
        char **ni = (char **)realloc(v->items, nc * sizeof(char *));
        if (!ni) return -1;
        v->items = ni;
        v->cap = nc;
    }
    {
        size_t n = strlen(s);
        char *copy = (char *)malloc(n + 1);
        if (!copy) return -1;
        memcpy(copy, s, n + 1);
        v->items[v->count++] = copy;
    }
    return 0;
}

typedef struct CbxCellList {
    CbxCell *items;
    size_t count;
    size_t cap;
} CbxCellList;

static int cells_push(CbxCellList *l, CbxCell c) {
    if (l->count == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 16;
        CbxCell *ni = (CbxCell *)realloc(l->items, nc * sizeof(CbxCell));
        if (!ni) return -1;
        l->items = ni;
        l->cap = nc;
    }
    l->items[l->count++] = c;
    return 0;
}

static int table_has_th(const CbDom *dom, uint32_t table) {
    uint32_t at = cb_dom_first_child(dom, table);
    while (at != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, at);
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            const char *nm = cbx_tag_name(dom, at);
            if (strcmp(nm, "th") == 0 || strcmp(nm, "thead") == 0 || strcmp(nm, "caption") == 0) return 1;
            if (strcmp(nm, "table") == 0) {
                at = n->next;
                continue;
            }
        }
        at = cb_dom_next_sibling(dom, at);
    }
    return 0;
}

static int table_two_columns(const CbDom *dom, uint32_t table) {
    uint32_t at = cb_dom_first_child(dom, table);
    /* pre-order walk within table, skipping nested tables */
    int cells = 0;
    int depth = 0;
    uint32_t cur = at;
    while (cur != CB_NODE_NONE && depth < 64) {
        const CbNode *n = cb_dom_node_const(dom, cur);
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            const char *nm = cbx_tag_name(dom, cur);
            if (strcmp(nm, "table") == 0) {
                /* skip */
            } else if (strcmp(nm, "tr") == 0) {
                cells = 0;
            } else if (strcmp(nm, "td") == 0 || strcmp(nm, "th") == 0) {
                cells++;
                if (cells >= 2) return 1;
            }
        }
        if (n->first_child != CB_NODE_NONE && depth < 64) {
            cur = n->first_child;
            depth++;
            continue;
        }
        while (cur != table) {
            const CbNode *c = cb_dom_node_const(dom, cur);
            if (c && c->next != CB_NODE_NONE) {
                cur = c->next;
                break;
            }
            cur = c ? c->parent : CB_NODE_NONE;
            depth--;
        }
        if (cur == table) break;
    }
    return 0;
}

static int table_is_data(const CbDom *dom, uint32_t table) {
    const char *role = cbx_attr(dom, table, "role");
    if (strcmp(role, "presentation") == 0 || strcmp(role, "none") == 0) return 0;
    if (strcmp(role, "table") == 0 || strcmp(role, "grid") == 0 || strcmp(role, "treegrid") == 0) return 1;
    if (table_has_th(dom, table)) return 1;
    if (!table_two_columns(dom, table)) return 0;
    /* Count rows and cells along with nested tables/headings. */
    {
        uint32_t cur = cb_dom_first_child(dom, table);
        int rows = 0, nested = 0, titled = 0;
        int depth = 0;
        while (cur != CB_NODE_NONE) {
            const CbNode *n = cb_dom_node_const(dom, cur);
            if (!n) break;
            if (n->type == CB_NT_ELEMENT && (n->ns == 0 || 1)) {
                const char *nm = cbx_tag_name(dom, cur);
                if (strcmp(nm, "table") == 0 && cur != table) {
                    nested = 1;
                    cur = cb_dom_next_sibling(dom, cur);
                    continue;
                }
                if (strcmp(nm, "tr") == 0) rows++;
                if (strcmp(nm, "h1") == 0 || strcmp(nm, "h2") == 0 || strcmp(nm, "h3") == 0 ||
                    strcmp(nm, "h4") == 0 || strcmp(nm, "h5") == 0 || strcmp(nm, "h6") == 0 ||
                    strcmp(nm, "hr") == 0) {
                    titled = 1;
                }
            }
            (void)depth;
            cur = cb_dom_next_sibling(dom, cur);
        }
        if (nested || titled) return 0;
        return rows >= 2;
    }
}

static int collect_cells(const CbDom *dom, const CbStyleTable *styles, uint32_t table, CbxCellList *cells,
                         CbxTableValues *values, uint32_t *out_rows) {
    uint32_t at = table;
    uint32_t rows = 0;
    int nested = 0;
    /* pre-order walk inside the table, skipping nested tables */
    uint32_t cur = cb_dom_first_child(dom, table);
    int depth = 0;
    uint32_t limit = dom->node_count + 16;
    uint32_t visited = 0;
    while (cur != CB_NODE_NONE && visited < limit) {
        const CbNode *n = cb_dom_node_const(dom, cur);
        if (!n) break;
        visited++;
        if (n->type == CB_NT_ELEMENT) {
            const char *nm = cbx_tag_name(dom, cur);
            if (strcmp(nm, "table") == 0 && cur != table) {
                nested++;
            } else if (nested == 0 && strcmp(nm, "tr") == 0) {
                rows++;
            } else if (nested == 0 && rows > 0 && (strcmp(nm, "td") == 0 || strcmp(nm, "th") == 0)) {
                CbxCell c;
                CbBuf text;
                uint32_t cols = cbx_num_attr(dom, cur, "colspan", 1);
                uint32_t rspan = cbx_num_attr(dom, cur, "rowspan", 1);
                if (cols == 0 || cols > 1000) cols = 1;
                if (rspan == 0 || rspan > 65534) rspan = 65534;
                c.from = 0;
                c.to = 0;
                c.row = rows - 1;
                c.cols = cols;
                c.rows = rspan;
                c.head = strcmp(nm, "th") == 0;
                c.align = 0;
                cb_buf_init(&text);
                cbx_visible_text(dom, styles, cur, 0, 1, &text);
                if (tvals_push(values, text.data ? text.data : "") != 0) {
                    cb_buf_drop(&text);
                    return -1;
                }
                cb_buf_drop(&text);
                if (cells_push(cells, c) != 0) return -1;
            }
        }
        if (n->first_child != CB_NODE_NONE && depth < 400) {
            cur = n->first_child;
            depth++;
            continue;
        }
        while (cur != table) {
            const CbNode *c = cb_dom_node_const(dom, cur);
            if (c && c->next != CB_NODE_NONE) {
                cur = c->next;
                break;
            }
            if (c && strcmp(cbx_tag_name(dom, cur), "table") == 0 && cur != table) nested--;
            cur = c ? c->parent : CB_NODE_NONE;
            depth--;
        }
        if (cur == table) break;
    }
    (void)at;
    *out_rows = rows;
    return 0;
}

static void csv_value(CbBuf *out, const char *v) {
    if (strchr(v, ',') || strchr(v, '\n') || strchr(v, '\r') || strchr(v, '"')) {
        cb_buf_putc(out, '"');
        for (; *v; v++) {
            if (*v == '"') cb_buf_putc(out, '"');
            cb_buf_putc(out, *v);
        }
        cb_buf_putc(out, '"');
    } else {
        cb_buf_puts(out, v);
    }
}

static void write_matrix(CbBuf *out, const CbxGrid *g, const CbxTableValues *values, int json) {
    size_t i, j;
    size_t total_entries = g->width * g->row_count;
    int fill = total_entries <= values->count * 8 + 20000;
    if (json) cb_buf_putc(out, '[');
    for (i = 0; i < g->row_count; i++) {
        size_t width;
        if (json) {
            if (i > 0) cb_buf_putc(out, ',');
            cb_buf_putc(out, '[');
        }
        width = fill ? g->width : (g->row_end[i] - g->row_start[i]);
        for (j = 0; j < width; j++) {
            uint32_t e;
            const char *v = "";
            if (j > 0) cb_buf_putc(out, ',');
            e = cbx_grid_entry(g, (uint32_t)i, j);
            if (e != CBX_NO_CELL && !(e & CBX_BY_COL)) {
                uint32_t idx = e & CBX_CELL_BITS;
                if (idx < values->count) v = values->items[idx];
            }
            if (json) {
                cbx_json_append(out, v);
            } else {
                csv_value(out, v);
            }
        }
        if (json) {
            cb_buf_putc(out, ']');
        } else {
            cb_buf_append(out, "\r\n", 2);
        }
    }
    if (json) cb_buf_putc(out, ']');
}

static int tables_walk(const CbDom *dom, const CbStyleTable *styles, uint32_t node, int json, CbBuf *out,
                       size_t *count, int depth) {
    uint32_t child;
    if (depth > 400) return -1;
    child = cb_dom_first_child(dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, child);
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            CbxTag tag = cbx_tag_of(dom, child);
            if (tag != CBX_TAG_SKIP && tag != CBX_TAG_SCRIPT) {
                int vis = cbx_node_shows(dom, styles, child, tag);
                if (vis != CBX_VIS_NO) {
                    if (tag == CBX_TAG_TABLE) {
                        if (table_is_data(dom, child)) {
                            CbxCellList cells;
                            CbxTableValues values;
                            CbxGrid grid;
                            uint32_t rows = 0;
                            memset(&cells, 0, sizeof(cells));
                            memset(&values, 0, sizeof(values));
                            memset(&grid, 0, sizeof(grid));
                            if (collect_cells(dom, styles, child, &cells, &values, &rows) != 0) {
                                tvals_drop(&values);
                                free(cells.items);
                                return -1;
                            }
                            if (cells.count > 0) {
                                if (cbx_grid_lay_out(cells.items, cells.count, rows, &grid) != 0) {
                                    tvals_drop(&values);
                                    free(cells.items);
                                    return -1;
                                }
                                if (*count > 0) cb_buf_append(out, json ? "," : "\r\n", json ? 1 : 2);
                                (*count)++;
                                write_matrix(out, &grid, &values, json);
                                cbx_grid_drop(&grid);
                            }
                            tvals_drop(&values);
                            free(cells.items);
                        }
                    } else {
                        if (tables_walk(dom, styles, child, json, out, count, depth + 1) != 0) return -1;
                    }
                }
            }
        }
        child = cb_dom_next_sibling(dom, child);
    }
    return 0;
}

int cb_extract_tables(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                      const char *format, CbBuf *out) {
    CbExtractOpts local;
    uint32_t root;
    int json;
    size_t count = 0;
    int rc;
    if (!dom || !out) return -1;
    cb_extract_opts_init(&local);
    if (opts) local = *opts;
    cb_buf_clear(out);
    json = !(format && strcmp(format, "csv") == 0);
    root = local.root;
    if (root == CB_NODE_NONE) root = dom->root;
    if (root == CB_NODE_NONE || root >= dom->node_count) {
        cb_buf_append(out, json ? "[]" : "", json ? 2 : 0);
        return 0;
    }
    if (json) cb_buf_putc(out, '[');
    rc = tables_walk(dom, styles, root, json, out, &count, 0);
    if (json) cb_buf_putc(out, ']');
    return rc;
}
