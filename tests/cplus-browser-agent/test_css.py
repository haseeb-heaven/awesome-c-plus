"""Unit and integration tests for the cplus-browser-agent CSS module.

The suite compiles a small C+ probe (generated into a temp directory) that
links `src/base/cb_base.cp` and `src/css/*.cp` and exposes the public
cb_css.hp surface: media-query evaluation, selector parsing/matching, the
stylesheet parser, inline style parsing and the cascade + typed computed-style
getters. Every test is offline and uses only local fixtures.

Run:  python3 -m pytest tests/cplus-browser-agent/test_css.py -q
"""
from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
INC = SRC / "include"
FIX = SRC / "css" / "fixtures"

PROBE_SRC = r"""#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <cplus/cplus.h>
#include "@INC@/cb_base.hp"
#include "@INC@/cb_dom.hp"
#include "@INC@/cb_css.hp"

#define CAP_LINE 1024
#define CAP_TAG 64
#define CAP_ID 128
#define CAP_CLASS 512
#define CAP_TOK 256
#define CAP_LOWER 128
#define CAP_TEXT 512
#define CAP_NAME 128
#define CAP_VAL 256
#define CAP_JOINED 1024
#define CAP_STACK 64
#define CAP_NODES 1024
#define CAP_ATTRS 1024

static CbNode *g_nodes = 0;
static CbAttr *g_attrs = 0;
static CbDom g_dom;
static int g_intern_ready = 0;

static void lower_copy(const char *s, char *out, size_t cap) {
    size_t i = 0;
    while (s[i] && i + 1 < cap) {
        unsigned char c = (unsigned char)s[i];
        out[i] = (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        i++;
    }
    out[i] = 0;
}

static void dom_reset(void) {
    if (!g_nodes) {
        g_nodes = (CbNode *)calloc(CAP_NODES, sizeof(CbNode));
        g_attrs = (CbAttr *)calloc(CAP_ATTRS, sizeof(CbAttr));
    }
    memset(g_nodes, 0, CAP_NODES * sizeof(CbNode));
    memset(g_attrs, 0, CAP_ATTRS * sizeof(CbAttr));
    memset(&g_dom, 0, sizeof(CbDom));
    g_dom.nodes = g_nodes;
    g_dom.node_capacity = CAP_NODES;
    g_dom.node_count = 1;
    g_dom.attrs = g_attrs;
    g_dom.attr_capacity = CAP_ATTRS;
    g_dom.attr_count = 0;
    if (!g_intern_ready) {
        cb_intern_init(&g_dom.intern, 8192);
        g_intern_ready = 1;
    } else {
        cb_intern_clear(&g_dom.intern);
    }
    {
        uint32_t doc = g_dom.node_count++;
        g_nodes[doc].type = CB_NT_DOCUMENT;
        g_nodes[doc].attr_offset = g_dom.attr_count;
        g_dom.root = doc;
    }
}

static uint32_t d_new(uint32_t type) {
    uint32_t id = g_dom.node_count++;
    CbNode *n = &g_nodes[id];
    memset(n, 0, sizeof(CbNode));
    n->type = type;
    n->attr_offset = g_dom.attr_count;
    return id;
}

static void d_attr(uint32_t node, const char *name, const char *value, size_t vlen) {
    CbAttr *a = &g_attrs[g_dom.attr_count];
    a->name = cb_intern_get(&g_dom.intern, name);
    a->value = cb_intern_getn(&g_dom.intern, value, vlen);
    a->ns = 0;
    g_dom.attr_count++;
    g_nodes[node].attr_count++;
}

static void d_append(uint32_t parent, uint32_t child) {
    CbNode *p = &g_nodes[parent];
    CbNode *c = &g_nodes[child];
    c->parent = parent;
    c->prev = p->last_child;
    if (p->last_child != 0) g_nodes[p->last_child].next = child;
    else p->first_child = child;
    p->last_child = child;
    p->child_count++;
}

static uint32_t d_text(uint32_t parent, const char *s, size_t len) {
    uint32_t id = d_new(CB_NT_TEXT);
    g_nodes[id].text = cb_intern_getn(&g_dom.intern, s, len);
    d_append(parent, id);
    return id;
}

static int build_dom(const char *path) {
    FILE *f = fopen(path, "rb");
    char line[CAP_LINE];
    uint32_t stack[CAP_STACK];
    int stack_count = 0;
    dom_reset();
    if (!f) return -1;
    memset(stack, 0, CAP_STACK * sizeof(uint32_t));
    while (fgets(line, CAP_LINE, f)) {
        size_t n = strlen(line);
        size_t i = 0;
        int indent = 0;
        int level;
        char tag[CAP_TAG];
        char id_buf[CAP_ID];
        char class_buf[CAP_CLASS];
        char text_buf[CAP_TEXT];
        int has_id = 0;
        int has_class = 0;
        int has_text = 0;
        uint32_t node;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        while (line[i] == ' ') {
            indent++;
            i++;
        }
        if (line[i] == 0 || line[i] == '#') continue;
        level = indent / 2;
        tag[0] = 0;
        id_buf[0] = 0;
        class_buf[0] = 0;
        text_buf[0] = 0;
        {
            char tok[CAP_TOK];
            size_t t = 0;
            while (line[i] && line[i] != ' ' && line[i] != '"' && t + 1 < CAP_TOK)
                tok[t++] = line[i++];
            tok[t] = 0;
            {
                char lower[CAP_LOWER];
                size_t j = 0;
                size_t k = 0;
                lower_copy(tok, lower, CAP_LOWER);
                while (lower[j] && lower[j] != '#' && lower[j] != '.' && k + 1 < CAP_TAG)
                    tag[k++] = lower[j++];
                tag[k] = 0;
                while (j < t) {
                    if (lower[j] == '#') {
                        size_t z = 0;
                        j++;
                        while (lower[j] && lower[j] != '.' && lower[j] != '#' && z + 1 < CAP_ID)
                            id_buf[z++] = lower[j++];
                        id_buf[z] = 0;
                        has_id = 1;
                    } else if (lower[j] == '.') {
                        size_t z = strlen(class_buf);
                        if (z > 0) class_buf[z++] = ' ';
                        j++;
                        while (lower[j] && lower[j] != '.' && lower[j] != '#' && z + 1 < CAP_CLASS)
                            class_buf[z++] = lower[j++];
                        class_buf[z] = 0;
                        has_class = 1;
                    } else {
                        j++;
                    }
                }
            }
        }
        if (tag[0] == 0) strcpy(tag, "div");
        node = d_new(CB_NT_ELEMENT);
        g_nodes[node].tag = cb_intern_get(&g_dom.intern, tag);
        if (has_id) d_attr(node, "id", id_buf, strlen(id_buf));
        if (has_class) d_attr(node, "class", class_buf, strlen(class_buf));
        for (;;) {
            char tok[CAP_TOK];
            size_t t = 0;
            while (line[i] == ' ' || line[i] == '\t') i++;
            if (line[i] == 0) break;
            if (line[i] == '"') {
                size_t z = 0;
                i++;
                while (line[i] && line[i] != '"' && z + 1 < CAP_TEXT) text_buf[z++] = line[i++];
                if (line[i] == '"') i++;
                text_buf[z] = 0;
                has_text = 1;
                break;
            }
            while (line[i] && line[i] != ' ' && line[i] != '\t' && t + 1 < CAP_TOK)
                tok[t++] = line[i++];
            tok[t] = 0;
            if (t == 0) break;
            {
                char *eq = strchr(tok, '=');
                if (eq) {
                    char name[CAP_NAME];
                    char val[CAP_VAL];
                    size_t nl = (size_t)(eq - tok);
                    size_t vl = strlen(eq + 1);
                    size_t z;
                    if (nl >= CAP_NAME) nl = CAP_NAME - 1;
                    if (vl >= CAP_VAL) vl = CAP_VAL - 1;
                    for (z = 0; z < nl; z++) {
                        unsigned char c = (unsigned char)tok[z];
                        name[z] = (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
                    }
                    name[nl] = 0;
                    memcpy(val, eq + 1, vl);
                    val[vl] = 0;
                    if (vl >= 2 && val[0] == '"' && val[vl - 1] == '"') {
                        memmove(val, val + 1, vl - 2);
                        val[vl - 2] = 0;
                    }
                    d_attr(node, name, val, strlen(val));
                } else if (tok[0] == '#') {
                    d_attr(node, "id", tok + 1, strlen(tok + 1));
                } else if (tok[0] == '.') {
                    d_attr(node, "class", tok + 1, strlen(tok + 1));
                } else {
                    d_attr(node, tok, "", 0);
                }
            }
        }
        if (level == 0) d_append((uint32_t)g_dom.root, node);
        else if (level - 1 < stack_count) d_append(stack[level - 1], node);
        else d_append((uint32_t)g_dom.root, node);
        if (level < CAP_STACK) stack[level] = node;
        if (level + 1 > stack_count) stack_count = level + 1;
        if (has_text) {
            size_t z;
            size_t tl = strlen(text_buf);
            for (z = 0; z < tl; z++) {
                if (text_buf[z] == '\\' && z + 1 < tl) {
                    text_buf[z] = text_buf[z + 1];
                    memmove(text_buf + z + 1, text_buf + z + 2, tl - z - 1);
                    tl--;
                }
            }
            d_text(node, text_buf, tl);
        }
    }
    fclose(f);
    return 0;
}

static int parse_css_file(const char *path, CbStylesheet *sheet) {
    FILE *f = fopen(path, "rb");
    long sz;
    char *buf;
    int rc = -1;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    if (sz < 0) sz = 0;
    buf = (char *)malloc((size_t)sz + 1);
    if (buf) {
        fseek(f, 0, SEEK_SET);
        if (sz == 0 || fread(buf, 1, (size_t)sz, f) == (size_t)sz) {
            buf[sz] = 0;
            if (cb_css_stylesheet_init(sheet, &g_dom.intern, CB_ORIGIN_AUTHOR) == 0) {
                rc = cb_css_parse(sheet, buf, (size_t)sz);
            }
        }
        free(buf);
    }
    fclose(f);
    return rc;
}

static int run_style(const char *css_path, int w, int h, int dark, int print, int reduced) {
    CbStylesheet sheet;
    CbMediaEnv env;
    const CbStylesheet *sheets[1];
    int rc;
    memset(&sheet, 0, sizeof(CbStylesheet));
    if (parse_css_file(css_path, &sheet) != 0) return -1;
    cb_css_media_env_default(&env);
    env.width = (float)w;
    env.height = (float)h;
    env.dark = dark;
    env.print = print;
    env.reduced_motion = reduced;
    sheets[0] = &sheet;
    if (cb_style_table_init(NULL, &g_dom) != 0) {
        cb_css_stylesheet_drop(&sheet);
        return -1;
    }
    rc = cb_cascade_compute(NULL, &g_dom, sheets, 1, &env);
    cb_css_stylesheet_drop(&sheet);
    return rc;
}

static int cmd_media(int argc, char **argv) {
    CbMediaEnv env;
    char joined[CAP_JOINED];
    int i;
    size_t n = 0;
    cb_css_media_env_default(&env);
    if (argc < 8) return 2;
    env.width = (float)atof(argv[2]);
    env.height = (float)atof(argv[3]);
    env.dark = atoi(argv[4]);
    env.print = atoi(argv[5]);
    env.reduced_motion = atoi(argv[6]);
    env.dpr = (float)atof(argv[7]);
    joined[0] = 0;
    for (i = 8; i < argc; i++) {
        size_t l = strlen(argv[i]);
        if (n > 0 && n + 1 < CAP_JOINED) joined[n++] = ' ';
        if (n + l >= CAP_JOINED) l = CAP_JOINED - 1 - n;
        memcpy(joined + n, argv[i], l);
        n += l;
        joined[n] = 0;
    }
    printf("%d\n", cb_css_media_matches(joined, n, &env));
    return 0;
}

static int cmd_select(int argc, char **argv) {
    CbNodeList list;
    int count;
    uint32_t i;
    if (argc < 4) return 2;
    memset(&list, 0, sizeof(CbNodeList));
    if (build_dom(argv[2]) != 0) return 3;
    count = cb_css_select_all(&g_dom, CB_NODE_NONE, argv[3], &list);
    if (count < 0) {
        printf("INVALID\n");
    } else {
        for (i = 0; i < list.count; i++) {
            uint32_t id = list.items[i];
            const char *tag = cb_intern_str(&g_dom.intern, g_nodes[id].tag);
            printf("%u:%s\n", id, tag ? tag : "");
        }
    }
    free(list.items);
    return 0;
}

static int cmd_selinfo(int argc, char **argv) {
    CbSelector sel;
    int rc;
    if (argc < 3) return 2;
    memset(&sel, 0, sizeof(CbSelector));
    rc = cb_css_selector_parse(&sel, argv[2], strlen(argv[2]));
    printf("rc=%d offset=%u length=%u spec=%u flags=%u\n", rc, sel.offset, sel.length,
           sel.specificity, sel.flags & 3u);
    return 0;
}

static int cmd_selmatch(int argc, char **argv) {
    CbSelector sel;
    uint32_t spec = 0;
    int rc;
    if (argc < 5) return 2;
    if (build_dom(argv[2]) != 0) return 3;
    memset(&sel, 0, sizeof(CbSelector));
    rc = cb_css_selector_parse(&sel, argv[4], strlen(argv[4]));
    if (rc != 0) {
        printf("INVALID\n");
        return 0;
    }
    rc = cb_css_selector_matches(&g_dom, (uint32_t)atoi(argv[3]), &sel, &spec);
    printf("%d spec=%u\n", rc, spec);
    return 0;
}

static int cmd_parse(int argc, char **argv) {
    CbStylesheet sheet;
    uint32_t i;
    uint32_t j;
    if (argc < 3) return 2;
    dom_reset();
    memset(&sheet, 0, sizeof(CbStylesheet));
    if (parse_css_file(argv[2], &sheet) != 0) {
        printf("INVALID\n");
        return 0;
    }
    printf("rules=%u decls=%u selectors=%u errors=%d\n", sheet.rule_count, sheet.decl_count,
           sheet.selector_count, sheet.has_errors);
    for (i = 0; i < sheet.rule_count; i++) {
        CbCssRule *r = &sheet.rules[i];
        const char *mq = r->media ? cb_intern_str(sheet.intern, r->media) : "";
        printf("rule %u origin=%u order=%u selectors=%u decls=%u media=[%s]\n", i, r->origin,
               r->order, r->selector_count, r->decl_count, mq ? mq : "");
        for (j = 0; j < r->selector_count; j++) {
            CbSelector *sel = &sheet.selectors[r->selector_offset + j];
            const char *st = (const char *)sheet.arena.data + sel->offset;
            printf("  sel[%.*s] spec=%u flags=%u\n", (int)sel->length, st, sel->specificity,
                   sel->flags & 3u);
        }
        for (j = 0; j < r->decl_count; j++) {
            CbCssDecl *d = &sheet.decls[r->decl_offset + j];
            printf("  decl %s=%s%s\n", cb_intern_str(sheet.intern, d->prop),
                   cb_intern_str(sheet.intern, d->value),
                   (d->flags & CB_DECL_IMPORTANT) ? " !" : "");
        }
    }
    cb_css_stylesheet_drop(&sheet);
    return 0;
}

static int cmd_inline(int argc, char **argv) {
    CbStylesheet sheet;
    uint32_t i;
    if (argc < 3) return 2;
    dom_reset();
    memset(&sheet, 0, sizeof(CbStylesheet));
    if (cb_css_stylesheet_init(&sheet, &g_dom.intern, CB_ORIGIN_AUTHOR) != 0) return 3;
    {
        int idx = cb_css_parse_inline(&sheet, argv[2], strlen(argv[2]));
        printf("idx=%d decls=%u\n", idx, sheet.decl_count);
        for (i = 0; i < sheet.decl_count; i++) {
            printf("  %s=%s%s\n", cb_intern_str(sheet.intern, sheet.decls[i].prop),
                   cb_intern_str(sheet.intern, sheet.decls[i].value),
                   (sheet.decls[i].flags & CB_DECL_IMPORTANT) ? " !" : "");
        }
    }
    cb_css_stylesheet_drop(&sheet);
    return 0;
}

static int cmd_query(int argc, char **argv) {
    uint32_t node;
    uint32_t prop;
    const char *op;
    if (argc < 11) return 2;
    if (build_dom(argv[2]) != 0) return 3;
    if (run_style(argv[3], atoi(argv[4]), atoi(argv[5]), atoi(argv[6]), atoi(argv[7]), atoi(argv[8])) != 0) {
        printf("COMPUTE_ERROR\n");
        return 0;
    }
    node = (uint32_t)atoi(argv[9]);
    op = argv[10];
    prop = argc > 11 ? cb_intern_get(&g_dom.intern, argv[11]) : 0;
    if (strcmp(op, "keyword") == 0) {
        uint32_t k = cb_style_keyword(NULL, node, prop);
        printf("%s\n", k ? cb_intern_str(&g_dom.intern, k) : "");
    } else if (strcmp(op, "keyword_is") == 0) {
        printf("%d\n", argc > 12 ? cb_style_keyword_is(NULL, node, prop, argv[12]) : 0);
    } else if (strcmp(op, "len") == 0) {
        float pct_base = argc > 12 ? (float)atof(argv[12]) : 0.0f;
        float fallback = argc > 13 ? (float)atof(argv[13]) : 0.0f;
        printf("%.4f\n", cb_style_len(NULL, node, prop, pct_base, fallback));
    } else if (strcmp(op, "number") == 0) {
        float v = 0.0f;
        if (cb_style_number(NULL, node, prop, 0.0f, &v)) printf("%.4f\n", v);
        else printf("unset\n");
    } else if (strcmp(op, "color") == 0) {
        CbColor c;
        if (cb_style_color(NULL, node, prop, &c))
            printf("%.4f,%.4f,%.4f,%.4f\n", c.r, c.g, c.b, c.a);
        else printf("unset\n");
    } else if (strcmp(op, "raw") == 0) {
        printf("%s\n", cb_style_raw(NULL, node, prop));
    } else if (strcmp(op, "has") == 0) {
        printf("%d\n", cb_style_has(NULL, node, prop));
    } else if (strcmp(op, "display_none") == 0) {
        printf("%d\n", cb_style_display_none(NULL, node));
    } else if (strcmp(op, "visible") == 0) {
        printf("%d\n", cb_style_visible(NULL, node));
    } else {
        printf("BADOP\n");
    }
    cb_style_table_drop(NULL);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: css_probe <media|select|selinfo|selmatch|parse|inline|query> ...\n");
        return 2;
    }
    if (strcmp(argv[1], "media") == 0) return cmd_media(argc, argv);
    if (strcmp(argv[1], "select") == 0) return cmd_select(argc, argv);
    if (strcmp(argv[1], "selinfo") == 0) return cmd_selinfo(argc, argv);
    if (strcmp(argv[1], "selmatch") == 0) return cmd_selmatch(argc, argv);
    if (strcmp(argv[1], "parse") == 0) return cmd_parse(argc, argv);
    if (strcmp(argv[1], "inline") == 0) return cmd_inline(argc, argv);
    if (strcmp(argv[1], "query") == 0) return cmd_query(argc, argv);
    return 2;
}
"""


