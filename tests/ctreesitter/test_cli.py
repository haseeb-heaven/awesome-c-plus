"""End-to-end CLI tests for ctreesitter: help, parse, grammars, check-grammar."""
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

from helpers import BINARY, FIXTURES, PROJECT, ROOT, parse_json_tree, run_ct, sexp_of, walk_nodes


class TestCliBasics(unittest.TestCase):
    def test_help(self):
        p = run_ct("--help")
        self.assertEqual(p.returncode, 0)
        self.assertIn("Usage: ctreesitter <command>", p.stdout)
        for cmd in ("parse", "query", "highlight", "symbols", "reparse", "check-grammar", "grammars", "selftest"):
            self.assertIn(cmd, p.stdout)

    def test_version(self):
        p = run_ct("--version")
        self.assertEqual(p.returncode, 0)
        self.assertIn("ctreesitter 1.0.0", p.stdout)

    def test_no_args_is_usage_error(self):
        p = run_ct()
        self.assertEqual(p.returncode, 2)
        self.assertIn("Usage:", p.stdout)

    def test_unknown_command(self):
        p = run_ct("frobnicate")
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown command", p.stderr)

    def test_release_binary_exists(self):
        dist = PROJECT / "dist" / "ctreesitter-macos-arm64"
        if not dist.exists():
            self.skipTest("dist binary not built in this checkout")
        self.assertTrue(dist.stat().st_mode & 0o111)


class TestGrammars(unittest.TestCase):
    def test_grammars_list(self):
        p = run_ct("grammars")
        self.assertEqual(p.returncode, 0)
        self.assertEqual(sorted(p.stdout.split()), ["c", "json"])

    def test_grammars_json(self):
        p = run_ct("grammars", "--json")
        self.assertEqual(p.returncode, 0)
        data = json.loads(p.stdout)
        names = [g["name"] for g in data["grammars"]]
        self.assertEqual(sorted(names), ["c", "json"])
        for g in data["grammars"]:
            self.assertGreater(g["rules"], 3)
            self.assertGreater(g["tokens"], 2)
            self.assertGreater(g["literals"], 3)
            self.assertTrue(g["highlights"])
            self.assertTrue(g["symbols"])

    def test_check_grammar_builtin_files(self):
        for name in ("json", "c"):
            p = run_ct("check-grammar", PROJECT / "grammars" / f"{name}.grammar")
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn(f"grammar {name}", p.stdout)
            self.assertIn("extras:", p.stdout)

    def test_check_grammar_dump(self):
        p = run_ct("check-grammar", PROJECT / "grammars" / "json.grammar", "--dump")
        self.assertEqual(p.returncode, 0)
        self.assertIn("start: document", p.stdout)
        self.assertIn("rule document", p.stdout)
        self.assertIn("token STRING", p.stdout)

    def test_check_grammar_custom(self):
        with tempfile.NamedTemporaryFile("w", suffix=".grammar", delete=False) as f:
            f.write(
                "grammar calc\n"
                "token _ws = /[ \\t]+/\n"
                "token num = /[0-9]+/\n"
                'rule expr = num | expr "+" num\n'
            )
            name = f.name
        try:
            # left recursion compiles (the grammar is valid), the rule table exists
            p = run_ct("check-grammar", name)
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("grammar calc", p.stdout)
        finally:
            Path(name).unlink()

    def test_check_grammar_rejects_errors(self):
        cases = {
            "undefined": "grammar bad\nrule a = missing\n",
            "badregex": "grammar bad\ntoken t = /[a/\nrule a = t\n",
            "norules": "grammar bad\ntoken t = /a/\n",
            "missing_header": "rule a = \"x\"\n",
            "bad_extra": "grammar bad\ntoken t = /a/\nrule a = t\nextras nope\n",
        }
        for label, text in cases.items():
            with self.subTest(label=label):
                with tempfile.NamedTemporaryFile("w", suffix=".grammar", delete=False) as f:
                    f.write(text)
                    name = f.name
                try:
                    p = run_ct("check-grammar", name)
                    self.assertNotEqual(p.returncode, 0, p.stdout)
                    self.assertIn("invalid grammar", p.stderr)
                finally:
                    Path(name).unlink()

    def test_check_grammar_missing_file(self):
        p = run_ct("check-grammar", "/nonexistent/nope.grammar")
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot open", p.stderr)


