#!/usr/bin/env python3
"""HTML5 + DOM tests for cplus-browser Wave 1 W1-2 (fc_dom.hp + fc_html.hp).

Compiles a small C+ driver against src/base/fc_base.cp, src/dom/fc_dom.cp and
src/html/fc_html_*.cp, then exercises the frozen fc_dom.hp / fc_html.hp
contract: tokenizer, tree builder, entities, encoding detection, serializer,
fragment parsing, XML parsing, innerText and golden DOM/text outputs captured
from upstream (tests/cplus-browser-agent/fixtures/golden).

Run: python3 -m pytest tests/cplus-browser/test_html_dom.py
"""
import hashlib
import os
import subprocess
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
APP = ROOT / "apps" / "cplus-browser"
SRC = APP / "src"
INCLUDE_DIR = SRC / "html"
CACHE_DIR = Path.home() / ".capy" / "work" / "cplus-browser-w1-2"
TOOL = CACHE_DIR / "fc_dom_tool"
GOLDEN_AGENT = ROOT / "tests" / "cplus-browser-agent" / "fixtures" / "golden"
PAGES_AGENT = ROOT / "tests" / "cplus-browser-agent" / "fixtures" / "pages"
FIXTURE_PAGES = HERE / "fixtures" / "pages"

DRIVER_TEMPLATE = '#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdint.h>\n#include "__INC__/fc_html_internal.hp"\n\nint fc_dom_selftest(void);\nint fc_html_selftest(void);\n\nstatic char *read_file(const char *path, uint32_t *out_len) {\n    static char empty_file[1] = {\'\\0\'};\n    FILE *f = fopen(path, "rb");\n    char *buf = empty_file;\n    long n = -1;\n    size_t got;\n    *out_len = 0u;\n    if (f != (FILE *)0) {\n        if (fseek(f, 0, SEEK_END) == 0) {\n            n = ftell(f);\n            if (n >= 0 && fseek(f, 0, SEEK_SET) == 0) {\n                char *alloc = (char *)malloc((size_t)n + 1u);\n                if (alloc != (char *)0) {\n                    got = fread(alloc, 1u, (size_t)n, f);\n                    alloc[got] = \'\\0\';\n                    *out_len = (uint32_t)got;\n                    buf = alloc;\n                }\n            }\n        }\n        fclose(f);\n    }\n    return buf;\n}\n\nstatic void out_bytes(const void *p, size_t n) {\n    if (n > 0u && fwrite(p, 1u, n, stdout) != n) exit(3);\n}\n\nstatic void emit_ser(const fc_document *doc, fc_node_id node) {\n    fc_arena out;\n    uint32_t n;\n    if (fc_arena_init(&out, 256u) != 0) return;\n    n = fc_html_serialize(doc, node, &out);\n    if (n > 0u && out.data != (unsigned char *)0)\n        out_bytes(out.data, (size_t)n);\n    fc_arena_drop(&out);\n}\n\nstatic int is_block_b_tag(const char *tag) {\n    return strcmp(tag, "p") == 0 || strcmp(tag, "blockquote") == 0 ||\n           strcmp(tag, "pre") == 0 || strcmp(tag, "figure") == 0 ||\n           strcmp(tag, "figcaption") == 0 || strcmp(tag, "form") == 0 ||\n           strcmp(tag, "fieldset") == 0 || strcmp(tag, "dl") == 0 ||\n           strcmp(tag, "header") == 0 || strcmp(tag, "footer") == 0 ||\n           strcmp(tag, "main") == 0 || strcmp(tag, "article") == 0 ||\n           strcmp(tag, "section") == 0 || strcmp(tag, "aside") == 0 ||\n           strcmp(tag, "address") == 0 || strcmp(tag, "hgroup") == 0;\n}\n\nstatic int is_block_l_tag(const char *tag) {\n    return strcmp(tag, "h1") == 0 || strcmp(tag, "h2") == 0 ||\n           strcmp(tag, "h3") == 0 || strcmp(tag, "h4") == 0 ||\n           strcmp(tag, "h5") == 0 || strcmp(tag, "h6") == 0 ||\n           strcmp(tag, "div") == 0 || strcmp(tag, "li") == 0 ||\n           strcmp(tag, "tr") == 0 || strcmp(tag, "ul") == 0 ||\n           strcmp(tag, "ol") == 0 || strcmp(tag, "table") == 0 ||\n           strcmp(tag, "thead") == 0 || strcmp(tag, "tbody") == 0 ||\n           strcmp(tag, "tfoot") == 0 || strcmp(tag, "caption") == 0 ||\n           strcmp(tag, "hr") == 0 || strcmp(tag, "nav") == 0 ||\n           strcmp(tag, "menu") == 0 || strcmp(tag, "dir") == 0;\n}\n\nstatic void text_walk(const fc_document *doc, fc_node_id id, fc_sbuf *b) {\n    const fc_node *n = fc_dom_node(doc, id);\n    fc_node_id cur;\n    if (n == (const fc_node *)0) return;\n    if (n->kind == FC_NODE_TEXT) {\n        uint32_t len = 0u;\n        const char *t = fc_dom_text(doc, id, &len);\n        fc_sbuf_append(b, t, len);\n        return;\n    }\n    if (n->kind == FC_NODE_ELEMENT) {\n        const char *tag = fc_dom_tag(doc, id);\n        int before = 0;\n        int after = 0;\n        if (strcmp(tag, "head") == 0 || strcmp(tag, "script") == 0 ||\n            strcmp(tag, "style") == 0 || strcmp(tag, "title") == 0 ||\n            strcmp(tag, "noscript") == 0) return;\n        if (strcmp(tag, "br") == 0) {\n            fc_sbuf_append(b, "\\x02", 1u);\n            return;\n        }\n        if (is_block_b_tag(tag)) { before = 3; after = 3; }\n        else if (is_block_l_tag(tag)) { before = 2; after = 2; }\n        else if (strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0) { before = 1; after = 1; }\n        if (before) fc_sbuf_append(b, (const char *)&before, 1u);\n        cur = n->first_child;\n        while (cur != FC_NONE_ID) {\n            const fc_node *cn = fc_dom_node(doc, cur);\n            fc_node_id next;\n            if (cn == (const fc_node *)0) break;\n            next = cn->next_sibling;\n            text_walk(doc, cur, b);\n            cur = next;\n        }\n        if (after) fc_sbuf_append(b, (const char *)&after, 1u);\n        return;\n    }\n    cur = n->first_child;\n    while (cur != FC_NONE_ID) {\n        const fc_node *cn = fc_dom_node(doc, cur);\n        fc_node_id next;\n        if (cn == (const fc_node *)0) break;\n        next = cn->next_sibling;\n        text_walk(doc, cur, b);\n        cur = next;\n    }\n}\n\nstatic int is_ws_byte(char c) { return c == \' \' || c == \'\\t\' || c == \'\\n\' || c == \'\\r\' || c == \'\\f\'; }\n\nstatic void emit_inner_text(const fc_document *doc) {\n    fc_sbuf raw;\n    fc_sbuf seg;\n    uint32_t i = 0u;\n    int have_out = 0;\n    int pending = 0;\n    int prev_ws = 0;\n    fc_sbuf_init(&raw);\n    fc_sbuf_init(&seg);\n    text_walk(doc, 0u, &raw);\n    while (i <= raw.len) {\n        unsigned char c = (i < raw.len) ? (unsigned char)raw.data[i] : 1u;\n        if (i >= raw.len || c == 1u || c == 2u || c == 3u) {\n            uint32_t a = 0u;\n            uint32_t b = seg.len;\n            while (a < b && seg.data[a] == \' \') a++;\n            while (b > a && seg.data[b - 1u] == \' \') b--;\n            if (b > a) {\n                if (have_out) {\n                    if (pending == 3) out_bytes("\\n\\n", 2u);\n                    else if (pending == 2) out_bytes("\\n", 1u);\n                    else if (pending == 1) out_bytes("\\t", 1u);\n                }\n                out_bytes(seg.data + a, (size_t)(b - a));\n                have_out = 1;\n                seg.len = 0u;\n                pending = 0;\n            }\n            if (i < raw.len) {\n                if ((int)c > pending) pending = (int)c;\n                seg.len = 0u;\n                prev_ws = 0;\n            }\n            i++;\n            continue;\n        }\n        if (is_ws_byte((char)c)) {\n            if (!prev_ws && seg.len > 0u && seg.data[seg.len - 1u] != \' \')\n                fc_sbuf_append(&seg, " ", 1u);\n            prev_ws = 1;\n        } else {\n            char ch = (char)c;\n            fc_sbuf_append(&seg, &ch, 1u);\n            prev_ws = 0;\n        }\n        i++;\n    }\n    fc_sbuf_free(&raw);\n    fc_sbuf_free(&seg);\n}\n\nint main(int argc, char **argv) {\n    fc_intern intern;\n    fc_document doc;\n    fc_html_error err;\n    char *bytes;\n    uint32_t len = 0u;\n    int rc = 0;\n    if (argc < 2) return 2;\n    if (strcmp(argv[1], "selftest") == 0) {\n        int a = fc_dom_selftest();\n        int b = fc_html_selftest();\n        return (a == 0 && b == 0) ? 0 : 1;\n    }\n    if (strcmp(argv[1], "entities") == 0 && argc >= 3) {\n        char out[1024];\n        uint32_t n = fc_html_decode_entities(argv[2], (uint32_t)strlen(argv[2]), out, sizeof(out));\n        out_bytes(out, (size_t)n);\n        return 0;\n    }\n    if (strcmp(argv[1], "fragment") == 0 && argc >= 4) {\n        uint32_t tlen = (uint32_t)strlen(argv[3]);\n        fc_node_id frag = FC_NONE_ID;\n        if (fc_intern_init(&intern) != 0) return 3;\n        if (fc_dom_init(&doc, &intern) != 0) return 3;\n        if (fc_html_parse_fragment(&doc, argv[2], (const unsigned char *)argv[3], tlen, &frag) != 0) return 4;\n        emit_ser(&doc, frag);\n        fc_dom_drop(&doc);\n        fc_intern_drop(&intern);\n        return 0;\n    }\n    if (argc < 3) return 2;\n    bytes = read_file(argv[2], &len);\n    if (fc_intern_init(&intern) != 0) return 3;\n    if (fc_dom_init(&doc, &intern) != 0) return 3;\n    if (strcmp(argv[1], "xml") == 0) {\n        if (fc_html_parse_xml(&doc, bytes, len) != 0) rc = 4;\n        else emit_ser(&doc, 0u);\n    } else {\n        if (fc_html_parse(&doc, (const unsigned char *)bytes, len, "text/html", &err) != 0) rc = 4;\n        else if (strcmp(argv[1], "html") == 0) emit_ser(&doc, 0u);\n        else if (strcmp(argv[1], "text") == 0) emit_inner_text(&doc);\n        else if (strcmp(argv[1], "style") == 0) {\n            char out[4096];\n            uint32_t n = fc_html_collect_style(&doc, out, sizeof(out));\n            out_bytes(out, (size_t)n);\n        } else if (strcmp(argv[1], "attr") == 0 && argc >= 5) {\n            fc_node_id id = fc_dom_find_by_id(&doc, argv[3]);\n            if (id == FC_NONE_ID) rc = 4;\n            else printf("%s", fc_dom_get_attr(&doc, id, argv[4]));\n        } else if (strcmp(argv[1], "count") == 0) {\n            printf("%u", fc_dom_count(&doc));\n        } else {\n            rc = 2;\n        }\n    }\n    fc_dom_drop(&doc);\n    fc_intern_drop(&intern);\n    free(bytes);\n    return rc;\n}\n'
SOURCES = [
    SRC / "base" / "fc_base.cp",
    SRC / "dom" / "fc_dom.cp",
    SRC / "html" / "fc_html_util.cp",
    SRC / "html" / "fc_html_entities.cp",
    SRC / "html" / "fc_html_token.cp",
    SRC / "html" / "fc_html_tree.cp",
    SRC / "html" / "fc_html_ser.cp",
]

