"""Debugger tests for Fleam IDE: F9 breakpoints in the margin, F6 to build
with symbols and launch lldb-dap over DAP, the call stack, variables and
expression evaluation, F10 step-over, continue and stop."""
import unittest

from fleam_harness import DEMO, Session, TempProject, have_lldb_dap


class DebugSession(unittest.TestCase):
    def setUp(self):
        if not have_lldb_dap():
            self.skipTest("lldb-dap is not installed")
        self.proj = TempProject()
        for f in DEMO.iterdir():
            if f.is_file() and f.suffix in (".cp", ".hp", ".json"):
                (self.proj.path / f.name).write_text(f.read_text())
        self.s = Session()
        self.s.cmd("root " + str(self.proj.path))
        self.s.cmd("open main.cp")

    def tearDown(self):
        try:
            self.s.cmd("action stop")
        except Exception:
            pass
        self.s.close()
        self.proj.cleanup()

    def test_breakpoint_stop_stack_variables_eval_step_continue(self):
        # F9 in the margin on line 7 (the for loop of main)
        self.s.cmd("goto 7:5")
        r = self.s.cmd("key F9")
        self.assertEqual(r["action"], "breakpoint_toggle")
        self.assertEqual(self.s.cmd("breakpoint 9")["bps"], [7, 9])
        self.assertEqual(self.s.cmd("breakpoint 9")["bps"], [7])
        # F6 builds with symbols and launches the debugger
        self.assertEqual(self.s.cmd("key F6")["action"], "debug_toggle")
        st = self.s.cmd("waitdebug 30000")
        self.assertEqual(st["state"], 4, "the debugger stopped at the breakpoint")
        self.assertTrue(st["stopped"])
        self.assertEqual(st["reason"], 1, "stopped because of a breakpoint")
        self.assertTrue(st["file"].endswith("main.cp"))
        self.assertEqual(st["line"], 7)
        names = [f["name"] for f in st["frames"]]
        self.assertIn("main", names)
        self.assertEqual(names[0], "main")
        # step over the for-init: line 8 is the loop body
        self.assertEqual(self.s.cmd("key F10")["action"], "step_over")
        st = self.s.cmd("waitdebug 8000")
        self.assertTrue(st["stopped"])
        self.assertEqual(st["reason"], 2, "stopped because of a step")
        self.assertEqual(st["line"], 8)
        vars_map = {v["name"]: v["value"] for v in st["vars"]}
        self.assertEqual(vars_map.get("i"), "0")
        # evaluate an expression in the stopped frame
        r = self.s.cmd("eval i + 41")
        self.assertIn("41", r["result"])
        # F6 continues; the program runs to the end
        self.assertEqual(self.s.cmd("key F6")["action"], "debug_toggle")
        st = self.s.cmd("waitdebug 10000")
        self.assertEqual(st["stopped"], 0)
        con = self.s.cmd("console")["text"]
        self.assertIn("[debug] running", con)
        self.assertIn("120", con)  # 5! printed by the debugged program
        self.assertIn("program finished", con)

    def test_breakpoint_in_library_file_and_step_out(self):
        # a breakpoint in the helper header: frames show factorial calling main
        self.s.cmd("open mathx.hp")
        self.s.cmd("goto 12:5")
        self.assertEqual(self.s.cmd("key F9")["action"], "breakpoint_toggle")
        self.s.cmd("open main.cp")
        self.s.cmd("key F6")
        st = self.s.cmd("waitdebug 30000")
        self.assertTrue(st["stopped"])
        self.assertTrue(st["file"].endswith("mathx.hp"))
        self.assertEqual(st["line"], 12)
        names = [f["name"] for f in st["frames"]]
        self.assertEqual(names[0], "factorial")
        self.assertIn("main", names)
        vars_map = {v["name"]: v["value"] for v in st["vars"]}
        self.assertIn("n", vars_map)
        # Shift+F11 steps out of factorial back into main
        self.assertEqual(self.s.cmd("key shift+F11")["action"], "step_out")
        st = self.s.cmd("waitdebug 8000")
        self.assertTrue(st["stopped"])
        self.assertEqual(st["frames"][0]["name"], "main")
        self.assertEqual(st["line"], 8)
        # Shift+F5 stops the debuggee and ends the session
        self.assertEqual(self.s.cmd("key shift+F5")["action"], "stop")
        self.s.cmd("sleep 200")
        self.assertEqual(self.s.cmd("debug_state")["state"], 0)

    def test_debug_build_failure_reports_diagnostics(self):
        self.s.cmd("goto 9:1")
        self.s.cmd("type oops ")
        self.s.cmd("key ctrl+s")
        self.s.cmd("key F6")
        st = self.s.cmd("waitdebug 20000")
        self.assertEqual(st["state"], 0)
        d = self.s.cmd("diags")
        self.assertGreaterEqual(len(d["diags"]), 1)
        con = self.s.cmd("console")["text"]
        self.assertIn("error", con)


if __name__ == "__main__":
    unittest.main()
