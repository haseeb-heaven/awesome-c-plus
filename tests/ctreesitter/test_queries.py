"""Query, highlight and symbol tests for ctreesitter."""
import json
import os
import re
import tempfile
import unittest
from pathlib import Path

from helpers import FIXTURES, PROJECT, run_ct

ANSI_RE = re.compile(r"\x1b\[[0-9;]*m")


def write_temp(text, suffix=".json"):
    f = tempfile.NamedTemporaryFile("w", suffix=suffix, delete=False)
    f.write(text)
    f.close()
    return Path(f.name)


def query_captures(path, query, grammar="json"):
    p = run_ct("query", path, "-g", grammar, "-q", query, "--json")
    assert p.returncode == 0, p.stderr
    return json.loads(p.stdout)["captures"]


class TestQueryLanguage(unittest.TestCase):
    def test_nested_fields_and_captures(self):
        caps = query_captures(
            FIXTURES / "sample.json",
            "(pair key: (STRING) @key value: (value (NUMBER)) @val)",
        )
        pairs = {}
        for c in caps:
            if c["capture"] == "key":
                pairs.setdefault("keys", []).append(c)
            else:
                pairs.setdefault("vals", []).append(c)
        key_texts = [c["text"] for c in pairs.get("keys", [])]
        val_texts = [c["text"] for c in pairs.get("vals", [])]
        self.assertEqual(key_texts, ['"version"', '"depth"', '"ratio"'])
        self.assertEqual(val_texts, ["2", "32", "-1.5e3"])
        self.assertEqual(pairs["keys"][0]["kind"], "STRING")
        self.assertEqual(pairs["vals"][0]["kind"], "value")
        self.assertEqual(pairs["keys"][0]["start_line"], 3)

    def test_capture_line_and_column(self):
        caps = query_captures(FIXTURES / "sample.json", "(pair key: (STRING) @key)")
        first = caps[0]
        self.assertEqual(first["text"], '"name"')
        src = (FIXTURES / "sample.json").read_text()
        # byte offsets slice the source exactly
        raw = src.encode()
        self.assertEqual(raw[first["start_byte"]:first["end_byte"]].decode(), first["text"])
        line_text = src.splitlines()[first["start_line"] - 1]
        self.assertEqual(line_text[first["start_col"] - 1], '"')

    def test_alternation(self):
        caps = query_captures(FIXTURES / "sample.json", '[ (NUMBER) (STRING) ] @atom')
        kinds = {c["kind"] for c in caps}
        self.assertEqual(kinds, {"NUMBER", "STRING"})
        self.assertGreater(len(caps), 8)

    def test_wildcards(self):
        caps = query_captures(FIXTURES / "sample.json", "(object (_) @child)")
        self.assertGreater(len(caps), 0)
        for c in caps:
            self.assertNotIn(c["kind"], ('"{"', '"}"'))
        anon = query_captures(FIXTURES / "sample.json", '(object _ @any)')
        self.assertEqual(len(anon), 2)  # one match per object node in the fixture

    def test_quantifier_plus(self):
        caps = query_captures(FIXTURES / "sample.json", "(array (value)+ @item)")
        self.assertEqual(len(caps), 5)
        texts = [c["text"] for c in caps]
        self.assertIn("true", texts)
        self.assertIn("null", texts)
        self.assertIn(chr(34) + "parse" + chr(34), texts)

    def test_quantifier_star_and_question(self):
        caps = query_captures(FIXTURES / "sample.json", "(pair key: (STRING) @k value: (value)* @v)")
        self.assertGreaterEqual(len(caps), 5)
        caps = query_captures(FIXTURES / "sample.json", '(object "{" @brace)')
        self.assertEqual(len(caps), 2)

    def test_literal_child_pattern(self):
        caps = query_captures(FIXTURES / "sample.json", '(array "[" @open)')
        self.assertEqual(len(caps), 1)
        self.assertEqual(caps[0]["text"], "[")

    def test_predicate_eq(self):
        with tempfile.NamedTemporaryFile("w", suffix=".scm", delete=False) as f:
            f.write('((STRING) @s (#eq? @s "\\"ctreesitter\\""))\n')
            qf = f.name
        try:
            p = run_ct("query", FIXTURES / "sample.json", "-g", "json", "-Q", qf)
            self.assertEqual(p.returncode, 0, p.stderr)
            lines = [l for l in p.stdout.splitlines() if l.strip()]
            self.assertEqual(len(lines), 1)
            self.assertIn('"ctreesitter"', lines[0])
        finally:
            os.unlink(qf)

    def test_predicate_not_eq(self):
        with tempfile.NamedTemporaryFile("w", suffix=".scm", delete=False) as f:
            f.write('((STRING) @s (#not-eq? @s "\\"ctreesitter\\""))\n')
            qf = f.name
        try:
            caps = json.loads(
                run_ct("query", FIXTURES / "sample.json", "-g", "json", "-Q", qf, "--json").stdout
            )["captures"]
            texts = [c["text"] for c in caps]
            self.assertNotIn('"ctreesitter"', texts)
            self.assertIn('"name"', texts)
        finally:
            os.unlink(qf)

    def test_predicate_match(self):
        with tempfile.NamedTemporaryFile("w", suffix=".scm", delete=False) as f:
            f.write('((STRING) @s (#match? @s "^\\"c[a-z]+\\"$"))\n')
            qf = f.name
        try:
            caps = json.loads(
                run_ct("query", FIXTURES / "sample.json", "-g", "json", "-Q", qf, "--json").stdout
            )["captures"]
            self.assertEqual([c["text"] for c in caps], ['"ctreesitter"'])
        finally:
            os.unlink(qf)

    def test_predicate_not_match_and_any_of(self):
        with tempfile.NamedTemporaryFile("w", suffix=".scm", delete=False) as f:
            f.write('((NUMBER) @n (#not-match? @n "^[0-9]+$"))\n')
            qf = f.name
        try:
            caps = json.loads(
                run_ct("query", FIXTURES / "sample.json", "-g", "json", "-Q", qf, "--json").stdout
            )["captures"]
            self.assertEqual([c["text"] for c in caps], ["-1.5e3"])
        finally:
            os.unlink(qf)
        with tempfile.NamedTemporaryFile("w", suffix=".scm", delete=False) as f:
            f.write('((STRING) @s (#any-of? @s "\\"name\\"" "\\"version\\""))\n')
            qf = f.name
        try:
            caps = json.loads(
                run_ct("query", FIXTURES / "sample.json", "-g", "json", "-Q", qf, "--json").stdout
            )["captures"]
            self.assertEqual(sorted(c["text"] for c in caps), ['"name"', '"version"'])
        finally:
            os.unlink(qf)

    def test_c_query_function_names(self):
        caps = query_captures(
            FIXTURES / "sample.c",
            "(function_def name: (identifier) @fn body: (compound) @body)",
            grammar="c",
        )
        fns = sorted(c["text"] for c in caps if c["capture"] == "fn")
        self.assertEqual(fns, ["add", "main"])
        bodies = [c for c in caps if c["capture"] == "body"]
        self.assertEqual(len(bodies), 2)

    def test_c_query_comment_and_call(self):
        caps = query_captures(FIXTURES / "sample.c", "(postfix (primary (identifier) @f) (postfix_op \"(\"))", grammar="c")
        names = sorted(c["text"] for c in caps)
        self.assertIn("printf", names)
        self.assertIn("add", names)

    def test_query_errors(self):
        cases = [
            ("(nosuchnode) @x", "unknown node type"),
            ("(pair", "expected ')'"),
            ("", "no patterns"),
            ("((STRING) @s (#eq? @s))", None),  # missing arg is allowed but never matches
            ("[ (NUMBER) ", "expected ']'"),
        ]
        for q, expected in cases:
            if expected is None:
                continue
            with self.subTest(query=q):
                p = run_ct("query", FIXTURES / "sample.json", "-g", "json", "-q", q)
                self.assertEqual(p.returncode, 2, (p.stdout, p.stderr))
                self.assertIn(expected, p.stderr)

    def test_query_requires_query_option(self):
        p = run_ct("query", FIXTURES / "sample.json", "-g", "json")
        self.assertEqual(p.returncode, 2)
        self.assertIn("usage: ctreesitter query", p.stderr)

    def test_query_missing_file(self):
        p = run_ct("query", "/nonexistent/x.json", "-g", "json", "-q", "(document) @d")
        self.assertEqual(p.returncode, 1)

    def test_query_unknown_field(self):
        p = run_ct("query", FIXTURES / "sample.json", "-g", "json", "-q", "(pair nosuch: (STRING))")
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown field", p.stderr)

    def test_query_syntax_error_exit_code(self):
        p = run_ct("query", FIXTURES / "sample.json", "-g", "json", "-q", "@x")
        self.assertEqual(p.returncode, 2)
        self.assertIn("query error", p.stderr)


