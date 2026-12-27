"""Headless end-to-end tests for the Fleam IDE core: buffers, undo/redo,
find, replace, folder search, completion, hover, go-to-definition, project
actions, keymap dispatch and compiler diagnostics."""
import pathlib
import subprocess
import unittest

from fleam_harness import BIN, DEMO, Session, TempProject, binary, env_with_tools


class Selftest(unittest.TestCase):
    def test_builtin_selftest(self):
        r = subprocess.run([str(binary()), "--selftest"], capture_output=True, text=True, timeout=120, env=env_with_tools())
        self.assertEqual(r.returncode, 0, r.stdout[-2000:])
        lines = [l for l in r.stdout.splitlines() if l.startswith("PASS ")]
        self.assertGreaterEqual(len(lines), 80)
        self.assertIn('"fail":0', r.stdout)


class Editing(unittest.TestCase):
    def setUp(self):
        self.proj = TempProject()
        self.s = Session()
        self.s.cmd("root " + str(self.proj.path))

    def tearDown(self):
        self.s.close()
        self.proj.cleanup()

    def test_open_type_save_roundtrip(self):
        f = self.proj.write("a.cp", "int main(void) {\n    return 0;\n}\n")
        r = self.s.cmd("open a.cp")
        self.assertTrue(r["ok"])
        st = self.s.cmd("state")
        self.assertFalse(st["dirty"])
        self.assertEqual(st["lines"], 4)
        self.assertEqual(st["lang"], "C+")
        self.s.cmd("goto 2:5")
        self.s.cmd("type int x = 41;")
        st = self.s.cmd("state")
        self.assertTrue(st["dirty"])
        self.assertEqual((st["line"], st["col"]), (2, 16))
        r = self.s.cmd("key ctrl+s")
        self.assertEqual(r["action"], "save")
        self.assertFalse(self.s.cmd("state")["dirty"])
        self.assertIn("int x = 41;", f.read_text())
        self.assertIn("    int x = 41;return 0;", f.read_text())

    def test_backspace_delete_enter_tab(self):
        self.proj.write("b.cp", "abc\ndef\n")
        self.s.cmd("open b.cp")
        self.s.cmd("goto 1:4")
        self.s.cmd("backspace")
        self.assertEqual(self.s.cmd("text")["text"], "ab\ndef\n")
        self.s.cmd("deletech")
        self.assertEqual(self.s.cmd("text")["text"], "abdef\n")
        self.s.cmd("backspace")
        self.s.cmd("type \\n")
        self.assertEqual(self.s.cmd("text")["text"], "a\ndef\n")
        self.s.cmd("goto 1:1")
        self.s.cmd("tab")
        self.assertEqual(self.s.cmd("text")["text"], "    a\ndef\n")
        self.s.cmd("goto 1:5")
        self.s.cmd("shifttab")
        self.assertEqual(self.s.cmd("text")["text"], "a\ndef\n")

    def test_undo_redo_via_keys(self):
        self.proj.write("u.cp", "one\n")
        self.s.cmd("open u.cp")
        self.s.cmd("goto 1:4")
        self.s.cmd("type two")
        self.assertEqual(self.s.cmd("text")["text"], "onetwo\n")
        self.assertEqual(self.s.cmd("key ctrl+z")["action"], "undo")
        self.assertEqual(self.s.cmd("text")["text"], "one\n")
        self.s.cmd("key ctrl+z")
        self.s.cmd("key ctrl+y")
        self.assertEqual(self.s.cmd("text")["text"], "onetwo\n")
        self.s.cmd("key ctrl+z")
        self.s.cmd("type 1")
        self.s.cmd("key ctrl+y")
        self.assertEqual(self.s.cmd("text")["text"], "one1\n")  # redo stack cleared by the new edit

    def test_selection_cut_copy_paste(self):
        self.proj.write("s.cp", "alpha beta gamma\n")
        self.s.cmd("open s.cp")
        self.s.cmd("goto 1:1")
        self.s.cmd("select 1:6")
        st = self.s.cmd("state")
        self.assertEqual(st["sel"], 5)
        self.assertEqual(self.s.cmd("key ctrl+x")["action"], "cut")
        self.assertEqual(self.s.cmd("text")["text"], " beta gamma\n")
        self.s.cmd("goto 1:1")
        self.s.cmd("key ctrl+v")
        self.assertEqual(self.s.cmd("text")["text"], "alpha beta gamma\n")
        self.s.cmd("goto 1:7")
        self.s.cmd("select 1:11")
        self.s.cmd("key ctrl+c")
        self.s.cmd("goto 1:1")
        self.s.cmd("key ctrl+v")
        self.assertEqual(self.s.cmd("text")["text"], "betaalpha beta gamma\n")

    def test_indent_selection_tab_shift_tab(self):
        self.proj.write("t.cp", "a\nb\nc\n")
        self.s.cmd("open t.cp")
        self.s.cmd("goto 1:1")
        self.s.cmd("select 3:2")
        self.assertEqual(self.s.cmd("key tab")["action"], "tab")
        self.assertEqual(self.s.cmd("text")["text"], "    a\n    b\n    c\n")
        st = self.s.cmd("state")
        self.s.cmd("goto 1:1")
        self.s.cmd("select 3:6")
        self.s.cmd("shifttab")
        self.assertEqual(self.s.cmd("text")["text"], "a\nb\nc\n")

    def test_tabs_new_close(self):
        self.proj.write("a.cp", "a\n")
        self.proj.write("b.cp", "b\n")
        self.s.cmd("open a.cp")
        self.s.cmd("open b.cp")
        self.s.cmd("open a.cp")
        st = self.s.cmd("state")
        self.assertEqual(st["tabs"], 2)
        self.assertTrue(st["path"].endswith("a.cp"))
        self.assertEqual(self.s.cmd("key ctrl+w")["action"], "close_tab")
        st = self.s.cmd("state")
        self.assertEqual(st["tabs"], 1)
        self.assertTrue(st["path"].endswith("b.cp"))
        self.assertEqual(self.s.cmd("key ctrl+n")["action"], "new_file")
        self.assertFalse(self.s.cmd("key ctrl+f12")["ok"])


