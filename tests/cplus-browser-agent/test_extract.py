"""End-to-end tests for the extract module (text, links, metadata, markdown,
tables, selector spec, readability).

Wave 1's dom/html/css streams are separate branches. Until they land the test
builds a standalone harness (``tests/cplus-browser-agent/extract_harness.cp``)
against the real ``cb_base.cp`` and ``src/extract/*.cp`` sources, and verifies
its output against the committed upstream goldens plus synthetic edge cases.

Zero external network.
"""
from __future__ import annotations

import json
import os
import subprocess
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
HARNESS_SRC = HERE / "extract_harness.cp"
FIXTURES = HERE / "fixtures"
PAGES = FIXTURES / "pages"
GOLDEN = FIXTURES / "golden"
SPEC = FIXTURES / "extract-spec.json"
BASE_PREFIX = "http://127.0.0.1:17443/pages"

PAGE_NAMES = [
    "01-article",
    "02-tables",
    "03-links-meta",
    "04-nested-css",
    "05-entities-unicode",
    "06-flex-layout",
]

GOLDENS = [
    ("text", "text.txt", ()),
    ("links", "links.json", ()),
    ("metadata", "meta.json", ()),
    ("markdown", "md.md", ()),
    ("tables", "tables.csv", ("--format", "csv")),
]


def _find_cplus() -> str:
    env = os.environ.get("CPLUS")
    if env and Path(env).exists():
        return env
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+"
    if sdk.exists():
        return str(sdk)
    fallback = Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+"
    if fallback.exists():
        return str(fallback)
    return "c+"


@pytest.fixture(scope="session")
def harness(tmp_path_factory) -> Path:
    outdir = tmp_path_factory.mktemp("extract_harness")
    binary = outdir / "extract_harness"
    sources = [
        SRC / "base" / "cb_base.cp",
        *sorted((SRC / "extract").glob("*.cp")),
        HARNESS_SRC,
    ]
    cmd = [
        _find_cplus(),
        *[str(s) for s in sources],
        "--default",
        "--no-werror",
        "--sanitize=none",
        "-I",
        str(SRC / "include"),
        "-I",
        str(SRC),
        "-l",
        "m",
        "-o",
        str(binary),
    ]
    proc = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True, timeout=600)
    assert proc.returncode == 0, proc.stdout[-2000:] + proc.stderr[-4000:]
    assert binary.exists()
    return binary