class TestHighlight(unittest.TestCase):
    def test_highlight_json_spans(self):
        p = run_ct("highlight", FIXTURES / "sample.json", "-g", "json", "--json")
        self.assertEqual(p.returncode, 0, p.stderr)
        spans = json.loads(p.stdout)
        self.assertGreater(len(spans), 10)
        by_capture = {}
        for s in spans:
            by_capture.setdefault(s["capture"], []).append(s)
        self.assertIn("property", by_capture)
        self.assertIn("string", by_capture)
        self.assertIn("number", by_capture)
        self.assertIn("constant", by_capture)
        self.assertIn("punctuation", by_capture)
        keys = {s["text"] for s in by_capture["property"]}
        self.assertIn('"name"', keys)
        self.assertIn('"version"', keys)
        src = (FIXTURES / "sample.json").read_text().encode()
        for s in spans:
            self.assertEqual(src[s["start_byte"]:s["end_byte"]].decode(), s["text"])
            self.assertLessEqual(s["start_byte"], s["end_byte"])

    def test_highlight_ansi_and_plain(self):
        colored = run_ct("highlight", FIXTURES / "sample.json", "-g", "json")
        self.assertEqual(colored.returncode, 0, colored.stderr)
        self.assertIn("\x1b[", colored.stdout)
        stripped = ANSI_RE.sub("", colored.stdout)
        original = (FIXTURES / "sample.json").read_text()
        self.assertEqual(stripped, original if original.endswith("\n") else original + "\n")
        plain = run_ct("highlight", FIXTURES / "sample.json", "-g", "json", "--no-color")
        self.assertEqual(plain.returncode, 0)
        self.assertNotIn("\x1b[", plain.stdout)
        self.assertEqual(plain.stdout, stripped)

    def test_highlight_c_captures(self):
        p = run_ct("highlight", FIXTURES / "sample.c", "-g", "c", "--json")
        self.assertEqual(p.returncode, 0, p.stderr)
        spans = json.loads(p.stdout)
        captures = {s["capture"] for s in spans}
        for expected in ("keyword", "type", "function", "number", "string", "preproc"):
            self.assertIn(expected, captures)
        # the function name is captured as @function
        fn_names = [s["text"] for s in spans if s["capture"] == "function"]
        self.assertIn("add", fn_names)
        self.assertIn("main", fn_names)

    def test_highlight_c_comment(self):
        src = "// note\nint x = 1; /* block */\n"
        pth = write_temp(src, suffix=".c")
        try:
            p = run_ct("highlight", pth, "-g", "c", "--json")
            self.assertEqual(p.returncode, 0, p.stderr)
            spans = json.loads(p.stdout)
            comments = [s["text"] for s in spans if s["capture"] == "comment"]
            self.assertEqual(comments, ["// note", "/* block */"])
        finally:
            pth.unlink()

    def test_highlight_custom_query(self):
        with tempfile.NamedTemporaryFile("w", suffix=".scm", delete=False) as f:
            f.write('(NUMBER) @number\n')
            qf = f.name
        try:
            p = run_ct("highlight", FIXTURES / "sample.json", "-g", "json", "--json", "--query", qf)
            self.assertEqual(p.returncode, 0, p.stderr)
            spans = json.loads(p.stdout)
            self.assertTrue(all(s["capture"] == "number" for s in spans))
            self.assertEqual(sorted(s["text"] for s in spans), ["-1.5e3", "2", "32"])
        finally:
            os.unlink(qf)

    def test_highlight_custom_grammar_without_query(self):
        g = write_temp(
            'grammar mini\ntoken n = /[0-9]+/\nrule doc = n\n', suffix=".grammar"
        )
        f = write_temp("12")
        try:
            p = run_ct("highlight", f, "-g", g)
            self.assertEqual(p.returncode, 2)
            self.assertIn("no built-in highlights query", p.stderr)
        finally:
            g.unlink()
            f.unlink()


