"""Incremental reparse tests: correctness (incremental == fresh), reuse, fuzzing."""
import json
import os
import random
import tempfile
import unittest
from pathlib import Path

from helpers import FIXTURES, run_ct

SAMPLE_JSON = (
    "{\n"
    '  "name": "ctreesitter",\n'
    '  "version": 1,\n'
    '  "tags": ["parser", "incremental", "query", true, null],\n'
    '  "nested": {"a": [1, 2, 3], "b": {"c": -4.5e2}}\n'
    "}\n"
)


def write_temp(text, suffix=".json"):
    f = tempfile.NamedTemporaryFile("w", suffix=suffix, delete=False)
    f.write(text)
    f.close()
    return Path(f.name)


def parse_stats_line(stderr):
    for line in stderr.splitlines():
        if line.startswith("edit 1:"):
            d = {}
            for tok in line.split():
                if "=" in tok:
                    k, v = tok.rstrip(",").split("=", 1)
                    d[k] = v
            return d
    raise AssertionError("no stats line in stderr: " + stderr)


class TestReparseCli(unittest.TestCase):
    def test_basic_number_edit(self):
        path = write_temp(SAMPLE_JSON)
        try:
            pos = SAMPLE_JSON.index('"version": 1') + len('"version": ')
            p = run_ct(
                "reparse",
                path,
                "-g",
                "json",
                "--edit",
                f"{pos}:{pos + 1}:7",
                "--verify",
                "--stats",
                "--quiet",
            )
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("verify: ok (1 edits", p.stderr)
            stats = parse_stats_line(p.stderr)
            self.assertEqual(stats["full"], "no")
            self.assertEqual(stats["reparsed"], "1")
            self.assertGreater(int(stats["reused"]), 10)
        finally:
            path.unlink()

    def test_output_matches_fresh_parse(self):
        path = write_temp(SAMPLE_JSON)
        edited = write_temp("")
        try:
            pos = SAMPLE_JSON.index("ctreesitter")
            repl = "ctparse"
            p = run_ct("reparse", path, "-g", "json", "--edit", f"{pos}:{pos + 9}:{repl}", "--verify")
            self.assertEqual(p.returncode, 0, p.stderr)
            new_text = SAMPLE_JSON[:pos] + repl + SAMPLE_JSON[pos + 9:]
            edited.write_text(new_text)
            fresh = run_ct("parse", edited, "-g", "json")
            self.assertEqual(p.stdout, fresh.stdout)
        finally:
            path.unlink()
            edited.unlink()

    def test_multiple_edits_sequentially(self):
        path = write_temp(SAMPLE_JSON)
        try:
            # edit 1: change version number; edit 2 (positions in text after edit 1):
            # insert a new key after the opening brace
            text = SAMPLE_JSON
            edits = []
            pos = text.index('"version": 1') + len('"version": ')
            edits.append(f"{pos}:{pos + 1}:9")
            text = text[:pos] + "9" + text[pos + 1:]
            ins = '  "fresh": true,\n'
            at = text.index("{") + 2
            edits.append(f"{at}:{at}:{ins}")
            text = text[:at] + ins + text[at:]
            args = ["reparse", path, "-g", "json", "--verify", "--stats", "--quiet"]
            for e in edits:
                args += ["--edit", e]
            p = run_ct(*args)
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("verify: ok (2 edits", p.stderr)
            self.assertIn('"fresh": true', text)
            self.assertNotIn("full=yes", p.stderr)
        finally:
            path.unlink()

    def test_delete_argument(self):
        path = write_temp(SAMPLE_JSON)
        try:
            # delete "query" from the tags array
            start = SAMPLE_JSON.index('"query", ')
            end = start + len('"query", ')
            p = run_ct("reparse", path, "-g", "json", "--edit", f"{start}:{end}:", "--verify", "--stats", "--quiet")
            self.assertEqual(p.returncode, 0, p.stderr)
            stats = parse_stats_line(p.stderr)
            self.assertEqual(stats["full"], "no")
            self.assertIn("verify: ok", p.stderr)
        finally:
            path.unlink()

    def test_insert_nested_object(self):
        path = write_temp(SAMPLE_JSON)
        try:
            at = SAMPLE_JSON.index('"a": [1, 2, 3]') + len('"a": [1, 2, 3]')
            ins = ', "extra": {"deep": [true, false]}'
            p = run_ct("reparse", path, "-g", "json", "--edit", f"{at}:{at}:{ins}", "--verify", "--quiet")
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("verify: ok", p.stderr)
        finally:
            path.unlink()

    def test_c_statement_insertion(self):
        src = (FIXTURES / "sample.c").read_text()
        path = write_temp(src, suffix=".c")
        try:
            at = src.index("int total = 0;") + len("int total = 0;")
            ins = "\n  total += 1;"
            p = run_ct(
                "reparse",
                path,
                "-g",
                "c",
                "--edit",
                f"{at}:{at}:\\n  total += 1;",
                "--verify",
                "--stats",
                "--quiet",
            )
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("verify: ok", p.stderr)
            self.assertIn("full=no", p.stderr)
        finally:
            path.unlink()

    def test_c_rename_function(self):
        src = (FIXTURES / "sample.c").read_text()
        path = write_temp(src, suffix=".c")
        try:
            at = src.index("add(")
            p = run_ct("reparse", path, "-g", "c", "--edit", f"{at}:{at + 3}:sum", "--verify", "--quiet")
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("verify: ok", p.stderr)
        finally:
            path.unlink()

    def test_c_delete_declaration(self):
        src = (FIXTURES / "sample.c").read_text()
        path = write_temp(src, suffix=".c")
        try:
            start = src.index("  struct point p;\n")
            end = start + len("  struct point p;\n")
            # replace with a shorter declaration to exercise a local splice
            p = run_ct("reparse", path, "-g", "c", "--edit", f"{start}:{end}:  int p = 0;", "--verify", "--quiet")
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("verify: ok", p.stderr)
        finally:
            path.unlink()

    def test_invalid_edit_specs(self):
        path = write_temp(SAMPLE_JSON)
        try:
            for spec in ("abc", "5", "5:x:y", "9:3:z"):
                with self.subTest(spec=spec):
                    p = run_ct("reparse", path, "-g", "json", "--edit", spec, "--quiet")
                    self.assertEqual(p.returncode, 2)
                    self.assertIn("bad edit spec", p.stderr)
        finally:
            path.unlink()

    def test_reparse_requires_edit(self):
        p = run_ct("reparse", FIXTURES / "sample.json", "-g", "json")
        self.assertEqual(p.returncode, 2)
        self.assertIn("usage: ctreesitter reparse", p.stderr)

    def test_escape_sequences_in_edit(self):
        path = write_temp('{"a": "x"}')
        try:
            pos = '{"a": "x"}'.index('"x"') + 2
            p = run_ct("reparse", path, "-g", "json", "--edit", f"{pos}:{pos}:\\n", "--verify", "--stats", "--quiet")
            self.assertEqual(p.returncode, 0, p.stderr)
            stats = parse_stats_line(p.stderr)
            self.assertEqual(stats["len"], str(len('{"a": "x"}') + 1))
        finally:
            path.unlink()