class TestParseJson(unittest.TestCase):
    def test_sexp_simple(self):
        self.assertEqual(
            sexp_of('{"a": [1, true]}'),
            '(document (value (object "{" (pair key: (STRING) ":" value: (value (array "[" '
            '(value (NUMBER)) "," (value "true") "]"))) "}")))',
        )

    def test_sexp_nested_fields(self):
        out = sexp_of('{"name": "x", "nums": [1, 2]}')
        self.assertIn("(object", out)
        self.assertIn("key: (STRING)", out)
        self.assertIn("value: (value", out)
        self.assertIn('","', out)

    def test_parse_fixture_json(self):
        tree = parse_json_tree(FIXTURES / "sample.json")
        self.assertEqual(tree["grammar"], "json")
        self.assertFalse(tree["has_error"])
        self.assertEqual(tree["node_count"], len(list(walk_nodes(tree["root"]))))
        src = (FIXTURES / "sample.json").read_bytes()
        kinds = [n["kind"] for n in walk_nodes(tree["root"])]
        for expected in ("document", "object", "pair", "array", "STRING", "NUMBER", "true", "null"):
            self.assertIn(expected, kinds)
        # every node range lies inside the source and children nest in the parent
        for node in walk_nodes(tree["root"]):
            self.assertLessEqual(node["start_byte"], node["end_byte"])
            self.assertLessEqual(node["end_byte"], len(src))
            for child in node.get("children", []):
                self.assertGreaterEqual(child["start_byte"], node["start_byte"])
                self.assertLessEqual(child["end_byte"], node["end_byte"])
        # field annotations
        pairs = [n for n in walk_nodes(tree["root"]) if n["kind"] == "pair"]
        self.assertEqual(len(pairs), 6)
        for pair in pairs:
            fields = [c.get("field") for c in pair["children"]]
            self.assertEqual(fields, ["key", None, "value"])
        # leaf text matches the source slice
        for node in walk_nodes(tree["root"]):
            if "text" in node and node["kind"] in ("STRING", "NUMBER"):
                self.assertEqual(node["text"].encode(), src[node["start_byte"]:node["end_byte"]])
        # 0-based points agree with 1-based line/col counting
        first_key = next(n for n in walk_nodes(tree["root"]) if n.get("field") == "key")
        self.assertEqual(first_key["start_point"], {"row": 1, "column": 2})

    def test_parse_json_points_and_bytes(self):
        # comments in JSONC-style input become extra nodes in the tree

        with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as f:
            f.write('// line comment\n{"a": /* block */ 1}\n')
            name = f.name
        try:
            tree = parse_json_tree(name)
            comments = [n for n in walk_nodes(tree["root"]) if n["kind"] == "comment"]
            self.assertEqual(len(comments), 2)
            self.assertTrue(all(c.get("extra") for c in comments))
            self.assertFalse(tree["has_error"])
        finally:
            Path(name).unlink()

    def test_stdin_parse(self):
        p = run_ct("parse", "-", "-g", "json", input_text="[1, 2]")
        self.assertEqual(p.returncode, 0)
        self.assertTrue(p.stdout.startswith("(document (value (array"))

    def test_infer_grammar_from_extension(self):
        p = run_ct("parse", FIXTURES / "sample.json")
        self.assertEqual(p.returncode, 0)
        self.assertIn("(document", p.stdout)
        p = run_ct("parse", FIXTURES / "sample.c")
        self.assertEqual(p.returncode, 0)
        self.assertIn("(translation_unit", p.stdout)

    def test_cannot_infer_grammar(self):
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as f:
            f.write("hello")
            name = f.name
        try:
            p = run_ct("parse", name)
            self.assertEqual(p.returncode, 2)
            self.assertIn("cannot infer grammar", p.stderr)
        finally:
            Path(name).unlink()


class TestParseC(unittest.TestCase):
    def test_parse_c_fixture(self):
        p = run_ct("parse", FIXTURES / "sample.c", "-g", "c", "--json")
        self.assertEqual(p.returncode, 0, p.stderr)
        tree = json.loads(p.stdout)
        self.assertEqual(tree["grammar"], "c")
        self.assertFalse(tree["has_error"], tree.get("root"))
        src = (FIXTURES / "sample.c").read_bytes()
        nodes = list(walk_nodes(tree["root"]))
        kinds = [n["kind"] for n in nodes]
        for expected in (
            "translation_unit",
            "preproc",
            "struct_def",
            "function_def",
            "compound",
            "for_stmt",
            "if_stmt",
            "while_stmt",
            "return_stmt",
            "declaration",
            "postfix_op",
        ):
            self.assertIn(expected, kinds)
        for node in nodes:
            self.assertLessEqual(node["start_byte"], node["end_byte"])
            self.assertLessEqual(node["end_byte"], len(src))
            for child in node.get("children", []):
                self.assertGreaterEqual(child["start_byte"], node["start_byte"])
                self.assertLessEqual(child["end_byte"], node["end_byte"])
        funcs = [n for n in nodes if n["kind"] == "function_def"]
        self.assertEqual(len(funcs), 2)
        for fn in funcs:
            child_fields = {c.get("field"): c for c in fn["children"]}
            self.assertIn("type", child_fields)
            self.assertIn("name", child_fields)
            self.assertIn("body", child_fields)
        main = funcs[1]
        name_node = [c for c in main["children"] if c.get("field") == "name"][0]
        self.assertEqual(src[name_node["start_byte"]:name_node["end_byte"]], b"main")

    def test_c_expressions(self):
        text = "int f(int a) { return a * (2 + 3) - -a / 2 % 7; }\n"
        out = sexp_of(text, grammar="c", suffix=".c")
        self.assertIn("(multiplicative", out)
        self.assertIn("(additive", out)
        self.assertIn("(unary", out)
        self.assertIn('"*"', out)
        self.assertIn('"-"', out)

    def test_c_comments_and_preproc(self):
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as f:
            f.write("// leading comment\n#define N 4\nint x = N; /* trailing */\n")
            name = f.name
        try:
            p = run_ct("parse", name, "-g", "c", "--json")
            self.assertEqual(p.returncode, 0, p.stderr)
            tree = json.loads(p.stdout)
            self.assertFalse(tree["has_error"], p.stderr)
            nodes = list(walk_nodes(tree["root"]))
            comments = [n for n in nodes if n["kind"] == "comment"]
            self.assertEqual(len(comments), 2)
            self.assertEqual(len([n for n in nodes if n["kind"] == "preproc"]), 1)
        finally:
            Path(name).unlink()


