/* fc_forms.cp — form control state and interaction (Wave 2).
 *
 * Implements the frozen fc_forms.hp contract plus the internal helpers in
 * fc_forms_internal.hp: focus/tab order, caret/selection editing with UTF-8
 * aware movement, masked password handling (rendering side), checkbox/radio
 * toggling, select option cycling and URL-encoded form submission.
 *
 * State is kept per control in an append-only table keyed by DOM node id and
 * mirrored back into the DOM (value/checked/selected attributes) so the paint
 * pipeline and the window overlay stay in sync.
 */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include "../include/fc_forms.hp"
#include "../include/fc_html.hp"
#include "fc_forms_internal.hp"

#define FC_FORM_VALUE_CAP 1024
#define FC_FORM_MAX_OPTIONS 64

typedef struct fc_form_ctl {
    uint32_t node;
    char value[FC_FORM_VALUE_CAP];
    int cursor;
    int sel_anchor;
    int checked;
    int select_index;
    int select_open;
} fc_form_ctl;

struct fc_form_state {
    fc_document *doc;
    fc_form_ctl *ctls;
    int count;
    int cap;
    uint32_t focus;
    uint32_t submit_node;
    uint32_t activate_node;
    const fc_layout *layout;
};

uint32_t fc_forms_form_of(const fc_form_state *fs, uint32_t node);

static int fc_f_tag_is(const fc_document *doc, uint32_t node, const char *tag) {
    const char *t = fc_dom_tag(doc, node);
    return t != (const char *)0 && strcmp(t, tag) == 0;
}

static const char *fc_f_input_type(const fc_document *doc, uint32_t node) {
    const char *t = fc_dom_get_attr(doc, node, "type");
    if (t == (const char *)0 || *t == '\0')
        return "text";
    return t;
}

static int fc_f_type_is(const char *t, const char *name) {
    return t != (const char *)0 && strcmp(t, name) == 0;
}

static int fc_f_is_text_type(const char *t) {
    if (t == (const char *)0)
        return 1;
    if (fc_f_type_is(t, "checkbox") || fc_f_type_is(t, "radio") ||
        fc_f_type_is(t, "submit") || fc_f_type_is(t, "button") ||
        fc_f_type_is(t, "reset") || fc_f_type_is(t, "hidden") ||
        fc_f_type_is(t, "image") || fc_f_type_is(t, "file"))
        return 0;
    return 1;
}

static int fc_f_has_attr(const fc_document *doc, uint32_t node, const char *name) {
    FCArena *fc_ref_0 = &doc->attrs;
    FCIntern *fc_ref_1 = doc->intern;
    const fc_node *n;
    const fc_attr *attrs;
    uint32_t i;
    if (doc == (const fc_document *)0 || doc->intern == (FCIntern *)0)
        return 0;
    n = fc_dom_node(doc, node);
    if (n == (const fc_node *)0 || n->attrs_off == FC_NONE_ID || n->attr_count == 0u)
        return 0;
    attrs = (const fc_attr *)fc_ref_0->ptr( n->attrs_off);
    if (attrs == (const fc_attr *)0)
        return 0;
    for (i = 0u; i < n->attr_count; i++) {
        const char *an = fc_ref_1->str( attrs[i].name_id);
        if (an != (const char *)0 && strcmp(an, name) == 0)
            return 1;
    }
    return 0;
}

static int fc_f_is_disabled(const fc_document *doc, uint32_t node) {
    return fc_f_has_attr(doc, node, "disabled");
}

static int fc_f_checked_attr(const fc_document *doc, uint32_t node) {
    return fc_f_has_attr(doc, node, "checked");
}

static void fc_f_copy(char *dst, uint32_t cap, const char *src) {
    size_t n;
    if (dst == (char *)0 || cap == 0u)
        return;
    if (src == (const char *)0)
        src = "";
    n = strlen(src);
    if (n >= cap)
        n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void fc_f_set_attr_flag(fc_document *doc, uint32_t node, const char *name, int on) {
    if (on)
        fc_dom_set_attr(doc, node, name, "");
    else
        fc_dom_remove_attr(doc, node, name);
}

/* ---- option helpers ---- */

static int fc_f_collect_options(const fc_document *doc, uint32_t node,
                                uint32_t *out, int max) {
    const fc_node *n = fc_dom_node(doc, node);
    uint32_t cur;
    int count = 0;
    if (n == (const fc_node *)0)
        return 0;
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        uint32_t next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        if (cn->kind == FC_NODE_ELEMENT) {
            if (fc_f_tag_is(doc, cur, "option")) {
                if (count < max)
                    out[count] = cur;
                count++;
            } else if (fc_f_tag_is(doc, cur, "optgroup")) {
                int sub = fc_f_collect_options(doc, cur, out + (count < max ? count : max - 1),
                                               count < max ? max - count : 0);
                count += sub;
            }
        }
        cur = next;
    }
    return count;
}

static void fc_f_text_rec(const fc_document *doc, uint32_t node,
                          char *out, uint32_t cap, uint32_t *len) {
    const fc_node *n = fc_dom_node(doc, node);
    uint32_t cur;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_TEXT) {
        uint32_t tl = 0u;
        const char *t = fc_dom_text(doc, node, &tl);
        uint32_t i;
        for (i = 0u; i < tl && *len + 1u < cap; i++)
            out[(*len)++] = t[i];
        if (out != (char *)0)
            out[*len] = '\0';
        return;
    }
    if (n->kind == FC_NODE_ELEMENT) {
        if (fc_f_tag_is(doc, node, "script") || fc_f_tag_is(doc, node, "style"))
            return;
        if (fc_f_tag_is(doc, node, "br")) {
            if (*len + 1u < cap) {
                out[*len] = '\n';
                (*len)++;
                out[*len] = '\0';
            }
            return;
        }
    }
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        uint32_t next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        fc_f_text_rec(doc, cur, out, cap, len);
        cur = next;
    }
}

static void fc_f_trim(char *s) {
    size_t n;
    size_t i;
    size_t start = 0u;
    if (s == (char *)0)
        return;
    n = strlen(s);
    while (start < n && ((unsigned char)s[start] <= 0x20u))
        start++;
    memmove(s, s + start, n - start + 1u);
    n = strlen(s);
    while (n > 0u && ((unsigned char)s[n - 1u] <= 0x20u))
        s[--n] = '\0';
    (void)i;
}

static void fc_f_option_text(const fc_document *doc, uint32_t option,
                             char *out, uint32_t cap) {
    uint32_t len = 0u;
    if (out == (char *)0 || cap == 0u)
        return;
    out[0] = '\0';
    fc_f_text_rec(doc, option, out, cap, &len);
    fc_f_trim(out);
}

static void fc_f_option_value(const fc_document *doc, uint32_t option,
                              char *out, uint32_t cap) {
    const char *v = fc_dom_get_attr(doc, option, "value");
    if (v != (const char *)0) {
        fc_f_copy(out, cap, v);
        return;
    }
    fc_f_option_text(doc, option, out, cap);
}

static int fc_f_option_count(const fc_document *doc, uint32_t select_node) {
    uint32_t ids[FC_FORM_MAX_OPTIONS];
    return fc_f_collect_options(doc, select_node, ids, FC_FORM_MAX_OPTIONS);
}

