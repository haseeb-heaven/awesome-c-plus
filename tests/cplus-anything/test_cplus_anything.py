#!/usr/bin/env python3
"""End-to-end tests for cplus-anything (apps/cplus-anything).

Covers the deterministic checker CLI (all languages, formats, exit codes) and
the differential-test harness with the worked slugify example.

    python3 tests/cplus-anything/test_cplus_anything.py -v
"""
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cplus-anything"
CANDIDATES = [
    PROJECT / "bin" / "cplus-anything",
    ROOT / "apps" / "cplus-anything" / "dist" / "cplus-anything-macos-arm64",
]
BIN = next((p for p in CANDIDATES if p.exists()), CANDIDATES[0])
DIFFTEST = PROJECT / "scripts" / "difftest.py"
EXAMPLE = PROJECT / "examples" / "slugify"


def run(args, env=None, timeout=60):
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.run(args, capture_output=True, text=True, env=e, timeout=timeout)


def scan(args, **kw):
    return run([str(BIN)] + args, **kw)


class CheckerTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.td = pathlib.Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, name, text):
        p = self.td / name
        p.write_text(text, encoding="utf-8")
        return p

    def scan_json(self, path, *extra):
        r = scan(["scan", "--format", "json", str(path)] + list(extra))
        return r, json.loads(r.stdout)

    # -- cli basics ------------------------------------------------------
    def test_version_and_help(self):
        r = scan(["version"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("cplus-anything", r.stdout)
        r = scan(["--help"])
        self.assertEqual(r.returncode, 0)
        for cmd in ["scan", "rules", "--format", "--min-severity", "--fail-on"]:
            self.assertIn(cmd, r.stdout)
        self.assertEqual(scan([]).returncode, 2)
        self.assertEqual(scan(["nope"]).returncode, 2)
        self.assertEqual(scan(["scan"]).returncode, 2)

    def test_rules_listing(self):
        r = run([str(BIN), "rules", "--format", "json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        rules = json.loads(r.stdout)
        self.assertGreaterEqual(len(rules), 40)
        ids = {x["id"] for x in rules}
        for expected in ["PY-SLICE", "JS-NULLISH", "RB-BLOCK", "GO-DEFER", "RS-UNSAFE", "C-MALLOC", "TS-ANY"]:
            self.assertIn(expected, ids)
        for x in rules:
            self.assertIn(x["severity"], {"high", "medium", "low"})
            self.assertTrue(x["cplus"])
        md = run([str(BIN), "rules", "--format", "markdown"]).stdout
        self.assertIn("| `PY-SLICE` | high |", md)
        txt = run([str(BIN), "rules", "--format", "text"]).stdout
        self.assertIn("RS-UNSAFE", txt)

    # -- python ----------------------------------------------------------
    def test_python_rules_and_markdown_checklist(self):
        p = self.write("mod.py", "\n".join([
            "import sys",
            "def f(items, cache={}):",
            "    out = [x for x in items[1:]]",
            "    try:",
            "        d = {'a': 1}",
            "    except KeyError:",
            "        pass",
            "    cb = lambda x: x",
            "    fh = open('x.txt')",
            "    return Any",
            "",
        ]))
        r, data = self.scan_json(p)
        self.assertEqual(r.returncode, 1)  # high findings by default
        self.assertEqual(len(data), 1)
        rep = data[0]
        self.assertEqual(rep["language"], "python")
        self.assertEqual(rep["lines"], 10)
        rules = {f["rule"]: f for f in rep["findings"]}
        for expected in ["PY-MUTABLE-DEFAULT", "PY-SLICE", "PY-EXCEPT", "PY-DICT", "PY-CLOSURE", "PY-OPEN"]:
            self.assertIn(expected, rules)
        self.assertEqual(rules["PY-MUTABLE-DEFAULT"]["line"], 2)
        self.assertEqual(rules["PY-MUTABLE-DEFAULT"]["severity"], "high")
        self.assertEqual(rules["PY-SLICE"]["line"], 3)
        self.assertIn("slice<T>", rules["PY-SLICE"]["cplus"])
        self.assertGreaterEqual(rep["counts"]["high"], 2)
        checklist_ids = {c["rule"] for c in rep["checklist"]}
        self.assertEqual(checklist_ids, set(rules.keys()))

        md = scan(["scan", str(p)]).stdout
        self.assertIn("# C+ port checklist", md)
        self.assertIn("- [ ] **PY-MUTABLE-DEFAULT** (high) line 2", md)
        self.assertIn("## C+ port checklist", md)
        self.assertIn("every owner is a C+ `class` with `drop()`", md)
        self.assertIn("Summary: 1 file(s) scanned", md)

    def test_python_comment_lines_are_ignored(self):
        p = self.write("clean.py", "\n".join([
            "# open('x') and lambda and items[1:] in a comment",
            "def add(a, b):",
            "    return a + b",
            "",
        ]))
        r, data = self.scan_json(p)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(data[0]["findings"], [])
        md = scan(["scan", str(p)]).stdout
        self.assertIn("No patterns from the deterministic rule set matched", md)
        self.assertIn("generic checklist", md)

    # -- js / ts ---------------------------------------------------------
    def test_javascript_rules(self):
        p = self.write("app.js", "\n".join([
            "async function load(x) {",
            "  const data = obj[\"key\"];",
            "  if (data === undefined || data === null) return;",
            "  const all = [...data, this.value];",
            "  const n = parseInt(data, 10);",
            "  return /abc/.test(String(data)) || data.replace(/a/g, 'b');",
            "}",
            "",
        ]))
        r, data = self.scan_json(p)
        rep = data[0]
        self.assertEqual(rep["language"], "javascript")
        ids = {f["rule"] for f in rep["findings"]}
        for expected in ["JS-ASYNC", "JS-DYNAMIC-KEY", "JS-NULLISH", "JS-SPREAD", "JS-NUMBER", "JS-THIS", "JS-REGEX"]:
            self.assertIn(expected, ids)
        self.assertNotIn("TS-ANY", ids)

    def test_typescript_any_and_js_rules(self):
        p = self.write("app.ts", "\n".join([
            "function f(x: any, y: unknown): void {",
            "  if (x === undefined) return;",
            "  console.log(x);",
            "}",
            "",
        ]))
        r, data = self.scan_json(p)
        rep = data[0]
        self.assertEqual(rep["language"], "typescript")
        ids = {f["rule"] for f in rep["findings"]}
        self.assertIn("TS-ANY", ids)
        self.assertIn("JS-NULLISH", ids)

    # -- ruby ------------------------------------------------------------
    def test_ruby_rules(self):
        p = self.write("mod.rb", "\n".join([
            "class Foo < Bar",
            "  def run(items)",
            "    items.each do |x|",
            "      puts x",
            "    end",
            "    send(:run)",
            "    v = nil",
            "    h = {a: 1}",
            "    File.open('x') { |f| f.read }",
            "  rescue => e",
            "    raise e",
            "  end",
            "end",
            "",
        ]))
        r, data = self.scan_json(p)
        rep = data[0]
        self.assertEqual(rep["language"], "ruby")
        ids = {f["rule"] for f in rep["findings"]}
        for expected in ["RB-INHERIT", "RB-BLOCK", "RB-DYNAMIC-DISPATCH", "RB-NIL", "RB-HASH", "RB-OPEN", "RB-EXCEPTION"]:
            self.assertIn(expected, ids)

    # -- go --------------------------------------------------------------
    def test_go_rules(self):
        p = self.write("main.go", "\n".join([
            "package main",
            "func work(m map[string]int, items []int) (int, error) {",
            "    defer cleanup()",
            "    go func() { ch <- 1 }()",
            "    var v any = items",
            "    p := unsafe.Pointer(&v)",
            "    out := append(items, 1)",
            "    for k := range m { _ = k }",
            "    if err != nil { return 0, err }",
            "    return len(out), nil",
            "}",
            "",
        ]))
        r, data = self.scan_json(p)
        rep = data[0]
        self.assertEqual(rep["language"], "go")
        ids = {f["rule"] for f in rep["findings"]}
        for expected in ["GO-DEFER", "GO-GOROUTINE", "GO-INTERFACE", "GO-UNSAFE", "GO-ERROR", "GO-MAP", "GO-RANGE", "GO-SLICE"]:
            self.assertIn(expected, ids)

    # -- rust ------------------------------------------------------------
    def test_rust_rules(self):
        p = self.write("lib.rs", "\n".join([
            "pub trait Greeter { fn hi(&self); }",
            "fn pick<'a>(v: &'a [i32]) -> Result<i32, String> {",
            "    let x = unsafe { *v.get_unchecked(0) };",
            "    let y = v.iter().map(|n| n.clone()).collect::<Vec<_>>();",
            "    println!(\"{}\", x);",
            "    Ok(y[0])",
            "}",
            "",
        ]))
        r, data = self.scan_json(p)
        rep = data[0]
        self.assertEqual(rep["language"], "rust")
        ids = {f["rule"] for f in rep["findings"]}
        for expected in ["RS-TRAIT", "RS-LIFETIME", "RS-RESULT", "RS-UNSAFE", "RS-CLOSURE", "RS-CLONE", "RS-MACRO"]:
            self.assertIn(expected, ids)

    # -- c ---------------------------------------------------------------
    def test_c_rules(self):
        p = self.write("legacy.c", "\n".join([
            "#include <stdlib.h>",
            "char *dup(const char *s) {",
            "    char *p = (char *)malloc(64);",
            "    if (!p) goto fail;",
            "    strcpy(p, s);",
            "    return p;",
            "fail:",
            "    return (void *)0;",
            "}",
            "",
        ]))
        r, data = self.scan_json(p)
        rep = data[0]
        self.assertEqual(rep["language"], "c")
        ids = {f["rule"] for f in rep["findings"]}
        for expected in ["C-MALLOC", "C-GOTO", "C-UNSAFE-STR", "C-RAW-CAST"]:
            self.assertIn(expected, ids)

    # -- options ---------------------------------------------------------
    def test_lang_override_and_severity_filter(self):
        p = self.write("snippet.txt", "def f(x=[]):\n    return x[1:]\n")
        r, data = self.scan_json(p)
        self.assertEqual(data[0]["language"], "unknown")
        self.assertEqual(data[0]["findings"], [])
        r, data = self.scan_json(p, "--lang", "python")
        self.assertEqual(data[0]["language"], "python")
        self.assertGreaterEqual(len(data[0]["findings"]), 2)
        r, data = self.scan_json(p, "--lang", "python", "--min-severity", "high")
        self.assertTrue(all(f["severity"] == "high" for f in data[0]["findings"]))
        self.assertGreaterEqual(len(data[0]["findings"]), 1)

    def test_fail_on_modes(self):
        p = self.write("medium.py", "import os\ntry:\n    pass\nexcept Exception:\n    pass\n")
        # medium-only file
        r = scan(["scan", str(p)])
        self.assertEqual(r.returncode, 0, r.stderr)  # default --fail-on high
        r = scan(["scan", "--fail-on", "medium", str(p)])
        self.assertEqual(r.returncode, 1)
        r = scan(["scan", "--fail-on", "never", "--min-severity", "high", str(p)])
        self.assertEqual(r.returncode, 0)

    def test_multiple_files_and_text_format(self):
        a = self.write("a.py", "x = open('f')\n")
        b = self.write("b.go", "package x\nfunc f() { defer g() }\n")
        r = scan(["scan", "--format", "text", str(a), str(b)])
        self.assertEqual(r.returncode, 0)  # medium only
        self.assertIn("== ", r.stdout)
        self.assertIn("a.py:1: medium PY-OPEN", r.stdout)
        self.assertIn("b.go:2: medium GO-DEFER", r.stdout)
        self.assertIn("summary: 2 files", r.stdout)
        md = scan(["scan", str(a), str(b)]).stdout
        self.assertIn("# C+ port checklist — " + str(a), md)
        self.assertIn("Summary: 2 file(s) scanned", md)

    def test_missing_file_returns_3(self):
        r = scan(["scan", str(self.td / "does-not-exist.py")])
        self.assertEqual(r.returncode, 3)
        self.assertIn("could not be read", r.stderr)

    def test_output_is_deterministic(self):
        p = self.write("det.py", "def f(x={}):\n    try:\n        return x[1:]\n    except Exception:\n        pass\n")
        a = scan(["scan", "--format", "json", str(p)]).stdout
        b = scan(["scan", "--format", "json", str(p)]).stdout
        self.assertEqual(a, b)
        self.assertEqual(scan(["scan", str(p)]).stdout, scan(["scan", str(p)]).stdout)

    def test_ported_example_has_no_high_findings(self):
        r = scan(["scan", "--fail-on", "high", str(EXAMPLE / "slugify.cp")])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("0 findings", r.stdout)


class DiffTestHarnessTests(unittest.TestCase):
    def run_diff(self, *args):
        return run([sys.executable, str(DIFFTEST)] + list(args))

    def test_worked_example_passes_all_cases(self):
        r = self.run_diff(
            "--python", str(EXAMPLE / "slugify.py"), "--function", "slugify",
            "--cplus-src", str(EXAMPLE / "slugify.cp"),
            "--cases", str(EXAMPLE / "cases.json"),
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("16 cases · 16 passed · 0 failed", r.stdout)
        self.assertIn("PASS", r.stdout)
        self.assertNotIn("FAIL", r.stdout)

    def test_json_report(self):
        r = self.run_diff(
            "--python", str(EXAMPLE / "slugify.py"), "--function", "slugify",
            "--cplus-src", str(EXAMPLE / "slugify.cp"),
            "--cases", str(EXAMPLE / "cases.json"), "--json",
        )
        self.assertEqual(r.returncode, 0)
        data = json.loads(r.stdout)
        self.assertTrue(data["summary"]["ok"])
        self.assertEqual(data["summary"]["cases"], 16)
        self.assertEqual(data["summary"]["passed"], 16)
        self.assertEqual(len(data["results"]), 16)
        self.assertEqual(data["results"][0]["python"], "hello-world")
        self.assertEqual(data["results"][0]["cplus"], "hello-world")
        self.assertTrue(all(x["pass"] for x in data["results"]))

    def test_wrong_port_is_detected(self):
        # /bin/cat echoes the input, so almost every slug differs from Python.
        r = self.run_diff(
            "--python", str(EXAMPLE / "slugify.py"), "--function", "slugify",
            "--cplus-bin", "/bin/cat",
            "--cases", str(EXAMPLE / "cases.json"),
        )
        self.assertEqual(r.returncode, 1)
        self.assertIn("FAIL", r.stdout)
        self.assertIn("MISMATCH", r.stdout)

    def test_bad_invocation(self):
        r = self.run_diff("--python", str(EXAMPLE / "slugify.py"), "--function", "slugify")
        self.assertEqual(r.returncode, 2)


class PlanAnalyzeTests(unittest.TestCase):
    """blood-anything parity commands: analyze, plan, guide, doctor, selftest."""

    def run_cli(self, args, timeout=30):
        return subprocess.run([str(BIN)] + args, capture_output=True, text=True, timeout=timeout)

    def test_analyze_lists_functions(self):
        r = self.run_cli(["analyze", str(PROJECT / "examples"), "--json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        names = [f["name"] for f in data]
        self.assertIn("slugify", names)
        entry = [f for f in data if f["name"] == "slugify"][0]
        self.assertEqual(entry["language"], "python")
        self.assertGreater(entry["line"], 0)

    def test_plan_classifies_functions(self):
        r = self.run_cli(["plan", str(PROJECT / "examples"), "--json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        classes = {f["name"]: f["class"] for f in data["functions"]}
        self.assertEqual(classes.get("slugify"), "automatic")
        self.assertEqual(data["counts"]["automatic"] + data["counts"]["needs_types"] + data["counts"]["manual"],
                         len(data["functions"]))
        md = self.run_cli(["plan", str(PROJECT / "examples")])
        self.assertEqual(md.returncode, 0)
        self.assertIn("| `slugify` |", md.stdout)
        self.assertIn("needs_types", md.stdout)

    def test_guide_doctor_and_selftest(self):
        for topic in ("workflow", "semantics", "verification", "delivery"):
            r = self.run_cli(["guide", topic])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertTrue(r.stdout.startswith("# "))
        r = self.run_cli(["guide", "--json"])
        self.assertIn("verification", json.loads(r.stdout)["topics"])
        r = self.run_cli(["selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 5/5", r.stdout)
        r = self.run_cli(["doctor"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("python3", r.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