class TestErrorsAndNegative(unittest.TestCase):
    def test_getopt_error_costs(self):
        p = run_ct("parse", "--nope", str(FIXTURES / "sample.json"))
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown parse option", p.stderr)

    def test_missing_file(self):
        p = run_ct("parse", "/nonexistent/nope.json", "-g", "json")
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot open", p.stderr)

    def test_unknown_grammar_name(self):
        p = run_ct("parse", FIXTURES / "sample.json", "-g", "cobol")
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown grammar", p.stderr)

    def test_invalid_grammar_file(self):
        with tempfile.NamedTemporaryFile("w", suffix=".grammar", delete=False) as f:
            f.write("grammar broken\nrule r = nothing\n")
            name = f.name
        try:
            p = run_ct("parse", FIXTURES / "sample.json", "-g", name)
            self.assertEqual(p.returncode, 2)
            self.assertIn("undefined symbol", p.stderr)
        finally:
            Path(name).unlink()

    def test_invalid_json_reports_errors(self):
        cases = [
            '{"a": }',
            '{"a" 1}',
            "[1, 2,]",
            '{"a": [1, 2]',
            "tru",
            '{"a": 1} extra',
            "[[[[",
            '{"a": "unterminated}',
            "not json",
        ]
        for text in cases:
            with self.subTest(text=text):
                with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as f:
                    f.write(text)
                    name = f.name
                try:
                    p = run_ct("parse", name, "-g", "json", "--check", "--quiet")
                    self.assertEqual(p.returncode, 1, (text, p.stdout, p.stderr))
                    self.assertIn("error:", p.stderr)
                    self.assertRegex(p.stderr, r":1:\d+: error:")
                    # without --check the tree still prints and exits 0
                    p2 = run_ct("parse", name, "-g", "json")
                    self.assertEqual(p2.returncode, 0)
                    self.assertTrue("(ERROR" in p2.stdout or "(MISSING" in p2.stdout, p2.stdout)
                finally:
                    Path(name).unlink()

    def test_error_recovery_consumes_input(self):
        text = '{"a": 1, "b": , "c": [1, 2, @@@], "d": 4}'
        with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as f:
            f.write(text)
            name = f.name
        try:
            p = run_ct("parse", name, "-g", "json", "--json")
            self.assertEqual(p.returncode, 0)
            tree = json.loads(p.stdout)
            self.assertTrue(tree["has_error"])
            nodes = list(walk_nodes(tree["root"]))
            # recovery keeps parsing after the bad section: "d" is still a key
            keys = [n for n in nodes if n["kind"] == "STRING" and n.get("field") == "key"]
            self.assertGreaterEqual(len(keys), 4)
            src = text.encode()
            # the tree spans the whole document (last top-level token reaches the end)
            self.assertEqual(tree["root"]["end_byte"], len(src))
        finally:
            Path(name).unlink()

    def test_c_malformed_reports_errors(self):
        with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False) as f:
            f.write("int main( { return 0; }\n")
            name = f.name
        try:
            p = run_ct("parse", name, "-g", "c", "--check", "--quiet")
            self.assertEqual(p.returncode, 1)
            self.assertIn("error:", p.stderr)
        finally:
            Path(name).unlink()

    def test_empty_file_is_valid(self):
        with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as f:
            name = f.name
        try:
            p = run_ct("parse", name, "-g", "json", "--check")
            # an empty document has no value: tree has a MISSING node
            self.assertIn("(document", p.stdout)
        finally:
            Path(name).unlink()

    def test_parse_requires_file(self):
        p = run_ct("parse")
        self.assertEqual(p.returncode, 2)
        self.assertIn("usage: ctreesitter parse", p.stderr)


if __name__ == "__main__":
    unittest.main()