static uint32_t fc_f_option_at(const fc_document *doc, uint32_t select_node, int idx) {
    uint32_t ids[FC_FORM_MAX_OPTIONS];
    int count = fc_f_collect_options(doc, select_node, ids, FC_FORM_MAX_OPTIONS);
    if (idx < 0 || idx >= count || idx >= FC_FORM_MAX_OPTIONS)
        return FC_NONE_ID;
    return ids[idx];
}

/* ---- control table ---- */

static fc_form_ctl * CPLUS_NULLABLE fc_f_find_ctl(const fc_form_state *fs, uint32_t node) {
    int i;
    if (fs == (const fc_form_state *)0)
        return (fc_form_ctl *)0;
    for (i = 0; i < fs->count; i++) {
        if (fs->ctls[i].node == node)
            return &fs->ctls[i];
    }
    return (fc_form_ctl *)0;
}

static void fc_f_init_ctl(fc_form_state *fs, fc_form_ctl *ctl) {
    fc_document *doc = fs->doc;
    uint32_t node = ctl->node;
    memset(ctl, 0, sizeof(*ctl));
    ctl->node = node;
    ctl->sel_anchor = -1;
    if (fc_f_tag_is(doc, node, "input")) {
        const char *t = fc_f_input_type(doc, node);
        if (fc_f_type_is(t, "checkbox") || fc_f_type_is(t, "radio")) {
            ctl->checked = fc_f_checked_attr(doc, node);
        } else {
            fc_f_copy(ctl->value, (uint32_t)sizeof(ctl->value),
                      fc_dom_get_attr(doc, node, "value"));
        }
    } else if (fc_f_tag_is(doc, node, "textarea")) {
        const char *v = fc_dom_get_attr(doc, node, "value");
        if (v != (const char *)0 && v[0] != '\0') {
            fc_f_copy(ctl->value, (uint32_t)sizeof(ctl->value), v);
        } else {
            uint32_t len = 0u;
            fc_f_text_rec(doc, node, ctl->value, (uint32_t)sizeof(ctl->value), &len);
            ctl->value[len] = '\0';
        }
    } else if (fc_f_tag_is(doc, node, "select")) {
        uint32_t ids[FC_FORM_MAX_OPTIONS];
        int count = fc_f_collect_options(doc, node, ids, FC_FORM_MAX_OPTIONS);
        int i;
        ctl->select_index = 0;
        for (i = 0; i < count && i < FC_FORM_MAX_OPTIONS; i++) {
            if (fc_f_has_attr(doc, ids[i], "selected")) {
                ctl->select_index = i;
                break;
            }
        }
    }
    ctl->cursor = (int)strlen(ctl->value);
}

static fc_form_ctl * CPLUS_NULLABLE fc_f_ensure_ctl(fc_form_state *fs, uint32_t node) {
    fc_form_ctl *ctl;
    fc_form_ctl *grown;
    int ncap;
    if (fs == (fc_form_state *)0 || fs->doc == (const fc_document *)0)
        return (fc_form_ctl *)0;
    ctl = fc_f_find_ctl(fs, node);
    if (ctl != (fc_form_ctl *)0)
        return ctl;
    if (fs->count == fs->cap) {
        ncap = fs->cap > 0 ? fs->cap * 2 : 16;
        grown = (fc_form_ctl *)realloc(fs->ctls, (size_t)ncap * sizeof(fc_form_ctl));
        if (grown == (fc_form_ctl *)0)
            return (fc_form_ctl *)0;
        fs->ctls = grown;
        fs->cap = ncap;
    }
    ctl = &fs->ctls[fs->count++];
    memset(ctl, 0, sizeof(*ctl));
    ctl->node = node;
    fc_f_init_ctl(fs, ctl);
    return ctl;
}

static void fc_f_mirror(fc_form_state *fs, fc_form_ctl *ctl) {
    fc_document *doc = fs->doc;
    uint32_t node = ctl->node;
    if (doc == (fc_document *)0)
        return;
    if (fc_f_tag_is(doc, node, "input")) {
        const char *t = fc_f_input_type(doc, node);
        if (fc_f_type_is(t, "checkbox") || fc_f_type_is(t, "radio"))
            fc_f_set_attr_flag(doc, node, "checked", ctl->checked);
        else
            fc_dom_set_attr(doc, node, "value", ctl->value);
    } else if (fc_f_tag_is(doc, node, "textarea")) {
        fc_dom_set_attr(doc, node, "value", ctl->value);
    } else if (fc_f_tag_is(doc, node, "select")) {
        uint32_t ids[FC_FORM_MAX_OPTIONS];
        int count = fc_f_collect_options(doc, node, ids, FC_FORM_MAX_OPTIONS);
        int i;
        for (i = 0; i < count && i < FC_FORM_MAX_OPTIONS; i++)
            fc_f_set_attr_flag(doc, ids[i], "selected", i == ctl->select_index);
    }
}

/* ---- value helpers for controls that have not been touched ---- */

static void fc_f_dom_value(const fc_form_state *fs, uint32_t node,
                           char *out, uint32_t cap) {
    const fc_document *doc = fs->doc;
    const char *tag;
    if (out == (char *)0 || cap == 0u)
        return;
    out[0] = '\0';
    if (doc == (const fc_document *)0)
        return;
    tag = fc_dom_tag(doc, node);
    if (tag == (const char *)0)
        return;
    if (strcmp(tag, "input") == 0) {
        const char *t = fc_f_input_type(doc, node);
        if (fc_f_type_is(t, "checkbox") || fc_f_type_is(t, "radio")) {
            if (fc_f_checked_attr(doc, node)) {
                const char *v = fc_dom_get_attr(doc, node, "value");
                fc_f_copy(out, cap, (v != (const char *)0 && v[0] != '\0') ? v : "on");
            }
        } else {
            fc_f_copy(out, cap, fc_dom_get_attr(doc, node, "value"));
        }
    } else if (strcmp(tag, "textarea") == 0) {
        const char *v = fc_dom_get_attr(doc, node, "value");
        if (v != (const char *)0 && v[0] != '\0') {
            fc_f_copy(out, cap, v);
        } else {
            uint32_t len = 0u;
            fc_f_text_rec(doc, node, out, cap, &len);
            out[len] = '\0';
        }
    } else if (strcmp(tag, "select") == 0) {
        uint32_t ids[FC_FORM_MAX_OPTIONS];
        int count = fc_f_collect_options(doc, node, ids, FC_FORM_MAX_OPTIONS);
        int idx = 0;
        int i;
        for (i = 0; i < count && i < FC_FORM_MAX_OPTIONS; i++) {
            if (fc_f_has_attr(doc, ids[i], "selected")) {
                idx = i;
                break;
            }
        }
        if (count > 0 && idx < count && idx < FC_FORM_MAX_OPTIONS)
            fc_f_option_value(doc, ids[idx], out, cap);
    }
}

int fc_forms_value(const fc_form_state *fs, uint32_t node, char *out, uint32_t cap) {
    const fc_form_ctl *ctl;
    if (fs == (const fc_form_state *)0 || out == (char *)0 || cap == 0u)
        return -1;
    if (node == FC_NONE_ID) {
        out[0] = '\0';
        return 0;
    }
    ctl = fc_f_find_ctl(fs, node);
    if (ctl != (const fc_form_ctl *)0) {
        fc_f_copy(out, cap, ctl->value);
    } else if (fc_f_tag_is(fs->doc, node, "select")) {
        if (fs->doc != (const fc_document *)0 && node != FC_NONE_ID) {
            const fc_node *n = fc_dom_node(fs->doc, node);
            if (n != (const fc_node *)0 && n->kind == FC_NODE_ELEMENT) {
                fc_f_dom_value(fs, node, out, cap);
            } else {
                out[0] = '\0';
            }
        } else {
            out[0] = '\0';
        }
    } else {
        fc_f_dom_value(fs, node, out, cap);
    }
    return (int)strlen(out);
}