def _find_cplus():
    candidates = [
        os.environ.get("CPLUS", ""),
        str(Path.home() / ".capy/work/cplus-sdk-0.4.0/bin/c+"),
        str(Path.home() / ".capy/work/cplus-sdk/bin/c+"),
        shutil.which("c+") or "",
    ]
    for c in candidates:
        if c and Path(c).exists():
            return c
    return None


@pytest.fixture(scope="session")
def probe():
    cplus = _find_cplus()
    if not cplus:
        pytest.skip("C+ compiler not found")
    srcs = [SRC / "base" / "cb_base.cp"] + sorted((SRC / "css").glob("*.cp"))
    text = PROBE_SRC.replace("@INC@", str(INC))
    h = hashlib.sha256(text.encode())
    for f in srcs:
        h.update(f.read_bytes())
    key = h.hexdigest()[:16]
    cache = Path(tempfile.gettempdir()) / f"cplus-cb-css-probe-{key}"
    binp = cache / "css_probe"
    if not binp.exists():
        cache.mkdir(parents=True, exist_ok=True)
        probe_cp = cache / "probe.cp"
        probe_cp.write_text(text)
        cmd = [
            cplus,
            *[str(f) for f in srcs],
            str(probe_cp),
            "--default",
            "--no-werror",
            "--sanitize=none",
            "-I",
            str(INC),
            "-I",
            str(SRC),
            "-l",
            "m",
            "-o",
            str(binp),
        ]
        res = subprocess.run(cmd, capture_output=True, text=True, cwd=str(ROOT))
        if res.returncode != 0:
            pytest.fail(
                "failed to build CSS probe:\n"
                + (res.stdout or "")[-4000:]
                + "\n"
                + (res.stderr or "")[-4000:]
            )
    return binp