class TestIncrementalFuzz(unittest.TestCase):
    POOL = '{}[]",:;()=+-*/<>!&|. 1aZ_\n'

    def _fuzz_run(self, initial, grammar, suffix, seeds, edits_per_seed):
        for seed in seeds:
            rng = random.Random(seed)
            text = initial
            edit_args = []
            for _ in range(edits_per_seed):
                op = rng.randrange(4)
                if op == 0:
                    pos = rng.randrange(len(text) + 1)
                    ch = rng.choice(self.POOL)
                    edit_args += ["--edit", f"{pos}:{pos}:{self._escape(ch)}"]
                    text = text[:pos] + ch + text[pos:]
                elif op == 1 and text:
                    pos = rng.randrange(len(text))
                    n = rng.randrange(1, 4)
                    end = min(len(text), pos + n)
                    edit_args += ["--edit", f"{pos}:{end}:"]
                    text = text[:pos] + text[end:]
                elif op == 2 and text:
                    pos = rng.randrange(len(text))
                    ch = rng.choice(self.POOL)
                    edit_args += ["--edit", f"{pos}:{pos + 1}:{self._escape(ch)}"]
                    text = text[:pos] + ch + text[pos + 1:]
                else:
                    pos = rng.randrange(len(text) + 1)
                    ins = rng.choice(['"k": 1', "x", ",", "{}", "[]", " 1 ", "\\n"])
                    edit_args += ["--edit", f"{pos}:{pos}:{self._escape(ins)}"]
                    text = text[:pos] + ins.replace("\\n", "\n") + text[pos:]
            path = write_temp(initial, suffix=suffix)
            try:
                p = run_ct("reparse", path, "-g", grammar, "--verify", "--quiet", *edit_args)
                self.assertEqual(
                    p.returncode,
                    0,
                    f"seed {seed} seed mismatch:\n{p.stderr[:1200]}\nfinal text:\n{text[:600]}",
                )
                self.assertIn("verify: ok", p.stderr)
            finally:
                path.unlink()

    @staticmethod
    def _escape(s):
        return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")

    def test_json_edit_fuzz(self):
        self._fuzz_run(SAMPLE_JSON, "json", ".json", seeds=[1, 2, 3], edits_per_seed=30)

    def test_json_small_document_fuzz(self):
        self._fuzz_run('{"a": [1, 2, {"b": null}], "c": true}\n', "json", ".json", seeds=[11, 12], edits_per_seed=40)

    def test_c_edit_fuzz(self):
        src = (FIXTURES / "sample.c").read_text()
        self._fuzz_run(src, "c", ".c", seeds=[7, 8], edits_per_seed=25)

    def test_fuzz_ends_in_error_free_and_error_trees_verified(self):
        # a deterministic sequence that deletes a quote, breaking JSON: recovery tree must
        # still equal a fresh parse of the broken text
        text = SAMPLE_JSON
        q = text.index('"tags"')
        edit = f"{q}:{q + 1}:"
        path = write_temp(text)
        try:
            p = run_ct("reparse", path, "-g", "json", "--edit", edit, "--verify", "--quiet")
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("verify: ok", p.stderr)
        finally:
            path.unlink()