class TestSymbols(unittest.TestCase):
    def test_symbols_json(self):
        p = run_ct("symbols", FIXTURES / "sample.json", "-g", "json")
        self.assertEqual(p.returncode, 0, p.stderr)
        rows = [l.split("\t") for l in p.stdout.splitlines() if l.strip()]
        self.assertEqual(len(rows), 6)
        self.assertTrue(all(r[0] == "definition.property" for r in rows))
        names = [r[1] for r in rows]
        self.assertEqual(names, ['"name"', '"version"', '"features"', '"limits"', '"depth"', '"ratio"'])

    def test_symbols_json_output(self):
        p = run_ct("symbols", FIXTURES / "sample.c", "-g", "c", "--json")
        self.assertEqual(p.returncode, 0, p.stderr)
        data = json.loads(p.stdout)
        kinds = {}
        for sym in data["symbols"]:
            kinds.setdefault(sym["kind"], []).append(sym["name"])
        self.assertEqual(sorted(kinds.get("definition.function", [])), ["add", "main"])
        self.assertIn("point", kinds.get("definition.type", []))
        params = kinds.get("definition.parameter", [])
        self.assertIn("a", params)
        self.assertIn("b", params)
        first_fn = next(s for s in data["symbols"] if s["name"] == "add")
        self.assertEqual(first_fn["line"], 5)
        self.assertEqual(first_fn["col"], 5)

    def test_symbols_requires_file(self):
        p = run_ct("symbols")
        self.assertEqual(p.returncode, 2)


if __name__ == "__main__":
    unittest.main()