def run_probe(probe, *args):
    res = subprocess.run(
        [str(probe), *[str(a) for a in args]],
        capture_output=True,
        text=True,
        timeout=60,
    )
    assert res.returncode == 0, f"probe failed ({res.returncode}): {res.stderr}"
    return res.stdout.rstrip("\n")


# ----------------------------------------------------------------------
# media queries
# ----------------------------------------------------------------------

MEDIA_CASES = [
    ("", 1000, 800, 0, 0, 0, 1, "1"),
    ("screen", 1000, 800, 0, 0, 0, 1, "1"),
    ("print", 1000, 800, 0, 0, 0, 1, "0"),
    ("print", 1000, 800, 0, 1, 0, 1, "1"),
    ("not print", 1000, 800, 0, 0, 0, 1, "1"),
    ("only screen", 1000, 800, 0, 0, 0, 1, "1"),
    ("screen and (min-width: 800px)", 1000, 800, 0, 0, 0, 1, "1"),
    ("screen and (min-width: 800px)", 500, 800, 0, 0, 0, 1, "0"),
    ("screen and (max-width: 600px)", 500, 800, 0, 0, 0, 1, "1"),
    ("(min-width: 40em)", 500, 800, 0, 0, 0, 1, "0"),
    ("(min-width: 40em)", 700, 800, 0, 0, 0, 1, "1"),
    ("(width >= 700px)", 800, 600, 0, 0, 0, 1, "1"),
    ("(width >= 700px)", 600, 600, 0, 0, 0, 1, "0"),
    ("(400px <= width <= 800px)", 500, 600, 0, 0, 0, 1, "1"),
    ("(400px <= width <= 800px)", 900, 600, 0, 0, 0, 1, "0"),
    ("(prefers-color-scheme: dark)", 1000, 800, 1, 0, 0, 1, "1"),
    ("(prefers-color-scheme: dark)", 1000, 800, 0, 0, 0, 1, "0"),
    ("(prefers-color-scheme: light)", 1000, 800, 0, 0, 0, 1, "1"),
    ("(prefers-reduced-motion: reduce)", 1000, 800, 0, 0, 1, 1, "1"),
    ("(prefers-reduced-motion: reduce)", 1000, 800, 0, 0, 0, 1, "0"),
    ("(orientation: landscape)", 800, 600, 0, 0, 0, 1, "1"),
    ("(orientation: portrait)", 800, 600, 0, 0, 0, 1, "0"),
    ("(min-resolution: 2dppx)", 1000, 800, 0, 0, 0, 2, "1"),
    ("(min-resolution: 2dppx)", 1000, 800, 0, 0, 0, 1, "0"),
    ("screen, print", 1000, 800, 0, 1, 0, 1, "1"),
    ("print and (min-width: 500px)", 600, 800, 0, 1, 0, 1, "1"),
    ("print and (min-width: 500px)", 400, 800, 0, 1, 0, 1, "0"),
    ("(unknown-feature: 3)", 1000, 800, 0, 0, 0, 1, "0"),
]


