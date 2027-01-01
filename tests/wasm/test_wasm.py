#!/usr/bin/env python3
"""WebAssembly target tests for the C+ showcase.

Checks every built .wasm under web/wasm/ without any third-party packages:

  * the file exists, starts with the wasm magic (\\0asm), is non-trivial,
  * its export section contains the symbols the web harness calls,
  * web/index.html, web/game.js, web/term.js and web/wasm/bundle.js exist and
    the page only uses relative paths,
  * if `node` is available, tests/wasm/smoke.mjs instantiates every module and
    drives the games (frames change the framebuffer) and apps (real output).

Run: python3 -m unittest tests/wasm/test_wasm.py -v
"""
import os
import shutil
import subprocess
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WEB = os.path.join(ROOT, "web")
WASM_DIR = os.path.join(WEB, "wasm")

GAME_SYMBOLS = ["cp_init", "cp_reset", "cp_frame", "cp_fb", "cp_w", "cp_h", "cp_hash"]
APP_SYMBOLS = [
    "shim_reset", "shim_scratch", "shim_vfs_put", "shim_set_argv", "shim_set_stdin",
    "shim_run", "shim_out_ptr", "shim_out_len", "shim_err_ptr", "shim_err_len",
]
CGIMP_SYMBOLS = [
    "cp_init", "cp_load_rgba", "cp_fb", "cp_w", "cp_h", "cp_hash",
    "cp_set_paint", "cp_begin_stroke", "cp_stroke_to", "cp_end_stroke",
    "cp_rect_select", "cp_select_none", "cp_lasso_begin", "cp_lasso_add", "cp_lasso_commit",
    "cp_selection_active", "cp_selection_count", "cp_sel_ptr",
    "cp_fill_at", "cp_fill_selection", "cp_apply_filter",
    "cp_crop", "cp_add_layer", "cp_layer_count", "cp_layer_name",
    "cp_undo", "cp_redo", "cp_can_undo", "cp_can_redo",
]
CODY_SYMBOLS = [
    "cp_init", "cp_alloc", "cp_free", "cp_doc_count", "cp_open_doc", "cp_close_doc",
    "cp_doc_len", "cp_text_ptr", "cp_insert", "cp_delete", "cp_undo", "cp_redo",
    "cp_line_count", "cp_line_of", "cp_line_start", "cp_line_end", "cp_goto", "cp_line_text",
    "cp_render", "cp_find", "cp_count", "cp_replace", "cp_lineop", "cp_indent",
    "cp_bracket", "cp_stats", "cp_lang", "cp_lang_name", "cp_detect_lang",
]
CODE_EDITOR_SYMBOLS = [
    "cp_init", "cp_alloc", "cp_free", "cp_doc_count", "cp_active", "cp_select",
    "cp_new_doc", "cp_close_doc", "cp_doc_name", "cp_doc_text", "cp_doc_len",
    "cp_doc_lang", "cp_doc_lang_name", "cp_line_count", "cp_insert", "cp_erase",
    "cp_replace", "cp_undo", "cp_redo", "cp_can_undo", "cp_can_redo",
    "cp_find", "cp_find_back", "cp_count", "cp_index_of", "cp_replace_all",
    "cp_line_of", "cp_col_of", "cp_offset_at", "cp_render",
]
CUI_SYMBOLS = [
    "cp_init", "cp_frame", "cp_fb", "cp_w", "cp_h", "cp_hash",
    "cp_pointer", "cp_key", "cp_text", "cp_sound", "cp_state",
]
DOOM_SYMBOLS = GAME_SYMBOLS + [
    "cp_wad_ptr", "cp_load_wad", "cp_mode", "cp_level", "cp_tic",
    "cp_px", "cp_py", "cp_audio_ptr", "cp_audio_frames",
]
SYSMON_SYMBOLS = APP_SYMBOLS + ["cp_tui_open", "cp_tui_frame", "cp_tui_key", "cp_tui_close"]
TARGETS = {
    "formula": GAME_SYMBOLS,
    "snake": GAME_SYMBOLS,
    "maze-3d": GAME_SYMBOLS,
    "retro-maze-3d": GAME_SYMBOLS,
    "pacman": GAME_SYMBOLS,
    "tic-tac-toe": GAME_SYMBOLS,
    "neon-breakout": GAME_SYMBOLS,
    "sky-dash": GAME_SYMBOLS,
    "super-goose": GAME_SYMBOLS,
    "voxel-runner": GAME_SYMBOLS,
    "cgimp": CGIMP_SYMBOLS,
    "cody": CODY_SYMBOLS,
    "code-editor": CODE_EDITOR_SYMBOLS,
    "doom": DOOM_SYMBOLS,
    "uq": APP_SYMBOLS,
    "cpython": APP_SYMBOLS,
    "cplusdb": APP_SYMBOLS,
    "mu": APP_SYMBOLS,
    "cpip": APP_SYMBOLS,
    "devbox": APP_SYMBOLS,
    "sysbench": APP_SYMBOLS,
    "sysmon": SYSMON_SYMBOLS,
    "calculator": CUI_SYMBOLS,
    "pomodoro": CUI_SYMBOLS,
    "e-journal": CUI_SYMBOLS,
    "pixel-studio": CUI_SYMBOLS,
}


