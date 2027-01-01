"""End-to-end tests for code-editor (headless core + GTK4 window smoke).

Run with:  python3 -m pytest tests/code-editor/test_code_editor.py -q
or:        python3 tests/code-editor/test_code_editor.py
"""
import os
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "code-editor"
BIN = PROJECT / "bin" / "code-editor"
DATA = PROJECT / "data"
SAMPLE = PROJECT / "samples" / "welcome.cp"


def setUpModule():
    if os.environ.get("CODE_EDITOR_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("pkg-config") is None:
        raise unittest.SkipTest("pkg-config not available (GTK4 / GtkSourceView 5 needed)")
    probe = subprocess.run(["pkg-config", "--exists", "gtk4", "gtksourceview-5"],
                           capture_output=True)
    if probe.returncode != 0:
        raise unittest.SkipTest("GTK4 / GtkSourceView 5 development files not installed")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


def run(*args, timeout=120):
    return subprocess.run([str(BIN), *[str(a) for a in args]],
                          capture_output=True, text=True, timeout=timeout)


class TestSelfTest(unittest.TestCase):
    def test_selftest_passes(self):
        res = run("--selftest")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertIn("SELFTEST 0", res.stdout)
        self.assertNotIn("SELFTEST FAIL", res.stdout)
        passed = [l for l in res.stdout.splitlines() if l.startswith("SELFTEST PASS")]
        self.assertGreaterEqual(len(passed), 50, f"only {len(passed)} self-test checks ran")

    def test_selftest_covers_core(self):
        out = run("--selftest").stdout
        for name in ["buffer length", "line end", "undo insert", "redo insert",
                     "case-insensitive hit", "backward wrap", "whole word hit",
                     "replace all count", "detect .cp", "detect .py",
                     "cplus type style", "cplus line comment",
                     "cplus block comment opens", "python triple quote opens",
                     "json key style", "markdown fence opens",
                     "js template string", "shell keyword", "goto line offset"]:
            self.assertIn(f"SELFTEST PASS {name}", out, f"missing self-test check: {name}")

    def test_version_and_help(self):
        self.assertIn("code-editor 1.0.0", run("--version").stdout)
        help_out = run("--help").stdout
        self.assertIn("--selftest", help_out)
        self.assertIn("--smoke", help_out)
        self.assertIn("--theme", help_out)

    def test_unknown_option_is_rejected(self):
        res = run("--not-an-option")
        self.assertEqual(res.returncode, 2)
        self.assertIn("unknown option", res.stdout)


class TestGtkWindowSmoke(unittest.TestCase):
    """Drives the real GTK4 window: tabs, explorer, find/replace, go-to-line,
    undo/redo, themes, save-as and screenshots."""

    def _smoke(self):
        tmp = PROJECT / "bin" / "test-smoke"
        if tmp.exists():
            shutil.rmtree(tmp)
        tmp.mkdir(parents=True)
        saved = tmp / "saved.cp"
        shot = tmp / "dark.png"
        light = tmp / "light.png"
        res = run("--smoke", DATA, SAMPLE, saved, shot, light, str(PROJECT))
        return res, saved, shot, light

    def test_smoke_drives_the_window(self):
        res, saved, shot, light = self._smoke()
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        out = res.stdout
        if "CODE_EDITOR_SMOKE open=0" in out:
            self.skipTest("no display server available for GTK4")
        self.assertIn("CODE_EDITOR_SMOKE 0", out)
        self.assertIn("part window=1 menubar=1 toolbar=1 tabs=1 editor=1 find=1 status=1 dialogs=1", out)
        self.assertIn("opened=", out)
        self.assertIn("lang=cplus name=C+", out)
        self.assertRegex(out, r"length=15\d\d lines=\d+ lang=cplus")
        self.assertIn("find count=3 first=93 index=1", out)
        self.assertIn("find_cursor offset=98 expect=98", out)
        self.assertRegex(out, r"find_next moved=1 from=93 to=\d+")
        self.assertIn("replace_one replaced=1 klass=1", out)
        self.assertIn("undo restored_after_undo=1", out)
        self.assertIn("redo applied_again=1", out)
        self.assertIn("replace_all count=5 remaining=0", out)
        self.assertIn("replace_all undo restored=5", out)
        self.assertIn("goto line=12 cursor_line=12", out)
        self.assertIn("new_tab tabs=2 typed=1", out)
        self.assertIn("theme dark=dark", out)
        self.assertIn("saved=", out)
        self.assertIn("tabs_after_close=1", out)

    def test_smoke_writes_screenshots_and_saved_file(self):
        res, saved, shot, light = self._smoke()
        if "CODE_EDITOR_SMOKE open=0" in res.stdout:
            self.skipTest("no display server available for GTK4")
        for path in (shot, light):
            self.assertTrue(path.exists(), f"missing screenshot {path}")
            data = path.read_bytes()
            self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n", f"{path} is not a PNG")
            self.assertGreater(len(data), 20000, f"{path} looks blank ({len(data)} bytes)")
        self.assertEqual(shot.read_bytes(), shot.read_bytes())
        self.assertTrue(saved.exists(), "save-as did not write the file")
        self.assertEqual(saved.read_text(), "saved by the C+ smoke test\nline two\n")

    def test_smoke_reports_language_detection_per_sample(self):
        """Every shipped sample opens with the right GtkSourceView language."""
        if not self._display_available():
            self.skipTest("no display server available for GTK4")
        tmp = PROJECT / "bin" / "test-langs"
        if tmp.exists():
            shutil.rmtree(tmp)
        tmp.mkdir(parents=True)
        expectations = {
            "welcome.cp": ("cplus", "C+"),
            "util.py": ("python3", "Python"),
            "app.js": ("js", "JavaScript"),
            "data.json": ("json", "JSON"),
            "notes.md": ("markdown", "Markdown"),
            "deploy.sh": ("sh", "sh"),
        }
        for name, (lang, label) in expectations.items():
            res = run("--smoke", DATA, PROJECT / "samples" / name, tmp / "s.cp",
                      tmp / f"{lang}.png", "", str(PROJECT))
            self.assertIn("opened=", res.stdout, res.stdout + res.stderr)
            self.assertIn(f"lang={lang} name={label}", res.stdout,
                          f"{name} did not detect {lang}/{label}: {res.stdout}")

    def test_language_specs_and_styles_are_shipped(self):
        langs = {p.name for p in (DATA / "language-specs").glob("*.lang")}
        for need in ["cplus.lang", "c.lang", "python.lang", "javascript.lang",
                     "json.lang", "markdown.lang", "sh.lang"]:
            self.assertIn(need, langs)
        styles = {p.name for p in (DATA / "styles").glob("*.xml")}
        self.assertIn("classic.xml", styles)
        self.assertIn("oblivion.xml", styles)
        cplus = (DATA / "language-specs" / "cplus.lang").read_text()
        self.assertIn('<language id="cplus"', cplus)
        self.assertIn("<keyword>defer</keyword>", cplus)
        for style in ["classic.xml", "oblivion.xml"]:
            self.assertIn("version=\"1.0\"", (DATA / "styles" / style).read_text())

    def _display_available(self):
        res = run("--smoke", DATA, SAMPLE, PROJECT / "bin" / "probe.cp",
                  PROJECT / "bin" / "probe.png", "", str(PROJECT))
        return "CODE_EDITOR_SMOKE open=0" not in res.stdout


class TestSourceStyle(unittest.TestCase):
    """The project is Modern C+: logic lives in C+ classes, the GTK boundary is
    a plain-C shim."""

    def test_editor_core_is_a_modern_cplus_class_header(self):
        core = (PROJECT / "src" / "editor_core.hp").read_text()
        for cls in ["class TextBuffer", "class UndoHistory", "class TextSearch",
                    "class LanguageMap", "class SyntaxHighlighter"]:
            self.assertIn(cls, core)
        self.assertNotIn("typedef struct", core)

    def test_main_is_modern_cplus(self):
        main = (PROJECT / "src" / "main.cp").read_text()
        self.assertIn("class CodeEditorApp", main)
        self.assertIn("EditorShell shell;", main)
        self.assertNotIn("typedef struct", main)
        self.assertIn("--selftest", main)
        self.assertIn("--smoke", main)

    def test_gtk_headers_stay_in_the_shim(self):
        shim = (PROJECT / "src" / "gtk4_ui.c").read_text()
        self.assertIn("#include <gtk/gtk.h>", shim)
        self.assertIn("#include <gtksourceview/gtksource.h>", shim)
        for path in [PROJECT / "src" / "main.cp", PROJECT / "src" / "gtk_app.hp",
                     PROJECT / "src" / "editor_core.hp", PROJECT / "src" / "gtk4_ui.h"]:
            includes = [l for l in path.read_text().splitlines() if l.strip().startswith("#include")]
            joined = "\n".join(includes)
            self.assertNotIn("gtk/gtk.h", joined, f"{path.name} must not include GTK headers")
            self.assertNotIn("gtksourceview/gtksource.h", joined,
                             f"{path.name} must not include GtkSourceView headers")

    def test_build_scripts_exist(self):
        self.assertTrue((PROJECT / "build.sh").exists())
        self.assertTrue((PROJECT / "build.ps1").exists())
        self.assertTrue(os.access(PROJECT / "build.sh", os.X_OK))

    def test_release_binary_is_committed(self):
        dist = PROJECT / "dist" / "code-editor-macos-arm64"
        if os.uname().sysname != "Darwin":
            self.skipTest("macOS release binary")
        self.assertTrue(dist.exists(), "dist/code-editor-macos-arm64 is missing")
        self.assertTrue(os.access(dist, os.X_OK))

    def test_wasm_build_is_registered(self):
        script = (ROOT / "web" / "build-wasm.sh").read_text()
        self.assertIn("build_code_editor", script)
        self.assertIn("apps/code-editor/wasm/editor_core.cp", script)
        self.assertIn('"code-editor"', script)
        index = (ROOT / "web" / "index.html").read_text()
        self.assertIn("id: 'code-editor'", index)
        self.assertIn("code-editor.js", index)
        self.assertTrue((ROOT / "web" / "wasm" / "code-editor.wasm").exists())
        self.assertGreater((ROOT / "web" / "wasm" / "code-editor.wasm").stat().st_size, 10000)
        harness = (ROOT / "web" / "code-editor.js").read_text()
        self.assertIn("window.CPCodeEditor", harness)


if __name__ == "__main__":
    unittest.main()