class FindReplace(unittest.TestCase):
    def setUp(self):
        self.proj = TempProject()
        self.s = Session()
        self.s.cmd("root " + str(self.proj.path))

    def tearDown(self):
        self.s.close()
        self.proj.cleanup()

    def test_find_highlights_and_navigation(self):
        self.proj.write("counts.cp", "count = 1\nCount = 2\ncount = 3\ndiscount = 4\n")
        self.s.cmd("open counts.cp")
        r = self.s.cmd("find count")
        self.assertTrue(r["ok"])
        self.assertEqual(r["hits"], 4)  # case-insensitive
        self.assertEqual((r["line"], r["col"]), (1, 1))
        self.assertEqual(self.s.cmd("key F3")["action"], "find_next")
        st = self.s.cmd("state")
        self.assertEqual(st["line"], 2)
        self.assertEqual(self.s.cmd("key shift+F3")["action"], "find_prev")
        self.assertEqual(self.s.cmd("state")["line"], 1)
        r = self.s.cmd("find_cs count")
        self.assertEqual(r["hits"], 3)
        self.assertEqual((r["line"], r["col"]), (3, 1))  # the capitalised Count on line 2 is skipped

    def test_replace_one_and_all_single_undo(self):
        self.proj.write("counts.cp", "count = 1\ncount = 2\ncount = 3\n")
        self.s.cmd("open counts.cp")
        self.s.cmd("find count")
        self.s.cmd("replace_with total")
        self.s.cmd("replace_one")
        self.assertEqual(self.s.cmd("text")["text"], "total = 1\ncount = 2\ncount = 3\n")
        r = self.s.cmd("replace_all")
        self.assertEqual(self.s.cmd("text")["text"], "total = 1\ntotal = 2\ntotal = 3\n")
        self.s.cmd("key ctrl+z")
        self.assertEqual(self.s.cmd("text")["text"], "total = 1\ncount = 2\ncount = 3\n")

    def test_find_replace_in_one_command(self):
        self.proj.write("counts.cp", "alpha beta alpha\n")
        self.s.cmd("open counts.cp")
        r = self.s.cmd("find_replace alpha omega")
        self.assertEqual(r["replaced"], 2)
        self.assertEqual(self.s.cmd("text")["text"], "omega beta omega\n")

    def test_find_in_folder(self):
        self.s.cmd("open counts.cp")
        self.proj.write("a.cp", "needle one\nnothing\nneedle two\n")
        self.proj.write("sub/b.hp", "int needle(void) { return 0; }\n")
        self.proj.write(".hidden.cp", "needle hidden\n")
        r = self.s.cmd("find_folder needle")
        self.assertTrue(r["ok"])
        files = [(h["file"], h["line"]) for h in r["hits"]]
        self.assertEqual(len(files), 3)
        self.assertIn(("a.cp", 1), files)
        self.assertIn(("a.cp", 3), files)
        self.assertIn(("sub/b.hp", 1), files)
        for h in r["hits"]:
            self.assertIn("needle", h["preview"])
        idx = next(i for i, (f, l) in enumerate(files, 1) if (f, l) == ("sub/b.hp", 1))
        r = self.s.cmd(f"hit {idx}")
        self.assertTrue(r["ok"])
        self.assertEqual(r["line"], 1)
        self.assertTrue(r["path"].endswith("sub/b.hp"))


