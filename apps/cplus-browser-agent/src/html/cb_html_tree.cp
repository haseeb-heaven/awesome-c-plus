/* cb_html_tree.cp — HTML5-style tree construction.
 *
 * Builds the document tree with the standard implicit html/head/body
 * elements, insertion modes (head, body, table, table body, row, cell,
 * caption, colgroup, select, after body) and the common auto-closing rules
 * (p, li, dd/dt, option/optgroup, td/th/tr, headings). It also implements
 * fragment parsing (innerHTML contexts).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "../include/cb_base.hp"
#include "../include/cb_dom.hp"
#include "../include/cb_html.hp"
#include "cb_html_internal.hp"

enum TbMode {
    M_INITIAL = 0,
    M_BEFORE_HTML,
    M_BEFORE_HEAD,
    M_IN_HEAD,
    M_AFTER_HEAD,
    M_IN_BODY,
    M_IN_TABLE,
    M_IN_TABLE_BODY,
    M_IN_ROW,
    M_IN_CELL,
    M_IN_CAPTION,
    M_IN_COLGROUP,
    M_IN_SELECT,
    M_IN_FRAMESET,
    M_AFTER_BODY,
    M_AFTER_AFTER_BODY
};

static int tb_is_special(const char *t);
static int tb_is_implied_end(const char *t);
static int tb_text_is_ws(const char *s, size_t len);
static int tb_is_block_start(const char *tag);
static int tb_is_heading(const char *tag);
static int tb_is_void_body_tag(const char *tag);
static int tb_is_formatting(const char *tag);
static uint32_t tb_for_context_mode(const char *tag);

class Tb {
    CbDom *dom;
    CbTokenizer tk;
    CbToken tok;
    uint32_t *open;
    uint32_t open_len;
    uint32_t open_cap;
    uint32_t *af;
    uint32_t af_len;
    uint32_t af_cap;
    int mode;
    int fragment;
    uint32_t fragment_target;
    uint32_t root;
    uint32_t html;
    uint32_t head;
    uint32_t body;
    uint32_t form;
    int scripting;
    int drop_doctype;
    uint32_t max_depth;
    int foster;
    int skip_lf;
    int failed;

    void release(void) {
        self->tok.drop();
        self->tk.drop();
    }

    void adoption_agency(const char *tag) {
        int af_idx = -1;
        uint32_t fmt;
        int stack_idx = -1;
        int i;
        for (i = (int)self->af_len - 1; i >= 0; i--) {
            uint32_t entry = self->af[i];
            if (entry != CB_NODE_NONE && strcmp(self->dom->tag(entry), tag) == 0) {
                af_idx = i;
                break;
            }
        }
        if (af_idx < 0) {
            self->generate_implied_and_pop(tag);
            return;
        }
        fmt = self->af[af_idx];
        for (i = (int)self->open_len - 1; i >= 0; i--) {
            if (self->open[i] == fmt) {
                stack_idx = i;
                break;
            }
        }
        if (stack_idx < 0) {
            self->af_remove(fmt);
            return;
        }
        if (self->find_in_scope(tag, 0) < 0) return;
        if (stack_idx == (int)self->open_len - 1) {
            self->implied_end_tags(tag);
            self->pop_open();
            self->af_remove(fmt);
            return;
        }
        {
            int fb_idx = -1;
            for (i = stack_idx + 1; i < (int)self->open_len; i++) {
                if (tb_is_special(self->dom->tag(self->open[i]))) {
                    fb_idx = i;
                    break;
                }
            }
            if (fb_idx < 0) {
                self->implied_end_tags(tag);
                self->pop_to(stack_idx);
                self->af_remove(fmt);
                return;
            }
            /* Furthest block: close the formatting element and remember the
             * formatting so reconstruction can reopen it after the block. */
            self->implied_end_tags(tag);
            self->pop_to(stack_idx);
            self->af_remove(fmt);
        }
    }

    void af_clear_to_marker() {
        while (self->af_len > 0) {
            uint32_t v = self->af[--self->af_len];
            if (v == CB_NODE_NONE) break;
        }
    }

    void af_marker() {
        self->af_push(CB_NODE_NONE);
    }

    void af_push(uint32_t node) {
        if (self->af_len >= self->af_cap) {
            uint32_t ncap = self->af_cap ? self->af_cap * 2 : 16;
            uint32_t *grown = (uint32_t *)realloc(self->af, (size_t)ncap * sizeof(uint32_t));
            if (!grown) {
                self->failed = 1;
                return;
            }
            self->af = grown;
            self->af_cap = ncap;
        }
        self->af[self->af_len++] = node;
    }

    void af_remove(uint32_t node) {
        uint32_t i;
        for (i = 0; i < self->af_len; i++) {
            if (self->af[i] == node) {
                if (i + 1 < self->af_len) {
                    memmove(&self->af[i], &self->af[i + 1],
                            (size_t)(self->af_len - i - 1) * sizeof(uint32_t));
                }
                self->af_len--;
                return;
            }
        }
    }

    int after_after_body() {
        int guard = 0;
        while (guard++ < 8) {
            if (self->tok.type == CB_TOK_COMMENT) {
                self->insert_comment(self->dom->root);
                return 1;
            }
            if (self->tok.type == CB_TOK_DOCTYPE) return 1;
            if (self->tok.type == CB_TOK_EOF) return 1;
            if (self->tok.type == CB_TOK_TEXT) {
                const char *data = self->tok.text_ptr();
                size_t len = self->tok.text_len();
                if (tb_text_is_ws(data, len)) {
                    return self->in_body();
                }
                self->mode = M_IN_BODY;
                return 0;
            }
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "html") == 0) {
                    return self->in_body();
                }
                self->mode = M_IN_BODY;
                return 0;
            }
            self->mode = M_IN_BODY;
            return 0;
        }
    }

    int after_body() {
        int guard = 0;
        while (guard++ < 8) {
            if (self->tok.type == CB_TOK_TEXT) {
                const char *data = self->tok.text_ptr();
                size_t len = self->tok.text_len();
                if (tb_text_is_ws(data, len)) {
                    return self->in_body();
                }
                self->mode = M_IN_BODY;
                return 0;
            }
            if (self->tok.type == CB_TOK_COMMENT) {
                uint32_t target = self->html != CB_NODE_NONE ? self->html : self->current();
                self->insert_comment(target);
                return 1;
            }
            if (self->tok.type == CB_TOK_DOCTYPE) return 1;
            if (self->tok.type == CB_TOK_EOF) return 1;
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "html") == 0) {
                    return self->in_body();
                }
                self->mode = M_IN_BODY;
                return 0;
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "html") == 0) {
                    self->mode = M_AFTER_AFTER_BODY;
                    return 1;
                }
                self->mode = M_IN_BODY;
                return 0;
            }
            return 1;
        }
    }

    int after_head() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_TEXT) {
                const char *data = self->tok.text_ptr();
                size_t len = self->tok.text_len();
                if (len == 0) return 1;
                if (self->current_is_head_content()) {
                    self->insert_text(data, len);
                    return 1;
                }
                if (tb_text_is_ws(data, len)) {
                    self->insert_text(data, len);
                    return 1;
                }
                /* Anything else: implicit body, reprocess. */
                {
                    uint32_t body = self->insert_element("body", 0, 1);
                    self->body = body;
                    self->mode = M_IN_BODY;
                    return 0;
                }
            }
            if (self->tok.type == CB_TOK_COMMENT) {
                self->insert_comment(self->current());
                return 1;
            }
            if (self->tok.type == CB_TOK_DOCTYPE) return 1;
            if (self->tok.type == CB_TOK_EOF) {
                uint32_t body = self->insert_element("body", 0, 1);
                self->body = body;
                self->mode = M_IN_BODY;
                return 0;
            }
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "html") == 0) {
                    return self->in_body();
                }
                if (strcmp(tag, "body") == 0) {
                    uint32_t body = self->insert_element("body", 1, 1);
                    self->body = body;
                    self->mode = M_IN_BODY;
                    return 1;
                }
                if (strcmp(tag, "frameset") == 0) {
                    self->insert_element("frameset", 1, 1);
                    self->mode = M_IN_FRAMESET;
                    return 1;
                }
                if (strcmp(tag, "base") == 0 || strcmp(tag, "basefont") == 0 ||
                    strcmp(tag, "bgsound") == 0 || strcmp(tag, "link") == 0 ||
                    strcmp(tag, "meta") == 0 || strcmp(tag, "noframes") == 0 ||
                    strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 ||
                    strcmp(tag, "template") == 0 || strcmp(tag, "title") == 0 ||
                    strcmp(tag, "noscript") == 0) {
                    /* Insert into the head element; keep the element on the stack
                     * while its contents tokenize. */
                    uint32_t target = self->head != CB_NODE_NONE ? self->head : self->current();
                    if (strcmp(tag, "base") == 0 || strcmp(tag, "basefont") == 0 ||
                        strcmp(tag, "bgsound") == 0 || strcmp(tag, "link") == 0 ||
                        strcmp(tag, "meta") == 0) {
                        uint32_t id = self->new_element(tag, 1);
                        if (id != CB_NODE_NONE) self->dom->append_child(target, id);
                        return 1;
                    }
                    {
                        uint32_t id = self->new_element(tag, 1);
                        if (id != CB_NODE_NONE) {
                            self->dom->append_child(target, id);
                            self->push_open(id);
                        }
                    }
                    return 1;
                }
                if (strcmp(tag, "head") == 0) return 1;
                {
                    uint32_t body = self->insert_element("body", 0, 1);
                    self->body = body;
                    self->mode = M_IN_BODY;
                    return 0;
                }
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (self->head_end_tag(tag)) return 1;
                if (strcmp(tag, "body") == 0 || strcmp(tag, "html") == 0 || strcmp(tag, "br") == 0) {
                    uint32_t body = self->insert_element("body", 0, 1);
                    self->body = body;
                    self->mode = M_IN_BODY;
                    return 0;
                }
                return 1;
            }
            return 1;
        }
    }

    uint32_t append_node(uint32_t node) {
        uint32_t parent;
        if (self->foster) {
            int i;
            for (i = (int)self->open_len - 1; i >= 0; i--) {
                if (strcmp(self->tag(self->open[i]), "table") == 0) {
                    uint32_t table = self->open[i];
                    uint32_t tp = self->dom->parent(table);
                    if (tp != CB_NODE_NONE) {
                        self->dom->insert_before(tp, node, table);
                        return node;
                    }
                    break;
                }
            }
        }
        parent = self->current();
        if (parent == CB_NODE_NONE) parent = self->root;
        if (parent == CB_NODE_NONE) parent = self->dom->root;
        self->dom->append_child(parent, node);
        return node;
    }

    void clear_to_row() {
        while (self->open_len > 1) {
            const char *t = self->tag(self->current());
            if (strcmp(t, "tr") == 0 || strcmp(t, "template") == 0 || strcmp(t, "html") == 0) break;
            self->pop_open();
        }
    }

    void clear_to_table() {
        while (self->open_len > 1) {
            const char *t = self->tag(self->current());
            if (strcmp(t, "table") == 0 || strcmp(t, "template") == 0 || strcmp(t, "html") == 0) break;
            self->pop_open();
        }
    }

    void clear_to_table_body() {
        while (self->open_len > 1) {
            const char *t = self->tag(self->current());
            if (strcmp(t, "tbody") == 0 || strcmp(t, "tfoot") == 0 || strcmp(t, "thead") == 0 ||
                strcmp(t, "template") == 0 || strcmp(t, "html") == 0) {
                break;
            }
            self->pop_open();
        }
    }

    void close_cell() {
        int idx_td = self->find_table_scope("td");
        int idx_th = self->find_table_scope("th");
        int idx = idx_td >= 0 ? idx_td : idx_th;
        if (idx >= 0) {
            self->implied_end_tags(NULL);
            self->pop_to(idx);
            self->af_clear_to_marker();
            self->mode = M_IN_ROW;
        }
    }

    void close_list_item(const char *tag) {
        int i;
        for (i = (int)self->open_len - 1; i >= 0; i--) {
            const char *t = self->tag(self->open[i]);
            if (strcmp(t, tag) == 0) {
                self->implied_end_tags(tag);
                self->pop_to(i);
                return;
            }
            if (strcmp(t, "dd") == 0 || strcmp(t, "dt") == 0 || strcmp(t, "li") == 0) {
                /* keep scanning: another list item may be above */
                continue;
            }
            if (tb_is_special(t) && strcmp(t, "address") != 0 && strcmp(t, "div") != 0 &&
                strcmp(t, "p") != 0) {
                return;
            }
        }
    }

    void close_p() {
        int idx = self->find_in_scope("p", 1);
        if (idx >= 0) {
            self->implied_end_tags("p");
            self->pop_to(idx);
        }
    }

    void close_tr() {
        int idx = self->find_table_scope("tr");
        if (idx >= 0) {
            self->clear_to_row();
            self->pop_to(idx);
            self->mode = M_IN_TABLE_BODY;
        }
    }

    uint32_t current() {
        if (self->open_len == 0) return CB_NODE_NONE;
        return self->open[self->open_len - 1];
    }

    int current_is_head_content() {
        uint32_t cur = self->current();
        if (cur == CB_NODE_NONE) return 0;
        {
            const char *t = self->tag(cur);
            return strcmp(t, "title") == 0 || strcmp(t, "style") == 0 || strcmp(t, "script") == 0 ||
                   strcmp(t, "noframes") == 0 || strcmp(t, "noscript") == 0 ||
                   strcmp(t, "template") == 0 || strcmp(t, "textarea") == 0;
        }
    }

    int find_in_scope(const char *tag, int boundary_mode) {
        /* boundary_mode: 0 default scope, 1 button scope, 2 list item scope */
        int i;
        for (i = (int)self->open_len - 1; i >= 0; i--) {
            const char *t = self->tag(self->open[i]);
            if (strcmp(t, tag) == 0) return i;
            if (strcmp(t, "html") == 0 || strcmp(t, "table") == 0 || strcmp(t, "td") == 0 ||
                strcmp(t, "th") == 0 || strcmp(t, "caption") == 0 || strcmp(t, "template") == 0 ||
                strcmp(t, "svg") == 0 || strcmp(t, "math") == 0) {
                return -1;
            }
            if (boundary_mode == 1 && strcmp(t, "button") == 0) return -1;
            if (boundary_mode == 2 && (strcmp(t, "ol") == 0 || strcmp(t, "ul") == 0)) return -1;
        }
        return -1;
    }

    int find_table_scope(const char *tag) {
        int i;
        for (i = (int)self->open_len - 1; i >= 0; i--) {
            const char *t = self->tag(self->open[i]);
            if (strcmp(t, tag) == 0) return i;
            if (strcmp(t, "html") == 0 || strcmp(t, "table") == 0 || strcmp(t, "template") == 0) {
                return -1;
            }
        }
        return -1;
    }

    uint32_t foster_parent() {
        int i;
        for (i = (int)self->open_len - 1; i >= 0; i--) {
            if (strcmp(self->tag(self->open[i]), "table") == 0) {
                uint32_t table = self->open[i];
                uint32_t parent = self->dom->parent(table);
                if (parent != CB_NODE_NONE) return parent;
                break;
            }
        }
        return self->current();
    }

    void generate_implied_and_pop(const char *tag) {
        int idx = self->find_in_scope(tag, 0);
        if (idx >= 0) {
            self->implied_end_tags(tag);
            self->pop_to(idx);
        }
    }

    int has_open(const char *tag) {
        int i;
        for (i = (int)self->open_len - 1; i >= 0; i--) {
            if (strcmp(self->tag(self->open[i]), tag) == 0) return 1;
        }
        return 0;
    }

    int head_end_tag(const char *tag) {
        if (self->open_len == 0) return 0;
        if (strcmp(self->tag(self->current()), tag) == 0) {
            self->pop_open();
            return 1;
        }
        return 0;
    }

    int head_start_tag(const char *tag) {
        if (strcmp(tag, "base") == 0 || strcmp(tag, "basefont") == 0 || strcmp(tag, "bgsound") == 0 ||
            strcmp(tag, "link") == 0 || strcmp(tag, "meta") == 0) {
            self->insert_element(tag, 1, 0);
            return 1;
        }
        if (strcmp(tag, "title") == 0 || strcmp(tag, "style") == 0 || strcmp(tag, "script") == 0 ||
            strcmp(tag, "noframes") == 0 || strcmp(tag, "template") == 0 ||
            strcmp(tag, "noscript") == 0) {
            self->insert_element(tag, 1, 1);
            return 1;
        }
        return 0;
    }

    void implied_end_tags(CPLUS_NULLABLE const char *except) {
        while (self->open_len > 0) {
            const char *t = self->tag(self->current());
            if (!tb_is_implied_end(t)) break;
            if (except && strcmp(t, except) == 0) break;
            self->pop_open();
        }
    }

    int in_body() {
        int guard = 0;
        while (guard++ < 32) {
            if (self->tok.type == CB_TOK_TEXT) {
                const char *data = self->tok.text_ptr();
                size_t len = self->tok.text_len();
                if (len == 0) return 1;
                self->reconstruct_af();
                self->insert_text(data, len);
                return 1;
            }
            if (self->tok.type == CB_TOK_COMMENT) {
                self->insert_comment(self->current());
                return 1;
            }
            if (self->tok.type == CB_TOK_DOCTYPE) return 1;
            if (self->tok.type == CB_TOK_EOF) return 1;
            if (self->tok.type == CB_TOK_CDATA) {
                self->insert_text(self->tok.text_ptr(), self->tok.text_len());
                return 1;
            }
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "html") == 0) {
                    self->merge_attrs(self->html);
                    return 1;
                }
                if (strcmp(tag, "head") == 0) return 1;
                if (strcmp(tag, "base") == 0 || strcmp(tag, "basefont") == 0 ||
                    strcmp(tag, "bgsound") == 0 || strcmp(tag, "link") == 0 ||
                    strcmp(tag, "meta") == 0) {
                    self->insert_element(tag, 1, 0);
                    return 1;
                }
                if (strcmp(tag, "title") == 0 || strcmp(tag, "style") == 0 ||
                    strcmp(tag, "script") == 0 || strcmp(tag, "noframes") == 0 ||
                    strcmp(tag, "template") == 0) {
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                if (strcmp(tag, "body") == 0) {
                    self->merge_attrs(self->body);
                    return 1;
                }
                if (strcmp(tag, "frameset") == 0) return 1;
                if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                    strcmp(tag, "colgroup") == 0 || strcmp(tag, "frame") == 0 ||
                    strcmp(tag, "tbody") == 0 || strcmp(tag, "td") == 0 ||
                    strcmp(tag, "tfoot") == 0 || strcmp(tag, "th") == 0 ||
                    strcmp(tag, "thead") == 0 || strcmp(tag, "tr") == 0) {
                    return 1;
                }
                if (tb_is_block_start(tag)) {
                    self->close_p();
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                if (tb_is_heading(tag)) {
                    self->close_p();
                    if (self->current() != CB_NODE_NONE && tb_is_heading(self->tag(self->current()))) {
                        self->pop_open();
                    }
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                if (strcmp(tag, "pre") == 0 || strcmp(tag, "listing") == 0) {
                    self->close_p();
                    self->insert_element(tag, 1, 1);
                    self->skip_lf = 1;
                    return 1;
                }
                if (strcmp(tag, "form") == 0) {
                    if (self->form != CB_NODE_NONE && !self->has_open("template")) return 1;
                    self->close_p();
                    {
                        uint32_t f = self->insert_element("form", 1, 1);
                        if (self->form == CB_NODE_NONE) self->form = f;
                    }
                    return 1;
                }
                if (strcmp(tag, "li") == 0) {
                    self->close_list_item("li");
                    self->close_p();
                    self->insert_element("li", 1, 1);
                    return 1;
                }
                if (strcmp(tag, "dd") == 0 || strcmp(tag, "dt") == 0) {
                    self->close_list_item("dd");
                    self->close_list_item("dt");
                    self->close_p();
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                if (strcmp(tag, "button") == 0) {
                    if (self->find_in_scope("button", 1) >= 0) {
                        self->implied_end_tags(NULL);
                        {
                            int idx = self->find_in_scope("button", 1);
                            if (idx >= 0) self->pop_to(idx);
                        }
                    }
                    self->insert_element("button", 1, 1);
                    return 1;
                }
                if (strcmp(tag, "a") == 0) {
                    int idx = self->find_in_scope("a", 1);
                    if (idx >= 0) {
                        uint32_t old_a = self->open[idx];
                        self->implied_end_tags(NULL);
                        self->pop_to(idx);
                        self->af_remove(old_a);
                    }
                    {
                        uint32_t a = self->insert_element("a", 1, 1);
                        self->af_push(a);
                    }
                    return 1;
                }
                if (tb_is_formatting(tag)) {
                    uint32_t f = self->insert_element(tag, 1, 1);
                    self->af_push(f);
                    return 1;
                }
                if (strcmp(tag, "table") == 0) {
                    self->close_p();
                    self->insert_element("table", 1, 1);
                    self->mode = M_IN_TABLE;
                    return 1;
                }
                if (strcmp(tag, "area") == 0 || strcmp(tag, "br") == 0 ||
                    strcmp(tag, "embed") == 0 || strcmp(tag, "img") == 0 ||
                    strcmp(tag, "keygen") == 0 || strcmp(tag, "wbr") == 0 ||
                    strcmp(tag, "input") == 0 || strcmp(tag, "param") == 0 ||
                    strcmp(tag, "source") == 0 || strcmp(tag, "track") == 0) {
                    self->insert_element(tag, 1, 0);
                    return 1;
                }
                if (strcmp(tag, "image") == 0) {
                    self->insert_element("img", 1, 0);
                    return 1;
                }
                if (strcmp(tag, "hr") == 0) {
                    self->close_p();
                    self->insert_element("hr", 1, 0);
                    return 1;
                }
                if (strcmp(tag, "textarea") == 0) {
                    self->insert_element("textarea", 1, 1);
                    self->skip_lf = 1;
                    return 1;
                }
                if (strcmp(tag, "xmp") == 0) {
                    self->close_p();
                    self->insert_element("xmp", 1, 1);
                    return 1;
                }
                if (strcmp(tag, "iframe") == 0 || strcmp(tag, "noembed") == 0 ||
                    strcmp(tag, "noscript") == 0) {
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                if (strcmp(tag, "select") == 0) {
                    self->insert_element("select", 1, 1);
                    self->mode = M_IN_SELECT;
                    return 1;
                }
                if (strcmp(tag, "option") == 0) {
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "option") == 0) {
                        self->pop_open();
                    }
                    self->insert_element("option", 1, 1);
                    return 1;
                }
                if (strcmp(tag, "optgroup") == 0) {
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "option") == 0) {
                        self->pop_open();
                    }
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "optgroup") == 0) {
                        self->pop_open();
                    }
                    self->insert_element("optgroup", 1, 1);
                    return 1;
                }
                if (strcmp(tag, "rb") == 0 || strcmp(tag, "rtc") == 0) {
                    if (self->find_in_scope("ruby", 0) >= 0) self->implied_end_tags(NULL);
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                if (strcmp(tag, "rp") == 0 || strcmp(tag, "rt") == 0) {
                    if (self->find_in_scope("ruby", 0) >= 0) self->implied_end_tags("rtc");
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                if (strcmp(tag, "plaintext") == 0) {
                    self->close_p();
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                if (strcmp(tag, "marquee") == 0 || strcmp(tag, "object") == 0 ||
                    strcmp(tag, "applet") == 0) {
                    self->insert_element(tag, 1, 1);
                    return 1;
                }
                /* Default: any other start tag. */
                self->reconstruct_af();
                self->insert_element(tag, 1, 1);
                return 1;
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "body") == 0) {
                    if (self->has_open("body")) self->mode = M_AFTER_BODY;
                    return 1;
                }
                if (strcmp(tag, "html") == 0) {
                    if (self->has_open("body")) self->mode = M_AFTER_BODY;
                    return 0;
                }
                if (strcmp(tag, "p") == 0) {
                    int idx = self->find_in_scope("p", 1);
                    if (idx < 0) {
                        self->insert_element("p", 0, 1);
                        idx = self->find_in_scope("p", 1);
                    }
                    if (idx >= 0) {
                        self->implied_end_tags("p");
                        self->pop_to(idx);
                    }
                    return 1;
                }
                if (strcmp(tag, "li") == 0) {
                    int idx = self->find_in_scope("li", 2);
                    if (idx >= 0) {
                        self->implied_end_tags("li");
                        self->pop_to(idx);
                    }
                    return 1;
                }
                if (strcmp(tag, "dd") == 0 || strcmp(tag, "dt") == 0) {
                    int idx = self->find_in_scope(tag, 0);
                    if (idx >= 0) {
                        self->implied_end_tags(tag);
                        self->pop_to(idx);
                    }
                    return 1;
                }
                if (tb_is_heading(tag)) {
                    int i;
                    int idx = -1;
                    for (i = (int)self->open_len - 1; i >= 0; i--) {
                        if (tb_is_heading(self->tag(self->open[i]))) {
                            idx = i;
                            break;
                        }
                        if (strcmp(self->tag(self->open[i]), "html") == 0 ||
                            strcmp(self->tag(self->open[i]), "body") == 0) {
                            break;
                        }
                    }
                    if (idx >= 0) {
                        self->implied_end_tags(NULL);
                        self->pop_to(idx);
                    }
                    return 1;
                }
                if (strcmp(tag, "br") == 0) {
                    self->insert_element("br", 0, 0);
                    return 1;
                }
                if (strcmp(tag, "template") == 0) {
                    self->generate_implied_and_pop("template");
                    return 1;
                }
                if (tb_is_block_start(tag) || strcmp(tag, "button") == 0 ||
                    strcmp(tag, "listing") == 0 || strcmp(tag, "pre") == 0) {
                    int idx = self->find_in_scope(tag, 0);
                    if (idx >= 0) {
                        self->implied_end_tags(tag);
                        self->pop_to(idx);
                    }
                    return 1;
                }
                if (tb_is_formatting(tag)) {
                    self->adoption_agency(tag);
                    return 1;
                }
                /* Any other end tag: walk the stack for a match. */
                {
                    int i;
                    for (i = (int)self->open_len - 1; i >= 0; i--) {
                        const char *t = self->tag(self->open[i]);
                        if (strcmp(t, tag) == 0) {
                            self->implied_end_tags(tag);
                            self->pop_to(i);
                            return 1;
                        }
                        if (tb_is_special(t)) return 1;
                    }
                    return 1;
                }
            }
            return 1;
        }
    }

    int in_caption() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "caption") == 0) {
                    if (self->find_table_scope("caption") >= 0) {
                        self->implied_end_tags(NULL);
                        {
                            int idx = self->find_table_scope("caption");
                            if (idx >= 0) self->pop_to(idx);
                        }
                        self->mode = M_IN_TABLE;
                    }
                    return 1;
                }
                if (strcmp(tag, "table") == 0) {
                    if (self->find_table_scope("caption") >= 0) {
                        self->implied_end_tags(NULL);
                        {
                            int idx = self->find_table_scope("caption");
                            if (idx >= 0) self->pop_to(idx);
                        }
                        self->mode = M_IN_TABLE;
                        return 0;
                    }
                    return 1;
                }
                if (strcmp(tag, "body") == 0 || strcmp(tag, "col") == 0 ||
                    strcmp(tag, "colgroup") == 0 || strcmp(tag, "html") == 0 ||
                    strcmp(tag, "tbody") == 0 || strcmp(tag, "td") == 0 ||
                    strcmp(tag, "tfoot") == 0 || strcmp(tag, "th") == 0 ||
                    strcmp(tag, "thead") == 0 || strcmp(tag, "tr") == 0) {
                    return 1;
                }
            }
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                    strcmp(tag, "colgroup") == 0 || strcmp(tag, "tbody") == 0 ||
                    strcmp(tag, "td") == 0 || strcmp(tag, "tfoot") == 0 ||
                    strcmp(tag, "th") == 0 || strcmp(tag, "thead") == 0 ||
                    strcmp(tag, "tr") == 0) {
                    if (self->find_table_scope("caption") >= 0) {
                        self->implied_end_tags(NULL);
                        {
                            int idx = self->find_table_scope("caption");
                            if (idx >= 0) self->pop_to(idx);
                        }
                        self->mode = M_IN_TABLE;
                        return 0;
                    }
                    return 1;
                }
            }
            return self->in_body();
        }
    }

    int in_cell() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0) {
                    if (self->find_table_scope(tag) >= 0) {
                        self->implied_end_tags(NULL);
                        {
                            int idx = self->find_table_scope(tag);
                            if (idx >= 0) self->pop_to(idx);
                        }
                        self->mode = M_IN_ROW;
                    }
                    return 1;
                }
                if (strcmp(tag, "table") == 0 || strcmp(tag, "tbody") == 0 ||
                    strcmp(tag, "tfoot") == 0 || strcmp(tag, "thead") == 0 ||
                    strcmp(tag, "tr") == 0) {
                    if (self->find_table_scope("td") >= 0 || self->find_table_scope("th") >= 0) {
                        self->close_cell();
                        return 0;
                    }
                    return 1;
                }
                if (strcmp(tag, "body") == 0 || strcmp(tag, "caption") == 0 ||
                    strcmp(tag, "col") == 0 || strcmp(tag, "colgroup") == 0 ||
                    strcmp(tag, "html") == 0) {
                    return 1;
                }
            }
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                    strcmp(tag, "colgroup") == 0 || strcmp(tag, "tbody") == 0 ||
                    strcmp(tag, "td") == 0 || strcmp(tag, "tfoot") == 0 ||
                    strcmp(tag, "th") == 0 || strcmp(tag, "thead") == 0 ||
                    strcmp(tag, "tr") == 0) {
                    if (self->find_table_scope("td") >= 0 || self->find_table_scope("th") >= 0) {
                        self->close_cell();
                        return 0;
                    }
                    return 1;
                }
            }
            return self->in_body();
        }
    }

    int in_colgroup() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_TEXT) {
                const char *data = self->tok.text_ptr();
                size_t len = self->tok.text_len();
                if (tb_text_is_ws(data, len)) {
                    self->insert_text(data, len);
                    return 1;
                }
            }
            if (self->tok.type == CB_TOK_COMMENT) {
                self->insert_comment(self->current());
                return 1;
            }
            if (self->tok.type == CB_TOK_DOCTYPE) return 1;
            if (self->tok.type == CB_TOK_EOF) return 1;
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "col") == 0) {
                    self->insert_element("col", 1, 0);
                    return 1;
                }
                if (strcmp(tag, "template") == 0) {
                    self->head_start_tag(tag);
                    return 1;
                }
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "colgroup") == 0) {
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "colgroup") == 0) {
                        self->pop_open();
                        self->mode = M_IN_TABLE;
                    }
                    return 1;
                }
                if (strcmp(tag, "col") == 0) return 1;
                if (strcmp(tag, "template") == 0) {
                    self->head_end_tag(tag);
                    return 1;
                }
            }
            if (self->current() != CB_NODE_NONE && strcmp(self->tag(self->current()), "colgroup") == 0) {
                self->pop_open();
                self->mode = M_IN_TABLE;
                return 0;
            }
            self->mode = M_IN_TABLE;
            return 0;
        }
    }

    int in_head() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_TEXT) {
                const char *data = self->tok.text_ptr();
                size_t len = self->tok.text_len();
                if (len == 0) return 1;
                if (self->current_is_head_content() || tb_text_is_ws(data, len)) {
                    self->insert_text(data, len);
                    return 1;
                }
                /* Non-whitespace text directly in head closes the head. */
                if (self->head != CB_NODE_NONE && self->current() == self->head) {
                    self->pop_open();
                }
                self->mode = M_AFTER_HEAD;
                return 0;
            }
            if (self->tok.type == CB_TOK_COMMENT) {
                self->insert_comment(self->current());
                return 1;
            }
            if (self->tok.type == CB_TOK_DOCTYPE) return 1;
            if (self->tok.type == CB_TOK_EOF) {
                if (self->head != CB_NODE_NONE) {
                    int idx = -1;
                    int i;
                    for (i = (int)self->open_len - 1; i >= 0; i--) {
                        if (self->open[i] == self->head) {
                            idx = i;
                            break;
                        }
                    }
                    if (idx >= 0) self->pop_to(idx);
                }
                self->mode = M_AFTER_HEAD;
                return 0;
            }
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "html") == 0) {
                    return self->in_body();
                }
                if (strcmp(tag, "head") == 0) return 1;
                if (self->head_start_tag(tag)) return 1;
                {
                    /* Anything else: close head and reprocess in after head. */
                    int idx = -1;
                    int i;
                    for (i = (int)self->open_len - 1; i >= 0; i--) {
                        if (self->open[i] == self->head) {
                            idx = i;
                            break;
                        }
                    }
                    if (idx >= 0) self->pop_to(idx);
                    self->mode = M_AFTER_HEAD;
                    return 0;
                }
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "head") == 0) {
                    if (self->head != CB_NODE_NONE) {
                        int idx = -1;
                        int i;
                        for (i = (int)self->open_len - 1; i >= 0; i--) {
                            if (self->open[i] == self->head) {
                                idx = i;
                                break;
                            }
                        }
                        if (idx >= 0) self->pop_to(idx);
                    }
                    self->mode = M_AFTER_HEAD;
                    return 1;
                }
                if (strcmp(tag, "body") == 0 || strcmp(tag, "html") == 0 || strcmp(tag, "br") == 0) {
                    if (self->head != CB_NODE_NONE) {
                        int idx = -1;
                        int i;
                        for (i = (int)self->open_len - 1; i >= 0; i--) {
                            if (self->open[i] == self->head) {
                                idx = i;
                                break;
                            }
                        }
                        if (idx >= 0) self->pop_to(idx);
                    }
                    self->mode = M_AFTER_HEAD;
                    return 0;
                }
                if (self->head_end_tag(tag)) return 1;
                if (strcmp(tag, "template") == 0) return 1;
                return 1;
            }
            return 1;
        }
    }

    int in_row() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "th") == 0 || strcmp(tag, "td") == 0) {
                    self->clear_to_row();
                    self->insert_element(tag, 1, 1);
                    self->af_marker();
                    self->mode = M_IN_CELL;
                    return 1;
                }
                if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                    strcmp(tag, "colgroup") == 0 || strcmp(tag, "tbody") == 0 ||
                    strcmp(tag, "tfoot") == 0 || strcmp(tag, "thead") == 0 ||
                    strcmp(tag, "tr") == 0) {
                    if (self->find_table_scope("tr") >= 0) {
                        self->clear_to_row();
                        self->pop_open();
                        self->mode = M_IN_TABLE_BODY;
                        return 0;
                    }
                    return 1;
                }
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "tr") == 0) {
                    if (self->find_table_scope("tr") >= 0) {
                        self->clear_to_row();
                        self->pop_open();
                        self->mode = M_IN_TABLE_BODY;
                    }
                    return 1;
                }
                if (strcmp(tag, "table") == 0) {
                    if (self->find_table_scope("tr") >= 0) {
                        self->clear_to_row();
                        self->pop_open();
                        self->mode = M_IN_TABLE_BODY;
                        return 0;
                    }
                    return 1;
                }
                if (strcmp(tag, "tbody") == 0 || strcmp(tag, "tfoot") == 0 ||
                    strcmp(tag, "thead") == 0) {
                    if (self->find_table_scope(tag) >= 0) {
                        if (self->find_table_scope("tr") >= 0) {
                            self->clear_to_row();
                            self->pop_open();
                            self->mode = M_IN_TABLE_BODY;
                            return 0;
                        }
                    }
                    return 1;
                }
                if (strcmp(tag, "body") == 0 || strcmp(tag, "caption") == 0 ||
                    strcmp(tag, "col") == 0 || strcmp(tag, "colgroup") == 0 ||
                    strcmp(tag, "html") == 0 || strcmp(tag, "td") == 0 ||
                    strcmp(tag, "th") == 0) {
                    return 1;
                }
            }
            if (self->tok.type == CB_TOK_EOF) return 1;
            self->in_table();
            return 1;
        }
    }

    int in_select() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_TEXT) {
                self->insert_text(self->tok.text_ptr(), self->tok.text_len());
                return 1;
            }
            if (self->tok.type == CB_TOK_COMMENT) {
                self->insert_comment(self->current());
                return 1;
            }
            if (self->tok.type == CB_TOK_DOCTYPE) return 1;
            if (self->tok.type == CB_TOK_EOF) return 1;
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "option") == 0) {
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "option") == 0) {
                        self->pop_open();
                    }
                    self->insert_element("option", 1, 1);
                    return 1;
                }
                if (strcmp(tag, "optgroup") == 0) {
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "option") == 0) {
                        self->pop_open();
                    }
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "optgroup") == 0) {
                        self->pop_open();
                    }
                    self->insert_element("optgroup", 1, 1);
                    return 1;
                }
                if (strcmp(tag, "select") == 0) {
                    int idx = self->find_in_scope("select", 0);
                    if (idx >= 0) {
                        self->pop_to(idx);
                        self->reset_mode();
                    }
                    return 1;
                }
                if (strcmp(tag, "input") == 0 || strcmp(tag, "keygen") == 0 ||
                    strcmp(tag, "textarea") == 0) {
                    int idx = self->find_in_scope("select", 0);
                    if (idx >= 0) {
                        self->pop_to(idx);
                        self->reset_mode();
                        return 0;
                    }
                    return 1;
                }
                if (strcmp(tag, "script") == 0 || strcmp(tag, "template") == 0) {
                    self->head_start_tag(tag);
                    return 1;
                }
                if (strcmp(tag, "html") == 0) {
                    return self->in_body();
                }
                return 1;
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "option") == 0) {
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "option") == 0) {
                        self->pop_open();
                    }
                    return 1;
                }
                if (strcmp(tag, "optgroup") == 0) {
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "option") == 0) {
                        self->pop_open();
                    }
                    if (self->current() != CB_NODE_NONE &&
                        strcmp(self->tag(self->current()), "optgroup") == 0) {
                        self->pop_open();
                    }
                    return 1;
                }
                if (strcmp(tag, "select") == 0) {
                    int idx = self->find_in_scope("select", 0);
                    if (idx >= 0) {
                        self->pop_to(idx);
                        self->reset_mode();
                    }
                    return 1;
                }
                if (strcmp(tag, "template") == 0) {
                    self->head_end_tag(tag);
                    return 1;
                }
                return 1;
            }
            return 1;
        }
    }

    int in_table() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_TEXT) {
                const char *data = self->tok.text_ptr();
                size_t len = self->tok.text_len();
                if (len == 0) return 1;
                if (self->is_table_context()) {
                    if (tb_text_is_ws(data, len)) {
                        self->insert_text(data, len);
                        return 1;
                    }
                    {
                        int old = self->foster;
                        self->foster = 1;
                        self->insert_text(data, len);
                        self->foster = old;
                    }
                    return 1;
                }
                return self->in_body();
            }
            if (self->tok.type == CB_TOK_COMMENT) {
                self->insert_comment(self->current());
                return 1;
            }
            if (self->tok.type == CB_TOK_DOCTYPE) return 1;
            if (self->tok.type == CB_TOK_EOF) return 1;
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "caption") == 0) {
                    self->clear_to_table();
                    self->insert_element("caption", 1, 1);
                    self->af_marker();
                    self->mode = M_IN_CAPTION;
                    return 1;
                }
                if (strcmp(tag, "colgroup") == 0) {
                    self->clear_to_table();
                    self->insert_element("colgroup", 1, 1);
                    self->mode = M_IN_COLGROUP;
                    return 1;
                }
                if (strcmp(tag, "col") == 0) {
                    self->clear_to_table();
                    self->insert_element("colgroup", 0, 1);
                    self->mode = M_IN_COLGROUP;
                    return 0;
                }
                if (strcmp(tag, "tbody") == 0 || strcmp(tag, "tfoot") == 0 ||
                    strcmp(tag, "thead") == 0) {
                    self->clear_to_table();
                    self->insert_element(tag, 1, 1);
                    self->mode = M_IN_TABLE_BODY;
                    return 1;
                }
                if (strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0 || strcmp(tag, "tr") == 0) {
                    self->insert_implicit_tbody();
                    self->mode = M_IN_TABLE_BODY;
                    return 0;
                }
                if (strcmp(tag, "table") == 0) {
                    int idx = self->find_table_scope("table");
                    if (idx >= 0) {
                        self->pop_to(idx);
                        self->reset_mode();
                        return 0;
                    }
                    return 1;
                }
                if (strcmp(tag, "style") == 0 || strcmp(tag, "script") == 0 ||
                    strcmp(tag, "template") == 0) {
                    self->head_start_tag(tag);
                    return 1;
                }
                if (strcmp(tag, "input") == 0) {
                    int hidden = 0;
                    uint32_t i;
                    for (i = 0; i < self->tok.attr_count; i++) {
                        if (strcmp(self->tok.attrs[i].name, "type") == 0) {
                            const char *v = self->tok.attrs[i].value;
                            if ((v[0] == 'h' || v[0] == 'H') && (v[1] == 'i' || v[1] == 'I') &&
                                (v[2] == 'd' || v[2] == 'D') && (v[3] == 'd' || v[3] == 'D') &&
                                (v[4] == 'e' || v[4] == 'E') && (v[5] == 'n' || v[5] == 'N') &&
                                v[6] == 0) {
                                hidden = 1;
                            }
                        }
                    }
                    if (hidden) {
                        int old = self->foster;
                        self->foster = 0;
                        self->insert_element("input", 1, 0);
                        self->foster = old;
                        return 1;
                    }
                }
                if (strcmp(tag, "form") == 0) {
                    if (self->form == CB_NODE_NONE) {
                        uint32_t f = self->insert_element("form", 1, 0);
                        self->form = f;
                    }
                    return 1;
                }
                /* Anything else: process using in-body rules with foster parenting. */
                {
                    int old = self->foster;
                    int done;
                    self->foster = 1;
                    done = self->in_body();
                    self->foster = old;
                    return done;
                }
                return 1;
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "table") == 0) {
                    int idx = self->find_table_scope("table");
                    if (idx >= 0) {
                        self->pop_to(idx);
                        self->reset_mode();
                    }
                    return 1;
                }
                if (strcmp(tag, "body") == 0 || strcmp(tag, "caption") == 0 ||
                    strcmp(tag, "col") == 0 || strcmp(tag, "colgroup") == 0 ||
                    strcmp(tag, "html") == 0 || strcmp(tag, "tbody") == 0 ||
                    strcmp(tag, "td") == 0 || strcmp(tag, "tfoot") == 0 ||
                    strcmp(tag, "th") == 0 || strcmp(tag, "thead") == 0 ||
                    strcmp(tag, "tr") == 0) {
                    return 1;
                }
                {
                    int old = self->foster;
                    int done;
                    self->foster = 1;
                    done = self->in_body();
                    self->foster = old;
                    return done;
                }
                return 1;
            }
            return 1;
        }
    }

    int in_table_body() {
        int guard = 0;
        while (guard++ < 16) {
            if (self->tok.type == CB_TOK_START) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "tr") == 0) {
                    self->clear_to_table_body();
                    self->insert_element("tr", 1, 1);
                    self->mode = M_IN_ROW;
                    return 1;
                }
                if (strcmp(tag, "th") == 0 || strcmp(tag, "td") == 0) {
                    self->clear_to_table_body();
                    self->insert_element("tr", 0, 1);
                    self->mode = M_IN_ROW;
                    return 0;
                }
                if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                    strcmp(tag, "colgroup") == 0 || strcmp(tag, "tbody") == 0 ||
                    strcmp(tag, "tfoot") == 0 || strcmp(tag, "thead") == 0) {
                    if (self->find_table_scope("tbody") >= 0 ||
                        self->find_table_scope("thead") >= 0 ||
                        self->find_table_scope("tfoot") >= 0) {
                        self->clear_to_table_body();
                        self->pop_open();
                        self->mode = M_IN_TABLE;
                        return 0;
                    }
                    return 1;
                }
            }
            if (self->tok.type == CB_TOK_END) {
                const char *tag = self->tok.name_ptr();
                if (strcmp(tag, "tbody") == 0 || strcmp(tag, "tfoot") == 0 ||
                    strcmp(tag, "thead") == 0) {
                    int idx = self->find_table_scope(tag);
                    if (idx >= 0) {
                        self->clear_to_table_body();
                        self->pop_to(idx);
                        self->mode = M_IN_TABLE;
                    }
                    return 1;
                }
                if (strcmp(tag, "table") == 0) {
                    if (self->find_table_scope("tbody") >= 0 ||
                        self->find_table_scope("thead") >= 0 ||
                        self->find_table_scope("tfoot") >= 0) {
                        self->clear_to_table_body();
                        self->pop_open();
                        self->mode = M_IN_TABLE;
                        return 0;
                    }
                    return 1;
                }
                if (strcmp(tag, "body") == 0 || strcmp(tag, "caption") == 0 ||
                    strcmp(tag, "col") == 0 || strcmp(tag, "colgroup") == 0 ||
                    strcmp(tag, "html") == 0 || strcmp(tag, "td") == 0 ||
                    strcmp(tag, "th") == 0 || strcmp(tag, "tr") == 0) {
                    return 1;
                }
            }
            if (self->tok.type == CB_TOK_EOF) return 1;
            self->in_table();
            return 1;
        }
    }

    void insert_comment(uint32_t parent) {
        uint32_t id = self->dom->new_comment(self->tok.text_ptr(), self->tok.text_len());
        if (id == CB_NODE_NONE) {
            self->failed = 1;
            return;
        }
        if (parent == CB_NODE_NONE) parent = self->dom->root;
        self->dom->append_child(parent, id);
    }

    void insert_doctype() {
        uint32_t id;
        if (self->drop_doctype) return;
        if (self->tok.name_len() == 0) return;
        id = self->dom->new_doctype(self->tok.name_ptr());
        if (id == CB_NODE_NONE) {
            self->failed = 1;
            return;
        }
        self->dom->append_child(self->dom->root, id);
    }

    uint32_t insert_element(const char *tag, int use_token_attrs, int push) {
        uint32_t id = self->new_element(tag, use_token_attrs);
        if (id == CB_NODE_NONE) return CB_NODE_NONE;
        self->append_node(id);
        if (push) self->push_open(id);
        return id;
    }

    void insert_implicit_tbody() {
        /* Only if there is no tbody/thead/tfoot on the stack above the table. */
        int i;
        for (i = (int)self->open_len - 1; i >= 0; i--) {
            const char *t = self->tag(self->open[i]);
            if (strcmp(t, "tbody") == 0 || strcmp(t, "thead") == 0 || strcmp(t, "tfoot") == 0) {
                return;
            }
            if (strcmp(t, "table") == 0) break;
        }
        self->clear_to_table();
        self->insert_element("tbody", 0, 1);
    }

    void insert_text(const char *text, size_t len) {
        uint32_t current;
        uint32_t last;
        if (self->skip_lf) {
            self->skip_lf = 0;
            if (len > 0 && text[0] == '\n') {
                text++;
                len--;
                if (len == 0) return;
            }
        }
        if (len == 0) return;
        if (self->foster) {
            /* foster-parented text goes before the table as a text node */
            uint32_t id = self->dom->new_text(text, len);
            if (id == CB_NODE_NONE) {
                self->failed = 1;
                return;
            }
            self->append_node(id);
            return;
        }
        current = self->current();
        if (current == CB_NODE_NONE) current = self->root;
        if (current == CB_NODE_NONE) current = self->dom->root;
        last = self->dom->last_child(current);
        if (last != CB_NODE_NONE) {
            const CbNode *ln = self->dom->node_const(last);
            if (ln && ln->type == CB_NT_TEXT) {
                const char *old = self->dom->text(last);
                size_t olen = strlen(old);
                CbBuf buf;
                buf.init();
                buf.append(old, olen);
                buf.append(text, len);
                {
                    uint32_t tid = self->dom->intern_getn(buf.data_ptr(), buf.length());
                    if (tid != CB_INTERN_NONE) {
                        CbNode *ln2 = self->dom->node(last);
                        if (ln2) ln2->text = tid;
                    }
                }
                buf.drop();
                return;
            }
        }
        {
            uint32_t id = self->dom->new_text(text, len);
            if (id == CB_NODE_NONE) {
                self->failed = 1;
                return;
            }
            self->dom->append_child(current, id);
        }
    }

    int is_table_context() {
        uint32_t cur = self->current();
        const char *t;
        if (cur == CB_NODE_NONE) return 0;
        t = self->tag(cur);
        return strcmp(t, "table") == 0 || strcmp(t, "tbody") == 0 || strcmp(t, "tfoot") == 0 ||
               strcmp(t, "thead") == 0 || strcmp(t, "tr") == 0;
    }

    int is_tag(uint32_t node, const char *tag) {
        return strcmp(self->tag(node), tag) == 0;
    }

    void merge_attrs(uint32_t node) {
        uint32_t i;
        if (node == CB_NODE_NONE) return;
        for (i = 0; i < self->tok.attr_count; i++) {
            if (!self->dom->has_attr(node, self->tok.attrs[i].name)) {
                self->dom->set_attr(node, self->tok.attrs[i].name, self->tok.attrs[i].value);
            }
        }
    }

    uint32_t new_element(const char *tag, int use_token_attrs) {
        uint32_t id = self->dom->new_element(tag);
        uint32_t i;
        if (id == CB_NODE_NONE) {
            self->failed = 1;
            return CB_NODE_NONE;
        }
        if (use_token_attrs) {
            for (i = 0; i < self->tok.attr_count; i++) {
                self->dom->set_attr(id, self->tok.attrs[i].name, self->tok.attrs[i].value);
            }
        }
        return id;
    }

    int on_stack(uint32_t node) {
        uint32_t i;
        for (i = 0; i < self->open_len; i++) {
            if (self->open[i] == node) return 1;
        }
        return 0;
    }

    void pop_open() {
        if (self->open_len > 0) self->open_len--;
    }

    void pop_to(uint32_t index) {
        /* Keeps stack entries [0..index-1], removing `index` and everything above. */
        if (index < self->open_len) self->open_len = index;
    }

    void process() {
        int guard = 0;
        while (guard++ < 32) {
            int before = self->mode;
            switch (self->mode) {
                case M_INITIAL:
                    if (self->tok.type == CB_TOK_COMMENT) {
                        self->insert_comment(self->dom->root);
                        return;
                    }
                    if (self->tok.type == CB_TOK_DOCTYPE) {
                        self->insert_doctype();
                        self->mode = M_BEFORE_HTML;
                        return;
                    }
                    if (self->tok.type == CB_TOK_TEXT) {
                        const char *data = self->tok.text_ptr();
                        size_t len = self->tok.text_len();
                        if (tb_text_is_ws(data, len)) return;
                    }
                    self->mode = M_BEFORE_HTML;
                    break;
                case M_BEFORE_HTML:
                    if (self->tok.type == CB_TOK_DOCTYPE) return;
                    if (self->tok.type == CB_TOK_COMMENT) {
                        self->insert_comment(self->dom->root);
                        return;
                    }
                    if (self->tok.type == CB_TOK_TEXT) {
                        const char *data = self->tok.text_ptr();
                        size_t len = self->tok.text_len();
                        if (tb_text_is_ws(data, len)) return;
                    }
                    if (self->tok.type == CB_TOK_START &&
                        strcmp(self->tok.name_ptr(), "html") == 0) {
                        uint32_t html = self->insert_element("html", 1, 1);
                        self->html = html;
                        self->mode = M_BEFORE_HEAD;
                        return;
                    }
                    if (self->tok.type == CB_TOK_END) {
                        const char *tag = self->tok.name_ptr();
                        if (strcmp(tag, "head") != 0 && strcmp(tag, "body") != 0 &&
                            strcmp(tag, "html") != 0 && strcmp(tag, "br") != 0) {
                            return;
                        }
                    }
                    {
                        uint32_t html = self->insert_element("html", 0, 1);
                        self->html = html;
                        self->mode = M_BEFORE_HEAD;
                    }
                    break;
                case M_BEFORE_HEAD:
                    if (self->tok.type == CB_TOK_TEXT) {
                        const char *data = self->tok.text_ptr();
                        size_t len = self->tok.text_len();
                        if (tb_text_is_ws(data, len)) return;
                    }
                    if (self->tok.type == CB_TOK_COMMENT) {
                        self->insert_comment(self->current());
                        return;
                    }
                    if (self->tok.type == CB_TOK_DOCTYPE) return;
                    if (self->tok.type == CB_TOK_START &&
                        strcmp(self->tok.name_ptr(), "html") == 0) {
                        self->in_body();
                        return;
                    }
                    if (self->tok.type == CB_TOK_START &&
                        strcmp(self->tok.name_ptr(), "head") == 0) {
                        uint32_t head = self->insert_element("head", 1, 1);
                        self->head = head;
                        self->mode = M_IN_HEAD;
                        return;
                    }
                    if (self->tok.type == CB_TOK_END) {
                        const char *tag = self->tok.name_ptr();
                        if (strcmp(tag, "head") != 0 && strcmp(tag, "body") != 0 &&
                            strcmp(tag, "html") != 0 && strcmp(tag, "br") != 0) {
                            return;
                        }
                    }
                    {
                        uint32_t head = self->insert_element("head", 0, 1);
                        self->head = head;
                        self->mode = M_IN_HEAD;
                    }
                    break;
                case M_IN_HEAD:
                    if (self->in_head()) return;
                    continue;
                case M_AFTER_HEAD:
                    if (self->after_head()) return;
                    continue;
                case M_IN_BODY:
                    if (self->in_body()) return;
                    continue;
                case M_IN_TABLE:
                    if (self->in_table()) return;
                    continue;
                case M_IN_TABLE_BODY:
                    if (self->in_table_body()) return;
                    continue;
                case M_IN_ROW:
                    if (self->in_row()) return;
                    continue;
                case M_IN_CELL:
                    if (self->in_cell()) return;
                    continue;
                case M_IN_CAPTION:
                    if (self->in_caption()) return;
                    continue;
                case M_IN_COLGROUP:
                    if (self->in_colgroup()) return;
                    continue;
                case M_IN_SELECT:
                    if (self->in_select()) return;
                    continue;
                case M_AFTER_BODY:
                    if (self->after_body()) return;
                    continue;
                case M_AFTER_AFTER_BODY:
                    if (self->after_after_body()) return;
                    continue;
                case M_IN_FRAMESET:
                    if (self->tok.type == CB_TOK_EOF) return;
                    if (self->tok.type == CB_TOK_TEXT) {
                        self->insert_text(self->tok.text_ptr(), self->tok.text_len());
                        return;
                    }
                    if (self->tok.type == CB_TOK_COMMENT) {
                        self->insert_comment(self->current());
                        return;
                    }
                    if (self->tok.type == CB_TOK_START) {
                        const char *tag = self->tok.name_ptr();
                        if (strcmp(tag, "frame") == 0) {
                            self->insert_element("frame", 1, 0);
                            return;
                        }
                        if (strcmp(tag, "frameset") == 0) {
                            self->insert_element("frameset", 1, 1);
                            return;
                        }
                        if (strcmp(tag, "noframes") == 0) {
                            self->insert_element(tag, 1, 1);
                            return;
                        }
                    }
                    if (self->tok.type == CB_TOK_END &&
                        strcmp(self->tok.name_ptr(), "frameset") == 0) {
                        self->pop_open();
                        self->mode = M_AFTER_BODY;
                    }
                    return;
                default:
                    self->mode = M_IN_BODY;
                    break;
            }
            if (self->mode == before) return;
        }
    }

    int push_open(uint32_t node) {
        if (self->open_len >= self->max_depth) return 0;
        if (self->open_len >= self->open_cap) {
            uint32_t ncap = self->open_cap ? self->open_cap * 2 : 32;
            uint32_t *grown = (uint32_t *)realloc(self->open, (size_t)ncap * sizeof(uint32_t));
            if (!grown) {
                self->failed = 1;
                return 0;
            }
            self->open = grown;
            self->open_cap = ncap;
        }
        self->open[self->open_len++] = node;
        return 1;
    }

    void reconstruct_af() {
        uint32_t i;
        uint32_t start;
        if (self->af_len == 0) return;
        if (self->af[self->af_len - 1] == CB_NODE_NONE) return;
        if (self->on_stack(self->af[self->af_len - 1])) return;
        /* Find the first entry that needs recreating. */
        i = self->af_len;
        while (i > 0) {
            uint32_t entry = self->af[i - 1];
            if (entry == CB_NODE_NONE || self->on_stack(entry)) break;
            i--;
        }
        start = i;
        for (i = start; i < self->af_len; i++) {
            uint32_t old = self->af[i];
            const char *tag = self->dom->tag(old);
            uint32_t fresh;
            uint32_t a;
            uint32_t count;
            if (old == CB_NODE_NONE) continue;
            fresh = self->dom->new_element(tag);
            if (fresh == CB_NODE_NONE) {
                self->failed = 1;
                return;
            }
            count = self->dom->node_const(old)->attr_count;
            for (a = 0; a < count; a++) {
                self->dom->set_attr(fresh, self->dom->attr_name(old, a), self->dom->attr_value_at(old, a));
            }
            self->append_node(fresh);
            self->push_open(fresh);
            self->af[i] = fresh;
        }
    }

    void reset_mode() {
        int i;
        for (i = (int)self->open_len - 1; i >= 0; i--) {
            const char *t = self->tag(self->open[i]);
            if (strcmp(t, "select") == 0) {
                self->mode = M_IN_SELECT;
                return;
            }
            if (strcmp(t, "td") == 0 || strcmp(t, "th") == 0) {
                self->mode = M_IN_CELL;
                return;
            }
            if (strcmp(t, "tr") == 0) {
                self->mode = M_IN_ROW;
                return;
            }
            if (strcmp(t, "tbody") == 0 || strcmp(t, "thead") == 0 || strcmp(t, "tfoot") == 0) {
                self->mode = M_IN_TABLE_BODY;
                return;
            }
            if (strcmp(t, "caption") == 0) {
                self->mode = M_IN_CAPTION;
                return;
            }
            if (strcmp(t, "colgroup") == 0) {
                self->mode = M_IN_COLGROUP;
                return;
            }
            if (strcmp(t, "table") == 0) {
                self->mode = M_IN_TABLE;
                return;
            }
            if (strcmp(t, "head") == 0) {
                self->mode = M_IN_HEAD;
                return;
            }
            if (strcmp(t, "body") == 0) {
                self->mode = M_IN_BODY;
                return;
            }
            if (strcmp(t, "frameset") == 0) {
                self->mode = M_IN_FRAMESET;
                return;
            }
            if (strcmp(t, "html") == 0) {
                self->mode = (self->head == CB_NODE_NONE) ? M_BEFORE_HEAD : M_AFTER_HEAD;
                return;
            }
        }
        self->mode = M_IN_BODY;
    }

    const char * tag(uint32_t node) {
        return self->dom->tag(node);
    }
};