def uleb(data, pos):
    result = shift = 0
    while True:
        byte = data[pos]
        pos += 1
        result |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return result, pos
        shift += 7


def read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def read_text(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def wasm_exports(data):
    """Parse the export section (id 7) of a wasm binary -> {name: kind}."""
    assert data[:4] == b"\0asm", "not a wasm binary"
    pos = 8
    exports = {}
    while pos < len(data):
        section_id = data[pos]
        pos += 1
        size, pos = uleb(data, pos)
        end = pos + size
        if section_id == 7:
            count, p = uleb(data, pos)
            for _ in range(count):
                nlen, p = uleb(data, p)
                name = data[p:p + nlen].decode("utf-8", "replace")
                p += nlen
                kind = data[p]
                p += 1
                _, p = uleb(data, p)
                exports[name] = kind
            break
        pos = end
    return exports


class WasmArtifacts(unittest.TestCase):
    def test_every_target_is_built(self):
        for name in TARGETS:
            with self.subTest(target=name):
                path = os.path.join(WASM_DIR, name + ".wasm")
                self.assertTrue(os.path.exists(path), f"missing {name}.wasm — run web/build-wasm.sh")
                data = read_bytes(path)
                self.assertEqual(data[:4], b"\0asm", f"{name}.wasm has no wasm magic")
                self.assertGreater(len(data), 8 * 1024, f"{name}.wasm is suspiciously small ({len(data)} bytes)")
                self.assertLess(len(data), 4 * 1024 * 1024, f"{name}.wasm is too large")

    def test_exports(self):
        for name, required in TARGETS.items():
            path = os.path.join(WASM_DIR, name + ".wasm")
            if not os.path.exists(path):
                self.skipTest(f"{name}.wasm missing")
            exports = wasm_exports(read_bytes(path))
            with self.subTest(target=name):
                self.assertIn("memory", exports)
                for sym in required:
                    self.assertIn(sym, exports, f"{name}.wasm does not export {sym}")

    def test_web_harness_files(self):
        for rel in ["index.html", "game.js", "term.js", "cui.js", "build-wasm.sh", "wasm/bundle.js"]:
            self.assertTrue(os.path.exists(os.path.join(WEB, rel)), f"missing web/{rel}")
        html = read_text(os.path.join(WEB, "index.html"))
        for tag in ["wasm/bundle.js", "game.js", "term.js", "cui.js"]:
            self.assertIn(tag, html, f"index.html does not load {tag}")
        # the page must be openable from disk: no absolute or remote asset URLs
        for bad in ['src="/', "src='http", 'href="http', 'fetch("http']:
            self.assertNotIn(bad, html)
        bundle = read_text(os.path.join(WEB, "wasm", "bundle.js"))
        self.assertIn("window.CP_WASM_B64", bundle)
        for name in TARGETS:
            self.assertIn(f'"{name}"', bundle, f"bundle.js is missing {name}")

    def test_doom_wad_asset(self):
        path = os.path.join(WASM_DIR, "doom1.wad")
        self.assertTrue(os.path.exists(path), "missing web/wasm/doom1.wad (shareware v1.9)")
        data = read_bytes(path)
        self.assertEqual(len(data), 4196020)
        self.assertEqual(data[:4], b"IWAD")
        import hashlib
        self.assertEqual(hashlib.md5(data).hexdigest(), "f0cefca49926d00903cf57551d901abe")
        html = read_text(os.path.join(WEB, "index.html"))
        self.assertIn("id: 'doom'", html)
        self.assertIn("wasm: 'doom'", html)
    def test_formula_is_the_3d_port(self):
        path = os.path.join(WASM_DIR, "formula.wasm")
        if not os.path.exists(path):
            self.skipTest("formula.wasm missing")
        exports = wasm_exports(read_bytes(path))
        for sym in ("cp_mode", "cp_speed", "cp_yaw", "cp_lat", "cp_turn"):
            self.assertIn(sym, exports, f"formula.wasm does not export {sym}")
        script = read_text(os.path.join(WEB, "build-wasm.sh"))
        self.assertIn("formula_core.cp", script)
        self.assertIn("extract_lowered.py", script)
        self.assertNotIn("top-down build", script)
        wrapper = read_text(os.path.join(ROOT, "games", "formula-cplus", "wasm", "formula_wasm.cp"))
        self.assertIn("if (held & (CPK_A | CPK_LEFT)) steer += 1.0f;", wrapper)
        self.assertIn("if (held & (CPK_D | CPK_RIGHT)) steer -= 1.0f;", wrapper)
        render_hp = read_text(os.path.join(ROOT, "games", "formula-cplus", "src", "render.hp"))
        self.assertIn("float z = za + beta * dz1 + (1.0f - alpha - beta) * dz2;", render_hp)

    def test_build_script_lowers_modern_cplus(self):
        script = read_text(os.path.join(WEB, "build-wasm.sh"))
        for needle in ["--emit-c", "--target=wasm32", "wasm_libc.c", "src/main.cp"]:
            self.assertIn(needle, script, f"build-wasm.sh does not reference {needle}")
        self.assertNotIn("emcc", script.replace("emscripten", ""), "wasm build must not depend on emscripten")

    def test_cgimp_browser_smoke(self):
        chrome_candidates = [
            os.environ.get("CHROME_PATH"),
            "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
            "/Applications/Chromium.app/Contents/MacOS/Chromium",
            "/usr/bin/google-chrome",
            "/usr/bin/chromium",
            "/usr/bin/chromium-browser",
        ]
        if not any(c and os.path.exists(c) for c in chrome_candidates):
            self.skipTest("Chrome/Chromium not installed")
        script = os.path.join(ROOT, "tests", "wasm", "cgimp_browser.mjs")
        proc = subprocess.run([shutil.which("node") or "node", script, ROOT], capture_output=True, text=True, timeout=120)
        self.assertEqual(proc.returncode, 0, f"cgimp browser smoke failed:\n{proc.stdout}\n{proc.stderr}")
        self.assertIn("all cgimp browser checks passed", proc.stdout)

    def test_cody_browser_smoke(self):
        chrome_candidates = [
            os.environ.get("CHROME_PATH"),
            "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
            "/Applications/Chromium.app/Contents/MacOS/Chromium",
            "/usr/bin/google-chrome",
            "/usr/bin/chromium",
            "/usr/bin/chromium-browser",
        ]
        if not any(c and os.path.exists(c) for c in chrome_candidates):
            self.skipTest("Chrome/Chromium not installed")
        script = os.path.join(ROOT, "tests", "wasm", "cody_browser.mjs")
        proc = subprocess.run([shutil.which("node") or "node", script, ROOT], capture_output=True, text=True, timeout=180)
        self.assertEqual(proc.returncode, 0, f"cody browser smoke failed:\n{proc.stdout}\n{proc.stderr}")
        self.assertIn("all cody browser checks passed", proc.stdout)

    def test_code_editor_browser_smoke(self):
        chrome_candidates = [
            os.environ.get("CHROME_PATH"),
            "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
            "/Applications/Chromium.app/Contents/MacOS/Chromium",
            "/usr/bin/google-chrome",
            "/usr/bin/chromium",
            "/usr/bin/chromium-browser",
        ]
        if not any(c and os.path.exists(c) for c in chrome_candidates):
            self.skipTest("Chrome/Chromium not installed")
        script = os.path.join(ROOT, "tests", "wasm", "code_editor_browser.mjs")
        proc = subprocess.run([shutil.which("node") or "node", script, ROOT], capture_output=True, text=True, timeout=180)
        self.assertEqual(proc.returncode, 0, f"code-editor browser smoke failed:\n{proc.stdout}\n{proc.stderr}")
        self.assertIn("all code-editor browser checks passed", proc.stdout)

    def test_games_browser_smoke(self):
        chrome_candidates = [
            os.environ.get("CHROME_PATH"),
            "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
            "/Applications/Chromium.app/Contents/MacOS/Chromium",
            "/usr/bin/google-chrome",
            "/usr/bin/chromium",
            "/usr/bin/chromium-browser",
        ]
        if not any(c and os.path.exists(c) for c in chrome_candidates):
            self.skipTest("Chrome/Chromium not installed")
        script = os.path.join(ROOT, "tests", "wasm", "games_browser.mjs")
        proc = subprocess.run([shutil.which("node") or "node", script, ROOT], capture_output=True, text=True, timeout=240)
        self.assertEqual(proc.returncode, 0, f"games browser smoke failed:\n{proc.stdout}\n{proc.stderr}")
        self.assertIn("all games browser checks passed", proc.stdout)

    def test_tools_browser_smoke(self):
        chrome_candidates = [
            os.environ.get("CHROME_PATH"),
            "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
            "/Applications/Chromium.app/Contents/MacOS/Chromium",
            "/usr/bin/google-chrome",
            "/usr/bin/chromium",
            "/usr/bin/chromium-browser",
        ]
        if not any(c and os.path.exists(c) for c in chrome_candidates):
            self.skipTest("Chrome/Chromium not installed")
        script = os.path.join(ROOT, "tests", "wasm", "tools_browser.mjs")
        proc = subprocess.run([shutil.which("node") or "node", script, ROOT], capture_output=True, text=True, timeout=180)
        self.assertEqual(proc.returncode, 0, f"tools browser smoke failed:\n{proc.stdout}\n{proc.stderr}")
        self.assertIn("all tools browser checks passed", proc.stdout)

    def test_cui_browser_smoke(self):
        chrome_candidates = [
            os.environ.get("CHROME_PATH"),
            "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
            "/Applications/Chromium.app/Contents/MacOS/Chromium",
            "/usr/bin/google-chrome",
            "/usr/bin/chromium",
            "/usr/bin/chromium-browser",
        ]
        if not any(c and os.path.exists(c) for c in chrome_candidates):
            self.skipTest("Chrome/Chromium not installed")
        script = os.path.join(ROOT, "tests", "wasm", "cui_browser.mjs")
        proc = subprocess.run([shutil.which("node") or "node", script, ROOT], capture_output=True, text=True, timeout=180)
        self.assertEqual(proc.returncode, 0, f"cui browser smoke failed:\n{proc.stdout}\n{proc.stderr}")
        self.assertIn("all cui browser checks passed", proc.stdout)

    def test_node_smoke(self):
        node = shutil.which("node")
        if not node:
            self.skipTest("node not installed")
        smoke = os.path.join(ROOT, "tests", "wasm", "smoke.mjs")
        proc = subprocess.run([node, smoke, WASM_DIR], capture_output=True, text=True, timeout=420)
        self.assertEqual(proc.returncode, 0, f"smoke failed:\n{proc.stdout}\n{proc.stderr}")
        self.assertIn("all wasm smoke checks passed", proc.stdout)
        self.assertEqual(proc.stdout.count("FAIL"), 0, proc.stdout)


if __name__ == "__main__":
    unittest.main()