class TestReparseReuse(unittest.TestCase):
    def test_large_document_local_edit(self):
        items = ",".join('{"id":%d,"name":"item%d"}' % (i, i) for i in range(400))
        text = "[" + items + "]"
        path = write_temp(text)
        try:
            pos = text.index('"id":200') + 6
            p = run_ct("reparse", path, "-g", "json", "--edit", f"{pos}:{pos + 1}:9", "--verify", "--stats", "--quiet")
            self.assertEqual(p.returncode, 0, p.stderr)
            stats = parse_stats_line(p.stderr)
            self.assertEqual(stats["full"], "no")
            total = int(stats["reused"]) + int(stats["reparsed"])
            self.assertGreater(int(stats["reused"]) / total, 0.95)
            self.assertLess(int(stats["bytes"]), 200)
        finally:
            path.unlink()

    def test_append_at_end(self):
        text = "[" + ",".join(str(i) for i in range(100)) + "]"
        path = write_temp(text)
        try:
            at = len(text) - 1
            p = run_ct(
                "reparse",
                path,
                "-g",
                "json",
                "--edit",
                f"{at}:{at}:,101",
                "--verify",
                "--stats",
                "--quiet",
            )
            self.assertEqual(p.returncode, 0, p.stderr)
            stats = parse_stats_line(p.stderr)
            self.assertEqual(stats["full"], "no")
            self.assertGreaterEqual(int(stats["reused"]), 1)
        finally:
            path.unlink()

    def test_verify_catches_working_tree_state(self):
        # after a verified edit, the printed tree must parse the edited text from scratch
        path = write_temp(SAMPLE_JSON)
        try:
            pos = SAMPLE_JSON.index("true")
            p = run_ct("reparse", path, "-g", "json", "--edit", f"{pos}:{pos + 4}:false", "--verify", "--stats", "--quiet")
            self.assertEqual(p.returncode, 0, p.stderr)
            # second edit on top of the first, referencing current text positions
            text = SAMPLE_JSON[:pos] + "false" + SAMPLE_JSON[pos + 4:]
            p2 = run_ct(
                "reparse",
                path,
                "-g",
                "json",
                "--edit",
                f"{pos}:{pos + 4}:false",
                "--edit",
                f"{pos}:{pos + 5}:true",
                "--verify",
                "--quiet",
            )
            self.assertEqual(p2.returncode, 0, p2.stderr)
            self.assertIn("verify: ok (2 edits", p2.stderr)
        finally:
            path.unlink()


class TestBench(unittest.TestCase):
    def test_bench_smoke(self):
        p = run_ct("bench", FIXTURES / "sample.json", "-g", "json", "-n", "2", "--incremental", "5")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("full parse:", p.stdout)
        self.assertIn("incremental:", p.stdout)
        self.assertIn("MB/s", p.stdout)

    def test_bench_json(self):
        p = run_ct("bench", FIXTURES / "sample.json", "-g", "json", "-n", "2", "--incremental", "3", "--json")
        self.assertEqual(p.returncode, 0, p.stderr)
        lines = [l for l in p.stdout.splitlines() if l.startswith("{")]
        data = json.loads(lines[-1])
        self.assertGreater(data["bytes"], 50)
        self.assertGreater(data["full_ms"], 0.0)
        self.assertEqual(data["incremental_edits"], 3)
        self.assertGreater(data["nodes"], 10)


if __name__ == "__main__":
    unittest.main()