class Navigation(unittest.TestCase):
    def setUp(self):
        self.proj = TempProject()
        self.proj.write("geom.hp", "/* A point in the plane. */\ntypedef struct Point {\n    int x;\n    int y;\n} Point;\n\n/* Adds two integers. */\nstatic int add(int a, int b) {\n    return a + b;\n}\n\n/* Returns n!. */\nstatic int factorial(int n) {\n    int r = 1;\n    for (int i = 2; i <= n; i++) r *= i;\n    return r;\n}\n")
        self.proj.write("main.cp", '#include "geom.hp"\nint main(void) {\n    Point p;\n    p.x = add(1, 2);\n    add(3, 4);\n    return p.x;\n}\n')
        self.s = Session()
        self.s.cmd("root " + str(self.proj.path))
        self.s.cmd("open main.cp")

    def tearDown(self):
        self.s.close()
        self.proj.cleanup()

    def test_goto_definition_and_back(self):
        self.s.cmd("goto 4:12")
        r = self.s.cmd("key F12")
        self.assertEqual(r["action"], "goto_def")
        st = self.s.cmd("state")
        self.assertTrue(st["path"].endswith("geom.hp"))
        self.assertEqual(st["line"], 8)
        r = self.s.cmd("key alt+left")
        self.assertEqual(r["action"], "back")
        st = self.s.cmd("state")
        self.assertTrue(st["path"].endswith("main.cp"))

    def test_hover_shows_declaration_and_doc(self):
        self.s.cmd("goto 4:12")
        r = self.s.cmd("hover")
        self.assertTrue(r["ok"])
        self.assertIn("add", r["text"])
        self.assertIn("Adds two integers", r["text"])
        self.s.cmd("goto 3:7")
        r = self.s.cmd("hover")
        self.assertTrue(r["ok"])
        self.assertIn("A point in the plane", r["text"])

    def test_completion_prefix_and_accept(self):
        self.s.cmd("goto 5:7")  # right after "ad" in "    add(3, 4);"
        r = self.s.cmd("key ctrl+space")
        self.assertEqual(r["action"], "complete")
        r = self.s.cmd("complete")
        labels = [c["label"] for c in r["cands"]]
        self.assertIn("add", labels)
        self.assertTrue(all(l.lower().startswith("ad") for l in labels), labels)
        detail = [c["detail"] for c in r["cands"] if c["label"] == "add"][0]
        self.assertIn("static int add", detail)
        self.s.cmd("accept")
        self.assertIn("    addd(3, 4);", self.s.cmd("text")["text"])

    def test_completion_fields_after_dot(self):
        self.s.cmd("goto 4:7")  # right after "p."
        r = self.s.cmd("complete")
        fields = [c["label"] for c in r["cands"] if c["kind"] == "field"]
        self.assertEqual(sorted(fields), ["x", "y"])

    def test_completion_tab_accepts(self):
        self.s.cmd("goto 5:1")
        self.s.cmd("type fac")
        r = self.s.cmd("complete")
        labels = [c["label"] for c in r["cands"]]
        self.assertIn("factorial", labels)
        self.assertEqual(self.s.cmd("key tab")["action"], "tab")
        self.assertIn("factorial    add(3, 4);", self.s.cmd("text")["text"])

    def test_symbols_index(self):
        r = self.s.cmd("symbols")
        names = {s["name"]: s for s in r["syms"]}
        self.assertEqual(names["Point"]["kind"], "struct")
        self.assertEqual(names["add"]["kind"], "fn")
        self.assertEqual(names["p"]["kind"], "var")