int fc_forms_node_kind(const fc_form_state *fs, uint32_t node) {
    const fc_document *doc;
    const char *tag;
    if (fs == (const fc_form_state *)0 || fs->doc == (const fc_document *)0 ||
        node == FC_NONE_ID)
        return FC_FORM_KIND_OTHER;
    doc = fs->doc;
    tag = fc_dom_tag(doc, node);
    if (tag == (const char *)0)
        return FC_FORM_KIND_OTHER;
    if (strcmp(tag, "input") == 0) {
        const char *t = fc_f_input_type(doc, node);
        if (fc_f_type_is(t, "checkbox"))
            return FC_FORM_KIND_CHECKBOX;
        if (fc_f_type_is(t, "radio"))
            return FC_FORM_KIND_RADIO;
        if (fc_f_type_is(t, "submit"))
            return FC_FORM_KIND_SUBMIT;
        if (fc_f_type_is(t, "button") || fc_f_type_is(t, "reset"))
            return FC_FORM_KIND_BUTTON;
        if (fc_f_is_text_type(t))
            return FC_FORM_KIND_TEXT;
        return FC_FORM_KIND_OTHER;
    }
    if (strcmp(tag, "textarea") == 0)
        return FC_FORM_KIND_TEXTAREA;
    if (strcmp(tag, "select") == 0)
        return FC_FORM_KIND_SELECT;
    if (strcmp(tag, "button") == 0) {
        const char *t = fc_dom_get_attr(doc, node, "type");
        if (t == (const char *)0 || strcmp(t, "submit") == 0)
            return FC_FORM_KIND_SUBMIT;
        return FC_FORM_KIND_BUTTON;
    }
    return FC_FORM_KIND_OTHER;
}

/* ---- focus ---- */

int fc_forms_is_focusable(const fc_document *doc, fc_node_id node) {
    const char *tag;
    const fc_node *n;
    if (doc == (const fc_document *)0 || node == FC_NONE_ID)
        return 0;
    n = fc_dom_node(doc, node);
    if (n == (const fc_node *)0 || n->kind != FC_NODE_ELEMENT)
        return 0;
    if (fc_f_is_disabled(doc, node))
        return 0;
    tag = fc_dom_tag(doc, node);
    if (tag == (const char *)0)
        return 0;
    if (strcmp(tag, "input") == 0) {
        const char *t = fc_f_input_type(doc, node);
        if (strcmp(t, "hidden") == 0 || strcmp(t, "file") == 0 ||
            strcmp(t, "image") == 0)
            return 0;
        return 1;
    }
    if (strcmp(tag, "textarea") == 0 || strcmp(tag, "select") == 0 ||
        strcmp(tag, "button") == 0)
        return 1;
    if (strcmp(tag, "a") == 0) {
        const char *href = fc_dom_get_attr(doc, node, "href");
        return href != (const char *)0 && href[0] != '\0';
    }
    return 0;
}

uint32_t fc_forms_focus_node(fc_form_state *fs, uint32_t node) {
    fc_form_ctl *ctl;
    fc_form_ctl *old;
    if (fs == (fc_form_state *)0 || fs->doc == (const fc_document *)0)
        return FC_NONE_ID;
    if (!fc_forms_is_focusable(fs->doc, node))
        return FC_NONE_ID;
    if (fs->focus != FC_NONE_ID && fs->focus != node) {
        old = fc_f_find_ctl(fs, fs->focus);
        if (old != (fc_form_ctl *)0)
            old->select_open = 0;
    }
    ctl = fc_f_ensure_ctl(fs, node);
    if (ctl == (fc_form_ctl *)0)
        return FC_NONE_ID;
    ctl->select_open = 0;
    ctl->sel_anchor = -1;
    ctl->cursor = (int)strlen(ctl->value);
    if (ctl->cursor > (int)strlen(ctl->value))
        ctl->cursor = (int)strlen(ctl->value);
    fs->focus = node;
    return node;
}

void fc_forms_blur(fc_form_state *fs) {
    fc_form_ctl *ctl;
    if (fs == (fc_form_state *)0)
        return;
    ctl = fc_f_find_ctl(fs, fs->focus);
    if (ctl != (fc_form_ctl *)0)
        ctl->select_open = 0;
    fs->focus = FC_NONE_ID;
}

uint32_t fc_forms_focus_next(fc_form_state *fs, int backwards) {
    const fc_document *doc;
    uint32_t count;
    uint32_t i;
    int total = 0;
    int pos = -1;
    int target;
    if (fs == (fc_form_state *)0 || fs->doc == (const fc_document *)0)
        return FC_NONE_ID;
    doc = fs->doc;
    count = fc_dom_count(doc);
    for (i = 0u; i < count; i++) {
        if (fc_forms_is_focusable(doc, i)) {
            if (i == fs->focus)
                pos = total;
            total++;
        }
    }
    if (total == 0)
        return FC_NONE_ID;
    if (pos < 0)
        target = backwards != 0 ? total - 1 : 0;
    else
        target = (pos + (backwards != 0 ? -1 : 1) + total) % total;
    total = 0;
    for (i = 0u; i < count; i++) {
        if (fc_forms_is_focusable(doc, i)) {
            if (total == target)
                return fc_forms_focus_node(fs, i);
            total++;
        }
    }
    return FC_NONE_ID;
}

uint32_t fc_forms_focused(const fc_form_state *fs) {
    if (fs == (const fc_form_state *)0)
        return FC_NONE_ID;
    return fs->focus;
}

int fc_forms_cursor(const fc_form_state *fs) {
    const fc_form_ctl *ctl;
    if (fs == (const fc_form_state *)0)
        return 0;
    ctl = fc_f_find_ctl(fs, fs->focus);
    if (ctl == (const fc_form_ctl *)0)
        return 0;
    return ctl->cursor;
}

int fc_forms_selection(const fc_form_state *fs, int *start, int *end) {
    const fc_form_ctl *ctl;
    int a;
    int b;
    int s;
    int e;
    if (start != (int *)0)
        *start = 0;
    if (end != (int *)0)
        *end = 0;
    if (fs == (const fc_form_state *)0)
        return 0;
    ctl = fc_f_find_ctl(fs, fs->focus);
    if (ctl == (const fc_form_ctl *)0 || ctl->sel_anchor < 0)
        return 0;
    a = ctl->sel_anchor;
    b = ctl->cursor;
    s = a < b ? a : b;
    e = a < b ? b : a;
    if (s == e)
        return 0;
    if (start != (int *)0)
        *start = s;
    if (end != (int *)0)
        *end = e;
    return 1;
}

int fc_forms_checked(const fc_form_state *fs, uint32_t node) {
    const fc_form_ctl *ctl;
    if (fs == (const fc_form_state *)0 || fs->doc == (const fc_document *)0)
        return 0;
    ctl = fc_f_find_ctl(fs, node);
    if (ctl != (const fc_form_ctl *)0)
        return ctl->checked;
    return fc_f_checked_attr(fs->doc, node);
}

