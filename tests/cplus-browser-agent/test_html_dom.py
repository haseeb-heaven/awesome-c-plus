"""Tests for the W1-2 dom + html module (cb_dom.hp / cb_html.hp).

Builds a small C+ driver against src/base, src/dom and src/html, then checks:

* serialise-back of every golden fixture page against fixtures/golden/*/dom.html
* text content of each golden page against fixtures/golden/*/text.txt
* encoding sniff/decode (BOM, <meta charset>, http-equiv, windows-1252, UTF-16)
* named/numeric character references (all 2231 WHATWG entries via spot checks)
* tokenizer recovery on malformed markup (unclosed tags/comments, bogus tags)
* tree construction: implicit html/head/body, auto-closing (p, li, dd/dt,
  option, td/th/tr), implicit tbody, formatting reconstruction, rawtext/RCDATA
* fragment parsing, DOM arena surgery and attribute helpers, selector subset,
  innerText, XML serialization and escaping
* negative cases (invalid ids, cycles, unknown encodings, deep nesting)

Zero external network; the C+ compiler is resolved like build.sh does.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
GOLDEN = HERE / "fixtures" / "golden"
PAGES = HERE / "fixtures" / "pages"

GOLDEN_PAGES = [
    "01-article",
    "02-tables",
    "03-links-meta",
    "04-nested-css",
    "05-entities-unicode",
    "06-flex-layout",
]

MODULE_SOURCES = [
    "base/cb_base.cp",
    "dom/cb_dom.cp",
    "dom/cb_dom_query.cp",
    "html/cb_html_enc.cp",
    "html/cb_html_entity.cp",
    "html/cb_html_serial.cp",
    "html/cb_html_token.cp",
    "html/cb_html_tree.cp",
]

DRIVER_SOURCE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "@APP@/src/include/cb_base.hp"
#include "@APP@/src/include/cb_dom.hp"
#include "@APP@/src/include/cb_html.hp"
#include "@APP@/src/dom/cb_dom_query.hp"

static CPLUS_NULLABLE char *w12_read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    CPLUS_NULLABLE char *buf = NULL;
    long n = 0;
    size_t got = 0;
    int ok = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        buf = (char *)malloc((size_t)n + 1);
        if (buf && n >= 0) {
            if (n > 0) got = fread(buf, 1, (size_t)n, f);
            buf[n] = 0;
            ok = (got == (size_t)n) ? 1 : 0;
        }
        fclose(f);
    }
    if (ok) {
        *out_len = (size_t)n;
        return buf;
    }
    if (buf) free(buf);
    return NULL;
}

static void w12_write_buf(CbBuf *b) {
    size_t n = cb_buf_len(b);
    if (fwrite(cb_buf_data(b), 1, n, stdout) != n) {
        fprintf(stderr, "short write\n");
    }
}

static int w12_emit_html(const char *path, CPLUS_NULLABLE const char *enc) {
    CbDom dom;
    CbHtmlOpts opts;
    CPLUS_NULLABLE char *bytes;
    size_t len = 0;
    CbBuf out;
    int rc;
    bytes = w12_read_file(path, &len);
    if (!bytes) return 4;
    if (cb_dom_init(&dom) != 0) { free(bytes); return 3; }
    cb_html_opts_init(&opts);
    if (enc) opts.encoding = enc;
    rc = cb_html_parse(&dom, bytes, len, &opts);
    if (rc == 0) {
        cb_buf_init(&out);
        cb_html_serialize(&dom, dom.root, &out);
        w12_write_buf(&out);
        cb_buf_drop(&out);
    }
    cb_dom_drop(&dom);
    free(bytes);
    return rc == 0 ? 0 : 5;
}

static int w12_emit_xml(const char *path) {
    CbDom dom;
    CbHtmlOpts opts;
    CPLUS_NULLABLE char *bytes;
    size_t len = 0;
    CbBuf out;
    bytes = w12_read_file(path, &len);
    if (!bytes) return 4;
    if (cb_dom_init(&dom) != 0) { free(bytes); return 3; }
    cb_html_opts_init(&opts);
    if (cb_html_parse(&dom, bytes, len, &opts) != 0) { cb_dom_drop(&dom); free(bytes); return 5; }
    cb_buf_init(&out);
    cb_html_serialize_xml(&dom, dom.root, &out);
    w12_write_buf(&out);
    cb_buf_drop(&out);
    cb_dom_drop(&dom);
    free(bytes);
    return 0;
}

static int w12_emit_text(const char *path, int inner) {
    CbDom dom;
    CbHtmlOpts opts;
    CPLUS_NULLABLE char *bytes;
    size_t len = 0;
    CbBuf out;
    uint32_t body;
    bytes = w12_read_file(path, &len);
    if (!bytes) return 4;
    if (cb_dom_init(&dom) != 0) { free(bytes); return 3; }
    cb_html_opts_init(&opts);
    if (cb_html_parse(&dom, bytes, len, &opts) != 0) { cb_dom_drop(&dom); free(bytes); return 5; }
    body = cb_dom_find_first_tag(&dom, dom.root, "body");
    cb_buf_init(&out);
    if (inner) {
        cb_dom_inner_text(&dom, body != CB_NODE_NONE ? body : dom.root, &out);
    } else {
        cb_dom_text_content(&dom, body != CB_NODE_NONE ? body : dom.root, &out);
    }
    w12_write_buf(&out);
    cb_buf_drop(&out);
    cb_dom_drop(&dom);
    free(bytes);
    return 0;
}

static int w12_query(const char *path, const char *selector) {
    CbDom dom;
    CbHtmlOpts opts;
    CPLUS_NULLABLE char *bytes;
    size_t len = 0;
    CbNodeList list;
    uint32_t i;
    bytes = w12_read_file(path, &len);
    if (!bytes) return 4;
    if (cb_dom_init(&dom) != 0) { free(bytes); return 3; }
    cb_html_opts_init(&opts);
    if (cb_html_parse(&dom, bytes, len, &opts) != 0) { cb_dom_drop(&dom); free(bytes); return 5; }
    cb_node_list_init(&list);
    cb_dom_query_selector(&dom, dom.root, selector, &list);
    for (i = 0; i < list.count; i++) {
        uint32_t n = list.items[i];
        const char *id = cb_dom_attr(&dom, n, "id");
        const char *cls = cb_dom_attr(&dom, n, "class");
        printf("%s", cb_dom_tag(&dom, n));
        if (id[0]) printf("#%s", id);
        if (cls[0]) printf(".%s", cls);
        printf("\n");
    }
    cb_node_list_drop(&list);
    cb_dom_drop(&dom);
    free(bytes);
    return 0;
}

static int w12_attrs(const char *path) {
    CbDom dom;
    CbHtmlOpts opts;
    CPLUS_NULLABLE char *bytes;
    size_t len = 0;
    uint32_t n;
    CPLUS_NULLABLE CbNode *node;
    uint32_t i;
    bytes = w12_read_file(path, &len);
    if (!bytes) return 4;
    if (cb_dom_init(&dom) != 0) { free(bytes); return 3; }
    cb_html_opts_init(&opts);
    if (cb_html_parse(&dom, bytes, len, &opts) != 0) { cb_dom_drop(&dom); free(bytes); return 5; }
    n = cb_dom_find_first_id(&dom, dom.root, "target");
    node = cb_dom_node(&dom, n);
    if (!node) { cb_dom_drop(&dom); free(bytes); return 7; }
    for (i = 0; i < node->attr_count; i++) {
        printf("%s=%s\n", cb_dom_attr_name(&dom, n, i), cb_dom_attr_value_at(&dom, n, i));
    }
    printf("get-class=%s\n", cb_dom_attr(&dom, n, "CLASS"));
    printf("has-data-x=%d\n", cb_dom_has_attr(&dom, n, "DATA-X"));
    printf("set=%d\n", cb_dom_set_attr(&dom, n, "Title", "new title"));
    printf("get-title=%s\n", cb_dom_attr(&dom, n, "title"));
    printf("rm=%d\n", cb_dom_remove_attr(&dom, n, "class"));
    printf("has-class=%d\n", cb_dom_has_attr(&dom, n, "class"));
    printf("count=%u\n", node->attr_count);
    printf("tag=%s\n", cb_dom_tag(&dom, n));
    cb_dom_drop(&dom);
    free(bytes);
    return 0;
}

static int w12_domapi(void) {
    CbDom dom;
    uint32_t html;
    uint32_t div;
    uint32_t span1;
    uint32_t span2;
    uint32_t text;
    uint32_t comment;
    uint32_t found;
    CbBuf out;
    CbNodeList list;
    int fails = 0;
    if (cb_dom_init(&dom) != 0) return 3;
    html = cb_dom_new_element(&dom, "HTML");
    div = cb_dom_new_element(&dom, "div");
    span1 = cb_dom_new_element(&dom, "span");
    span2 = cb_dom_new_element(&dom, "span");
    text = cb_dom_new_text(&dom, "hello", 5);
    comment = cb_dom_new_comment(&dom, "note", 4);
    if (cb_dom_append_child(&dom, dom.root, html) != 0) fails++;
    if (cb_dom_append_child(&dom, html, div) != 0) fails++;
    if (cb_dom_append_child(&dom, div, span1) != 0) fails++;
    if (cb_dom_append_child(&dom, div, span2) != 0) fails++;
    if (cb_dom_append_child(&dom, span1, text) != 0) fails++;
    if (cb_dom_append_child(&dom, dom.root, comment) != 0) fails++;
    printf("tag-lower=%d\n", strcmp(cb_dom_tag(&dom, html), "html") == 0 ? 1 : 0);
    printf("parent=%d\n", cb_dom_parent(&dom, span1) == div ? 1 : 0);
    printf("first-child=%d\n", cb_dom_first_child(&dom, div) == span1 ? 1 : 0);
    printf("last-child=%d\n", cb_dom_last_child(&dom, div) == span2 ? 1 : 0);
    printf("next-sibling=%d\n", cb_dom_next_sibling(&dom, span1) == span2 ? 1 : 0);
    printf("prev-sibling=%d\n", cb_dom_prev_sibling(&dom, span2) == span1 ? 1 : 0);
    printf("next-element-skip-text=%d\n", cb_dom_next_element(&dom, html) == comment ? 0 : 1);
    printf("count=%u\n", cb_dom_node(&dom, div)->child_count);
    if (cb_dom_insert_before(&dom, div, comment, span2) != 0) fails++;
    printf("insert-before=%d\n", cb_dom_next_sibling(&dom, span1) == comment ? 1 : 0);
    if (cb_dom_remove_child(&dom, div, comment) != 0) fails++;
    printf("removed=%d\n", cb_dom_parent(&dom, comment) == CB_NODE_NONE ? 1 : 0);
    if (cb_dom_append_child(&dom, div, comment) != 0) fails++;
    if (cb_dom_detach(&dom, comment) != 0) fails++;
    printf("detached=%d\n", cb_dom_parent(&dom, comment) == CB_NODE_NONE ? 1 : 0);
    if (cb_dom_set_attr(&dom, div, "ID", "box") != 0) fails++;
    if (cb_dom_set_attr(&dom, div, "Data-K", "v") != 0) fails++;
    printf("attr-get=%d\n", strcmp(cb_dom_attr(&dom, div, "id"), "box") == 0 ? 1 : 0);
    printf("attr-name-lower=%d\n", strcmp(cb_dom_attr_name(&dom, div, 1), "data-k") == 0 ? 1 : 0);
    printf("attr-remove=%d\n", cb_dom_remove_attr(&dom, div, "data-k") == 0 ? 1 : 0);
    printf("attr-count=%u\n", cb_dom_node(&dom, div)->attr_count);
    found = cb_dom_find_first_tag(&dom, dom.root, "SPAN");
    printf("find-tag=%d\n", found == span1 ? 1 : 0);
    found = cb_dom_find_first_id(&dom, dom.root, "box");
    printf("find-id=%d\n", found == div ? 1 : 0);
    cb_buf_init(&out);
    cb_dom_text_content(&dom, span1, &out);
    printf("text-content=%s\n", cb_buf_data(&out));
    cb_buf_clear(&out);
    cb_dom_inner_text(&dom, span1, &out);
    printf("inner-text=%s\n", cb_buf_data(&out));
    cb_buf_drop(&out);
    cb_node_list_init(&list);
    if (cb_node_list_push(&list, span1) != 0) fails++;
    if (cb_node_list_push(&list, span2) != 0) fails++;
    printf("list-count=%u\n", list.count);
    cb_node_list_drop(&list);
    /* cycle rejection: div is an ancestor of span1 */
    printf("cycle-append=%d\n", cb_dom_append_child(&dom, span1, div));
    printf("cycle-insert=%d\n", cb_dom_insert_before(&dom, span1, div, span1));
    printf("remove-wrong-parent=%d\n", cb_dom_remove_child(&dom, span1, span2));
    printf("bad-id-parent=%u\n", cb_dom_parent(&dom, 9999));
    printf("bad-id-attr=%s\n", cb_dom_attr(&dom, 0, "id"));
    printf("bad-id-set=%d\n", cb_dom_set_attr(&dom, 0, "id", "x"));
    printf("bad-id-remove=%d\n", cb_dom_remove_attr(&dom, 9999, "id"));
    printf("bad-ids-append=%d\n", cb_dom_append_child(&dom, 0, span1));
    printf("is-element=%d\n", cb_dom_is_element(&dom, text) == 0 && cb_dom_is_element(&dom, div) == 1);
    printf("fails=%d\n", fails);
    cb_dom_drop(&dom);
    return 0;
}

static int w12_clear_test(void) {
    CbDom dom;
    CbHtmlOpts opts;
    CbBuf out;
    cb_html_opts_init(&opts);
    if (cb_dom_init(&dom) != 0) return 3;
    if (cb_html_parse(&dom, "<p>one</p>", 10, &opts) != 0) return 5;
    if (cb_html_parse(&dom, "<span>two</span>", 16, &opts) != 0) return 5;
    cb_buf_init(&out);
    cb_html_serialize(&dom, dom.root, &out);
    w12_write_buf(&out);
    cb_buf_drop(&out);
    cb_dom_drop(&dom);
    return 0;
}

static int w12_max_depth(const char *path, int max_depth) {
    CbDom dom;
    CbHtmlOpts opts;
    CPLUS_NULLABLE char *bytes;
    size_t len = 0;
    CbBuf out;
    int deepest = 0;
    uint32_t stack[2048];
    int depth[2048];
    int sp = 0;
    bytes = w12_read_file(path, &len);
    if (!bytes) return 4;
    if (cb_dom_init(&dom) != 0) { free(bytes); return 3; }
    cb_html_opts_init(&opts);
    opts.max_depth = max_depth;
    if (cb_html_parse(&dom, bytes, len, &opts) != 0) { cb_dom_drop(&dom); free(bytes); return 5; }
    stack[sp] = dom.root;
    depth[sp] = 0;
    sp++;
    while (sp > 0) {
        sp--;
        {
            uint32_t n = stack[sp];
            int d = depth[sp];
            uint32_t c = cb_dom_first_child(&dom, n);
            if (cb_dom_is_element(&dom, n) && d > deepest) deepest = d;
            while (c != CB_NODE_NONE && sp < 2048) {
                stack[sp] = c;
                depth[sp] = cb_dom_is_element(&dom, n) ? d + 1 : d;
                sp++;
                c = cb_dom_next_sibling(&dom, c);
            }
        }
    }
    printf("deepest=%d\n", deepest);
    cb_buf_init(&out);
    cb_html_serialize(&dom, dom.root, &out);
    printf("len=%zu\n", cb_buf_len(&out));
    cb_buf_drop(&out);
    cb_dom_drop(&dom);
    free(bytes);
    return 0;
}

static int w12_fragment(const char *ctx, const char *markup) {
    CbDom dom;
    CbHtmlOpts opts;
    CbBuf out;
    uint32_t context;
    if (cb_dom_init(&dom) != 0) return 3;
    cb_html_opts_init(&opts);
    context = CB_NODE_NONE;
    if (strcmp(ctx, "-") != 0) {
        context = cb_dom_new_element(&dom, ctx);
    }
    if (cb_html_parse_fragment(&dom, context, markup, strlen(markup), &opts) != 0) {
        cb_dom_drop(&dom);
        return 5;
    }
    cb_buf_init(&out);
    if (context != CB_NODE_NONE) {
        cb_html_serialize_children(&dom, context, &out);
    } else {
        cb_html_serialize_children(&dom, dom.root, &out);
    }
    w12_write_buf(&out);
    cb_buf_drop(&out);
    cb_dom_drop(&dom);
    return 0;
}

static int w12_entity(const char *s) {
    CbBuf out;
    size_t used;
    cb_buf_init(&out);
    used = cb_html_decode_entity(s, strlen(s), &out);
    printf("%zu|", used);
    w12_write_buf(&out);
    cb_buf_drop(&out);
    return 0;
}

int main(int argc, char **argv) {
    CbDom dom;
    CbBuf out;
    if (argc < 2) return 2;
    if (strcmp(argv[1], "html") == 0 && argc >= 3) return w12_emit_html(argv[2], NULL);
    if (strcmp(argv[1], "html-enc") == 0 && argc >= 4) return w12_emit_html(argv[2], argv[3]);
    if (strcmp(argv[1], "xml") == 0 && argc >= 3) return w12_emit_xml(argv[2]);
    if (strcmp(argv[1], "text") == 0 && argc >= 3) return w12_emit_text(argv[2], 0);
    if (strcmp(argv[1], "innertext") == 0 && argc >= 3) return w12_emit_text(argv[2], 1);
    if (strcmp(argv[1], "query") == 0 && argc >= 4) return w12_query(argv[2], argv[3]);
    if (strcmp(argv[1], "attrs") == 0 && argc >= 3) return w12_attrs(argv[2]);
    if (strcmp(argv[1], "domapi") == 0) return w12_domapi();
    if (strcmp(argv[1], "clear") == 0) return w12_clear_test();
    if (strcmp(argv[1], "max-depth") == 0 && argc >= 4) return w12_max_depth(argv[2], atoi(argv[3]));
    if (strcmp(argv[1], "fragment") == 0 && argc >= 4) return w12_fragment(argv[2], argv[3]);
    if (strcmp(argv[1], "entity") == 0 && argc >= 3) return w12_entity(argv[2]);
    if (strcmp(argv[1], "canon") == 0 && argc >= 3) {
        const char *c = cb_html_encoding_canonical(argv[2]);
        printf("%s", c ? c : "NULL");
        return 0;
    }
    if (strcmp(argv[1], "encoding") == 0 && argc >= 3) {
        CPLUS_NULLABLE char *bytes;
        size_t len = 0;
        bytes = w12_read_file(argv[2], &len);
        if (!bytes) return 4;
        printf("%s", cb_html_sniff_encoding(bytes, len));
        free(bytes);
        return 0;
    }
    if (strcmp(argv[1], "decode") == 0 && argc >= 4) {
        CPLUS_NULLABLE char *bytes;
        size_t len = 0;
        bytes = w12_read_file(argv[2], &len);
        if (!bytes) return 4;
        if (cb_dom_init(&dom) != 0) { free(bytes); return 3; }
        cb_buf_init(&out);
        if (cb_html_decode(bytes, len, argv[3], &out) != 0) {
            cb_buf_drop(&out);
            cb_dom_drop(&dom);
            free(bytes);
            return 6;
        }
        w12_write_buf(&out);
        cb_buf_drop(&out);
        cb_dom_drop(&dom);
        free(bytes);
        return 0;
    }
    if (strcmp(argv[1], "escape-text") == 0 && argc >= 3) {
        cb_buf_init(&out);
        cb_html_escape_text(&out, argv[2], strlen(argv[2]));
        w12_write_buf(&out);
        cb_buf_drop(&out);
        return 0;
    }
    if (strcmp(argv[1], "escape-attr") == 0 && argc >= 3) {
        cb_buf_init(&out);
        cb_html_escape_attr(&out, argv[2], strlen(argv[2]));
        w12_write_buf(&out);
        cb_buf_drop(&out);
        return 0;
    }
    return 2;
}
'''


def _find_cplus() -> str:
    env = os.environ.get("CPLUS")
    if env and os.access(env, os.X_OK):
        return env
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+"
    if sdk.is_file() and os.access(sdk, os.X_OK):
        return str(sdk)
    found = shutil.which("c+")
    if found:
        return found
    pytest.skip("C+ 0.4.0-alpha compiler not available")


@pytest.fixture(scope="session")
def driver(tmp_path_factory: pytest.TempPathFactory) -> Path:
    cplus = _find_cplus()
    build_dir = tmp_path_factory.mktemp("w1_2_driver")
    source = DRIVER_SOURCE.replace("@APP@", str(APP))
    driver_cp = build_dir / "driver.cp"
    driver_cp.write_text(source, encoding="utf-8")
    out_bin = build_dir / "driver"
    cmd = [cplus, str(driver_cp)]
    cmd += [str(SRC / rel) for rel in MODULE_SOURCES]
    cmd += [
        "--debug",
        "--default",
        "--no-werror",
        "--sanitize=none",
        "-I",
        str(SRC / "include"),
        "-I",
        str(SRC),
        "-lm",
        "-o",
        str(out_bin),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=600)
    assert proc.returncode == 0, (proc.stdout + proc.stderr)[-4000:]
    assert out_bin.is_file()
    return out_bin


def run(driver: Path, *args: str, check: bool = True) -> subprocess.CompletedProcess:
    proc = subprocess.run([str(driver), *args], capture_output=True, timeout=60)
    if check:
        assert proc.returncode == 0, (
            f"driver {' '.join(args)} failed with {proc.returncode}: "
            + proc.stderr.decode("utf-8", "replace")[-1000:]
        )
    return proc


def run_text(driver: Path, *args: str) -> str:
    return run(driver, *args).stdout.decode("utf-8")


def write_page(tmp_path: Path, name: str, data: bytes | str) -> Path:
    path = tmp_path / name
    if isinstance(data, str):
        path.write_text(data, encoding="utf-8")
    else:
        path.write_bytes(data)
    return path


# ------------------------------------------------------------------ #
# Golden fixtures                                                     #
# ------------------------------------------------------------------ #


@pytest.mark.parametrize("name", GOLDEN_PAGES)
def test_golden_dom_matches_upstream(driver: Path, name: str) -> None:
    page = PAGES / f"{name}.html"
    expected = (GOLDEN / name / "dom.html").read_bytes()
    got = run(driver, "html", str(page)).stdout
    assert got == expected


@pytest.mark.parametrize("name", GOLDEN_PAGES)
def test_golden_text_tokens(driver: Path, name: str) -> None:
    page = PAGES / f"{name}.html"
    golden_text = (GOLDEN / name / "text.txt").read_text(encoding="utf-8")
    our_text = run_text(driver, "text", str(page))
    our_inner = run_text(driver, "innertext", str(page))
    words = [w for w in golden_text.split() if any(ch.isalnum() for ch in w)]
    assert words, "golden text should contain words"
    for word in words:
        assert word in our_text, f"textContent missing {word!r}"
        assert word in our_inner, f"innerText missing {word!r}"


# ------------------------------------------------------------------ #
# Tree construction                                                   #
# ------------------------------------------------------------------ #


@pytest.mark.parametrize(
    "markup,expected",
    [
        ("<p>a<p>b", "<html><head></head><body><p>a</p><p>b</p></body></html>"),
        (
            "<ul><li>a<li>b</ul>",
            "<html><head></head><body><ul><li>a</li><li>b</li></ul></body></html>",
        ),
        (
            "<dl><dt>a<dd>b<dt>c</dl>",
            "<html><head></head><body><dl><dt>a</dt><dd>b</dd><dt>c</dt></dl></body></html>",
        ),
        (
            "<table><tr><td>x<td>y<tr><td>z</table>",
            "<html><head></head><body><table><tbody><tr><td>x</td><td>y</td></tr>"
            "<tr><td>z</td></tr></tbody></table></body></html>",
        ),
        (
            "<table><thead><tr><th>h</thead><tbody><tr><td>c</table>",
            "<html><head></head><body><table><thead><tr><th>h</th></tr></thead>"
            "<tbody><tr><td>c</td></tr></tbody></table></body></html>",
        ),
        (
            "<select><option>a<option>b</select>",
            "<html><head></head><body><select><option>a</option><option>b</option>"
            "</select></body></html>",
        ),
        (
            "<h1>a<h2>b",
            "<html><head></head><body><h1>a</h1><h2>b</h2></body></html>",
        ),
        (
            "<p>1<div>2</div>3",
            "<html><head></head><body><p>1</p><div>2</div>3</body></html>",
        ),
        (
            "<p><b>a<i>b</b>c</i>",
            "<html><head></head><body><p><b>a<i>b</i></b><i>c</i></p></body></html>",
        ),
        (
            "<p><b>x</p>y",
            "<html><head></head><body><p><b>x</b></p><b>y</b></body></html>",
        ),
        ("<p>a</p></body></html>trail", "<html><head></head><body><p>a</p>trail</body></html>"),
        (
            "<html lang=x><head><title>t</title></head><body class=y>b</body></html>",
            '<html lang="x"><head><title>t</title></head><body class="y">b</body></html>',
        ),
        ("<title>T &amp; T</title><p>x", "<html><head><title>T &amp; T</title></head>"
                                          "<body><p>x</p></body></html>"),
        (
            "<script>if (a < b) { x = \"&amp;\"; }</script>",
            "<html><head><script>if (a < b) { x = \"&amp;\"; }</script></head>"
            "<body></body></html>",
        ),
        (
            "<style>a > b { color: red }</style><p>x",
            "<html><head><style>a > b { color: red }</style></head><body><p>x</p></body></html>",
        ),
        (
            "<textarea>\nhello &amp; bye</textarea>",
            "<html><head></head><body><textarea>hello &amp; bye</textarea></body></html>",
        ),
        (
            "<form><input><form><input></form>",
            "<html><head></head><body><form><input><input></form></body></html>",
        ),
        (
            "<table><div>outside</div><tr><td>c</table>",
            "<html><head></head><body><div>outside</div><table><tbody><tr><td>c</td></tr>"
            "</tbody></table></body></html>",
        ),
    ],
)
def test_tree_construction(driver: Path, tmp_path: Path, markup: str, expected: str) -> None:
    page = write_page(tmp_path, "case.html", markup)
    assert run_text(driver, "html", str(page)) == expected


def test_empty_document_has_implicit_html_head_body(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "empty.html", "")
    assert run_text(driver, "html", str(page)) == "<html><head></head><body></body></html>"


def test_doctype_and_comment_serialization(driver: Path, tmp_path: Path) -> None:
    page = write_page(
        tmp_path, "doc.html", "<!-- c --><!doctype html><html><body>x</body></html>"
    )
    got = run_text(driver, "html", str(page))
    assert got == "<!-- c --><!DOCTYPE html><html><head></head><body>x</body></html>"


def test_void_elements_and_attributes(driver: Path, tmp_path: Path) -> None:
    page = write_page(
        tmp_path, "void.html", '<br/><img src=a alt="x &amp; &quot;y&quot;"><input disabled>'
    )
    got = run_text(driver, "html", str(page))
    assert got == (
        '<html><head></head><body><br><img src="a" alt="x &amp; &quot;y&quot;">'
        '<input disabled=""></body></html>'
    )


def test_duplicate_attr_keeps_first(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "dup.html", '<div a=1 a=2>text</div>')
    got = run_text(driver, "html", str(page))
    assert '<div a="1">text</div>' in got


# ------------------------------------------------------------------ #
# Malformed markup / recovery                                         #
# ------------------------------------------------------------------ #


@pytest.mark.parametrize(
    "markup,expected",
    [
        ("<", "<html><head></head><body>&lt;</body></html>"),
        ('<p unclosed="x', "<html><head></head><body></body></html>"),
        ("<!-- never closed", "<!-- never closed--><html><head></head><body></body></html>"),
        ("<!foo>bar", "<!--foo--><html><head></head><body>bar</body></html>"),
        ("a</>b", "<html><head></head><body>ab</body></html>"),
        ("<div><span>x</div>", "<html><head></head><body><div><span>x</span></div></body></html>"),
    ],
)
def test_malformed_markup_recovers(driver: Path, tmp_path: Path, markup: str, expected: str) -> None:
    page = write_page(tmp_path, "bad.html", markup)
    assert run_text(driver, "html", str(page)) == expected


def test_misnested_end_tag_ignored(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "mis.html", "<p>a</span>b")
    assert run_text(driver, "html", str(page)) == (
        "<html><head></head><body><p>ab</p></body></html>"
    )


def test_parse_clears_existing_dom(driver: Path) -> None:
    assert run_text(driver, "clear") == "<html><head></head><body><span>two</span></body></html>"


def test_max_depth_limits_nesting(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "deep.html", "<div>" * 40 + "x")
    out = run_text(driver, "max-depth", str(page), "8")
    deepest = int(out.splitlines()[0].split("=")[1])
    assert deepest <= 8
    assert "len=" in out


# ------------------------------------------------------------------ #
# Entities                                                            #
# ------------------------------------------------------------------ #


@pytest.mark.parametrize(
    "raw,used,decoded",
    [
        ("&amp;", 5, "&"),
        ("&amp", 4, "&"),
        ("&lt;", 4, "<"),
        ("&gt;", 4, ">"),
        ("&quot;", 6, '"'),
        ("&apos;", 6, "'"),
        ("&nbsp;", 6, "\u00a0"),
        ("&copy;", 6, "\u00a9"),
        ("&mdash;", 7, "\u2014"),
        ("&eacute;", 8, "\u00e9"),
        ("&NotEqualTilde;", 15, "\u2242\u0338"),
        ("&#65;", 5, "A"),
        ("&#x41;", 6, "A"),
        ("&#x1F600;", 9, "\U0001f600"),
        ("&#128;", 6, "\u20ac"),
        ("&#0;", 4, "\ufffd"),
        ("&#xD800;", 8, "\ufffd"),
        ("&#999999999;", 12, "\ufffd"),
        ("&bogus;", 0, ""),
        ("plain", 0, ""),
        ("&notit;", 4, "\u00ac"),
    ],
)
def test_decode_entity(driver: Path, raw: str, used: int, decoded: str) -> None:
    out = run_text(driver, "entity", raw)
    got_used, _, got_text = out.partition("|")
    assert int(got_used) == used
    assert got_text == decoded


def test_entities_in_text_and_attributes(driver: Path, tmp_path: Path) -> None:
    page = write_page(
        tmp_path,
        "ent.html",
        '<p title="&amp;&quot;">&lt;tag&gt; &amp; &copy; &#169; &bogus;</p>',
    )
    got = run_text(driver, "html", str(page))
    assert 'title="&amp;&quot;"' in got
    assert "&lt;tag&gt; &amp; \u00a9 \u00a9 &amp;bogus;" in got


def test_legacy_entity_in_attribute_not_decoded(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "amp.html", '<a href="?a=1&copy=2">x</a>')
    got = run_text(driver, "html", str(page))
    assert 'href="?a=1&amp;copy=2"' in got


# ------------------------------------------------------------------ #
# Encoding                                                            #
# ------------------------------------------------------------------ #


@pytest.mark.parametrize(
    "label,expected",
    [
        ("utf-8", "utf-8"),
        ("UTF8", "utf-8"),
        ("  Unicode-1-1-utf-8 ", "utf-8"),
        ("latin1", "windows-1252"),
        ("ISO-8859-1", "windows-1252"),
        ("ascii", "windows-1252"),
        ("cp1252", "windows-1252"),
        ("windows-1252", "windows-1252"),
        ("utf-16", "utf-16le"),
        ("utf-16le", "utf-16le"),
        ("UTF-16BE", "utf-16be"),
        ("definitely-not-an-encoding", "NULL"),
        ("", "NULL"),
    ],
)
def test_encoding_canonical(driver: Path, label: str, expected: str) -> None:
    assert run_text(driver, "canon", label) == expected


@pytest.mark.parametrize(
    "data,expected",
    [
        (b"<p>hi</p>", "windows-1252"),
        (b"\xef\xbb\xbf<p>hi</p>", "utf-8"),
        (b"\xff\xfe" + "<p>hi</p>".encode("utf-16-le"), "utf-16le"),
        (b"\xfe\xff" + "<p>hi</p>".encode("utf-16-be"), "utf-16be"),
        (b'<meta charset="utf-8"><p>hi</p>', "utf-8"),
        (b"<meta charset=latin1>", "windows-1252"),
        (
            b'<meta http-equiv="Content-Type" content="text/html; charset=iso-8859-1">',
            "windows-1252",
        ),
        (b"<!-- <meta charset=utf-8> --><p>caf\xe9</p>", "windows-1252"),
        (b"<meta charset=bogus><p>x</p>", "windows-1252"),
    ],
)
def test_sniff_encoding(driver: Path, tmp_path: Path, data: bytes, expected: str) -> None:
    page = write_page(tmp_path, "enc.html", data)
    assert run_text(driver, "encoding", str(page)) == expected


def test_decode_windows_1252_and_invalid_utf8(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "cp.html", b"caf\xe9 \x80")
    assert run_text(driver, "decode", str(page), "windows-1252") == "caf\u00e9 \u20ac"
    bad = write_page(tmp_path, "badutf.html", b"ok \xff\xfe bad")
    decoded = run_text(driver, "decode", str(bad), "utf-8")
    assert "\ufffd" in decoded and decoded.startswith("ok ")


def test_parse_decodes_meta_charset(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "latin.html", b"<meta charset=latin1><p>caf\xe9 \x80</p>")
    got = run_text(driver, "html", str(page))
    assert "<p>caf\u00e9 \u20ac</p>" in got


def test_parse_forced_encoding_and_invalid_encoding(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "forced.html", b"<p>caf\xe9</p>")
    got = run_text(driver, "html-enc", str(page), "latin1")
    assert "<p>caf\u00e9</p>" in got
    proc = run(driver, "html-enc", str(page), "not-an-encoding", check=False)
    assert proc.returncode != 0
    proc = run(driver, "decode", str(page), "not-an-encoding", check=False)
    assert proc.returncode != 0


def test_parse_strips_utf8_bom(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "bom.html", b"\xef\xbb\xbf<p>hi</p>")
    assert run_text(driver, "html", str(page)) == (
        "<html><head></head><body><p>hi</p></body></html>"
    )


# ------------------------------------------------------------------ #
# Fragments                                                           #
# ------------------------------------------------------------------ #


def test_fragment_div_context(driver: Path) -> None:
    assert run_text(driver, "fragment", "div", "<b>bold</b> text") == "<b>bold</b> text"


def test_fragment_table_row_context(driver: Path) -> None:
    assert run_text(driver, "fragment", "tr", "<td>a</td><td>b</td>") == "<td>a</td><td>b</td>"


def test_fragment_textarea_context(driver: Path) -> None:
    assert run_text(driver, "fragment", "textarea", "a &amp; <b>x</b>") == "a &amp; &lt;b&gt;x&lt;/b&gt;"


def test_fragment_default_body_context(driver: Path) -> None:
    assert run_text(driver, "fragment", "-", "<p>x</p><span>y</span>") == "<p>x</p><span>y</span>"


def test_fragment_table_context(driver: Path) -> None:
    got = run_text(driver, "fragment", "table", "<tr><td>x</td></tr>")
    assert got == "<tbody><tr><td>x</td></tr></tbody>"


# ------------------------------------------------------------------ #
# DOM arena API                                                       #
# ------------------------------------------------------------------ #


def test_dom_api(driver: Path) -> None:
    lines = run_text(driver, "domapi").splitlines()
    values = dict(line.split("=", 1) for line in lines)
    for key in [
        "tag-lower",
        "parent",
        "first-child",
        "last-child",
        "next-sibling",
        "prev-sibling",
        "next-element-skip-text",
        "insert-before",
        "removed",
        "detached",
        "attr-get",
        "attr-name-lower",
        "attr-remove",
        "find-tag",
        "find-id",
        "is-element",
    ]:
        assert values[key] == "1", (key, values)
    assert values["count"] == "2"
    assert values["attr-count"] == "1"
    assert values["text-content"] == "hello"
    assert values["inner-text"] == "hello"
    assert values["list-count"] == "2"
    assert values["cycle-append"] == "-1"
    assert values["cycle-insert"] == "-1"
    assert values["remove-wrong-parent"] == "-1"
    assert values["bad-id-parent"] == "0"
    assert values["bad-id-attr"] == ""
    assert values["bad-id-set"] == "-1"
    assert values["bad-id-remove"] == "-1"
    assert values["bad-ids-append"] == "-1"
    assert values["fails"] == "0"


def test_attribute_helpers(driver: Path, tmp_path: Path) -> None:
    page = write_page(
        tmp_path,
        "attrs.html",
        '<div id="target" class="x y" data-x="1" title="old" disabled>hi</div>',
    )
    lines = run_text(driver, "attrs", str(page)).splitlines()
    values = dict(line.split("=", 1) for line in lines)
    assert values["get-class"] == "x y"
    assert values["has-data-x"] == "1"
    assert values["set"] == "0"
    assert values["get-title"] == "new title"
    assert values["rm"] == "0"
    assert values["has-class"] == "0"
    assert values["count"] == "4"
    assert values["tag"] == "div"


# ------------------------------------------------------------------ #
# Query helpers                                                       #
# ------------------------------------------------------------------ #


QUERY_HTML = (
    '<!doctype html><html><body>'
    '<div class="a" id="box">'
    '<p id="p1">One</p>'
    '<p class="a b" data-x="1">Two <b>bold</b></p>'
    "</div>"
    '<span class="a">Three</span>'
    "</body></html>"
)


@pytest.mark.parametrize(
    "selector,expected",
    [
        ("p", ["p#p1", "p.a b"]),
        (".a", ["div#box.a", "p.a b", "span.a"]),
        ("#p1", ["p#p1"]),
        ("div p", ["p#p1", "p.a b"]),
        ("div > p", ["p#p1", "p.a b"]),
        ("body > span", ["span.a"]),
        ('[data-x="1"]', ["p.a b"]),
        ("[data-x]", ["p.a b"]),
        ('[class~="b"]', ["p.a b"]),
        ('[id^="p"]', ["p#p1"]),
        ('[id$="1"]', ["p#p1"]),
        ('[class*="a"]', ["div#box.a", "p.a b", "span.a"]),
        ("p, span", ["p#p1", "p.a b", "span.a"]),
        ("nonexistent", []),
        ("div > span", []),
    ],
)
def test_query_selectors(driver: Path, tmp_path: Path, selector: str, expected: list[str]) -> None:
    page = write_page(tmp_path, "query.html", QUERY_HTML)
    got = [line for line in run_text(driver, "query", str(page), selector).splitlines() if line]
    assert got == expected


def test_query_wildcard_returns_every_element_in_document_order(
    driver: Path, tmp_path: Path
) -> None:
    page = write_page(tmp_path, "q2.html", "<div><p>a</p><span>b</span></div>")
    got = run_text(driver, "query", str(page), "*").splitlines()
    assert got == ["html", "head", "body", "div", "p", "span"]


# ------------------------------------------------------------------ #
# innerText / textContent / serialization                             #
# ------------------------------------------------------------------ #


def test_inner_text_skips_non_rendered_content(driver: Path, tmp_path: Path) -> None:
    page = write_page(
        tmp_path,
        "inner.html",
        "<style>p{color:red}</style><script>var x=1;</script>"
        "<!-- hidden --><div><p>One</p><p>Two <b>bold</b></p></div>",
    )
    assert run_text(driver, "innertext", str(page)) == "One\nTwo bold\n"


def test_text_content_includes_nested_text(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "tc.html", "<p>One <b>bold</b><!--c--> two</p>")
    assert run_text(driver, "text", str(page)) == "One bold two"


def test_xml_serialization(driver: Path, tmp_path: Path) -> None:
    page = write_page(tmp_path, "x.html", '<div class="x" disabled>a &amp; b<br><!--c--></div>')
    got = run_text(driver, "xml", str(page))
    assert got == (
        '<html><head/><body><div class="x" disabled="">a &amp; b<br/><!--c--></div>'
        "</body></html>"
    )


def test_escape_helpers(driver: Path) -> None:
    assert run_text(driver, "escape-text", "a < b & c > d \u00a0") == (
        "a &lt; b &amp; c &gt; d &nbsp;"
    )
    assert run_text(driver, "escape-attr", 'a"b&<>\u00a0') == (
        "a&quot;b&amp;&lt;&gt;&nbsp;"
    )