GOLDEN_NAMES = [
    "01-article",
    "02-tables",
    "03-links-meta",
    "04-nested-css",
    "05-entities-unicode",
    "06-flex-layout",
]


def _compiler():
    for cand in (
        Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+",
        Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+",
    ):
        if cand.is_file():
            return str(cand)
    found = None
    for d in os.environ.get("PATH", "").split(os.pathsep):
        p = Path(d) / "c+"
        if p.is_file():
            found = str(p)
            break
    if not found:
        pytest.skip("C+ compiler not found")
    return found


def _build_tool():
    h = hashlib.sha256()
    h.update(DRIVER_TEMPLATE.encode())
    for s in SOURCES:
        h.update(s.read_bytes())
    digest = h.hexdigest()[:16]
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    stamp = CACHE_DIR / "stamp.txt"
    if TOOL.is_file() and stamp.is_file() and stamp.read_text() == digest:
        return TOOL
    driver_path = CACHE_DIR / "driver.cp"
    driver_path.write_text(DRIVER_TEMPLATE.replace("__INC__", str(INCLUDE_DIR)))
    cmd = [
        _compiler(),
        "--debug",
        "--no-werror",
        "--sanitize=none",
        str(driver_path),
        *[str(s) for s in SOURCES],
        "-lm",
        "-o",
        str(TOOL),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
    if proc.returncode != 0:
        raise AssertionError(
            "C+ driver build failed:\n" + proc.stdout + "\n" + proc.stderr
        )
    stamp.write_text(digest)
    return TOOL


@pytest.fixture(scope="session")
def tool():
    return _build_tool()


def run_tool(tool, *args):
    return subprocess.run([str(tool), *args], capture_output=True, timeout=60)


def _write(tmp_path, name, data):
    p = tmp_path / name
    if isinstance(data, str):
        p.write_text(data, encoding="utf-8")
    else:
        p.write_bytes(data)
    return str(p)


def test_selftest_passes(tool):
    p = run_tool(tool, "selftest")
    assert p.returncode == 0, p.stderr.decode("utf-8", "replace")
    err = p.stderr.decode("utf-8", "replace")
    assert "fc_dom: PASS (0 failures)" in err
    assert "fc_html: PASS (0 failures)" in err
    assert "FAIL" not in err


@pytest.mark.parametrize("name", GOLDEN_NAMES)
def test_golden_dom_matches_upstream(tool, name):
    gold = GOLDEN_AGENT / name / "dom.html"
    page = PAGES_AGENT / (name + ".html")
    if not gold.is_file() or not page.is_file():
        pytest.skip("golden corpus not present")
    p = run_tool(tool, "html", str(page))
    assert p.returncode == 0, p.stderr
    assert p.stdout == gold.read_bytes()


@pytest.mark.parametrize("name", GOLDEN_NAMES)
def test_golden_text_matches_upstream(tool, name):
    gold = GOLDEN_AGENT / name / "text.txt"
    page = PAGES_AGENT / (name + ".html")
    if not gold.is_file() or not page.is_file():
        pytest.skip("golden corpus not present")
    p = run_tool(tool, "text", str(page))
    assert p.returncode == 0, p.stderr
    assert p.stdout == gold.read_bytes()


def test_entities_named_and_numeric(tool):
    p = run_tool(tool, "entities", "&amp; &lt; &#65; &#x1F600; &eacute; &nbsp; &bogus;")
    assert p.returncode == 0
    assert p.stdout.decode("utf-8") == "& < A \U0001F600 \u00e9 \u00a0 &bogus;"


def test_doctype_implicit_head_body_voids_comments_entities(tool, tmp_path):
    html = (
        "<!DOCTYPE html><title>T &amp; U</title>"
        "<p id=\"p1\" title=\"a &amp; b\">Hi &copy; &#x42;  "
        "<br><img src=x.png alt='pic'></p><!-- note -->"
        "<style>p { color: red; }</style>"
    )
    page = _write(tmp_path, "doc.html", html)
    p = run_tool(tool, "html", page)
    assert p.returncode == 0, p.stderr
    out = p.stdout.decode("utf-8")
    assert out.startswith("<!DOCTYPE html><html><head><title>T &amp; U</title>")
    assert "p { color: red; }</style>" in out
    assert 'id="p1"' in out and 'title="a &amp; b"' in out
    assert "Hi © B  <br><img src=\"x.png\" alt=\"pic\">" in out
    assert "<!-- note -->" in out
    assert "</head><body>" in out


def test_attributes_and_queries(tool, tmp_path):
    page = _write(
        tmp_path,
        "q.html",
        "<div id=\"main\" class=\"box wide\" data-x=\"1\"><span id=\"s\">s</span></div>",
    )
    assert run_tool(tool, "attr", page, "main", "class").stdout == b"box wide"
    assert run_tool(tool, "attr", page, "s", "id").stdout == b"s"
    assert run_tool(tool, "attr", page, "nope", "id").returncode != 0
    count = int(run_tool(tool, "count", page).stdout)
    assert count >= 7


def test_auto_close_and_tables(tool, tmp_path):
    page = _write(
        tmp_path,
        "t.html",
        "<ul><li>one<li>two</ul><table><tr><td>c<td>d</table><p>a<p>b",
    )
    out = run_tool(tool, "html", page).stdout.decode("utf-8")
    assert "<li>one</li><li>two</li>" in out
    assert "<tbody><tr><td>c</td><td>d</td></tr></tbody>" in out
    assert "<p>a</p><p>b</p>" in out


def test_rawtext_script_style(tool, tmp_path):
    page = _write(
        tmp_path,
        "raw.html",
        "<script>if (a < b) { x = '</div>'; }</script><style>a>b{color:red}</style><textarea><b>not a tag</b></textarea>",
    )
    out = run_tool(tool, "html", page).stdout.decode("utf-8")
    assert "<script>if (a < b) { x = '</div>'; }</script>" in out
    assert "<style>a>b{color:red}</style>" in out
    assert "<textarea>&lt;b&gt;not a tag&lt;/b&gt;</textarea>" in out


def test_foster_parenting_and_adoption_agency(tool, tmp_path):
    page = _write(tmp_path, "f.html", "<table><div>hi</div><tr><td>x</td></tr></table>")
    out = run_tool(tool, "html", page).stdout.decode("utf-8")
    assert out.index("<div>hi</div>") < out.index("<table>")
    page = _write(tmp_path, "a.html", "<b>a<i>b</b>c</i>")
    out = run_tool(tool, "html", page).stdout.decode("utf-8")
    assert "<b>a<i>b</i></b><i>c</i>" in out


def test_fragment_parsing(tool):
    p = run_tool(tool, "fragment", "div", "a<em>b</em>")
    assert p.returncode == 0 and p.stdout == b"a<em>b</em>"
    p = run_tool(tool, "fragment", "tr", "<td>a</td><td>b</td>")
    assert p.returncode == 0 and p.stdout == b"<td>a</td><td>b</td>"
    p = run_tool(tool, "fragment", "table", "<tr><td>x</td></tr>")
    assert p.returncode == 0 and b"<tbody><tr><td>x</td></tr></tbody>" in p.stdout


def test_xml_parser(tool, tmp_path):
    svg = (
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10">'
        '<path d="M0 0 L10 10"/><g><circle cx="5" cy="5" r="2"/></g></svg>'
    )
    page = _write(tmp_path, "t.svg", svg)
    p = run_tool(tool, "xml", page)
    assert p.returncode == 0, p.stderr
    out = p.stdout.decode("utf-8")
    assert 'viewBox="0 0 10 10"' in out
    assert '<path d="M0 0 L10 10"></path>' in out
    assert '<circle cx="5" cy="5" r="2"></circle>' in out
    bad = _write(tmp_path, "bad.svg", "<a><b></a></b>")
    assert run_tool(tool, "xml", bad).returncode != 0


def test_style_collection(tool, tmp_path):
    page = _write(
        tmp_path,
        "s.html",
        "<style>a{color:red}</style><p>x</p><style> b { color: blue; } </style>",
    )
    p = run_tool(tool, "style", page)
    assert p.returncode == 0
    assert p.stdout.decode("utf-8") == "a{color:red}\n b { color: blue; } "


def test_all_fixture_pages_parse(tool):
    pages = sorted(FIXTURE_PAGES.glob("*.html"))
    assert pages
    for page in pages:
        p = run_tool(tool, "html", str(page))
        assert p.returncode == 0, f"{page.name}: {p.stderr!r}"
        out = p.stdout.decode("utf-8", "replace")
        assert "<html" in out and "<head" in out and "<body" in out
        assert not out.startswith("<html><head></head><body></body></html>")


def test_malformed_fixture_recovery(tool):
    page = FIXTURE_PAGES / "malformed.html"
    if not page.is_file():
        pytest.skip("malformed fixture missing")
    out = run_tool(tool, "html", str(page)).stdout.decode("utf-8")
    assert "<tbody><tr><td>cell one</td><td>cell two" in out
    assert "Item one" in out and "<li>" in out
    assert "<title>Malformed HTML</title>" in out
    assert "p { margin: 6px 0; }" in out


def test_determinism(tool, tmp_path):
    page = _write(tmp_path, "d.html", "<p>Hi <b>there</b><table><tr><td>x</table>")
    a = run_tool(tool, "html", page).stdout
    b = run_tool(tool, "html", page).stdout
    assert a == b and len(a) > 20