int fc_forms_select_info(const fc_form_state *fs, uint32_t node, int *index,
                         int *count, int *open) {
    const fc_form_ctl *ctl;
    int n = 0;
    int idx = 0;
    int is_open = 0;
    uint32_t ids[FC_FORM_MAX_OPTIONS];
    if (fs == (fc_form_state *)0 || fs->doc == (const fc_document *)0)
        return 0;
    n = fc_f_collect_options(fs->doc, node, ids, FC_FORM_MAX_OPTIONS);
    if (n > FC_FORM_MAX_OPTIONS)
        n = FC_FORM_MAX_OPTIONS;
    ctl = fc_f_find_ctl(fs, node);
    if (ctl != (const fc_form_ctl *)0) {
        idx = ctl->select_index;
        is_open = ctl->select_open;
    } else {
        int i;
        for (i = 0; i < n; i++) {
            if (fc_f_has_attr(fs->doc, ids[i], "selected")) {
                idx = i;
                break;
            }
        }
    }
    if (idx < 0)
        idx = 0;
    if (n > 0 && idx >= n)
        idx = n - 1;
    if (index != (int *)0)
        *index = idx;
    if (count != (int *)0)
        *count = n;
    if (open != (int *)0)
        *open = is_open;
    return n;
}

int fc_forms_option_text(const fc_form_state *fs, uint32_t node, int idx,
                         char *out, uint32_t cap) {
    uint32_t opt;
    if (fs == (fc_form_state *)0 || out == (char *)0 || cap == 0u)
        return -1;
    opt = fc_f_option_at(fs->doc, node, idx);
    if (opt == FC_NONE_ID) {
        out[0] = '\0';
        return -1;
    }
    fc_f_option_text(fs->doc, opt, out, cap);
    return 0;
}

int fc_forms_option_value(const fc_form_state *fs, uint32_t node, int idx,
                          char *out, uint32_t cap) {
    uint32_t opt;
    if (fs == (fc_form_state *)0 || out == (char *)0 || cap == 0u)
        return -1;
    opt = fc_f_option_at(fs->doc, node, idx);
    if (opt == FC_NONE_ID) {
        out[0] = '\0';
        return -1;
    }
    fc_f_option_value(fs->doc, opt, out, cap);
    return 0;
}

int fc_forms_select_choose(fc_form_state *fs, uint32_t node, int idx) {
    fc_form_ctl *ctl;
    int n;
    if (fs == (fc_form_state *)0 || !fc_f_tag_is(fs->doc, node, "select"))
        return 0;
    n = fc_f_option_count(fs->doc, node);
    if (n <= 0)
        return 0;
    if (idx < 0)
        idx = 0;
    if (idx >= n)
        idx = n - 1;
    ctl = fc_f_ensure_ctl(fs, node);
    if (ctl == (fc_form_ctl *)0)
        return 0;
    ctl->select_index = idx;
    ctl->select_open = 0;
    fc_f_mirror(fs, ctl);
    return 1;
}

/* ---- editing ---- */

static int fc_f_prev_char(const char *s, int pos) {
    int i = pos;
    if (i <= 0)
        return 0;
    i--;
    while (i > 0 && ((unsigned char)s[i] & 0xC0u) == 0x80u)
        i--;
    return i;
}

static int fc_f_next_char(const char *s, int pos) {
    int i = pos;
    int l = (int)strlen(s);
    if (i >= l)
        return l;
    i++;
    while (i < l && ((unsigned char)s[i] & 0xC0u) == 0x80u)
        i++;
    return i;
}

static void fc_f_sel_bounds(const fc_form_ctl *ctl, int *start, int *end) {
    int a = ctl->sel_anchor;
    int b = ctl->cursor;
    if (a < 0 || a == b) {
        *start = ctl->cursor;
        *end = ctl->cursor;
        return;
    }
    if (a < b) {
        *start = a;
        *end = b;
    } else {
        *start = b;
        *end = a;
    }
}

static void fc_f_delete_sel(fc_form_ctl *ctl) {
    int s = 0;
    int e = 0;
    size_t l;
    fc_f_sel_bounds(ctl, &s, &e);
    if (s >= e)
        return;
    l = strlen(ctl->value);
    if (e > (int)l)
        e = (int)l;
    if (s < 0)
        s = 0;
    memmove(ctl->value + s, ctl->value + e, l - (size_t)e + 1u);
    ctl->cursor = s;
    ctl->sel_anchor = -1;
}

static void fc_f_insert(fc_form_state *fs, fc_form_ctl *ctl, const char *text) {
    size_t tl;
    size_t l;
    if (text == (const char *)0 || *text == '\0')
        return;
    if (ctl->sel_anchor >= 0)
        fc_f_delete_sel(ctl);
    l = strlen(ctl->value);
    tl = strlen(text);
    if (ctl->cursor < 0)
        ctl->cursor = 0;
    if ((size_t)ctl->cursor > l)
        ctl->cursor = (int)l;
    if (l + tl + 1u > sizeof(ctl->value))
        tl = sizeof(ctl->value) - 1u - l;
    if (tl == 0u)
        return;
    memmove(ctl->value + ctl->cursor + (int)tl, ctl->value + ctl->cursor,
            l - (size_t)ctl->cursor + 1u);
    memcpy(ctl->value + ctl->cursor, text, tl);
    ctl->cursor += (int)tl;
    ctl->sel_anchor = -1;
    fc_f_mirror(fs, ctl);
}

static void fc_f_backspace(fc_form_state *fs, fc_form_ctl *ctl) {
    int l;
    int start;
    if (ctl->sel_anchor >= 0) {
        fc_f_delete_sel(ctl);
        fc_f_mirror(fs, ctl);
        return;
    }
    l = (int)strlen(ctl->value);
    if (ctl->cursor <= 0) {
        ctl->cursor = 0;
        return;
    }
    if (ctl->cursor > l)
        ctl->cursor = l;
    start = fc_f_prev_char(ctl->value, ctl->cursor);
    memmove(ctl->value + start, ctl->value + ctl->cursor,
            (size_t)(l - ctl->cursor) + 1u);
    ctl->cursor = start;
    fc_f_mirror(fs, ctl);
}

static void fc_f_delete_fwd(fc_form_state *fs, fc_form_ctl *ctl) {
    int l;
    int end;
    if (ctl->sel_anchor >= 0) {
        fc_f_delete_sel(ctl);
        fc_f_mirror(fs, ctl);
        return;
    }
    l = (int)strlen(ctl->value);
    if (ctl->cursor < 0)
        ctl->cursor = 0;
    if (ctl->cursor >= l)
        return;
    end = fc_f_next_char(ctl->value, ctl->cursor);
    memmove(ctl->value + ctl->cursor, ctl->value + end,
            (size_t)(l - end) + 1u);
    fc_f_mirror(fs, ctl);
}

static void fc_f_move(fc_form_ctl *ctl, int new_cursor, int shift) {
    int l = (int)strlen(ctl->value);
    if (new_cursor < 0)
        new_cursor = 0;
    if (new_cursor > l)
        new_cursor = l;
    if (shift != 0) {
        if (ctl->sel_anchor < 0)
            ctl->sel_anchor = ctl->cursor;
        ctl->cursor = new_cursor;
        if (ctl->sel_anchor == ctl->cursor)
            ctl->sel_anchor = -1;
    } else {
        ctl->sel_anchor = -1;
        ctl->cursor = new_cursor;
    }
}

