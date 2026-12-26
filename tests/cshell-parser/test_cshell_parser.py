#!/usr/bin/env python3
"""End-to-end tests for cshell-parser: a POSIX shell lexer, parser, AST and
pretty-printer in Modern C+.

Run with pytest (`python3 -m pytest tests/cshell-parser -q`) or unittest
(`python3 -m unittest discover -s tests/cshell-parser`). The suite builds
apps/cshell-parser/bin/cshell-parser on first use and uses only local files.
"""
import json
import os
import re
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cshell-parser")
BIN = os.path.join(APP, "bin", "cshell-parser")
EMBED = os.path.join(APP, "bin", "embed")
FIXTURES = os.path.join(HERE, "fixtures")
GOLDEN = os.path.join(HERE, "golden")


def _cplus():
    env = os.environ.get("CPLUS")
    if env:
        return env
    sdk = os.path.join(os.path.expanduser("~"), ".capy", "work", "cplus-sdk", "bin", "c+")
    if os.path.isfile(sdk) and os.access(sdk, os.X_OK):
        return sdk
    return shutil.which("c+")


def ensure_built():
    if not os.path.isfile(BIN) and not os.path.isfile(os.path.join(APP, "bin", "cshell-parser")):
        subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True, cwd=APP)


def run(args, stdin=None, cwd=None):
    return subprocess.run([BIN] + list(args), input=stdin, capture_output=True, text=True, cwd=cwd)


def norm_ast(x):
    """Strip source positions and separator spellings so canonical output can
    be compared with the AST of the original source."""
    if isinstance(x, dict):
        return {k: norm_ast(v) for k, v in x.items() if k not in ("line", "col", "seps")}
    if isinstance(x, list):
        return [norm_ast(v) for v in x]
    return x


def fixture_names():
    return sorted(f[:-3] for f in os.listdir(FIXTURES) if f.endswith(".sh"))


class ShellTestCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def json_of(self, src=None, path=None):
        args = ["--json"]
        if path:
            args.append(path)
            p = run(args)
        else:
            args += ["-e", src]
            p = run(args)
        self.assertEqual(p.returncode, 0, p.stderr)
        return json.loads(p.stdout)