@pytest.mark.parametrize("query,w,h,dark,pr,red,dpr,expected", MEDIA_CASES)
def test_media_queries(probe, query, w, h, dark, pr, red, dpr, expected):
    got = run_probe(probe, "media", w, h, dark, pr, red, dpr, query)
    assert got == expected


# ----------------------------------------------------------------------
# selectors
# ----------------------------------------------------------------------

GOLDEN_DOM = FIX / "golden.dom"

SELECT_CASES = [
    ("*", "2:html 3:body 4:h1 6:div 8:p 10:ul 11:li 13:li 15:a 17:span"),
    ("#box", "6:div"),
    (".item", "11:li 13:li"),
    ("li", "11:li 13:li"),
    ("ul > li", "11:li 13:li"),
    ("body > div", "6:div"),
    ("h1 + div", "6:div"),
    ("h1 ~ div", "6:div"),
    ("div p", "8:p"),
    ("p:is(.lead)", "8:p"),
    ("p:where(.lead)", "8:p"),
    (":where(li)", "11:li 13:li"),
    ("p:not(.lead)", ""),
    ("li:not(.first)", "11:li 13:li"),
    ("li:first-child", "11:li"),
    ("li:last-child", "13:li"),
    ("li:nth-child(2)", "13:li"),
    ("li:nth-child(2n+1)", "11:li"),
    ("li:nth-child(even)", "13:li"),
    ("li:first-of-type", "11:li"),
    ("li:last-of-type", "13:li"),
    ("li:nth-of-type(2)", "13:li"),
    ("li:only-child", ""),
    ("body:has(ul#list)", "3:body"),
    ("body:has(> ul)", "3:body"),
    ("body:has(> ul > li.item:last-child)", "3:body"),
    ("li:has(+ li)", "11:li"),
    ("a[href]", "15:a"),
    ('a[href="/docs"]', "15:a"),
    ('a[href^="/d"]', "15:a"),
    ('a[href$="cs"]', "15:a"),
    ('a[href*="/do"]', "15:a"),
    ("span[style]", "17:span"),
    ("span:empty", ""),
    ("p::before", ""),
    ("p:hover", ""),
    ("div >> p", "INVALID"),
    ("p:not(", "INVALID"),
    ("[attr=]", "INVALID"),
]