static void fc_f_toggle_check(fc_form_state *fs, fc_form_ctl *ctl) {
    ctl->checked = ctl->checked != 0 ? 0 : 1;
    fc_f_mirror(fs, ctl);
}

static void fc_f_radio_group_uncheck(fc_form_state *fs, uint32_t target) {
    fc_document *doc = fs->doc;
    const char *name = fc_dom_get_attr(doc, target, "name");
    uint32_t count = fc_dom_count(doc);
    uint32_t i;
    uint32_t form_target = fc_forms_form_of(fs, target);
    if (name == (const char *)0 || *name == '\0')
        return;
    for (i = 0u; i < count; i++) {
        const char *t;
        const char *nm;
        fc_form_ctl *other;
        if (i == target || !fc_f_tag_is(doc, i, "input"))
            continue;
        t = fc_f_input_type(doc, i);
        if (strcmp(t, "radio") != 0)
            continue;
        nm = fc_dom_get_attr(doc, i, "name");
        if (nm == (const char *)0 || strcmp(nm, name) != 0)
            continue;
        if (fc_forms_form_of(fs, i) != form_target)
            continue;
        fc_f_set_attr_flag(doc, i, "checked", 0);
        other = fc_f_find_ctl(fs, i);
        if (other != (fc_form_ctl *)0)
            other->checked = 0;
    }
}

static int fc_f_select_key(fc_form_state *fs, fc_form_ctl *ctl, int key,
                           const char *text) {
    int count = fc_f_option_count(fs->doc, ctl->node);
    int idx;
    if (count <= 0)
        return 1;
    idx = ctl->select_index;
    if (idx < 0)
        idx = 0;
    if (idx >= count)
        idx = count - 1;
    if (key == FC_FKEY_UP) {
        idx = idx > 0 ? idx - 1 : 0;
        ctl->select_index = idx;
        fc_f_mirror(fs, ctl);
        return 1;
    }
    if (key == FC_FKEY_DOWN) {
        idx = idx + 1 < count ? idx + 1 : count - 1;
        ctl->select_index = idx;
        fc_f_mirror(fs, ctl);
        return 1;
    }
    if (key == FC_FKEY_HOME) {
        ctl->select_index = 0;
        fc_f_mirror(fs, ctl);
        return 1;
    }
    if (key == FC_FKEY_END) {
        ctl->select_index = count - 1;
        fc_f_mirror(fs, ctl);
        return 1;
    }
    if (key == FC_FKEY_ENTER || key == ' ') {
        ctl->select_open = ctl->select_open != 0 ? 0 : 1;
        return 1;
    }
    if (key == FC_FKEY_ESCAPE) {
        ctl->select_open = 0;
        return 1;
    }
    if (key >= 32 && key < 127) {
        char want = (char)key;
        int i;
        if (want >= 'A' && want <= 'Z')
            want = (char)(want - 'A' + 'a');
        for (i = 0; i < count; i++) {
            char buf[256];
            int j = (idx + 1 + i) % count;
            uint32_t opt = fc_f_option_at(fs->doc, ctl->node, j);
            if (opt == FC_NONE_ID)
                continue;
            fc_f_option_text(fs->doc, opt, buf, (uint32_t)sizeof(buf));
            if (buf[0] == want || buf[0] == (char)(want - 'a' + 'A')) {
                ctl->select_index = j;
                fc_f_mirror(fs, ctl);
                return 1;
            }
        }
        return 1;
    }
    (void)text;
    return 1;
}

int fc_forms_key_ex(fc_form_state *fs, int key, const char * CPLUS_NULLABLE text, int mods) {
    uint32_t focus;
    fc_form_ctl *ctl;
    int kind;
    int shift;
    if (fs == (fc_form_state *)0 || fs->doc == (fc_document *)0)
        return 0;
    if (key == FC_FKEY_TAB) {
        fc_forms_focus_next(fs, (mods & FC_FMOD_SHIFT) != 0);
        return 1;
    }
    focus = fs->focus;
    if (focus == FC_NONE_ID)
        return 0;
    kind = fc_forms_node_kind(fs, focus);
    if (kind == FC_FORM_KIND_OTHER) {
        if (key == FC_FKEY_ESCAPE) {
            fc_forms_blur(fs);
            return 1;
        }
        return 0;
    }
    ctl = fc_f_ensure_ctl(fs, focus);
    if (ctl == (fc_form_ctl *)0)
        return 0;
    if (kind == FC_FORM_KIND_SELECT) {
        if (key == FC_FKEY_TAB)
            return 1;
        return fc_f_select_key(fs, ctl, key, text);
    }
    if (kind == FC_FORM_KIND_CHECKBOX || kind == FC_FORM_KIND_RADIO) {
        if (key == ' ' || key == FC_FKEY_ENTER) {
            if (kind == FC_FORM_KIND_RADIO) {
                fc_f_radio_group_uncheck(fs, focus);
                ctl->checked = 1;
                fc_f_mirror(fs, ctl);
            } else {
                fc_f_toggle_check(fs, ctl);
            }
            if (key == FC_FKEY_ENTER && fc_forms_form_of(fs, focus) != FC_NONE_ID)
                fs->submit_node = focus;
            return 1;
        }
        if (key == FC_FKEY_ESCAPE) {
            fc_forms_blur(fs);
            return 1;
        }
        return 0;
    }
    if (kind == FC_FORM_KIND_SUBMIT || kind == FC_FORM_KIND_BUTTON) {
        if (key == FC_FKEY_ENTER || key == ' ') {
            fs->activate_node = focus;
            if (kind == FC_FORM_KIND_SUBMIT)
                fs->submit_node = focus;
            return 1;
        }
        if (key == FC_FKEY_ESCAPE) {
            fc_forms_blur(fs);
            return 1;
        }
        return 0;
    }
    shift = (mods & FC_FMOD_SHIFT) != 0;
    if ((mods & (FC_FMOD_CTRL | FC_FMOD_ALT)) != 0) {
        if ((key == 'a' || key == 'A') && (mods & FC_FMOD_CTRL) != 0) {
            ctl->sel_anchor = 0;
            ctl->cursor = (int)strlen(ctl->value);
            return 1;
        }
        if (key == FC_FKEY_LEFT || key == FC_FKEY_RIGHT || key == FC_FKEY_HOME ||
            key == FC_FKEY_END || key == FC_FKEY_BACKSPACE || key == FC_FKEY_DELETE)
            return 0;
        if (key >= 32 && text == (const char *)0)
            return 0;
    }
    if (key == FC_FKEY_ESCAPE) {
        fc_forms_blur(fs);
        return 1;
    }
    if (key == FC_FKEY_BACKSPACE) {
        fc_f_backspace(fs, ctl);
        return 1;
    }
    if (key == FC_FKEY_DELETE) {
        fc_f_delete_fwd(fs, ctl);
        return 1;
    }
    if (key == FC_FKEY_LEFT) {
        fc_f_move(ctl, fc_f_prev_char(ctl->value, ctl->cursor), shift);
        return 1;
    }
    if (key == FC_FKEY_RIGHT) {
        fc_f_move(ctl, fc_f_next_char(ctl->value, ctl->cursor), shift);
        return 1;
    }
    if (key == FC_FKEY_HOME) {
        fc_f_move(ctl, 0, shift);
        return 1;
    }
    if (key == FC_FKEY_END) {
        fc_f_move(ctl, (int)strlen(ctl->value), shift);
        return 1;
    }
    if (key == FC_FKEY_ENTER) {
        if (kind == FC_FORM_KIND_TEXTAREA) {
            fc_f_insert(fs, ctl, "\n");
            return 1;
        }
        if (fc_forms_form_of(fs, focus) != FC_NONE_ID)
            fs->submit_node = focus;
        return 1;
    }
    if (text != (const char *)0 && text[0] != '\0') {
        fc_f_insert(fs, ctl, text);
        return 1;
    }
    if (key >= 32 && key < 127) {
        char one[2];
        one[0] = (char)key;
        one[1] = '\0';
        fc_f_insert(fs, ctl, one);
        return 1;
    }
    if (key == FC_FKEY_UP || key == FC_FKEY_DOWN)
        return 0;
    return 0;
}