/* ------------------------------------------------------------------ */
/* Stack helpers                                                       */
/* ------------------------------------------------------------------ */










static int tb_is_special(const char *t) {
    static const char *special[] = {
        "address", "applet", "area", "article", "aside", "base", "basefont", "bgsound",
        "blockquote", "body", "br", "button", "caption", "center", "col", "colgroup", "dd",
        "details", "dir", "div", "dl", "dt", "embed", "fieldset", "figcaption", "figure",
        "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head",
        "header", "hgroup", "hr", "html", "iframe", "img", "input", "keygen", "li", "link",
        "listing", "main", "marquee", "menu", "meta", "nav", "noembed", "noframes",
        "noscript", "object", "ol", "p", "param", "plaintext", "pre", "script", "section",
        "select", "source", "style", "summary", "table", "tbody", "td", "template",
        "textarea", "tfoot", "th", "thead", "title", "tr", "track", "ul", "wbr", "xmp", NULL};
    int i;
    for (i = 0; special[i] != NULL; i++) {
        if (strcmp(t, special[i]) == 0) return 1;
    }
    return 0;
}

static int tb_is_implied_end(const char *t) {
    return strcmp(t, "dd") == 0 || strcmp(t, "dt") == 0 || strcmp(t, "li") == 0 ||
           strcmp(t, "optgroup") == 0 || strcmp(t, "option") == 0 || strcmp(t, "p") == 0 ||
           strcmp(t, "rb") == 0 || strcmp(t, "rp") == 0 || strcmp(t, "rt") == 0 ||
           strcmp(t, "rtc") == 0;
}


