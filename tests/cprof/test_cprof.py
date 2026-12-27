#!/usr/bin/env python3
"""End-to-end tests for cprof — the sampling CPU profiler written in Modern C+.

Run with:  python3 -m pytest tests/cprof -q
       or  python3 -m unittest discover -s tests/cprof -v

The tests build the release binary (apps/cprof/bin/cprof +
libcprof_agent.dylib) and a deterministic CPU-burn fixture compiled with the
C+ compiler, then profile it the way a user would: text summary, call tree,
JSON, folded stacks, SVG flame graph, --top, --duration, --sampling and
--keep-samples. Zero network access.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cprof"
BIN = Path(os.environ.get("CPROF_BIN") or (PROJECT / "bin" / "cprof"))
FIXTURE_SRC = Path(__file__).resolve().parent / "fixtures" / "burn.cp"


def find_cplus():
    env = os.environ.get("CPLUS")
    if env and Path(env).exists():
        return env
    candidates = [
        Path.home() / ".capy/work/cplus-sdk-0.4.0/bin/c+",
        Path.home() / ".capy/work/cplus-sdk/bin/c+",
    ]
    for c in candidates:
        if c.exists():
            return str(c)
    return shutil.which("c+")


def ensure_binary():
    if BIN.exists() and Path(str(BIN) + "").exists() and (
        sys.platform != "darwin" or (PROJECT / "bin" / "libcprof_agent.dylib").exists()
    ):
        return
    subprocess.run(["bash", str(PROJECT / "build.sh")], cwd=str(PROJECT), check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


@unittest.skipUnless(sys.platform == "darwin",
                     "cprof sampling uses macOS-only APIs (agent dylib); the Linux build is CLI/selftest only")
class CprofTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_binary()
        cls.tmp = tempfile.mkdtemp(prefix="cprof-test-")
        cls.fixture = Path(cls.tmp) / "burn"
        cplus = find_cplus()
        if cplus is None:
            raise unittest.SkipTest("C+ compiler not found; cannot build the burn fixture")
        r = subprocess.run(
            [cplus, str(FIXTURE_SRC), "--release", "--default", "--no-werror",
             "--sanitize=none", "-o", str(cls.fixture)],
            cwd=cls.tmp, capture_output=True, text=True,
        )
        if r.returncode != 0 or not cls.fixture.exists():
            raise RuntimeError(f"failed to compile fixture: {r.stderr[-1000:]}")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def run_cprof(self, args, timeout=60, cwd=None):
        return subprocess.run(
            [str(BIN)] + [str(a) for a in args],
            cwd=cwd or self.tmp, capture_output=True, text=True, timeout=timeout,
        )

    def profile_fixture(self, extra=None, rounds=12):
        args = ["run"] + (extra or []) + [str(self.fixture), str(rounds)]
        return self.run_cprof(args)

    # ---------------- CLI basics ----------------

    def test_help(self):
        r = self.run_cprof(["--help"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("cprof", r.stdout)
        self.assertIn("cprof run", r.stdout)
        for opt in ("--top", "--duration", "--sampling", "--json", "--folded",
                    "--flamegraph", "--tree", "--selftest"):
            self.assertIn(opt, r.stdout)

    def test_version(self):
        r = self.run_cprof(["--version"])
        self.assertEqual(r.returncode, 0)
        self.assertRegex(r.stdout.strip(), r"^cprof \d+\.\d+\.\d+$")

    def test_selftest(self):
        r = self.run_cprof(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stderr)
        m = re.search(r"cprof --selftest: (\d+) checks passed", r.stdout)
        self.assertIsNotNone(m, r.stdout)
        self.assertGreaterEqual(int(m.group(1)), 30)
        self.assertNotIn("FAIL", r.stderr)

    def test_usage_errors(self):
        self.assertEqual(self.run_cprof([]).returncode, 2)
        self.assertEqual(self.run_cprof(["bogus"]).returncode, 2)
        self.assertEqual(self.run_cprof(["run"]).returncode, 2)
        self.assertEqual(self.run_cprof(["run", "--sampling", "0", str(self.fixture)]).returncode, 2)
        self.assertEqual(self.run_cprof(["run", "--sampling", "5xy", str(self.fixture)]).returncode, 2)
        self.assertEqual(self.run_cprof(["run", "--top", "0", str(self.fixture)]).returncode, 2)
        self.assertEqual(self.run_cprof(["run", "--duration", "-1", str(self.fixture)]).returncode, 2)
        self.assertEqual(self.run_cprof(["run", "--nonsense", str(self.fixture)]).returncode, 2)
        self.assertEqual(self.run_cprof(["run", "--top"]).returncode, 2)

    def test_missing_program(self):
        r = self.run_cprof(["run", "/definitely/not/a/program"])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("cannot execute", r.stderr + r.stdout)

    # ---------------- text report ----------------

    def test_text_report(self):
        r = self.profile_fixture(rounds=12)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("cprof 0.1.0", out)
        self.assertIn("Functions (top", out)
        self.assertIn("Incl%", out)
        for fn in ("main", "work_alpha", "work_beta", "burn_leaf_a", "burn_leaf_b"):
            self.assertIn(fn, out)
        m = re.search(r"Samples: (\d+)\s+Interval: 5 ms \(200 Hz\)", out)
        self.assertIsNotNone(m, out)
        self.assertGreaterEqual(int(m.group(1)), 10)
        self.assertRegex(out, r"\d+\.\d%")

    def test_top_option_limits_rows(self):
        r = self.profile_fixture(extra=["--top", "3"], rounds=10)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Functions (top 3 of", r.stdout)
        rows = [ln for ln in r.stdout.splitlines()
                if re.match(r"^  \S.*\s\d+\.\d% .* \d+\.\d% +\d+$", ln)]
        self.assertEqual(len(rows), 3, r.stdout)

    def test_inclusive_ordering_matches_workload(self):
        r = self.profile_fixture(extra=["--json"], rounds=16)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        by_name = {f["name"]: f for f in data["functions"]}
        self.assertIn("work_alpha", by_name)
        self.assertIn("work_beta", by_name)
        self.assertGreater(by_name["work_alpha"]["inclusive"], by_name["work_beta"]["inclusive"],
                           "heavier work_alpha should collect more inclusive samples")
        self.assertGreater(by_name["work_alpha"]["inclusive_pct"], 40.0)
        self.assertGreater(by_name["work_beta"]["inclusive_pct"], 10.0)
        self.assertGreater(by_name["burn_leaf_a"]["inclusive"], 0)
        self.assertGreater(by_name["burn_leaf_b"]["inclusive"], 0)
        # every sample has one leaf, so exclusive samples sum to the total
        self.assertEqual(sum(f["exclusive"] for f in data["functions"]), data["samples"])
        # most samples unwind up to main; a few may stop at a callee with no fp chain
        self.assertGreaterEqual(by_name["main"]["inclusive"], int(data["samples"] * 0.8))
        self.assertLessEqual(by_name["main"]["inclusive"], data["samples"])

    # ---------------- JSON ----------------

    def test_json_report(self):
        r = self.profile_fixture(extra=["--json"], rounds=10)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertEqual(data["tool"], "cprof")
        self.assertEqual(data["version"], "0.1.0")
        self.assertIn("burn", data["program"])
        self.assertEqual(data["interval_ms"], 5)
        self.assertGreater(data["duration_s"], 0.05)
        self.assertGreaterEqual(data["samples"], 8)
        self.assertIsInstance(data["functions"], list)
        self.assertGreaterEqual(len(data["functions"]), 5)
        # sorted by inclusive, then exclusive
        keys = [(-f["inclusive"], -f["exclusive"], f["name"]) for f in data["functions"]]
        self.assertEqual(keys, sorted(keys))
        for f in data["functions"]:
            self.assertIn("name", f)
            self.assertIn("inclusive", f)
            self.assertIn("exclusive", f)
            self.assertAlmostEqual(f["inclusive_pct"],
                                   100.0 * f["inclusive"] / data["samples"], places=1)
        self.assertIsInstance(data["call_tree"], list)
        names = set()

        def walk(nodes):
            for n in nodes:
                names.add(n["name"])
                self.assertIn("children", n)
                self.assertLessEqual(n["exclusive"], n["inclusive"])
                walk(n["children"])
        walk(data["call_tree"])
        self.assertIn("work_alpha", names)
        self.assertIn("work_beta", names)

    def test_json_stdout_clean_despite_target_output(self):
        # The fixture prints a checksum; --json must still produce pure JSON.
        r = self.profile_fixture(extra=["--json"], rounds=8)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertIn("samples", data)
        self.assertRegex(r.stderr, r"(?m)^\d+$")  # target output moved to stderr

    # ---------------- call tree ----------------

    def test_tree_report(self):
        r = self.profile_fixture(extra=["--tree"], rounds=12)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        self.assertIn("Call tree (inclusive samples):", out)
        self.assertRegex(out, r"main \(\d+\.\d%, \d+\)")
        self.assertRegex(out, r"\s+work_alpha \(\d+\.\d%, \d+\)")
        self.assertRegex(out, r"\s+burn_leaf_a \(\d+\.\d%, \d+\)")

    # ---------------- folded stacks ----------------

    def test_folded_output(self):
        r = self.profile_fixture(extra=["--folded"], rounds=12)
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = [ln for ln in r.stdout.splitlines() if ln.strip()]
        self.assertGreaterEqual(len(lines), 2)
        total = 0
        for ln in lines:
            self.assertRegex(ln, r"^[A-Za-z0-9_.<>;:+-]+ \d+$")
            stack, count = ln.rsplit(" ", 1)
            self.assertGreater(int(count), 0)
            self.assertGreaterEqual(len(stack.split(";")), 1)
            total += int(count)
        self.assertGreater(total, 0)
        self.assertIn("work_alpha", r.stdout)
        self.assertIn("work_beta", r.stdout)

    # ---------------- SVG flame graph ----------------

    def test_flamegraph_svg(self):
        svg = Path(self.tmp) / "flame.svg"
        r = self.profile_fixture(extra=["--flamegraph", str(svg), "--json"], rounds=12)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertTrue(svg.exists())
        text = svg.read_text()
        self.assertIn("<svg", text)
        self.assertIn("</svg>", text)
        self.assertIn("cprof flame graph", text)
        self.assertIn("work_alpha", text)
        self.assertIn("burn_leaf_b", text)
        self.assertGreaterEqual(text.count("<rect"), 5)
        self.assertIn(f"{data['samples']} samples", text)
        # every frame has a hover title with its sample count
        self.assertRegex(text, r"<title>work_alpha — \d+ samples \(\d+\.\d%\)</title>")

    # ---------------- sampling / duration ----------------

    def test_sampling_interval_option(self):
        r = self.profile_fixture(extra=["--sampling", "20ms", "--json"], rounds=12)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertEqual(data["interval_ms"], 20)
        r2 = self.profile_fixture(extra=["--sampling", "50hz", "--json"], rounds=12)
        self.assertEqual(r2.returncode, 0, r2.stderr)
        self.assertEqual(json.loads(r2.stdout)["interval_ms"], 20)

    def test_duration_stops_target(self):
        t0 = time.perf_counter()
        r = self.run_cprof(["run", "--duration", "0.4", "--sampling", "10ms", "--json",
                            str(self.fixture), "600"])
        elapsed = time.perf_counter() - t0
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertGreaterEqual(data["samples"], 2)
        self.assertLess(elapsed, 5.0, "long fixture should be stopped by --duration")
        self.assertLess(data["duration_s"], 3.0)
        # the text variant reports the stop reason
        rt = self.run_cprof(["run", "--duration", "0.3", str(self.fixture), "600"])
        self.assertEqual(rt.returncode, 0, rt.stderr)
        self.assertIn("stopped by --duration", rt.stdout)

    def test_keep_samples(self):
        raw = Path(self.tmp) / "raw-samples.txt"
        r = self.profile_fixture(extra=["--keep-samples", str(raw), "--json"], rounds=10)
        self.assertEqual(r.returncode, 0, r.stderr)
        text = raw.read_text()
        self.assertIn("H cprof-agent 1 5", text)
        s_lines = [ln for ln in text.splitlines() if ln.startswith("S ")]
        self.assertGreaterEqual(len(s_lines), 5)
        for ln in s_lines:
            for tok in ln.split()[1:]:
                int(tok, 16)  # offsets are hexadecimal

    def test_run_from_dist_binary(self):
        dist = PROJECT / "dist" / "cprof-macos-arm64"
        if not dist.exists():
            self.skipTest("dist binary not built")
        r = subprocess.run([str(dist), "run", "--json", str(self.fixture), "8"],
                           cwd=self.tmp, capture_output=True, text=True, timeout=60)
        if r.returncode != 0 and "agent library" in r.stderr:
            self.skipTest("dist agent library not present next to dist binary")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertGreaterEqual(json.loads(r.stdout)["samples"], 5)


if __name__ == "__main__":
    unittest.main()