int fc_forms_key(fc_form_state *fs, int key, const char *text) {
    return fc_forms_key_ex(fs, key, text, 0);
}

/* ---- click ---- */

int fc_forms_click(fc_form_state *fs, fc_node_id node) {
    fc_document *doc;
    const char *tag;
    if (fs == (fc_form_state *)0 || fs->doc == (fc_document *)0 ||
        node == FC_NONE_ID)
        return 0;
    doc = fs->doc;
    if (node >= fc_dom_count(doc))
        return 0;
    if (fc_f_is_disabled(doc, node))
        return 0;
    {
        const fc_node *n = fc_dom_node(doc, node);
        if (n == (const fc_node *)0 || n->kind != FC_NODE_ELEMENT)
            return 0;
    }
    tag = fc_dom_tag(doc, node);
    if (tag == (const char *)0)
        return 0;
    if (strcmp(tag, "input") == 0) {
        const char *t = fc_f_input_type(doc, node);
        fc_form_ctl *ctl;
        if (strcmp(t, "hidden") == 0)
            return 0;
        if (strcmp(t, "checkbox") == 0) {
            ctl = fc_f_ensure_ctl(fs, node);
            if (ctl == (fc_form_ctl *)0)
                return 0;
            fc_forms_focus_node(fs, node);
            fc_f_toggle_check(fs, ctl);
            return 1;
        }
        if (strcmp(t, "radio") == 0) {
            ctl = fc_f_ensure_ctl(fs, node);
            if (ctl == (fc_form_ctl *)0)
                return 0;
            fc_forms_focus_node(fs, node);
            fc_f_radio_group_uncheck(fs, node);
            ctl->checked = 1;
            fc_f_mirror(fs, ctl);
            return 1;
        }
        if (strcmp(t, "submit") == 0) {
            fc_forms_focus_node(fs, node);
            fs->submit_node = node;
            fs->activate_node = node;
            return 1;
        }
        if (strcmp(t, "button") == 0) {
            fc_forms_focus_node(fs, node);
            fs->activate_node = node;
            return 1;
        }
        if (strcmp(t, "reset") == 0) {
            fc_forms_focus_node(fs, node);
            return 1;
        }
        fc_forms_focus_node(fs, node);
        return 1;
    }
    if (strcmp(tag, "textarea") == 0) {
        fc_forms_focus_node(fs, node);
        return 1;
    }
    if (strcmp(tag, "select") == 0) {
        fc_form_ctl *ctl;
        fc_forms_focus_node(fs, node);
        ctl = fc_f_ensure_ctl(fs, node);
        if (ctl != (fc_form_ctl *)0)
            ctl->select_open = 1;
        return 1;
    }
    if (strcmp(tag, "button") == 0) {
        int kind = fc_forms_node_kind(fs, node);
        fc_forms_focus_node(fs, node);
        fs->activate_node = node;
        if (kind == FC_FORM_KIND_SUBMIT)
            fs->submit_node = node;
        return 1;
    }
    return 0;
}

/* ---- submit ---- */

uint32_t fc_forms_form_of(const fc_form_state *fs, uint32_t node) {
    const fc_document *doc;
    const fc_node *n;
    uint32_t cur;
    if (fs == (fc_form_state *)0 || fs->doc == (const fc_document *)0 ||
        node == FC_NONE_ID)
        return FC_NONE_ID;
    doc = fs->doc;
    cur = node;
    while (cur != FC_NONE_ID) {
        if (fc_f_tag_is(doc, cur, "form"))
            return cur;
        n = fc_dom_node(doc, cur);
        if (n == (const fc_node *)0)
            return FC_NONE_ID;
        cur = n->parent;
    }
    return FC_NONE_ID;
}

typedef struct fc_f_out {
    char *buf;
    uint32_t cap;
    uint32_t len;
    int overflow;
} fc_f_out;

static void fc_f_out_byte(fc_f_out *o, char c) {
    if (o->len + 1u >= o->cap) {
        o->overflow = 1;
        return;
    }
    o->buf[o->len++] = c;
}

static void fc_f_out_raw(fc_f_out *o, const char *s) {
    while (*s != '\0') {
        fc_f_out_byte(o, *s);
        s++;
    }
}

static void fc_f_out_enc(fc_f_out *o, const char *s) {
    static const char *hex = "0123456789ABCDEF";
    const unsigned char *p = (const unsigned char *)s;
    if (s == (const char *)0)
        return;
    while (*p != 0u) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~') {
            fc_f_out_byte(o, (char)c);
        } else if (c == ' ') {
            fc_f_out_byte(o, '+');
        } else {
            fc_f_out_byte(o, '%');
            fc_f_out_byte(o, hex[(c >> 4) & 0x0Fu]);
            fc_f_out_byte(o, hex[c & 0x0Fu]);
        }
        p++;
    }
}

static void fc_f_out_pair(fc_f_out *o, const char *name, const char *value) {
    if (o->len > 0u)
        fc_f_out_byte(o, '&');
    fc_f_out_enc(o, name);
    fc_f_out_byte(o, '=');
    fc_f_out_enc(o, value);
}

static void fc_f_append_value(const fc_form_state *fs, uint32_t node,
                              char *out, uint32_t cap) {
    const fc_form_ctl *ctl = fc_f_find_ctl(fs, node);
    if (ctl != (const fc_form_ctl *)0) {
        if (fc_f_tag_is(fs->doc, node, "input")) {
            const char *t = fc_f_input_type(fs->doc, node);
            if (fc_f_type_is(t, "checkbox") || fc_f_type_is(t, "radio")) {
                const char *v = fc_dom_get_attr(fs->doc, node, "value");
                fc_f_copy(out, cap, (v != (const char *)0 && v[0] != '\0') ? v : "on");
            } else {
                fc_f_copy(out, cap, ctl->value);
            }
        } else {
            fc_f_copy(out, cap, ctl->value);
        }
        return;
    }
    fc_f_dom_value(fs, node, out, cap);
}

static int fc_f_control_checked(const fc_form_state *fs, uint32_t node) {
    const fc_form_ctl *ctl = fc_f_find_ctl(fs, node);
    if (ctl != (const fc_form_ctl *)0)
        return ctl->checked;
    return fc_f_checked_attr(fs->doc, node);
}