@pytest.mark.parametrize("selector,expected", SELECT_CASES)
def test_selectors(probe, selector, expected):
    got = run_probe(probe, "select", GOLDEN_DOM, selector)
    assert " ".join(got.splitlines()) == expected


SELINFO_CASES = [
    ("#box", "rc=0 offset=0 length=4 spec=1048576 flags=0"),
    (".item", "rc=0 offset=0 length=5 spec=1024 flags=0"),
    ("div p", "rc=0 offset=0 length=5 spec=2 flags=0"),
    ("div > p.x", "rc=0 offset=0 length=9 spec=1026 flags=0"),
    ("p:is(.a,#b)", "rc=0 offset=0 length=11 spec=1048577 flags=0"),
    (":where(li)", "rc=0 offset=0 length=10 spec=0 flags=0"),
    ("li:has(+ li)", "rc=0 offset=0 length=12 spec=2 flags=0"),
    ("a[href='/x']", "rc=0 offset=0 length=12 spec=1025 flags=0"),
    ("p::before", "rc=0 offset=0 length=9 spec=2 flags=1"),
    ("  .lead  ", "rc=0 offset=2 length=5 spec=1024 flags=0"),
    ("a, b", "rc=-1 offset=0 length=4 spec=0 flags=2"),
]


@pytest.mark.parametrize("selector,expected", SELINFO_CASES)
def test_selector_parse_info(probe, selector, expected):
    got = run_probe(probe, "selinfo", selector)
    assert got == expected