/* ------------------------------------------------------------------ */
/* Insertion primitives                                                */
/* ------------------------------------------------------------------ */
















static int tb_text_is_ws(const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') return 0;
    }
    return 1;
}







/* ------------------------------------------------------------------ */
/* Forward declarations                                                */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* Head                                                                 */
/* ------------------------------------------------------------------ */






/* ------------------------------------------------------------------ */
/* Table modes                                                         */
/* ------------------------------------------------------------------ */












/* ------------------------------------------------------------------ */
/* In body                                                             */
/* ------------------------------------------------------------------ */


static int tb_is_block_start(const char *tag) {
    return strcmp(tag, "address") == 0 || strcmp(tag, "article") == 0 ||
           strcmp(tag, "aside") == 0 || strcmp(tag, "blockquote") == 0 ||
           strcmp(tag, "center") == 0 || strcmp(tag, "details") == 0 ||
           strcmp(tag, "dialog") == 0 || strcmp(tag, "dir") == 0 || strcmp(tag, "div") == 0 ||
           strcmp(tag, "dl") == 0 || strcmp(tag, "fieldset") == 0 ||
           strcmp(tag, "figcaption") == 0 || strcmp(tag, "figure") == 0 ||
           strcmp(tag, "footer") == 0 || strcmp(tag, "header") == 0 ||
           strcmp(tag, "hgroup") == 0 || strcmp(tag, "main") == 0 ||
           strcmp(tag, "menu") == 0 || strcmp(tag, "nav") == 0 || strcmp(tag, "ol") == 0 ||
           strcmp(tag, "p") == 0 || strcmp(tag, "section") == 0 ||
           strcmp(tag, "summary") == 0 || strcmp(tag, "ul") == 0;
}