static void fc_f_submit_walk(fc_form_state *fs, uint32_t node, uint32_t trigger,
                             fc_f_out *o) {
    const fc_document *doc = fs->doc;
    const fc_node *n = fc_dom_node(doc, node);
    uint32_t cur;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_ELEMENT) {
        const char *tag = fc_dom_tag(doc, node);
        if (tag != (const char *)0 && !fc_f_is_disabled(doc, node)) {
            const char *name = fc_dom_get_attr(doc, node, "name");
            if (strcmp(tag, "input") == 0) {
                const char *t = fc_f_input_type(doc, node);
                if (name != (const char *)0 && name[0] != '\0') {
                    int skip = 0;
                    char val[FC_FORM_VALUE_CAP];
                    val[0] = '\0';
                    if (strcmp(t, "submit") == 0 || strcmp(t, "button") == 0 ||
                        strcmp(t, "reset") == 0) {
                        if (node != trigger)
                            skip = 1;
                        else
                            fc_f_copy(val, (uint32_t)sizeof(val),
                                      fc_dom_get_attr(doc, node, "value"));
                    } else if (strcmp(t, "checkbox") == 0 || strcmp(t, "radio") == 0) {
                        if (!fc_f_control_checked(fs, node))
                            skip = 1;
                        else {
                            const char *v = fc_dom_get_attr(doc, node, "value");
                            fc_f_copy(val, (uint32_t)sizeof(val),
                                      (v != (const char *)0 && v[0] != '\0') ? v : "on");
                        }
                    } else if (strcmp(t, "file") == 0 || strcmp(t, "image") == 0) {
                        skip = 1;
                    } else {
                        fc_f_append_value(fs, node, val, (uint32_t)sizeof(val));
                    }
                    if (!skip)
                        fc_f_out_pair(o, name, val);
                }
            } else if (strcmp(tag, "textarea") == 0) {
                if (name != (const char *)0 && name[0] != '\0') {
                    char val[FC_FORM_VALUE_CAP];
                    fc_f_append_value(fs, node, val, (uint32_t)sizeof(val));
                    fc_f_out_pair(o, name, val);
                }
            } else if (strcmp(tag, "select") == 0) {
                if (name != (const char *)0 && name[0] != '\0') {
                    char val[FC_FORM_VALUE_CAP];
                    const fc_form_ctl *ctl = fc_f_find_ctl(fs, node);
                    int idx = 0;
                    int count = fc_f_option_count(doc, node);
                    uint32_t ids[FC_FORM_MAX_OPTIONS];
                    val[0] = '\0';
                    if (ctl != (const fc_form_ctl *)0) {
                        idx = ctl->select_index;
                    } else {
                        int i;
                        int c2 = fc_f_collect_options(doc, node, ids, FC_FORM_MAX_OPTIONS);
                        for (i = 0; i < c2 && i < FC_FORM_MAX_OPTIONS; i++) {
                            if (fc_f_has_attr(doc, ids[i], "selected")) {
                                idx = i;
                                break;
                            }
                        }
                    }
                    if (count > 0) {
                        uint32_t opt = fc_f_option_at(doc, node, idx);
                        if (opt != FC_NONE_ID)
                            fc_f_option_value(doc, opt, val, (uint32_t)sizeof(val));
                    }
                    fc_f_out_pair(o, name, val);
                }
            } else if (strcmp(tag, "button") == 0) {
                if (node == trigger && name != (const char *)0 && name[0] != '\0') {
                    char val[FC_FORM_VALUE_CAP];
                    const char *v = fc_dom_get_attr(doc, node, "value");
                    uint32_t len = 0u;
                    val[0] = '\0';
                    if (v != (const char *)0) {
                        fc_f_copy(val, (uint32_t)sizeof(val), v);
                    } else {
                        fc_f_text_rec(doc, node, val, (uint32_t)sizeof(val), &len);
                        val[len] = '\0';
                        fc_f_trim(val);
                    }
                    fc_f_out_pair(o, name, val);
                }
            }
        }
    }
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        uint32_t next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        fc_f_submit_walk(fs, cur, trigger, o);
        cur = next;
    }
}

int fc_forms_submit(fc_form_state *fs, fc_node_id node, char *out, uint32_t cap) {
    uint32_t form;
    fc_f_out o;
    if (fs == (fc_form_state *)0 || fs->doc == (fc_document *)0 ||
        out == (char *)0 || cap == 0u)
        return -1;
    out[0] = '\0';
    form = fc_forms_form_of(fs, node);
    if (form == FC_NONE_ID)
        return -1;
    o.buf = out;
    o.cap = cap;
    o.len = 0u;
    o.overflow = 0;
    fc_f_submit_walk(fs, form, node, &o);
    if (o.overflow)
        return -1;
    out[o.len] = '\0';
    return (int)o.len;
}

uint32_t fc_forms_take_submit(fc_form_state *fs) {
    uint32_t n;
    if (fs == (fc_form_state *)0)
        return FC_NONE_ID;
    n = fs->submit_node;
    fs->submit_node = FC_NONE_ID;
    return n;
}

uint32_t fc_forms_take_activate(fc_form_state *fs) {
    uint32_t n;
    if (fs == (fc_form_state *)0)
        return FC_NONE_ID;
    n = fs->activate_node;
    fs->activate_node = FC_NONE_ID;
    return n;
}

void fc_forms_set_layout(fc_form_state *fs, const fc_layout *layout) {
    if (fs == (fc_form_state *)0)
        return;
    fs->layout = layout;
}

/* ---- lifecycle ---- */

fc_form_state *fc_forms_new(fc_document *doc) {
    fc_form_state *fs;
    if (doc == (fc_document *)0)
        return (fc_form_state *)0;
    fs = (fc_form_state *)calloc(1, sizeof(*fs));
    if (fs == (fc_form_state *)0)
        return (fc_form_state *)0;
    fs->doc = doc;
    fs->ctls = (fc_form_ctl *)0;
    fs->count = 0;
    fs->cap = 0;
    fs->focus = FC_NONE_ID;
    fs->submit_node = FC_NONE_ID;
    fs->activate_node = FC_NONE_ID;
    fs->layout = (const fc_layout *)0;
    return fs;
}

void fc_forms_drop(fc_form_state *fs) {
    if (fs == (fc_form_state *)0)
        return;
    if (fs->ctls != (fc_form_ctl *)0)
        free(fs->ctls);
    free(fs);
}

/* ---- selftest ---- */

static int fc_f_st_check(const char *name, int ok) {
    if (!ok) {
        fprintf(stderr, "fc_forms selftest FAIL: %s\n", name);
        return 1;
    }
    return 0;
}