class ProjectActions(unittest.TestCase):
    def setUp(self):
        self.proj = TempProject()
        self.proj.write("keep.cp", "int main(void) { return 0; }\n")
        self.s = Session()
        self.s.cmd("root " + str(self.proj.path))

    def tearDown(self):
        self.s.close()
        self.proj.cleanup()

    def test_create_rename_delete_and_tree(self):
        r = self.s.cmd("newfile fresh.cp")
        self.assertTrue(r["ok"])
        self.assertTrue((self.proj.path / "fresh.cp").exists())
        self.assertTrue(self.s.cmd("state")["path"].endswith("fresh.cp"))
        self.s.cmd("mkdir src")
        self.assertTrue((self.proj.path / "src").is_dir())
        r = self.s.cmd("tree")
        names = [e["name"] for e in r["entries"]]
        self.assertIn("src", names)
        self.assertIn("fresh.cp", names)
        self.assertTrue(r["entries"][0]["dir"], "folders come first")
        self.assertFalse(self.s.cmd("newfile fresh.cp")["ok"])  # never overwrite
        self.assertTrue(self.s.cmd("rename fresh.cp renamed.cp")["ok"])
        self.assertTrue((self.proj.path / "renamed.cp").exists())
        self.assertFalse((self.proj.path / "fresh.cp").exists())
        self.assertTrue(self.s.cmd("state")["path"].endswith("renamed.cp"))
        self.assertTrue(self.s.cmd("delete renamed.cp")["ok"])
        self.assertFalse((self.proj.path / "renamed.cp").exists())
        self.assertEqual(self.s.cmd("state")["tabs"], 0)

    def test_tree_expand_collapse(self):
        self.proj.write("src/x.cp", "int x;\n")
        self.s.cmd("root " + str(self.proj.path))
        names = [e["name"] for e in self.s.cmd("tree")["entries"]]
        self.assertNotIn("x.cp", names)
        self.s.cmd("treetoggle src")
        names = [e["name"] for e in self.s.cmd("tree")["entries"]]
        self.assertIn("x.cp", names)
        self.s.cmd("treetoggle src")
        names = [e["name"] for e in self.s.cmd("tree")["entries"]]
        self.assertNotIn("x.cp", names)

    def test_breakpoints_toggle_f9(self):
        self.s.cmd("open keep.cp")
        self.s.cmd("goto 1:1")
        r = self.s.cmd("key F9")
        self.assertEqual(r["action"], "breakpoint_toggle")
        self.assertEqual(self.s.cmd("breakpoint 1")["bps"], [])
        self.assertEqual(self.s.cmd("breakpoint 3")["bps"], [3])
        self.assertEqual(self.s.cmd("key F9")["action"], "breakpoint_toggle")