static int tb_is_heading(const char *tag) {
    return (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && tag[2] == 0);
}

static int tb_is_void_body_tag(const char *tag) {
    return strcmp(tag, "area") == 0 || strcmp(tag, "br") == 0 || strcmp(tag, "embed") == 0 ||
           strcmp(tag, "img") == 0 || strcmp(tag, "keygen") == 0 || strcmp(tag, "wbr") == 0 ||
           strcmp(tag, "input") == 0 || strcmp(tag, "param") == 0 ||
           strcmp(tag, "source") == 0 || strcmp(tag, "track") == 0;
}

static int tb_is_formatting(const char *tag) {
    return strcmp(tag, "b") == 0 || strcmp(tag, "big") == 0 || strcmp(tag, "code") == 0 ||
           strcmp(tag, "em") == 0 || strcmp(tag, "font") == 0 || strcmp(tag, "i") == 0 ||
           strcmp(tag, "s") == 0 || strcmp(tag, "small") == 0 || strcmp(tag, "strike") == 0 ||
           strcmp(tag, "strong") == 0 || strcmp(tag, "tt") == 0 || strcmp(tag, "u") == 0 ||
           strcmp(tag, "nobr") == 0 || strcmp(tag, "a") == 0;
}


/* ------------------------------------------------------------------ */
/* Full-document modes                                                 */
/* ------------------------------------------------------------------ */




