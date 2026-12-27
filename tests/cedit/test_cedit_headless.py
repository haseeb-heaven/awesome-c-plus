"""Headless export tests for cedit: Unicode, large documents, CRLF input and
I/O error handling.  These run without SDL or a display."""
import os
import subprocess
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cedit" / "bin" / "cedit"


def export(src, dst, timeout=60):
    env = dict(os.environ)
    env["SDL_VIDEODRIVER"] = "dummy"
    return subprocess.run([str(BIN), "--export", str(src), str(dst)],
                          capture_output=True, text=True, env=env, timeout=timeout)


def test_export_preserves_unicode_text(tmp_path):
    src = tmp_path / "u.md"
    dst = tmp_path / "u.html"
    src.write_text("# Café λ ✓\n\nHello **wörld** — 🚀 कोशिश\n", encoding="utf-8")
    p = export(src, dst)
    assert p.returncode == 0, p.stderr
    html = dst.read_text(encoding="utf-8")
    assert "Café λ ✓" in html
    assert "wörld" in html
    assert "🚀 कोशिश" in html
    assert "CEDIT_EXPORT ok=1" in p.stdout


def test_export_large_document_completes_quickly(tmp_path):
    src = tmp_path / "big.md"
    dst = tmp_path / "big.html"
    with open(src, "w", encoding="utf-8") as f:
        f.write("# Big\n\n")
        for i in range(5000):
            f.write("## Sec %d\n\ntext **bold** para %d with `code` and [l](https://x.y)\n\n" % (i, i))
    start = time.time()
    p = export(src, dst)
    elapsed = time.time() - start
    assert p.returncode == 0, p.stderr
    assert elapsed < 15.0, elapsed
    html = dst.read_text(encoding="utf-8")
    assert html.count("<h2>Sec ") == 5000
    assert "Sec 4999" in html


def test_crlf_input_is_normalised_in_output(tmp_path):
    src = tmp_path / "crlf.md"
    dst = tmp_path / "crlf.html"
    src.write_bytes(b"# CRLF Title\r\n\r\npara one\r\n\r\n- item a\r\n- item b\r\n")
    p = export(src, dst)
    assert p.returncode == 0, p.stderr
    html = dst.read_bytes()
    assert b"\r" not in html
    text = html.decode("utf-8")
    assert "CRLF Title" in text and "item a" in text


def test_missing_input_reports_error_without_writing_output(tmp_path):
    dst = tmp_path / "missing.html"
    p = export(tmp_path / "nope.md", dst)
    assert p.returncode != 0
    assert "cannot read" in p.stderr
    assert not dst.exists()


def test_unwritable_output_directory_reports_failure(tmp_path):
    src = tmp_path / "doc.md"
    src.write_text("# Title\n\nbody\n", encoding="utf-8")
    ro = tmp_path / "ro"
    ro.mkdir()
    ro.chmod(0o555)
    try:
        p = export(src, ro / "out.html")
        assert p.returncode != 0
        assert "ok=0" in p.stdout
        assert not (ro / "out.html").exists()
    finally:
        ro.chmod(0o755)