def test_selector_matches_selector_api(probe):
    got = run_probe(probe, "selmatch", GOLDEN_DOM, "11", ".item:first-child")
    assert got.startswith("1 spec=2048")
    got = run_probe(probe, "selmatch", GOLDEN_DOM, "13", ".item:first-child")
    assert got.startswith("0 spec=2048")
    got = run_probe(probe, "selmatch", GOLDEN_DOM, "6", "div:has(> p.lead)")
    assert got.startswith("1 spec=1026")
    got = run_probe(probe, "selmatch", GOLDEN_DOM, "6", "div >> p")
    assert got == "INVALID"


# ----------------------------------------------------------------------
# parser
# ----------------------------------------------------------------------


def test_parser_rules_and_at_rules(probe, tmp_path):
    css = tmp_path / "mini.css"
    css.write_text(
        '@import url("x.css");\n'
        "/* comment */\n"
        ".a, #b > c { color: red; margin: 1px 2px !important; bad-decl }\n"
        "@media screen and (min-width: 600px) { p { color: blue; } }\n"
        "@font-face { src: url(x); }\n"
        "@media print { @media (max-width: 300px) { .x { color: green; } } }\n"
        "broken { color: red }\n"
        "/* unterminated comment"
    )
    out = run_probe(probe, "parse", css).splitlines()
    assert out[0] == "rules=4 decls=5 selectors=5 errors=0"
    assert out[1] == "rule 0 origin=2 order=0 selectors=2 decls=2 media=[]"
    assert out[2] == "  sel[.a] spec=1024 flags=0"
    assert out[3] == "  sel[#b > c] spec=1048577 flags=0"
    assert out[4] == "  decl color=red"
    assert out[5] == "  decl margin=1px 2px !"
    assert out[6] == "rule 1 origin=2 order=1 selectors=1 decls=1 media=[screen and (min-width: 600px)]"
    assert out[7] == "  sel[p] spec=1 flags=0"
    assert out[8] == "  decl color=blue"
    assert out[9] == "rule 2 origin=2 order=2 selectors=1 decls=1 media=[(print) and ((max-width: 300px))]"
    assert out[10] == "  sel[.x] spec=1024 flags=0"
    assert out[11] == "  decl color=green"
    assert out[-2] == "  sel[broken] spec=1 flags=0"
    assert out[-1] == "  decl color=red"