/* ------------------------------------------------------------------ */
/* Entry points                                                        */
/* ------------------------------------------------------------------ */

static uint32_t tb_for_context_mode(const char *tag) {
    if (strcmp(tag, "table") == 0) return M_IN_TABLE;
    if (strcmp(tag, "tbody") == 0 || strcmp(tag, "thead") == 0 || strcmp(tag, "tfoot") == 0) {
        return M_IN_TABLE_BODY;
    }
    if (strcmp(tag, "tr") == 0) return M_IN_ROW;
    if (strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0) return M_IN_CELL;
    if (strcmp(tag, "caption") == 0) return M_IN_CAPTION;
    if (strcmp(tag, "colgroup") == 0) return M_IN_COLGROUP;
    if (strcmp(tag, "select") == 0) return M_IN_SELECT;
    return M_IN_BODY;
}

int cb_html_tree_parse(CbDom *dom, const char *utf8, size_t len, const CbHtmlOpts *opts,
                       uint32_t fragment_context, int fragment_mode) {
    Tb tb;
    uint32_t max_depth = 512;
    int scripting = 0;
    int guard;
    memset(&tb, 0, sizeof(tb));
    tb.dom = dom;
    tb.fragment = fragment_mode ? 1 : 0;
    if (opts) {
        if (opts->max_depth > 0) max_depth = (uint32_t)opts->max_depth;
        scripting = opts->scripting ? 1 : 0;
        tb.drop_doctype = opts->drop_doctype ? 1 : 0;
    }
    tb.max_depth = max_depth;
    tb.scripting = scripting;
    tb.form = CB_NODE_NONE;
    tb.tk.init(utf8, len, scripting);
    tb.tok.init();

    if (fragment_mode) {
        const char *ctx_tag = "body";
        uint32_t ctx = CB_NODE_NONE;
        if (fragment_context != CB_NODE_NONE &&
            fragment_context < dom->node_count &&
            dom->nodes[fragment_context].type == CB_NT_ELEMENT) {
            ctx = fragment_context;
            ctx_tag = dom->tag(fragment_context);
        }
        tb.root = dom->new_element("html");
        if (tb.root == CB_NODE_NONE) {
            tb.tok.drop();
            tb.tk.drop();
            return -1;
        }
        tb.html = tb.root;
        tb.push_open(tb.root);
        tb.fragment_target = (ctx != CB_NODE_NONE) ? ctx : dom->root;
        tb.mode = tb_for_context_mode(ctx_tag);
        if (strcmp(ctx_tag, "plaintext") == 0) {
            tb.tk.force_state("plaintext", 0);
            tb.tk.state = 3;
        } else if (cb_html_is_rcdata_tag(ctx_tag)) {
            tb.tk.force_state(ctx_tag, 1);
        } else if (cb_html_is_rawtext_tag(ctx_tag)) {
            if (strcmp(ctx_tag, "noscript") == 0) {
                if (scripting) tb.tk.force_state(ctx_tag, 0);
            } else {
                tb.tk.force_state(ctx_tag, 0);
            }
        }
    } else {
        tb.mode = M_INITIAL;
        dom->parsing = 1;
    }

    guard = 0;
    while (guard++ < 20000000) {
        if (tb.tk.next(&tb.tok)) {
            if (tb.tok.type == CB_TOK_EOF) break;
            tb.process();
        } else {
            tb.tok.type = CB_TOK_EOF;
            tb.tok.clear_buffers();
            tb.process();
            break;
        }
        if (tb.failed) break;
    }

    if (fragment_mode) {
        uint32_t target = tb.fragment_target;
        uint32_t child = dom->first_child(tb.root);
        while (child != CB_NODE_NONE) {
            uint32_t next = dom->next_sibling(child);
            dom->append_child(target, child);
            child = next;
        }
    }
    dom->parsing = 0;
    if (tb.open) free(tb.open);
    if (tb.af) free(tb.af);
    tb.release();
    return tb.failed ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Public entry points (cb_html.hp)                                    */
/* ------------------------------------------------------------------ */

void cb_html_opts_init(CbHtmlOpts *opts) {
    if (!opts) return;
    opts->scripting = 0;
    opts->encoding = NULL;
    opts->base_url = NULL;
    opts->drop_doctype = 0;
    opts->max_depth = 0;
}

int cb_html_parse(CbDom *dom, const char *bytes, size_t len, const CbHtmlOpts *opts) {
    CbBuf decoded;
    const char *enc;
    int rc;
    if (!dom) return -1;
    if (!bytes) {
        bytes = "";
        len = 0;
    }
    dom->clear();
    dom->source_url = NULL;
    if (opts && opts->base_url) dom->source_url = opts->base_url;
    if (opts && opts->encoding) {
        enc = cb_html_encoding_canonical(opts->encoding);
        if (!enc) return -1;
    } else {
        enc = cb_html_sniff_encoding(bytes, len);
    }
    decoded.init();
    if (cb_html_decode(bytes, len, enc, &decoded) != 0) {
        decoded.drop();
        return -1;
    }
    rc = cb_html_tree_parse(dom, decoded.data_ptr(), decoded.length(), opts, CB_NODE_NONE, 0);
    decoded.drop();
    return rc;
}

int cb_html_parse_fragment(CbDom *dom, uint32_t context, const char *bytes, size_t len,
                           const CbHtmlOpts *opts) {
    CbBuf decoded;
    const char *enc;
    int rc;
    if (!dom) return -1;
    if (!bytes) {
        bytes = "";
        len = 0;
    }
    if (opts && opts->encoding) {
        enc = cb_html_encoding_canonical(opts->encoding);
        if (!enc) return -1;
    } else {
        enc = cb_html_sniff_encoding(bytes, len);
    }
    decoded.init();
    if (cb_html_decode(bytes, len, enc, &decoded) != 0) {
        decoded.drop();
        return -1;
    }
    rc = cb_html_tree_parse(dom, decoded.data_ptr(), decoded.length(), opts, context, 1);
    decoded.drop();
    return rc;
}