def run(harness: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run([str(harness), *args], capture_output=True, timeout=60)


def page(name: str) -> Path:
    return PAGES / f"{name}.html"


def golden(name: str, filename: str) -> bytes:
    return (GOLDEN / name / filename).read_bytes()


@pytest.mark.parametrize("page_name", PAGE_NAMES)
@pytest.mark.parametrize("mode,filename,extra", GOLDENS, ids=[g[0] for g in GOLDENS])
def test_golden_extraction(harness: Path, page_name: str, mode: str, filename: str, extra: tuple) -> None:
    proc = run(harness, mode, "--base", f"{BASE_PREFIX}/{page_name}.html", *extra, str(page(page_name)))
    assert proc.returncode == 0, proc.stderr
    assert proc.stdout == golden(page_name, filename)


@pytest.mark.parametrize("page_name", PAGE_NAMES)
def test_golden_spec(harness: Path, page_name: str) -> None:
    proc = run(
        harness,
        "spec",
        "--base",
        f"{BASE_PREFIX}/{page_name}.html",
        "--spec",
        str(SPEC),
        str(page(page_name)),
    )
    assert proc.returncode == 0, proc.stderr
    assert proc.stdout == golden(page_name, "extract.json")


def test_tables_json_format(harness: Path) -> None:
    proc = run(harness, "tables", "--format", "json", "--base", f"{BASE_PREFIX}/02-tables.html",
               str(page("02-tables")))
    assert proc.returncode == 0, proc.stderr
    tables = json.loads(proc.stdout.decode())
    assert tables == [
        [["Name", "Qty", "Price"], ["Tea", "2", "4.50"], ["Coffee", "1", "3.25"]],
        [["Summary", ""], ["Rows", "2"]],
    ]


def test_spec_custom_fields(harness: Path, tmp_path: Path) -> None:
    spec = tmp_path / "spec.json"
    spec.write_text(
        json.dumps(
            {
                "heading": "h2",
                "first_para": "p",
                "all_paras": {"selector": "p", "all": True},
                "href": {"selector": "a", "attr": "href", "absolute": True},
                "anchor_texts": {"selector": "a", "all": True, "fields": {"t": {"type": "text"}}},
                "lead_class": {"selector": "p", "attr": "id"},
                "missing": ".no-such-class",
                "missing_all": {"selector": ".no-such-class", "all": True},
                "count_text": {"selector": "li", "all": True, "type": "text"},
            }
        )
    )
    proc = run(harness, "spec", "--base", f"{BASE_PREFIX}/01-article.html", "--spec", str(spec),
               str(page("01-article")))
    assert proc.returncode == 0, proc.stderr
    out = json.loads(proc.stdout.decode())
    assert out["heading"] == "Details"
    assert out["first_para"] == "A short article used to capture cplus-browser-agent goldens."
    assert len(out["all_paras"]) == 2
    assert out["href"] == f"{BASE_PREFIX}/03-links-meta.html"
    assert out["anchor_texts"] == [{"t": "relative link"}]
    assert out["lead_class"] == "lead"
    assert out["missing"] is None
    assert out["missing_all"] == []
    assert out["count_text"] == ["First item", "Second item"]


def test_selector_scoping(harness: Path) -> None:
    proc = run(harness, "text", "--selector", "#lead", "--base", f"{BASE_PREFIX}/01-article.html",
               str(page("01-article")))
    assert proc.returncode == 0, proc.stderr
    assert proc.stdout.decode() == "A short article used to capture cplus-browser-agent goldens."

    proc = run(harness, "text", "--selector", "article > ul", "--base", f"{BASE_PREFIX}/01-article.html",
               str(page("01-article")))
    assert proc.returncode == 0, proc.stderr
    assert proc.stdout.decode() == "First item\nSecond item"


def test_markdown_no_links_and_no_images(harness: Path) -> None:
    proc = run(harness, "markdown", "--no-links", "--base", f"{BASE_PREFIX}/03-links-meta.html",
               str(page("03-links-meta")))
    assert proc.returncode == 0, proc.stderr
    text = proc.stdout.decode()
    assert "Article page" in text
    assert "](http" not in text

    proc = run(harness, "markdown", "--no-images", "--base", f"{BASE_PREFIX}/04-nested-css.html",
               str(page("04-nested-css")))
    assert proc.returncode == 0, proc.stderr
    assert "![pixel]" not in proc.stdout.decode()
    assert "Nested boxes with an external stylesheet." in proc.stdout.decode()


def test_markdown_code_block_lists_and_quote(harness: Path, tmp_path: Path) -> None:
    html = (
        "<!doctype html><html><body><article>"
        "<h1>Title</h1>"
        "<p>Text with <code>inline()</code> and <em>emph</em>.</p>"
        '<pre><code class="language-c">int main() {\n  return 0;\n}</code></pre>'
        "<ul><li>one</li><li>two<ul><li>nested</li></ul></li></ul>"
        "<blockquote><p>Quoted text.</p></blockquote>"
        "</article></body></html>"
    )
    f = tmp_path / "syn.html"
    f.write_text(html)
    proc = run(harness, "markdown", "--base", "http://example.com/page.html", str(f))
    assert proc.returncode == 0, proc.stderr
    expected = (
        "# Title\n\n"
        "Text with `inline()` and *emph*.\n\n"
        "```c\n"
        "int main() {\n"
        "  return 0;\n"
        "}\n"
        "```\n\n"
        "- one\n"
        "- two\n"
        "  - nested\n\n"
        "> Quoted text.\n"
    )
    assert proc.stdout.decode() == expected


def test_readability_main_only(harness: Path, tmp_path: Path) -> None:
    filler = "This article body carries enough prose to be read as the main content of the page. " * 6
    html = (
        "<!doctype html><html><body>"
        "<nav>Home About Contact</nav>"
        "<div class=\"sidebar\">Sidebar links</div>"
        f"<article><h1>Readable</h1><p>{filler}</p></article>"
        "<footer>Footer stuff</footer>"
        "</body></html>"
    )
    f = tmp_path / "read.html"
    f.write_text(html)
    full = run(harness, "text", str(f))
    assert full.returncode == 0, full.stderr
    assert "Home About Contact" in full.stdout.decode()
    assert "Footer stuff" in full.stdout.decode()

    main = run(harness, "text", "--main-only", str(f))
    assert main.returncode == 0, main.stderr
    text = main.stdout.decode()
    assert "Readable" in text
    assert filler.strip() in text
    assert "Home About Contact" not in text
    assert "Footer stuff" not in text
    assert "Sidebar links" not in text

    md = run(harness, "markdown", "--main-only", str(f))
    assert md.returncode == 0, md.stderr
    md_text = md.stdout.decode()
    assert md_text.startswith("# Readable\n\n")
    assert "Footer stuff" not in md_text
    assert "Home About Contact" not in md_text


def test_metadata_icons_feeds_alternates_and_fallbacks(harness: Path, tmp_path: Path) -> None:
    html = (
        "<!doctype html><html lang=\"fr\"><head>"
        "<meta property=\"og:title\" content=\"OG Title\">"
        "<meta property=\"og:url\" content=\"/canon\">"
        "<meta name=\"twitter:title\" content=\"TW Title\">"
        "<link rel=\"icon\" href=\"/favicon.ico\">"
        "<link rel=\"alternate\" type=\"application/atom+xml\" title=\"Atom\" href=\"/atom.xml\">"
        "<link rel=\"alternate\" hreflang=\"de\" href=\"/de/\">"
        "</head><body><p>hi</p></body></html>"
    )
    f = tmp_path / "meta.html"
    f.write_text(html)
    proc = run(harness, "metadata", "--base", "http://example.com/dir/page.html", str(f))
    assert proc.returncode == 0, proc.stderr
    meta = json.loads(proc.stdout.decode())
    assert meta["title"] == "OG Title"
    assert meta["canonical"] == "http://example.com/canon"
    assert meta["language"] == "fr"
    assert meta["open_graph"]["title"] == ["OG Title"]
    assert meta["twitter"]["title"] == ["TW Title"]
    assert meta["icons"][0]["url"] == "http://example.com/favicon.ico"
    assert meta["feeds"][0]["mime"] == "application/atom+xml"
    assert meta["alternates"][0]["lang"] == "de"


def test_table_csv_quoting(harness: Path, tmp_path: Path) -> None:
    html = (
        "<!doctype html><table>"
        "<tr><th>Name</th><th>Note</th></tr>"
        "<tr><td>Tea, green</td><td>He said \"hi\"</td></tr>"
        "<tr><td>Coffee</td><td>plain</td></tr>"
        "</table>"
    )
    f = tmp_path / "tbl.html"
    f.write_text(html)
    proc = run(harness, "tables", "--format", "csv", str(f))
    assert proc.returncode == 0, proc.stderr
    assert proc.stdout == (
        b'Name,Note\r\n'
        b'"Tea, green","He said ""hi"""\r\n'
        b'Coffee,plain\r\n'
    )


def test_links_relative_without_base(harness: Path, tmp_path: Path) -> None:
    html = (
        "<!doctype html><body>"
        "<a href=\"/docs/page\">Docs</a>"
        "<a href=\"mailto:x@example.com\">Mail</a>"
        "<a href=\"javascript:void(0)\">JS</a>"
        "<a href=\"\">Empty</a>"
        "</body>"
    )
    f = tmp_path / "links.html"
    f.write_text(html)
    proc = run(harness, "links", str(f))
    assert proc.returncode == 0, proc.stderr
    links = json.loads(proc.stdout.decode())
    urls = [l["url"] for l in links]
    assert urls == ["/docs/page", "mailto:x@example.com"]
    assert links[0]["internal"] is False
    assert links[1]["text"] == "Mail"


def test_metadata_microdata_and_time(harness: Path, tmp_path: Path) -> None:
    html = (
        "<!doctype html><html><body>"
        "<div itemscope itemtype=\"https://schema.org/Person\" itemid=\"/p/1\">"
        "<span itemprop=\"name\">Ada</span>"
        "<a itemprop=\"url\" href=\"/ada\">Ada page</a>"
        "<time itemprop=\"dateModified\" datetime=\"2026-01-02\">Jan 2</time>"
        "<div itemprop=\"worksFor\" itemscope itemtype=\"https://schema.org/Org\">"
        "<span itemprop=\"name\">Analytical Engines</span>"
        "</div></div></body></html>"
    )
    f = tmp_path / "micro.html"
    f.write_text(html)
    proc = run(harness, "metadata", "--base", "http://example.com/x", str(f))
    assert proc.returncode == 0, proc.stderr
    meta = json.loads(proc.stdout.decode())
    assert meta["modified"] == "2026-01-02"
    assert meta["microdata"] == [
        {
            "types": ["https://schema.org/Person"],
            "id": "http://example.com/p/1",
            "properties": {
                "name": ["Ada"],
                "url": ["http://example.com/ada"],
                "dateModified": ["2026-01-02"],
                "worksFor": [
                    {
                        "types": ["https://schema.org/Org"],
                        "id": "",
                        "properties": {"name": ["Analytical Engines"]},
                    }
                ],
            },
        }
    ]


def test_extract_outputs_are_deterministic(harness: Path) -> None:
    first = run(harness, "markdown", "--base", f"{BASE_PREFIX}/01-article.html", str(page("01-article")))
    second = run(harness, "markdown", "--base", f"{BASE_PREFIX}/01-article.html", str(page("01-article")))
    assert first.returncode == 0 and second.returncode == 0
    assert first.stdout == second.stdout == golden("01-article", "md.md")