def test_parser_invalid_selector_drops_rule(probe, tmp_path):
    css = tmp_path / "bad.css"
    css.write_text("p { color: red; }\ndiv >> p { color: blue; }\nspan { color: green; }\n")
    out = run_probe(probe, "parse", css).splitlines()
    assert out[0].startswith("rules=2 decls=2 selectors=2 errors=1")
    joined = "\n".join(out)
    assert "color=blue" not in joined
    assert "color=red" in joined and "color=green" in joined


def test_inline_parse(probe):
    out = run_probe(probe, "inline", "color:red; font-size: 12px !important; margin: 1px 2px")
    lines = out.splitlines()
    assert lines[0] == "idx=0 decls=3"
    assert lines[1] == "  color=red"
    assert lines[2] == "  font-size=12px !"
    assert lines[3] == "  margin=1px 2px"


# ----------------------------------------------------------------------
# computed styles, cascade and inheritance
# ----------------------------------------------------------------------


def test_golden_fixture(probe):
    queries = (FIX / "golden.queries").read_text().splitlines()
    expected = (FIX / "golden.expected").read_text().splitlines()
    got = []
    for q in queries:
        parts = q.split()
        got.append(
            run_probe(
                probe,
                "query",
                FIX / "golden.dom",
                FIX / "golden.css",
                "640",
                "500",
                "0",
                "0",
                "0",
                *parts,
            )
        )
    assert got == expected


CASCADE_DOM = """html
  body
    div#a.b.c "A"
      span#in "in"
    div#b "B"
    ul#u
      li#l1 "one"
      li#l2 "two"
    div#flex.row "F"
    div#none style=display:none "N"
    div#hid style=visibility:hidden "H"
    h2#abs "H2"
"""

CASCADE_CSS = """body { font-size: 10px; line-height: 1.5; color: green; }
#a { color: red; }
.b { color: blue; }
.c { color: purple; }
#a.b { color: orange; }
#in { font-size: 20px; }
span { color: initial; }
#b { color: inherit; margin-top: unset; }
div:has(> span) { padding-left: 7px; }
ul { list-style-type: square; }
li { display: list-item; color: inherit; }
.row {
  display: flex; flex-direction: column; flex-wrap: wrap; flex: 1 0 100px;
  gap: 8px 12px; justify-content: center; align-items: flex-end; order: 2;
}
#abs {
  position: absolute; top: 10px; left: 50%; width: calc(100% - 20px);
  border-left: 3px solid #00ff00; margin-left: auto; text-align: right;
  white-space: pre; font: italic 700 16px/24px Arial, sans-serif;
}
#b { color: red !important; color: inherit; }
@media (max-width: 500px) { #b { color: purple; } }
@media (min-width: 600px) { #abs { letter-spacing: 2px; } }
p { color: rgb(10, 20, 30); }
p.alt { color: #a0b0c0; }
"""


def _node_ids(probe, dom_path):
    out = run_probe(probe, "select", dom_path, "*")
    ids = {}
    tags = {}
    for line in out.splitlines():
        nid, tag = line.split(":", 1)
        ids.setdefault((tag, int(nid)), int(nid))
        tags[int(nid)] = tag
    return ids, tags


def test_cascade_features(probe, tmp_path):
    dom = tmp_path / "dom.txt"
    css = tmp_path / "style.css"
    dom.write_text(CASCADE_DOM)
    css.write_text(CASCADE_CSS)

    def q(node, op, prop, *extra):
        return run_probe(probe, "query", dom, css, "640", "480", "0", "0", "0", node, op, prop, *extra)

    # ids: 1 doc, 2 html, 3 body, 4 #a, 6 span, 8 #b, 10 ul, 11 li#l1, 13 li#l2,
    #      15 #flex, 17 #none, 19 #hid, 21 #abs (text nodes interleaved)
    assert q(4, "color", "color") == "1.0000,0.6471,0.0000,1.0000"  # #a.b beats .c / #a
    assert q(4, "len", "line-height", 0, 0) == "15.0000"
    assert q(4, "number", "line-height", 0) == "1.5000"
    assert q(6, "len", "font-size", 0, 0) == "20.0000"
    assert q(6, "len", "line-height", 0, 0) == "30.0000"  # unitless inherited and re-based
    assert q(6, "color", "color") == "0.0000,0.0000,0.0000,1.0000"  # initial
    assert q(8, "color", "color") == "1.0000,0.0000,0.0000,1.0000"  # !important red beats inherit
    assert q(8, "len", "margin-top", 0, 0) == "0.0000"  # unset on non-inherited
    assert q(4, "len", "padding-left", 0, 0) == "7.0000"  # :has in cascade
    assert q(10, "keyword", "list-style-type") == "square"
    assert q(11, "keyword", "display") == "list-item"
    assert q(11, "color", "color") == "0.0000,0.5020,0.0000,1.0000"  # inherit from ul/body
    assert q(15, "keyword", "display") == "flex"
    assert q(15, "number", "order", 0) == "2.0000"
    assert q(15, "keyword", "flex-direction") == "column"
    assert q(15, "keyword", "flex-wrap") == "wrap"
    assert q(15, "number", "flex-grow", 0) == "1.0000"
    assert q(15, "number", "flex-shrink", 0) == "0.0000"
    assert q(15, "len", "flex-basis", 0, 0) == "100.0000"
    assert q(15, "len", "row-gap", 0, 0) == "8.0000"
    assert q(15, "len", "column-gap", 0, 0) == "12.0000"
    assert q(15, "keyword", "justify-content") == "center"
    assert q(15, "keyword", "align-items") == "flex-end"
    assert q(17, "display_none", "display") == "1"
    assert q(17, "visible", "visibility") == "0"
    assert q(19, "visible", "visibility") == "0"
    assert q(21, "keyword", "position") == "absolute"
    assert q(21, "len", "top", 0, 0) == "10.0000"
    assert q(21, "len", "left", 100, -1) == "50.0000"
    assert q(21, "len", "width", 300, -1) == "280.0000"
    assert q(21, "len", "border-left-width", 0, 0) == "3.0000"
    assert q(21, "color", "border-left-color") == "0.0000,1.0000,0.0000,1.0000"
    assert q(21, "keyword", "text-align") == "right"
    assert q(21, "keyword", "white-space") == "pre"
    assert q(21, "raw", "font-family") == "Arial, sans-serif"
    assert q(21, "keyword", "font-style") == "italic"
    assert q(21, "number", "font-weight", 0) == "700.0000"
    assert q(21, "len", "font-size", 0, 0) == "16.0000"
    assert q(21, "number", "line-height", 0) == "24.0000"
    assert q(21, "len", "line-height", 0, 0) == "24.0000"
    assert q(21, "len", "letter-spacing", 0, 0) == "2.0000"
    assert q(21, "len", "margin-left", 100, -1) == "-1.0000"  # auto -> fallback