class DiagnosticsAndKeys(unittest.TestCase):
    def setUp(self):
        self.proj = TempProject()
        self.s = Session(env=env_with_tools())

    def start(self):
        return self.s.cmd("root " + str(self.proj.path))

    def tearDown(self):
        self.s.close()
        self.proj.cleanup()

    def test_check_marks_errors_inline(self):
        self.proj.write("bad.cp", "int main(void) {\n    return missing_name;\n}\n")
        self.start()
        self.s.cmd("open bad.cp")
        r = self.s.cmd("key F7")
        self.assertEqual(r["action"], "check")
        st = self.s.cmd("waitidle 20000")
        self.assertEqual(st["proc"], 0)
        d = self.s.cmd("diags")
        self.assertEqual(len(d["diags"]), 1)
        g = d["diags"][0]
        self.assertEqual(g["line"], 2)
        self.assertGreater(g["col"], 0)
        self.assertEqual(g["sev"], 0)
        self.assertIn("missing_name", g["msg"])
        con = self.s.cmd("console")["text"]
        self.assertIn("c+ check", con)
        self.assertIn("error:", con)
        st = self.s.cmd("state")
        self.assertEqual(st["ndiags"], 1)

    def test_run_action_and_console(self):
        self.proj.write("hi.cp", '#include <stdio.h>\nint main(void) { printf("hello fleam\\n"); return 0; }\n')
        self.start()
        self.s.cmd("open hi.cp")
        self.assertEqual(self.s.cmd("key F5")["action"], "run")
        st = self.s.cmd("waitidle 30000")
        self.assertEqual(st["proc"], 0)
        con = self.s.cmd("console")["text"]
        self.assertIn("hello fleam", con)
        self.assertIn("exit 0", con)

    def test_clean_check_has_no_diagnostics(self):
        self.proj.write("ok.cp", "int main(void) { return 0; }\n")
        self.start()
        self.s.cmd("open ok.cp")
        self.s.cmd("action check")
        self.s.cmd("waitidle 20000")
        self.assertEqual(self.s.cmd("diags")["diags"], [])

    def test_custom_commands_from_config(self):
        self.proj.write(".fleam.json", '{"run": "echo custom-command-{name} {file}"}')
        self.proj.write("x.cp", "int main(void) { return 0; }\n")
        self.start()
        self.s.cmd("open x.cp")
        self.s.cmd("action run")
        self.s.cmd("waitidle 10000")
        con = self.s.cmd("console")["text"]
        self.assertIn("custom-command-", con)
        self.assertIn("x.cp", con)

    def test_keymap_actions(self):
        self.proj.write("k.cp", "int main(void) { return 0; }\n")
        self.start()
        self.s.cmd("open k.cp")
        expectations = {
            "ctrl+s": "save", "ctrl+w": "close_tab", "ctrl+n": "new_file", "F2": "rename",
            "ctrl+f": "find", "ctrl+h": "replace", "ctrl+shift+f": "find_folder",
            "F3": "find_next", "shift+F3": "find_prev", "F7": "check", "F8": "test",
            "F5": "run", "F6": "debug_toggle", "F9": "breakpoint_toggle", "F10": "step_over",
            "F11": "step_into", "shift+F11": "step_out", "shift+F5": "stop",
            "ctrl+z": "undo", "ctrl+y": "redo", "ctrl+x": "cut", "ctrl+c": "copy", "ctrl+v": "paste",
            "F1": "hover", "F12": "goto_def", "alt+left": "back", "ctrl+space": "complete",
            "ctrl+q": "quit", "ctrl+o": "open_folder",
        }
        for chord, action in expectations.items():
            r = self.s.cmd("key " + chord)
            self.assertTrue(r["ok"], chord)
            self.assertEqual(r["action"], action, chord)

    def test_unknown_commands_and_chords(self):
        r = self.s.cmd("banana")
        self.assertFalse(r["ok"])
        r = self.s.cmd("key ctrl+shift+9")
        self.assertFalse(r["ok"])

    def test_state_after_close(self):
        self.s.cmd("close")
        st = self.s.cmd("state")
        self.assertEqual(st["path"], "")
        self.assertEqual(st["tabs"], 0)


class DemoProject(unittest.TestCase):
    def test_demo_runs_and_checks(self):
        proj = TempProject()
        for f in DEMO.iterdir():
            if f.is_file() and f.suffix in (".cp", ".hp", ".json"):
                (proj.path / f.name).write_text(f.read_text())
        s = Session(env=env_with_tools())
        try:
            r = s.cmd("root " + str(proj.path))
            self.assertEqual(r["kind"], "C+")
            s.cmd("open main.cp")
            s.cmd("action check")
            s.cmd("waitidle 20000")
            self.assertEqual(s.cmd("diags")["diags"], [])
            s.cmd("action run")
            s.cmd("waitidle 30000")
            con = s.cmd("console")["text"]
            self.assertIn("120", con)  # 5! from the demo
            self.assertIn("max = 7", con)
        finally:
            s.close()
            proj.cleanup()


if __name__ == "__main__":
    unittest.main()