int fc_forms_selftest(void) {
    static const char *html =
        "<!doctype html>\n<html>\n<body>\n"
        "<form id=\"f\" action=\"/go\" method=\"get\">\n"
        "<input id=\"t\" name=\"q\" value=\"ab\">\n"
        "<input id=\"p\" name=\"pw\" type=\"password\" value=\"x\">\n"
        "<input id=\"c\" name=\"c\" type=\"checkbox\" checked>\n"
        "<input id=\"r1\" name=\"r\" type=\"radio\" value=\"one\" checked>\n"
        "<input id=\"r2\" name=\"r\" type=\"radio\" value=\"two\">\n"
        "<input type=\"hidden\" name=\"h\" value=\"1\">\n"
        "<input id=\"dis\" name=\"dis\" value=\"no\" disabled>\n"
        "<input id=\"btn\" name=\"go\" type=\"submit\" value=\"yes\">\n"
        "<select id=\"sel\" name=\"s\">\n<option value=\"a\">A</option>\n"
        "<option value=\"b\">B</option>\n</select>\n"
        "<textarea id=\"ta\" name=\"ta\">hey</textarea>\n"
        "</form>\n</body>\n</html>\n";
    FCIntern intern;
    fc_document doc;
    fc_html_error err;
    fc_form_state *fs;
    uint32_t t;
    uint32_t p;
    uint32_t c;
    uint32_t r1;
    uint32_t r2;
    uint32_t s;
    uint32_t ta;
    uint32_t btn;
    uint32_t dis;
    char out[512];
    char val[256];
    int fails = 0;
    int idx = -1;
    int count = 0;
    int open = 0;

    memset(&err, 0, sizeof(err));
    if (intern.init() != 0)
        return 1;
    if (fc_dom_init(&doc, &intern) != 0) {
        intern.drop();
        return 1;
    }
    if (fc_html_parse(&doc, (const unsigned char *)html, (uint32_t)strlen(html),
                      (const char *)0, &err) != 0) {
        fc_dom_drop(&doc);
        intern.drop();
        return 1;
    }
    fs = fc_forms_new(&doc);
    if (fs == (fc_form_state *)0) {
        fc_dom_drop(&doc);
        intern.drop();
        return 1;
    }
    t = fc_dom_find_by_id(&doc, "t");
    p = fc_dom_find_by_id(&doc, "p");
    c = fc_dom_find_by_id(&doc, "c");
    r1 = fc_dom_find_by_id(&doc, "r1");
    r2 = fc_dom_find_by_id(&doc, "r2");
    s = FC_NONE_ID;
    {
        uint32_t cnt = fc_dom_count(&doc);
        uint32_t ci;
        for (ci = 0u; ci < cnt; ci++) {
            const char *tg = fc_dom_tag(&doc, ci);
            if (tg != (const char *)0 && strcmp(tg, "select") == 0) {
                s = ci;
                break;
            }
        }
    }
    ta = fc_dom_find_by_id(&doc, "ta");
    btn = fc_dom_find_by_id(&doc, "btn");
    dis = fc_dom_find_by_id(&doc, "dis");

    fails += fc_f_st_check("focusable text", fc_forms_is_focusable(&doc, t) == 1);
    fails += fc_f_st_check("focusable disabled", fc_forms_is_focusable(&doc, dis) == 0);
    fails += fc_f_st_check("focus next first", fc_forms_focus_next(fs, 0) == t);
    fails += fc_f_st_check("focus next second", fc_forms_focus_next(fs, 0) == p);
    fails += fc_f_st_check("focus next backwards", fc_forms_focus_next(fs, 1) == t);
    fails += fc_f_st_check("focus node", fc_forms_focus_node(fs, t) == t);
    fails += fc_f_st_check("focus hidden rejected",
                           fc_forms_focus_node(fs, dis) == FC_NONE_ID);

    /* typing + editing */
    fc_forms_key(fs, 0, "hi");
    fc_forms_value(fs, t, val, (uint32_t)sizeof(val));
    fails += fc_f_st_check("insert text", strcmp(val, "abhi") == 0);
    fc_forms_key(fs, FC_FKEY_HOME, "");
    fc_forms_key(fs, FC_FKEY_DELETE, "");
    fc_forms_value(fs, t, val, (uint32_t)sizeof(val));
    fails += fc_f_st_check("home delete", strcmp(val, "bhi") == 0);
    fc_forms_key_ex(fs, 'a', "", FC_FMOD_CTRL);
    fc_forms_key(fs, 0, "z");
    fc_forms_value(fs, t, val, (uint32_t)sizeof(val));
    fails += fc_f_st_check("select all replace", strcmp(val, "z") == 0);
    fails += fc_f_st_check("cursor end", fc_forms_cursor(fs) == 1);
    fc_forms_key(fs, FC_FKEY_END, "");
    fc_forms_key(fs, FC_FKEY_BACKSPACE, "");
    fc_forms_value(fs, t, val, (uint32_t)sizeof(val));
    fails += fc_f_st_check("backspace", strcmp(val, "") == 0);
    fc_forms_key(fs, 0, "a b&c");
    fc_forms_value(fs, t, val, (uint32_t)sizeof(val));
    fails += fc_f_st_check("space amp value", strcmp(val, "a b&c") == 0);

    /* shift selection */
    fc_forms_focus_node(fs, t);
    fc_forms_key(fs, FC_FKEY_LEFT, "");
    fc_forms_key_ex(fs, FC_FKEY_LEFT, "", FC_FMOD_SHIFT);
    fails += fc_f_st_check("shift selection",
                           fc_forms_selection(fs, &idx, &count) == 1 && idx == 3 && count == 4);
    fc_forms_key(fs, FC_FKEY_BACKSPACE, "");
    fc_forms_value(fs, t, val, (uint32_t)sizeof(val));
    fails += fc_f_st_check("delete selection", strcmp(val, "a bc") == 0);

    /* checkbox / radio */
    fails += fc_f_st_check("checkbox click", fc_forms_click(fs, c) == 1);
    fails += fc_f_st_check("checkbox toggled", fc_forms_checked(fs, c) == 0);
    fc_forms_click(fs, c);
    fails += fc_f_st_check("checkbox on", fc_forms_checked(fs, c) == 1);
    fc_forms_click(fs, r2);
    fails += fc_f_st_check("radio r2 checked", fc_forms_checked(fs, r2) == 1);
    fails += fc_f_st_check("radio r1 unchecked", fc_forms_checked(fs, r1) == 0);
    fails += fc_f_st_check("disabled click ignored", fc_forms_click(fs, dis) == 0);

    /* select */
    fc_forms_click(fs, s);
    fc_forms_select_info(fs, s, &idx, &count, &open);
    fails += fc_f_st_check("select options", count == 2 && idx == 0 && open == 1);
    fc_forms_key(fs, FC_FKEY_DOWN, "");
    fc_forms_select_info(fs, s, &idx, &count, &open);
    fails += fc_f_st_check("select down", idx == 1);
    fc_forms_key(fs, FC_FKEY_ENTER, "");
    fc_forms_select_info(fs, s, &idx, &count, &open);
    fails += fc_f_st_check("select closed", open == 0);

    /* textarea keeps newlines */
    fc_forms_focus_node(fs, ta);
    fc_forms_key(fs, FC_FKEY_ENTER, "");
    fc_forms_value(fs, ta, val, (uint32_t)sizeof(val));
    fails += fc_f_st_check("textarea newline", strcmp(val, "hey\n") == 0);

    /* submit query string (GET body) */
    {
        int n = fc_forms_submit(fs, t, out, (uint32_t)sizeof(out));
        fails += fc_f_st_check("submit length", n > 0);
        fails += fc_f_st_check("submit query",
            strcmp(out, "q=a+bc&pw=x&c=on&r=two&h=1&s=b&ta=hey%0A") == 0);
    }
    fc_forms_click(fs, btn);
    fails += fc_f_st_check("submit button pressed", fc_forms_take_submit(fs) == btn);
    {
        char out2[512];
        int n = fc_forms_submit(fs, btn, out2, (uint32_t)sizeof(out2));
        fails += fc_f_st_check("submit button value",
            n > 0 && strstr(out2, "go=yes") != (char *)0);
    }

    fc_forms_drop(cplus_move(fs));
    fc_dom_drop(&doc);
    intern.drop();
    return fails;
}
