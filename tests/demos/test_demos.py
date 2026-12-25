#!/usr/bin/env python3
"""End-to-end tests for the C+ language demos (apps/demos/A_hello ... P_std_library).

Run:
    python3 -m pytest tests/demos -q
or:
    python3 -m unittest discover -s tests/demos -t tests/demos -p 'test_*.py' -v

The suite builds every demo with apps/demos/build.sh (honoring $CPLUS, release mode)
and then runs each binary, asserting real output.  Demo B intentionally
triggers an out-of-bounds read and must abort with the C+ bounds diagnostic.
"""
import os
import platform
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEMOS = ROOT / "apps" / "demos"
BIN = DEMOS / "bin"
DIST = ROOT / "apps" / "demos" / "dist"

EXPECTED = {
    "A_hello": "Hello from C+\n",
    "C_resource": (
        "normal return\nclose log\nrun(0)=0\n"
        "early return\nclose log\nrun(1)=1\n"
    ),
    "D_class": (
        "after damage: 70\nafter heal: 80\nthrough pointer: 75\n"
    ),
    "F_concurrency": "counter=150000\n",
    "G_borrow": "borrowed value: 42\nowner still alive\ndrop slot 42\n",
    "H_allocation_borrow": "len=4 total=100\n",
    "I_raii_safe": "drop 1\ndrop 2\ndrop 3\ndrop 2\nearly=-1\n",
    "J_modern_io": (
        "enter count ratio label:count= 7 ratio= 2.5 "
        "label= demo values.len= 3"
    ),
    "K_state_class": "count= 3 average= 8",
    "L_class_lifecycle": "total 10drop point 10",
    "M_default_args": "first 10 default 6 partial 9",
    "N_range_for": "total 60buffer.len 3",
    "O_extensions": "counter 15",
    "P_std_library": "language C+ scores 2 20\n",
}

ALL_DEMOS = [
    "A_hello", "B_bounds", "C_resource", "D_class", "E_networking",
    "F_concurrency", "G_borrow", "H_allocation_borrow", "I_raii_safe",
    "J_modern_io", "K_state_class", "L_class_lifecycle", "M_default_args",
    "N_range_for", "O_extensions", "P_std_library",
]


def run_demo(name):
    stdin_path = DEMOS / f"{name}.stdin"
    if stdin_path.exists():
        return subprocess.run(
            [str(BIN / name)], stdin=stdin_path.open("rb"),
            capture_output=True, timeout=60,
        )
    return subprocess.run([str(BIN / name)], capture_output=True, timeout=60)


class DemoBuildTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.run(
            ["bash", str(DEMOS / "build.sh"), "--release"],
            cwd=DEMOS, check=True, capture_output=True, timeout=600,
        )

    def test_01_all_binaries_built(self):
        for name in ALL_DEMOS:
            with self.subTest(demo=name):
                self.assertTrue((BIN / name).is_file(), f"missing binary {name}")

    def test_02_dist_binaries_on_macos_arm64(self):
        if platform.system() != "Darwin" or platform.machine() != "arm64":
            self.skipTest("apps/demos/dist macOS arm64 binaries only built on Apple Silicon")
        for name in ALL_DEMOS:
            binary = DIST / f"{name}-macos-arm64"
            with self.subTest(demo=name):
                self.assertTrue(binary.is_file(), f"missing {binary}")
                self.assertTrue(os.access(binary, os.X_OK), f"not executable: {binary}")


class DemoOutputTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.run(
            ["bash", str(DEMOS / "build.sh"), "--release"],
            cwd=DEMOS, check=True, capture_output=True, timeout=600,
        )

    def _assert_exact(self, name):
        proc = run_demo(name)
        self.assertEqual(proc.returncode, 0, proc.stderr.decode(errors="replace"))
        self.assertEqual(proc.stdout.decode(), EXPECTED[name])

    def test_A_hello(self):
        self._assert_exact("A_hello")

    def test_B_bounds_aborts_with_diagnostic(self):
        proc = run_demo("B_bounds")
        self.assertNotEqual(proc.returncode, 0, "out-of-bounds read must abort")
        stderr = proc.stderr.decode(errors="replace")
        self.assertIn("outside the bounds of 'samples'", stderr)
        self.assertIn("valid: 30", proc.stdout.decode())
        self.assertNotIn("this line must not be reached", proc.stdout.decode())

    def test_C_resource(self):
        self._assert_exact("C_resource")

    def test_D_class(self):
        self._assert_exact("D_class")

    def test_E_networking(self):
        proc = run_demo("E_networking")
        self.assertEqual(proc.returncode, 0, proc.stderr.decode(errors="replace"))
        out = proc.stdout.decode()
        for token in (
            "listening on 127.0.0.1:",
            "server received: GET / HTTP/1.0",
            "client received: HTTP/1.0 200 OK",
            "server closing connection",
        ):
            self.assertIn(token, out)

    def test_F_concurrency(self):
        self._assert_exact("F_concurrency")

    def test_G_borrow(self):
        self._assert_exact("G_borrow")

    def test_H_allocation_borrow(self):
        self._assert_exact("H_allocation_borrow")

    def test_I_raii_safe(self):
        self._assert_exact("I_raii_safe")

    def test_J_modern_io(self):
        self._assert_exact("J_modern_io")

    def test_K_state_class(self):
        self._assert_exact("K_state_class")

    def test_L_class_lifecycle(self):
        self._assert_exact("L_class_lifecycle")

    def test_M_default_args(self):
        self._assert_exact("M_default_args")

    def test_N_range_for(self):
        self._assert_exact("N_range_for")

    def test_O_extensions(self):
        self._assert_exact("O_extensions")

    def test_P_std_library(self):
        self._assert_exact("P_std_library")


class DemoHarnessTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.run(
            ["bash", str(DEMOS / "build.sh"), "--release"],
            cwd=DEMOS, check=True, capture_output=True, timeout=600,
        )

    def test_run_all_reports_all_pass(self):
        proc = subprocess.run(
            ["bash", str(DEMOS / "run_all.sh"), "--no-build"],
            cwd=DEMOS, capture_output=True, timeout=300,
        )
        out = proc.stdout.decode(errors="replace")
        self.assertEqual(proc.returncode, 0, out + proc.stderr.decode(errors="replace"))
        self.assertIn("16 passed, 0 failed", out)
        for name in ALL_DEMOS:
            self.assertIn(f"ok   {name}", out)

    def test_run_demos_wrapper_runs_single_demo(self):
        proc = subprocess.run(
            ["bash", str(DEMOS / "run_demos.sh"), "--no-build", "A_hello"],
            cwd=DEMOS, capture_output=True, timeout=120,
        )
        out = proc.stdout.decode(errors="replace")
        self.assertEqual(proc.returncode, 0, out + proc.stderr.decode(errors="replace"))
        self.assertIn("ok   A_hello", out)
        self.assertIn("1 passed, 0 failed", out)

    def test_constant_out_of_bounds_index_is_rejected_at_compile_time(self):
        cplus = os.environ.get("CPLUS")
        if not cplus:
            sdk = Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+"
            cplus = str(sdk) if sdk.exists() else "c+"
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "badconst.c"
            src.write_text(
                "#include <stdio.h>\n"
                "int main(void) {\n"
                "    int samples[4] = {10, 20, 30, 40};\n"
                "    printf(\"%d\\n\", samples[9]);\n"
                "    return 0;\n"
                "}\n"
            )
            proc = subprocess.run(
                [cplus, "build", str(src), "-o", str(Path(tmp) / "badconst")],
                capture_output=True, timeout=120,
            )
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn(
                "constant array index 9 is outside the bounds of 'samples'",
                proc.stderr.decode(errors="replace"),
            )


if __name__ == "__main__":
    unittest.main(verbosity=2)
