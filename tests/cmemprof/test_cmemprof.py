#!/usr/bin/env python3
"""End-to-end tests for cmemprof — the allocation interposer and report CLI.

The fixtures are small C programs compiled with the system C compiler (clang /
gcc) so the interposer is exercised on real ordinary binaries. Every test runs
the built binary (`apps/cmemprof/bin/cmemprof`) end to end; no network access.

Run: python3 -m unittest tests/cmemprof/test_cmemprof.py -v
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps", "cmemprof")
BIN = os.path.join(PROJ, "bin", "cmemprof")
LIB = os.path.join(PROJ, "bin", "libcmemprof.dylib")
if not os.path.exists(LIB):
    LIB = os.path.join(PROJ, "bin", "libcmemprof.so")
FIXTURES = os.path.join(ROOT, "tests", "cmemprof", "fixtures")


def ensure_built():
    if not os.path.exists(BIN) or not os.path.exists(LIB):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run_cli(*args, timeout=90):
    return subprocess.run([BIN, *args], capture_output=True, text=True, timeout=timeout)


def run_json(*args, timeout=90):
    proc = run_cli(*args, timeout=timeout)
    data = None
    try:
        data = json.loads(proc.stdout)
    except json.JSONDecodeError as exc:
        raise AssertionError(f"invalid JSON from cmemprof {args}: {exc}\n{proc.stdout[:500]}\n{proc.stderr[:300]}")
    return proc, data


class CmemprofTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.cc = os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc")
        if not cls.cc:
            raise unittest.SkipTest("no C compiler (clang/gcc) available for fixtures")
        cls.tmp = tempfile.mkdtemp(prefix="cmemprof-test-")
        cls.fixture = os.path.join(cls.tmp, "fixture")
        subprocess.run([cls.cc, "-g", "-O0", os.path.join(FIXTURES, "fixture.c"), "-o", cls.fixture],
                       check=True, capture_output=True, text=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    @staticmethod
    def extra_args(cli):
        extra = []
        for key, value in cli.items():
            flag = "--" + key.replace("_", "-")
            if value is True:
                extra.append(flag)
            elif value is False:
                continue
            else:
                extra.extend([flag, str(value)])
        return extra

    def run_fixture(self, *args, **cli):
        return run_cli("run", *self.extra_args(cli), "--", self.fixture, *args)

    def run_fixture_json(self, *args, **cli):
        return run_json("run", *self.extra_args(cli), "--format", "json", "--", self.fixture, *args)

    # ---- basics ----

    def test_selftest_passes(self):
        proc = run_cli("--selftest")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("0 failed", proc.stdout)
        self.assertIn("ok 1 - parses the CMEMPROF header", proc.stdout)

    def test_help_and_version(self):
        proc = run_cli("--help")
        self.assertEqual(proc.returncode, 0)
        for word in ("run", "report", "--leaks-only", "--filter-fn", "--backtrace-depth", "--svg"):
            self.assertIn(word, proc.stdout)
        proc = run_cli("--version")
        self.assertEqual(proc.returncode, 0)
        self.assertIn("cmemprof 1.0.0", proc.stdout)

    def test_clean_program_has_no_leaks_or_violations(self):
        proc, data = self.run_fixture_json("clean")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(data["leaks"], [])
        self.assertEqual(data["violations"], [])
        self.assertGreaterEqual(data["summary"]["allocations"], 3)
        self.assertTrue(data["exited"])
        # the only block still live at exit is libc's internal stdio buffer,
        # which is counted in the summary but classified as an external leak
        self.assertEqual(data["summary"]["live_bytes"], data["excluded_external"]["bytes"])

    def test_leaks_text_report(self):
        proc = self.run_fixture("leaks")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("leaks      3 blocks, 1,188 B", proc.stdout)
        self.assertIn("violations 0", proc.stdout)
        self.assertIn("leak_a", proc.stdout)
        self.assertIn("leak_b", proc.stdout)
        self.assertIn("top allocation sites", proc.stdout)
        self.assertIn("timeline", proc.stdout)

    def test_leaks_json_details(self):
        proc, data = self.run_fixture_json("leaks")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        leaks = data["leaks"]
        self.assertEqual(len(leaks), 3)
        self.assertEqual(sorted(l["size"] for l in leaks), [64, 100, 1024])
        self.assertEqual(sum(l["size"] for l in leaks), 1188)
        by_size = {l["size"]: l for l in leaks}
        self.assertTrue(any("leak_a" in frame for frame in by_size[100]["stack"]))
        self.assertTrue(any("leak_a" in frame for frame in by_size[1024]["stack"]))
        self.assertTrue(any("leak_b" in frame for frame in by_size[64]["stack"]))
        for leak in leaks:
            self.assertGreater(leak["gen"], 0)
            self.assertTrue(leak["ptr"].startswith("0x"))
        ext_bytes = data["excluded_external"]["bytes"]
        self.assertEqual(data["summary"]["live_bytes"], 1188 + ext_bytes)
        self.assertEqual(data["summary"]["peak_bytes"], 1188 + ext_bytes)
        self.assertEqual(data["shown_leaks"], {"blocks": 3, "bytes": 1188})

    def test_double_free_detected(self):
        proc, data = self.run_fixture_json("double_free")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        kinds = [v["kind"] for v in data["violations"]]
        self.assertIn("double-free", kinds)
        viol = data["violations"][kinds.index("double-free")]
        self.assertEqual(viol["size"], 64)
        self.assertGreater(viol["gen"], 0)
        self.assertTrue(any("double_free_case" in f for f in viol["alloc_stack"]))
        self.assertTrue(any("double_free_case" in f for f in viol["stack"]))
        text = self.run_fixture("double_free").stdout
        self.assertIn("double-free", text)
        self.assertIn("double_free_case", text)

    def test_use_after_free_write_detected(self):
        proc, data = self.run_fixture_json("uaf")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        kinds = [v["kind"] for v in data["violations"]]
        self.assertIn("use-after-free", kinds)
        viol = data["violations"][kinds.index("use-after-free")]
        self.assertEqual(viol["size"], 48)
        self.assertGreaterEqual(viol["bad_bytes"], 1)
        self.assertTrue(any("use_after_free_case" in f for f in viol["alloc_stack"]))
        text = self.run_fixture("uaf").stdout
        self.assertIn("use-after-free", text)
        self.assertIn("overwritten", text)

    def test_realloc_is_tracked_and_clean(self):
        proc, data = self.run_fixture_json("realloc")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(data["leaks"], [])
        self.assertEqual(data["violations"], [])
        self.assertEqual(data["summary"]["live_bytes"], data["excluded_external"]["bytes"])
        self.assertGreaterEqual(data["summary"]["allocations"], 1)
        self.assertGreaterEqual(data["summary"]["frees"], 1)

    # ---- filtering ----

    def test_filter_by_function(self):
        proc, data = self.run_fixture_json("leaks", filter_fn="leak_a")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(sorted(l["size"] for l in data["leaks"]), [100, 1024])
        self.assertEqual(data["shown_leaks"], {"blocks": 2, "bytes": 1124})

    def test_filter_by_size(self):
        _, data = self.run_fixture_json("leaks", max_size=100)
        self.assertEqual(sorted(l["size"] for l in data["leaks"]), [64, 100])
        _, data = self.run_fixture_json("leaks", min_size=1000)
        self.assertEqual([l["size"] for l in data["leaks"]], [1024])
        _, data = self.run_fixture_json("leaks", min_size=200, max_size=500)
        self.assertEqual(data["leaks"], [])

    def test_leaks_only_hides_sites_and_timeline(self):
        proc, data = self.run_fixture_json("leaks", leaks_only=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(data["top_sites"], [])
        text = self.run_fixture("leaks", leaks_only=True).stdout
        self.assertNotIn("top allocation sites", text)
        self.assertNotIn("timeline", text)
        self.assertIn("leaks      3 blocks", text)
        self.assertIn("violations 0", text)

    def test_top_limits_sites(self):
        _, data = self.run_fixture_json("leaks", top=2)
        self.assertEqual(len(data["top_sites"]), 2)
        _, data = self.run_fixture_json("leaks", top=1)
        self.assertEqual(len(data["top_sites"]), 1)
        self.assertGreaterEqual(data["top_sites"][0]["alloc_bytes"], data["top_sites"][0]["bytes"])

    def test_backtrace_depth(self):
        _, data = self.run_fixture_json("leaks", backtrace_depth=0)
        self.assertGreaterEqual(len(data["leaks"]), 3)
        sizes = sorted(l["size"] for l in data["leaks"])
        self.assertTrue({64, 100, 1024}.issubset(set(sizes)))
        for leak in data["leaks"]:
            self.assertEqual(leak["stack"], [])
        _, data = self.run_fixture_json("leaks", backtrace_depth=2)
        self.assertEqual(len(data["leaks"]), 3)
        for leak in data["leaks"]:
            self.assertLessEqual(len(leak["stack"]), 2)
            self.assertGreaterEqual(len(leak["stack"]), 1)

    def test_include_external_leaks(self):
        _, data = self.run_fixture_json("clean")
        self.assertEqual(len(data["leaks"]), 0)
        # the stdio buffer allocated inside libc is an external-stack allocation
        _, data = self.run_fixture_json("clean", include_external=True)
        self.assertGreaterEqual(data["excluded_external"]["blocks"], 1)
        self.assertGreaterEqual(len(data["leaks"]), 1)
        self.assertTrue(any(l["size"] >= 1024 for l in data["leaks"]))

    def test_quarantine_size_option(self):
        proc, data = self.run_fixture_json("double_free", quarantine=8)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("double-free", [v["kind"] for v in data["violations"]])
        proc, data = self.run_fixture_json("realloc", quarantine=0)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(data["violations"], [])

    # ---- outputs ----

    def test_svg_timeline(self):
        svg_path = os.path.join(self.tmp, "timeline.svg")
        proc = self.run_fixture("leaks", svg=svg_path)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(os.path.exists(svg_path))
        tree = ET.parse(svg_path)
        root = tree.getroot()
        self.assertTrue(root.tag.endswith("svg"))
        text = open(svg_path, encoding="utf-8").read()
        self.assertIn("<polyline", text)
        self.assertIn("peak", text)
        self.assertIn("cmemprof heap timeline", text)

    def test_svg_marks_violations(self):
        svg_path = os.path.join(self.tmp, "violations.svg")
        proc = self.run_fixture("double_free", svg=svg_path)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        text = open(svg_path, encoding="utf-8").read()
        self.assertIn("violation(s)", text)
        self.assertIn("#ff6b7a", text)

    def test_output_file(self):
        out_path = os.path.join(self.tmp, "report.json")
        proc = self.run_fixture("leaks", format="json", output=out_path)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        data = json.load(open(out_path))
        self.assertEqual(len(data["leaks"]), 3)

    def test_saved_trace_can_be_reported_later(self):
        trace = os.path.join(self.tmp, "saved.trace")
        proc, data = self.run_fixture_json("leaks", trace_out=trace, keep_trace=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(os.path.exists(trace))
        self.assertGreater(os.path.getsize(trace), 512)
        proc2, data2 = run_json("report", trace, "--format", "json")
        self.assertEqual(proc2.returncode, 0, proc2.stderr)
        self.assertEqual(len(data2["leaks"]), len(data["leaks"]))
        self.assertEqual(sorted(l["size"] for l in data2["leaks"]), [64, 100, 1024])
        self.assertEqual(data2["summary"]["peak_bytes"], data["summary"]["peak_bytes"])

    def test_fail_on_leak_gate(self):
        proc = self.run_fixture("leaks", fail_on_leak=True)
        self.assertEqual(proc.returncode, 1)
        proc = self.run_fixture("double_free", fail_on_leak=True)
        self.assertEqual(proc.returncode, 1)
        proc = self.run_fixture("clean", fail_on_leak=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_child_exit_code_passthrough(self):
        proc = self.run_fixture("exit3")
        self.assertEqual(proc.returncode, 3)

    # ---- negative paths ----

    def test_report_missing_and_corrupt_trace(self):
        proc = run_cli("report", os.path.join(self.tmp, "nope.trace"))
        self.assertEqual(proc.returncode, 2)
        self.assertIn("cannot open trace", proc.stderr)
        bad = os.path.join(self.tmp, "bad.trace")
        with open(bad, "wb") as f:
            f.write(b"NOTATRACE" + b"\0" * 600)
        proc = run_cli("report", bad)
        self.assertEqual(proc.returncode, 2)
        self.assertIn("bad magic", proc.stderr)
        short = os.path.join(self.tmp, "short.trace")
        with open(short, "wb") as f:
            f.write(b"CMEM")
        proc = run_cli("report", short)
        self.assertEqual(proc.returncode, 2)

    def test_usage_errors(self):
        for args in ([], ["bogus"], ["run"], ["report"], ["run", "--format", "xml", "--", self.fixture],
                     ["run", "--backtrace-depth", "99", "--", self.fixture],
                     ["run", "--quarantine", "nope", "--", self.fixture]):
            proc = run_cli(*args)
            self.assertEqual(proc.returncode, 2, f"args={args} rc={proc.returncode}")
        proc = run_cli("run", "--", os.path.join(self.tmp, "does-not-exist"))
        self.assertEqual(proc.returncode, 127)

    def test_program_exit_code_with_leaks_still_reports(self):
        proc = run_cli("run", "--", self.fixture, "leaks")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("leak_a", proc.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