class TestCli(ShellTestCase):
    def test_help(self):
        p = run(["--help"])
        self.assertEqual(p.returncode, 0)
        for flag in ("--json", "--sexp", "--tokens", "--pretty", "--stats", "--check",
                     "--bench", "--selftest", "-e", "--version"):
            self.assertIn(flag, p.stdout)

    def test_version(self):
        p = run(["--version"])
        self.assertEqual(p.returncode, 0)
        self.assertRegex(p.stdout.strip(), r"^cshell-parser \d+\.\d+\.\d+$")

    def test_unknown_option(self):
        p = run(["--bogus"])
        self.assertEqual(p.returncode, 2)
        self.assertIn("unknown option", p.stderr)

    def test_missing_file(self):
        p = run(["/nonexistent/definitely-missing.sh"])
        self.assertEqual(p.returncode, 2)
        self.assertIn("cannot open", p.stderr)

    def test_check_quiet_on_success(self):
        p = run(["--check", "-e", "echo ok"])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, "")
        self.assertEqual(p.stderr, "")

    def test_check_reports_error(self):
        p = run(["--check", "-e", "if true; then echo"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("<string>:1:19: SyntaxError: unexpected end of input (expected `fi')", p.stderr)

    def test_stdin_is_default_input(self):
        p = run(["--json"], stdin="echo hi\n")
        self.assertEqual(p.returncode, 0, p.stderr)
        ast = json.loads(p.stdout)
        self.assertEqual(ast["type"], "Script")

    def test_dash_means_stdin(self):
        p = run(["--pretty", "-"], stdin="echo   hi\n")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, "echo hi\n")

    def test_file_input_and_position_in_error(self):
        with tempfile.TemporaryDirectory() as td:
            path = os.path.join(td, "broken.sh")
            with open(path, "w") as f:
                f.write("echo ok\nif true; then\n  echo \"unterminated\nfi\n")
            p = run(["--check", path])
            self.assertEqual(p.returncode, 1)
            self.assertIn(path + ":3:8: SyntaxError: unterminated double-quoted string", p.stderr)


class TestLexer(ShellTestCase):
    def tokens(self, src):
        p = run(["--tokens", "-e", src])
        self.assertEqual(p.returncode, 0, p.stderr)
        rows = []
        for line in p.stdout.split("\n"):
            if not line.strip():
                continue
            parts = line.split(" ", 2)
            while len(parts) < 3:
                parts.append("")
            rows.append(parts)
        return rows

    def test_operator_and_word_tokens(self):
        toks = self.tokens("echo a | grep -v x && true")
        kinds = [t[1] for t in toks]
        self.assertEqual(kinds[-1], "EOF")
        self.assertEqual(kinds.count("OP"), 2)
        self.assertEqual(toks[0][0], "1:1")
        self.assertEqual(toks[0][2], "echo")

    def test_io_number(self):
        toks = self.tokens("cmd 2>&1 >out")
        kinds = [t[1] for t in toks]
        self.assertEqual(kinds[1], "IONUM")
        self.assertEqual(toks[1][2], "2")
        self.assertEqual(toks[2][2], ">&")

    def test_comments_and_line_continuation(self):
        p = run(["--tokens", "-e", "echo a # comment here\n"])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertNotIn("#", p.stdout)
        self.assertIn("WORD echo", p.stdout)
        self.assertIn("WORD a", p.stdout)
        p = run(["--tokens", "-e", "echo a\\\nb"])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("1:6 WORD a\\\nb", p.stdout)

    def test_raw_word_keeps_quotes(self):
        toks = self.tokens("echo \"a b\" 'c d'")
        self.assertEqual(toks[1][2], "\"a b\"")
        self.assertEqual(toks[2][2], "'c d'")

    def test_multiline_quotes(self):
        p = run(["--tokens", "-e", "echo \"line1\nline2\"\nafter"])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("1:6 WORD \"line1\nline2\"", p.stdout)
        self.assertIn("3:1 WORD after", p.stdout)


    def test_raw_word_keeps_quotes(self):
        toks = self.tokens("echo \"a b\" 'c d'")
        self.assertEqual(toks[1][2], "\"a b\"")
        self.assertEqual(toks[2][2], "'c d'")

class TestAst(ShellTestCase):
    def test_pipeline(self):
        ast = self.json_of("a | b | c")
        pipe = ast["commands"][0]["items"][0]
        self.assertEqual(pipe["type"], "Pipeline")
        self.assertEqual(len(pipe["commands"]), 3)
        self.assertEqual(pipe["ops"], ["|", "|"])
        self.assertFalse(pipe["bang"])

    def test_bang_pipeline(self):
        pipe = self.json_of("! a | b")["commands"][0]["items"][0]
        self.assertTrue(pipe["bang"])
        self.assertEqual(len(pipe["commands"]), 2)

    def test_and_or_left_assoc(self):
        node = self.json_of("a && b || c")["commands"][0]["items"][0]
        self.assertEqual(node["type"], "AndOr")
        self.assertEqual(node["op"], "||")
        self.assertEqual(node["left"]["op"], "&&")
        self.assertEqual(node["right"]["type"], "Simple")

    def test_assignments_and_words_and_redirs(self):
        simple = self.json_of("A=1 B+=two cmd arg 2>err <in")["commands"][0]["items"][0]
        self.assertEqual([a["name"] for a in simple["assignments"]], ["A", "B"])
        self.assertNotIn("append", simple["assignments"][0])
        self.assertTrue(simple["assignments"][1]["append"])
        self.assertEqual(len(simple["words"]), 2)
        self.assertEqual([r["op"] for r in simple["redirs"]], [">", "<"])
        self.assertEqual(simple["redirs"][0]["fd"], "2")
        self.assertIsNone(simple["redirs"][1]["fd"])

    def test_if_elif_else(self):
        ast = self.json_of("if a; then b; elif c; then d; elif e; then f; else g; fi")
        node = ast["commands"][0]["items"][0]
        self.assertEqual(node["type"], "If")
        self.assertEqual(len(node["branches"]), 3)
        self.assertEqual(node["branches"][0]["cond"]["type"], "List")
        self.assertIsNotNone(node["else"])

    def test_if_without_else(self):
        node = self.json_of("if a; then b; fi")["commands"][0]["items"][0]
        self.assertIsNone(node["else"])

    def test_while_and_until(self):
        w = self.json_of("while a; do b; done")["commands"][0]["items"][0]
        u = self.json_of("until a; do b; done")["commands"][0]["items"][0]
        self.assertEqual((w["type"], w["until"]), ("While", False))
        self.assertEqual((u["type"], u["until"]), ("While", True))

    def test_for_with_and_without_in(self):
        f1 = self.json_of("for i in a b c; do echo $i; done")["commands"][0]["items"][0]
        self.assertEqual(f1["type"], "For")
        self.assertEqual(f1["name"], "i")
        self.assertTrue(f1["has_in"])
        self.assertEqual(len(f1["words"]), 3)
        f2 = self.json_of("for i; do echo; done")["commands"][0]["items"][0]
        self.assertFalse(f2["has_in"])
        f3 = self.json_of("for i do echo; done")["commands"][0]["items"][0]
        self.assertFalse(f3["has_in"])

    def test_case(self):
        node = self.json_of("case $x in a|b) echo ab ;; c) ;; *) echo other; esac")["commands"][0]["items"][0]
        self.assertEqual(node["type"], "Case")
        self.assertEqual(len(node["items"]), 3)
        self.assertEqual(len(node["items"][0]["patterns"]), 2)
        self.assertEqual(node["items"][0]["terminator"], ";;")
        self.assertIsNone(node["items"][1]["body"])
        self.assertIsNotNone(node["items"][2]["body"])

    def test_subshell_brace_function(self):
        ast = self.json_of("(a) ; { b; c; } ; f() { echo hi; }")
        items = ast["commands"][0]["items"]
        self.assertEqual([i["type"] for i in items], ["Subshell", "Brace", "Func"])
        self.assertEqual(items[2]["name"], "f")
        self.assertEqual(items[2]["body"]["type"], "Brace")

    def test_compound_redirects(self):
        node = self.json_of("{ echo a; } >out 2>&1")["commands"][0]["items"][0]
        self.assertEqual([r["op"] for r in node["redirs"]], [">", ">&"])
        self.assertEqual(node["redirs"][1]["fd"], "2")

    def test_heredoc_ast(self):
        node = self.json_of("cat <<EOF\nhello $x\nEOF\n")["commands"][0]["items"][0]
        r = node["redirs"][0]
        self.assertEqual(r["op"], "<<")
        self.assertEqual(r["heredoc"]["delim"], "EOF")
        self.assertFalse(r["heredoc"]["quoted"])
        self.assertEqual(r["heredoc"]["body"], "hello $x\n")

    def test_heredoc_quoted_and_strip(self):
        node = self.json_of("cat <<-'END'\n\tbody\n\tEND\n")["commands"][0]["items"][0]
        r = node["redirs"][0]
        self.assertEqual(r["op"], "<<-")
        self.assertTrue(r["heredoc"]["quoted"])
        self.assertEqual(r["heredoc"]["body"], "\tbody\n")

    def test_multiple_heredocs_on_one_line(self):
        node = self.json_of("cat <<A <<B\nfirst\nA\nsecond\nB\n")["commands"][0]["items"][0]
        self.assertEqual(node["redirs"][0]["heredoc"]["body"], "first\n")
        self.assertEqual(node["redirs"][1]["heredoc"]["body"], "second\n")

    def test_word_parts(self):
        word = self.json_of("echo a\"b$c\"'d'")["commands"][0]["items"][0]["words"][1]
        kinds = [p["type"] for p in word["parts"]]
        self.assertEqual(kinds, ["Literal", "DoubleQuote", "SingleQuote"])
        dq = word["parts"][1]["parts"]
        self.assertEqual([p["type"] for p in dq], ["Literal", "Param"])
        self.assertEqual(dq[1]["name"], "c")

    def test_param_operators(self):
        words = self.json_of("echo ${x:-d} ${#y} ${z:=1} ${w#p} ${v%%s} ${u:+alt} ${t:?err}")["commands"][0]["items"][0]["words"]
        params = [w["parts"][0] for w in words[1:]]
        got = [(p["name"], p.get("op"), p.get("length")) for p in params]
        self.assertEqual(got, [("x", ":-", None), ("y", None, True), ("z", ":=", None),
                               ("w", "#", None), ("v", "%%", None), ("u", ":+", None), ("t", ":?", None)])
        self.assertEqual(params[0]["arg"]["type"], "Word")

    def test_bash_array_and_indirect_params(self):
        words = self.json_of("echo ${a[@]} ${!prefix} ${x:1:2} ${y//a/b}")["commands"][0]["items"][0]["words"]
        parts = [w["parts"][0] for w in words[1:]]
        self.assertEqual(parts[0]["name"], "a[@]")
        self.assertEqual(parts[1]["op"], "!")
        self.assertEqual(parts[1]["name"], "prefix")
        self.assertEqual(parts[2]["op"], ":")
        self.assertEqual(parts[3]["op"], "//")

    def test_command_substitution_nested(self):
        word = self.json_of("echo $(echo $(printf '%s' inner))")["commands"][0]["items"][0]["words"][1]
        sub = word["parts"][0]
        self.assertEqual(sub["type"], "CmdSub")
        inner = sub["script"]["commands"][0]["items"][0]["words"][1]["parts"][0]
        self.assertEqual(inner["type"], "CmdSub")

    def test_backquote(self):
        sub = self.json_of("echo `date +%s`")["commands"][0]["items"][0]["words"][1]["parts"][0]
        self.assertEqual(sub["type"], "Backquote")
        self.assertEqual(sub["script"]["commands"][0]["items"][0]["words"][0]["parts"][0]["text"], "date")

    def test_arithmetic_precedence(self):
        expr = self.json_of("echo $((1 + 2 * 3))")["commands"][0]["items"][0]["words"][1]["parts"][0]["expr"]
        self.assertEqual(expr["op"], "+")
        self.assertEqual(expr["left"]["text"], "1")
        self.assertEqual(expr["right"]["op"], "*")

    def test_arithmetic_ternary_and_assign(self):
        words = self.json_of("echo $((a ? b : c)) $((x += 2))")["commands"][0]["items"][0]["words"]
        tern = words[1]["parts"][0]["expr"]
        self.assertEqual(tern["type"], "Ternary")
        asg = words[2]["parts"][0]["expr"]
        self.assertEqual(asg["type"], "Assign")
        self.assertEqual(asg["op"], "+=")

    def test_ansi_quote(self):
        p = self.json_of("echo $'a\\nb'")["commands"][0]["items"][0]["words"][1]["parts"][0]
        self.assertEqual(p, {"type": "AnsiQuote", "text": "a\nb"})

    def test_script_with_separators(self):
        ast = self.json_of("echo a\necho b; echo c\n")
        items = ast["commands"][0]["items"]
        self.assertEqual(len(items), 3)
        self.assertEqual(ast["commands"][0]["seps"], ["\n", ";", "\n"])
        one = self.json_of("echo a\n")
        self.assertEqual(len(one["commands"]), 1)
        self.assertEqual(len(one["commands"][0]["items"]), 1)

    def test_sexp_output(self):
        p = run(["--sexp", "-e", "echo hi | wc -l"])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertTrue(p.stdout.startswith("(script (list (pipe (simple (word (lit \"echo\"))"))
        p = run(["--sexp", "-e", "if a; then b; fi"])
        self.assertIn("(if (cond", p.stdout)


class TestGolden(ShellTestCase):
    def test_golden_json(self):
        for name in fixture_names():
            with self.subTest(fixture=name):
                p = run(["--json", os.path.join(FIXTURES, name + ".sh")])
                self.assertEqual(p.returncode, 0, p.stderr)
                self.assertEqual(json.loads(p.stdout),
                                 json.load(open(os.path.join(GOLDEN, name + ".json"))))

    def test_golden_pretty(self):
        for name in fixture_names():
            with self.subTest(fixture=name):
                p = run(["--pretty", os.path.join(FIXTURES, name + ".sh")])
                self.assertEqual(p.returncode, 0, p.stderr)
                self.assertEqual(p.stdout, open(os.path.join(GOLDEN, name + ".pretty.sh")).read())


class TestPrettyRoundTrip(ShellTestCase):
    def test_pretty_is_idempotent_and_ast_stable(self):
        for name in fixture_names():
            with self.subTest(fixture=name):
                src = os.path.join(FIXTURES, name + ".sh")
                first = run(["--pretty", src])
                self.assertEqual(first.returncode, 0, first.stderr)
                second = run(["--pretty", "-"], stdin=first.stdout)
                self.assertEqual(second.returncode, 0, second.stderr)
                self.assertEqual(first.stdout, second.stdout)
                ast1 = self.json_of(path=src)
                ast2 = self.json_of(src=first.stdout)
                self.assertEqual(norm_ast(ast1), norm_ast(ast2))


class TestExecution(ShellTestCase):
    """End-to-end: the pretty-printed script must execute exactly like the
    original under POSIX dash (same stdout/stderr, same exit code)."""

    def test_exec_fixtures_match_dash(self):
        exec_dir = os.path.join(FIXTURES, "exec")
        names = sorted(f for f in os.listdir(exec_dir) if f.endswith(".sh"))
        self.assertGreaterEqual(len(names), 8)
        for name in names:
            with self.subTest(fixture=name):
                src = os.path.join(exec_dir, name)
                pretty = run(["--pretty", src])
                self.assertEqual(pretty.returncode, 0, pretty.stderr)
                with tempfile.TemporaryDirectory() as td:
                    pp = os.path.join(td, "pretty.sh")
                    with open(pp, "w") as f:
                        f.write(pretty.stdout)
                    a = subprocess.run(["dash", src], capture_output=True, text=True, cwd=td)
                    b = subprocess.run(["dash", pp], capture_output=True, text=True, cwd=td)
                    self.assertEqual(a.returncode, b.returncode, (name, a.stderr, b.stderr))
                    self.assertEqual(a.stdout, b.stdout, name)
                    self.assertEqual(a.stderr, b.stderr, name)

    def test_glob_semantics_preserved(self):
        script = "echo *.txt \\*.txt\nfor f in *.txt; do echo got $f; done\n"
        pretty = run(["--pretty", "-e", script])
        self.assertEqual(pretty.returncode, 0, pretty.stderr)
        with tempfile.TemporaryDirectory() as td:
            for n in ("b.txt", "a.txt"):
                open(os.path.join(td, n), "w").write("x")
            pp = os.path.join(td, "pp.sh")
            open(pp, "w").write(pretty.stdout)
            a = subprocess.run(["dash", "-c", script], capture_output=True, text=True, cwd=td)
            b = subprocess.run(["dash", pp], capture_output=True, text=True, cwd=td)
            self.assertEqual(a.stdout, b.stdout)
            self.assertIn("*.txt", b.stdout)
            self.assertIn("got a.txt", b.stdout)

    def test_case_pattern_glob_preserved(self):
        script = "for f in foo.tmp bar.log baz.tmp; do case $f in *.tmp) echo tmp:$f ;; *) echo other:$f ;; esac; done\n"
        pretty = run(["--pretty", "-e", script])
        self.assertEqual(pretty.returncode, 0, pretty.stderr)
        a = subprocess.run(["dash", "-c", script], capture_output=True, text=True)
        b = subprocess.run(["dash", "-c", pretty.stdout], capture_output=True, text=True)
        self.assertEqual(a.stdout, b.stdout)
        self.assertEqual(b.stdout.count("tmp:"), 2)


class TestNegative(ShellTestCase):
    def test_negative_fixtures(self):
        expected = json.load(open(os.path.join(FIXTURES, "negative", "expected.json")))
        self.assertGreaterEqual(len(expected), 20)
        for name, want in expected.items():
            with self.subTest(fixture=name):
                path = os.path.join(FIXTURES, "negative", name)
                p = run(["--json", path])
                self.assertEqual(p.returncode, 1, p.stderr)
                self.assertEqual(p.stdout, "")
                line = p.stderr.strip()
                self.assertTrue(line.startswith("%s:%d:%d: SyntaxError: " % (path, want["line"], want["col"])), line)
                self.assertIn(want["message"], line)
                if want.get("dash_rejects"):
                    # POSIX syntax errors are rejected by dash as well
                    d = subprocess.run(["dash", "-n", path], capture_output=True, text=True)
                    self.assertNotEqual(d.returncode, 0, name)

    def test_inline_syntax_errors(self):
        cases = [
            "echo hi |",
            "echo hi &&",
            "echo hi >",
            "if true; then echo",
            "for i in 1 2; do echo $i",
            "while true; do",
            "case x in a) echo",
            "echo $(",
            "echo $((1 / ))",
            "echo ${x",
            "echo `date",
            "cat <<EOF\nno end\n",
            "f() ",
            "{ }",
            "then echo x",
            "echo hi )",
        ]
        for src in cases:
            with self.subTest(src=src):
                p = run(["--json", "-e", src])
                self.assertEqual(p.returncode, 1, (src, p.stdout[:80]))
                self.assertIn("SyntaxError", p.stderr)

    def test_tokens_mode_also_reports_lex_errors(self):
        p = run(["--tokens", "-e", "echo 'unterminated"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("unterminated single-quoted string", p.stderr)


class TestStatsAndBench(ShellTestCase):
    def test_stats(self):
        p = run(["--stats", "-e", "for i in 1 2; do echo $i; done"])
        self.assertEqual(p.returncode, 0, p.stderr)
        kv = dict(line.split(": ", 1) for line in p.stdout.strip().split("\n"))
        self.assertEqual(kv["tokens"], "11")
        self.assertGreater(int(kv["nodes"]), 5)
        self.assertGreater(int(kv["depth"]), 2)
        self.assertEqual(kv["bytes"], str(len("for i in 1 2; do echo $i; done")))

    def test_bench(self):
        p = run(["--bench", "5", os.path.join(FIXTURES, "complex.sh")])
        self.assertEqual(p.returncode, 0, p.stderr)
        kv = dict(line.split(": ", 1) for line in p.stdout.strip().split("\n"))
        self.assertEqual(kv["parses"], "5")
        self.assertGreater(float(kv["total_ms"]), 0.0)
        self.assertGreater(float(kv["throughput_mb_s"]), 0.0)
        self.assertGreater(int(kv["nodes"]), 50)

    def test_selftest(self):
        p = run(["--selftest"])
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertRegex(p.stdout.strip(), r"^selftest: \d+ passed, 0 failed, \d+ total$")


class TestRepoScripts(ShellTestCase):
    def test_differential_against_dash_on_repository_scripts(self):
        """For every shell script in the repository, our accept/reject verdict
        matches `dash -n` (POSIX). Bash-only scripts are rejected by both."""
        import glob
        paths = sorted(set(glob.glob(os.path.join(ROOT, "scripts", "*.sh")) +
                           glob.glob(os.path.join(ROOT, "apps", "*", "build.sh")) +
                           glob.glob(os.path.join(ROOT, "apps", "*", "run.sh"))))
        self.assertGreaterEqual(len(paths), 8)
        accepted = 0
        for path in paths:
            if not os.path.isfile(path):
                continue
            with self.subTest(script=os.path.relpath(path, ROOT)):
                ours = run(["--check", path])
                dash = subprocess.run(["dash", "-n", path], capture_output=True, text=True)
                self.assertEqual(ours.returncode == 0, dash.returncode == 0,
                                 (ours.stderr, dash.stderr))
                if ours.returncode == 0:
                    accepted += 1
        self.assertGreaterEqual(accepted, 6)


class TestLibraryEmbed(ShellTestCase):
    def test_embed_example_builds_and_runs(self):
        cplus = _cplus()
        self.assertIsNotNone(cplus, "C+ compiler not found")
        os.makedirs(os.path.join(APP, "bin"), exist_ok=True)
        subprocess.run([cplus, "build", os.path.join(APP, "examples", "embed.cp"),
                        "--release", "--default", "--no-werror", "--sanitize=none",
                        "-I", os.path.join(APP, "src"), "-o", EMBED],
                       check=True, cwd=APP, capture_output=True, text=True)
        p = subprocess.run([EMBED, "for f in a b; do echo $f; done"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("top-level lists: 1, statements in first list: 1", p.stdout)
        self.assertIn("for-loop variable: f, word count: 2", p.stdout)
        self.assertIn("for f in a b; do", p.stdout)
        p = subprocess.run([EMBED, "a | b | c"], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("pipeline stages: 3", p.stdout)


if __name__ == "__main__":
    unittest.main()