def test_media_queries_in_cascade(probe, tmp_path):
    dom = tmp_path / "dom.txt"
    css = tmp_path / "style.css"
    dom.write_text("html\n  body\n    div#x.box style=color:teal \"X\"\n")
    css.write_text(
        ".box { color: red; }\n"
        "@media (max-width: 500px) { .box { color: purple; } }\n"
        "@media (prefers-color-scheme: dark) { .box { background: black; } }\n"
        "#x { color: blue; }\n"
    )

    def q(w, dark, op, prop):
        return run_probe(
            probe, "query", dom, css, w, "480", dark, "0", "0", "4", op, prop
        )

    # inline style (teal) wins over all author rules including media-query ones
    assert q("640", "0", "color", "color") == "0.0000,0.5020,0.5020,1.0000"
    assert q("400", "0", "color", "color") == "0.0000,0.5020,0.5020,1.0000"
    # prefers-color-scheme:dark matches only when dark=1
    assert q("640", "1", "color", "background-color") == "0.0000,0.0000,0.0000,1.0000"
    assert q("640", "0", "color", "background-color") == "0.0000,0.0000,0.0000,0.0000"


def test_inline_and_important_precedence(probe, tmp_path):
    dom = tmp_path / "dom.txt"
    css = tmp_path / "style.css"
    dom.write_text(
        "html\n"
        "  body\n"
        "    div#i style=color:teal \"I\"\n"
        "    div#j style=color:yellow!important \"J\"\n"
    )
    css.write_text(
        "#i { color: red; }\n"
        "#j { color: blue !important; }\n"
        ".x { color: green; }\n"
    )

    def q(node, op, prop):
        return run_probe(probe, "query", dom, css, "640", "480", "0", "0", "0", node, op, prop)

    assert q(4, "color", "color") == "0.0000,0.5020,0.5020,1.0000"  # teal inline
    # Inline !important beats author !important (yellow)
    assert q(6, "color", "color") == "1.0000,1.0000,0.0000,1.0000"
    assert q(4, "has", "color") == "1"
    assert q(4, "raw", "color") == "teal"


def test_border_color_background_shorthands(probe, tmp_path):
    dom = tmp_path / "dom.txt"
    css = tmp_path / "style.css"
    dom.write_text("html\n  body\n    div#b \"B\"\n")
    css.write_text(
        "body { color: rgb(10, 20, 30); }\n"
        "#b { border: 1px dashed currentColor; background: #abcdef; padding: 1px 2px 3px 4px; }\n"
    )

    def q(node, op, prop, *extra):
        return run_probe(probe, "query", dom, css, "640", "480", "0", "0", "0", node, op, prop, *extra)

    assert q(4, "len", "border-bottom-width", 0, 0) == "1.0000"
    assert q(4, "keyword", "border-right-style") == "dashed"
    assert q(4, "color", "border-left-color") == "0.0392,0.0784,0.1176,1.0000"
    assert q(4, "color", "background-color") == "0.6706,0.8039,0.9373,1.0000"
    assert q(4, "color", "background") == "0.6706,0.8039,0.9373,1.0000"
    assert q(4, "len", "padding-top", 0, 0) == "1.0000"
    assert q(4, "len", "padding-right", 0, 0) == "2.0000"
    assert q(4, "len", "padding-bottom", 0, 0) == "3.0000"
    assert q(4, "len", "padding-left", 0, 0) == "4.0000"
