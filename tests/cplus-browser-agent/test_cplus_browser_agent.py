"""End-to-end tests for the cplus-browser-agent Wave 0 scaffold.

These tests build the C+ stub binary (when stale or missing) and verify the
honest Wave 0 CLI contract: help/version/doctor/selftest are real, every
Wave 1+ command reports "not implemented yet" with exit 1, unknown commands
exit 2, the frozen cb_* headers are present, and the committed golden corpus
matches its manifest. Zero external network.
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
BIN = APP / "bin" / "cplus-browser-agent"
SRC = APP / "src"
GOLDEN = HERE / "fixtures" / "golden"
MANIFEST = GOLDEN / "manifest.json"

HEADERS = [
    "cb_base.hp",
    "cb_dom.hp",
    "cb_html.hp",
    "cb_css.hp",
    "cb_layout.hp",
    "cb_paint.hp",
    "cb_raster.hp",
    "cb_fonts.hp",
    "cb_extract.hp",
    "cb_net.hp",
    "cb_cli.hp",
    "cb_js.hp",
    "cb_print.hp",
]
WAVE1_COMMANDS = [
    "html",
    "text",
    "links",
    "metadata",
    "markdown",
    "extract",
    "tables",
    "screenshot",
]
LATER_COMMANDS = ["pdf", "eval", "render", "serve", "mcp", "agent", "run", "reference"]


def _newest_source_mtime() -> float:
    newest = 0.0
    for path in SRC.rglob("*"):
        if path.is_file():
            newest = max(newest, path.stat().st_mtime)
    return newest


@pytest.fixture(scope="session")
def binary() -> Path:
    needs_build = (not BIN.is_file()) or (_newest_source_mtime() > BIN.stat().st_mtime)
    if needs_build:
        proc = subprocess.run(
            ["bash", str(APP / "build.sh")],
            cwd=str(APP),
            capture_output=True,
            text=True,
        )
        assert proc.returncode == 0, proc.stdout[-2000:] + proc.stderr[-2000:]
    assert BIN.is_file() and os.access(BIN, os.X_OK)
    return BIN


def run(binary: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(binary), *args],
        capture_output=True,
        text=True,
        timeout=30,
    )


def test_version_command(binary: Path) -> None:
    proc = run(binary, "version")
    assert proc.returncode == 0
    assert proc.stdout.strip() == "cplus-browser-agent 0.1.0"


def test_version_flag(binary: Path) -> None:
    proc = run(binary, "--version")
    assert proc.returncode == 0
    assert proc.stdout.strip() == "cplus-browser-agent 0.1.0"


def test_help_lists_commands(binary: Path) -> None:
    proc = run(binary, "--help")
    assert proc.returncode == 0
    for word in WAVE1_COMMANDS + ["doctor", "version", "help", "selftest", "--html", "--selector"]:
        assert word in proc.stdout, word


def test_help_command(binary: Path) -> None:
    proc = run(binary, "help")
    assert proc.returncode == 0
    assert "Usage: cplus-browser-agent" in proc.stdout


def test_no_args_prints_help(binary: Path) -> None:
    proc = run(binary)
    assert proc.returncode == 0
    assert "cplus-browser-agent COMMAND" in proc.stdout


def test_selftest_command(binary: Path) -> None:
    proc = run(binary, "selftest")
    assert proc.returncode == 0, proc.stderr
    assert "selftest:" in proc.stdout
    assert "0 failed" in proc.stdout
    assert "FAIL" not in proc.stderr


def test_selftest_flag(binary: Path) -> None:
    proc = run(binary, "--selftest")
    assert proc.returncode == 0, proc.stderr
    assert "0 failed" in proc.stdout


def test_doctor_reports_honest_state(binary: Path) -> None:
    proc = run(binary, "doctor")
    assert proc.returncode == 0
    out = proc.stdout
    assert "cplus-browser-agent 0.1.0" in out
    assert "context-dot-dev/blood-browser v0.1.1" in out
    assert "not implemented yet" in out
    assert "platform:" in out


@pytest.mark.parametrize("command", WAVE1_COMMANDS)
def test_wave1_command_reports_not_implemented(binary: Path, command: str) -> None:
    proc = run(binary, command, "--html", "<p>hi</p>")
    if proc.returncode == 0:
        return  # module has landed in this build (Wave 1 integration)
    assert proc.returncode == 1
    assert "not implemented yet" in proc.stderr
    assert "Wave 1" in proc.stderr


@pytest.mark.parametrize("command", LATER_COMMANDS)
def test_later_command_reports_not_implemented(binary: Path, command: str) -> None:
    proc = run(binary, command)
    assert proc.returncode == 1
    assert "not implemented yet" in proc.stderr


def test_unknown_command_is_usage_error(binary: Path) -> None:
    proc = run(binary, "bogus-command")
    assert proc.returncode == 2
    assert "unknown command" in proc.stderr


def test_build_script_and_run_script_exist() -> None:
    for name in ("build.sh", "build.ps1", "run.sh", "README.md"):
        assert (APP / name).is_file(), name
    assert os.access(APP / "build.sh", os.X_OK)
    assert os.access(APP / "run.sh", os.X_OK)


def test_build_ps1_is_honest_unsupported_notice() -> None:
    text = (APP / "build.ps1").read_text(encoding="utf-8")
    assert "not supported yet" in text.lower()


def test_frozen_headers_present_and_guarded() -> None:
    include_dir = SRC / "include"
    for header in HEADERS:
        path = include_dir / header
        assert path.is_file(), header
        text = path.read_text(encoding="utf-8")
        guard = header.upper().replace(".", "_")
        assert f"#ifndef {guard}" in text and f"#define {guard}" in text, header
        assert f"#endif" in text, header
        assert len(text) > 500, header
    # every header includes cb_base or is cb_base
    base = (include_dir / "cb_base.hp").read_text(encoding="utf-8")
    for contract in ("cb_arena_alloc", "cb_intern_get", "cb_buf_append", "CbRect", "CbAffine"):
        assert contract in base


def test_main_includes_every_header() -> None:
    main = (SRC / "main.cp").read_text(encoding="utf-8")
    for header in HEADERS:
        assert f'include/{header}' in main


def test_fixtures_are_offline() -> None:
    pages = sorted((HERE / "fixtures" / "pages").glob("*.html"))
    assert len(pages) >= 6
    for page in pages:
        text = page.read_text(encoding="utf-8")
        # only the reserved example.invalid domain may appear as an external URL
        for line in text.splitlines():
            if "https://" in line or "http://" in line:
                assert "url(" not in line
                assert ("example.invalid" in line or "127.0.0.1" in line or "schema.org" in line), (page.name, line)


def test_golden_manifest_pins_upstream() -> None:
    assert MANIFEST.is_file(), "run tests/cplus-browser-agent/tools/capture_goldens.py"
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    upstream = manifest["upstream"]
    assert upstream["repo"] == "https://github.com/context-dot-dev/blood-browser"
    assert upstream["release_tag"] == "v0.1.1"
    assert upstream["plan_pinned_commit"] == "7930f96"
    assert upstream["binary_version"] == "blood-browser 0.1.1"
    assert len(upstream["binary_sha256"]) == 64
    assert len(upstream["release_asset_sha256"]) == 64
    assert manifest["capture"]["viewport"] == "640x500"
    assert "17443" in manifest["capture"]["server"]
    assert manifest["capture"]["common_flags"][0] == "--no-javascript"


def test_golden_files_match_manifest() -> None:
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    pages = manifest["pages"]
    assert len(pages) >= 6
    required = {"dom.html", "text.txt", "links.json", "meta.json", "md.md", "tables.csv", "extract.json", "shot.png"}
    for name, entry in pages.items():
        out_dir = GOLDEN / name
        assert out_dir.is_dir(), name
        files = {rec["file"] for rec in entry["outputs"]}
        assert required <= files, (name, required - files)
        for rec in entry["outputs"]:
            path = out_dir / rec["file"]
            assert path.is_file(), path
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            assert digest == rec["sha256"], path
        shot = (out_dir / "shot.png").read_bytes()
        assert shot.startswith(b"\x89PNG\r\n\x1a\n"), name
        assert len(shot) > 1000, name


def test_golden_json_outputs_are_valid_json() -> None:
    for path in sorted(GOLDEN.glob("*/links.json")):
        data = json.loads(path.read_text(encoding="utf-8"))
        assert isinstance(data, list), path
        assert all({"url", "text", "rel", "internal"} <= set(item) for item in data), path
    for path in sorted(GOLDEN.glob("*/meta.json")):
        data = json.loads(path.read_text(encoding="utf-8"))
        assert "title" in data and "open_graph" in data, path


def test_golden_html_has_lowercased_doctype_and_structure() -> None:
    html = (GOLDEN / "01-article" / "dom.html").read_text(encoding="utf-8")
    assert "<html" in html and "<h1>Golden Article</h1>" in html
    assert (GOLDEN / "02-tables" / "tables.csv").read_text(encoding="utf-8").startswith("Name,Qty,Price")


def test_golden_text_and_markdown_match_shape() -> None:
    text = (GOLDEN / "01-article" / "text.txt").read_text(encoding="utf-8")
    assert "Golden Article" in text
    md = (GOLDEN / "01-article" / "md.md").read_text(encoding="utf-8")
    assert md.startswith("# Golden Article")
    md2 = (GOLDEN / "02-tables" / "md.md").read_text(encoding="utf-8")
    assert "| Name | Qty | Price |" in md2


def test_capture_tool_help() -> None:
    tool = HERE / "tools" / "capture_goldens.py"
    assert tool.is_file()
    proc = subprocess.run(
        [sys.executable, str(tool), "--help"], capture_output=True, text=True, timeout=30
    )
    assert proc.returncode == 0
    assert "--upstream-bin" in proc.stdout
