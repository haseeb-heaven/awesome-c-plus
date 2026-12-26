#!/usr/bin/env python3
"""End-to-end and unit tests for cflex, the lex/flex-style lexer generator.

Run with either runner:
    python3 -m pytest tests/cflex -q
    python3 -m unittest discover -s tests/cflex -t tests/cflex -p 'test_*.py'

The tests build the cflex binary if it is missing, exercise its CLI and table
dumps, then generate real C+ lexers, compile them with the C+ compiler and run
them against sample input.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / "apps" / "cflex"
BIN = APP / "bin" / "cflex"
EXAMPLES = APP / "examples"


def find_cplus():
    env = os.environ.get("CPLUS")
    if env and os.path.isfile(env):
        return env
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+"
    if sdk.is_file():
        return str(sdk)
    found = shutil.which("c+")
    return found


CPLUS = find_cplus()


def ensure_built():
    if not BIN.is_file():
        subprocess.run(["bash", str(APP / "build.sh"), "--release"], check=True,
                       capture_output=True)


def run_cflex(args, input_text=None, cwd=None, timeout=60):
    ensure_built()
    return subprocess.run([str(BIN)] + list(args), input=input_text,
                          capture_output=True, text=True, cwd=cwd, timeout=timeout)


def compile_cplus(src, out):
    if CPLUS is None:
        raise unittest.SkipTest("C+ compiler not found")
    p = subprocess.run([CPLUS, "build", str(src), "--release", "--default",
                        "--no-werror", "--sanitize=none", "-o", str(out)],
                       capture_output=True, text=True, timeout=600)
    if p.returncode != 0:
        raise AssertionError("c+ build failed for %s:\n%s\n%s" %
                             (src, p.stdout[-3000:], p.stderr[-3000:]))
    return out


def stats_of(spec_text, extra=None):
    """Runs --check --stats on a spec and returns the key: value dict."""
    with tempfile.TemporaryDirectory(prefix="cflex-stats-") as td:
        spec = Path(td) / "s.l"
        spec.write_text(spec_text)
        args = ["--check", "--stats", "--quiet", str(spec)]
        if extra:
            args = extra + args
        p = run_cflex(args)
        if p.returncode != 0:
            raise AssertionError("cflex failed: %s" % p.stderr)
        d = {}
        for line in p.stdout.splitlines()[1:]:
            if ": " in line:
                k, v = line.split(": ", 1)
                d[k.strip()] = v.strip()
        return d


class TestCli(unittest.TestCase):
    def test_help(self):
        p = run_cflex(["--help"])
        self.assertEqual(p.returncode, 0)
        for word in ("usage: cflex", "--header", "--dump-dfa", "--selftest",
                     "--unmatched", "--version"):
            self.assertIn(word, p.stdout)

    def test_version(self):
        p = run_cflex(["--version"])
        self.assertEqual(p.returncode, 0)
        self.assertTrue(p.stdout.startswith("cflex 1.0.0"))
        self.assertEqual(run_cflex(["-V"]).stdout, p.stdout)

    def test_selftest(self):
        p = run_cflex(["--selftest"])
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertRegex(p.stdout, r"cflex selftest: \d+ passed, 0 failed")
        self.assertNotIn("FAIL", p.stdout)

    def test_no_args(self):
        p = run_cflex([])
        self.assertEqual(p.returncode, 1)
        self.assertIn("no spec file", p.stderr)

    def test_unknown_option(self):
        p = run_cflex(["--frobnicate", "x.l"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("unknown option", p.stderr)

    def test_missing_spec_file(self):
        p = run_cflex(["/nonexistent/path/spec.l"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot read spec file", p.stderr)

    def test_bad_unmatched_mode(self):
        p = run_cflex(["--unmatched", "explode", "x.l"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("unknown --unmatched mode", p.stderr)

    def test_two_specs_rejected(self):
        p = run_cflex(["a.l", "b.l"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("more than one spec", p.stderr)


class TestRegexToDfa(unittest.TestCase):
    """Deterministic state-count checks for regex -> NFA -> DFA -> minimized DFA."""

    def states(self, pattern, extra=None):
        d = stats_of("%%\n" + pattern + " { return 1; }\n", extra)
        return int(d["dfa states raw"]), int(d["dfa states minimized"]), \
            int(d["char classes"])

    def test_plus_class(self):
        raw, mini, cls = self.states("[a-z]+")
        self.assertEqual((raw, mini, cls), (2, 2, 2))

    def test_abb_star(self):
        _, mini, _ = self.states("(a|b)*abb")
        self.assertEqual(mini, 4)

    def test_optional_chain(self):
        _, mini, _ = self.states("a?b?c")
        self.assertEqual(mini, 4)

    def test_bounded_repeat(self):
        _, mini, _ = self.states("[0-9]{1,3}")
        self.assertEqual(mini, 4)

    def test_alternation_strings(self):
        raw, mini, _ = self.states('"abc"|"abd"')
        self.assertEqual((raw, mini), (5, 4))

    def test_minimization_shrinks(self):
        raw, mini, _ = self.states("a|b|c|d|e")
        self.assertEqual((raw, mini), (6, 2))

    def test_no_minimize_flag(self):
        d = stats_of("%%\na|b|c|d|e { return 1; }\n", ["--no-minimize"])
        self.assertEqual(d["minimized"], "no")
        self.assertEqual(int(d["dfa states minimized"]), 6)

    def test_classes_merge_alnum(self):
        _, _, cls = self.states("[a-z0-9_]+")
        self.assertEqual(cls, 2)

    def test_negated_class(self):
        _, mini, cls = self.states("[^0-9]+")
        self.assertEqual((mini, cls), (2, 2))

    def test_posix_classes(self):
        raw, mini, cls = self.states("[[:digit:]]+")
        self.assertEqual((mini, cls), (2, 2))

    def test_dot_excludes_newline(self):
        _, mini, cls = self.states(".+")
        self.assertEqual((mini, cls), (2, 2))

    def test_repeat_unbounded(self):
        _, mini, _ = self.states("ab{2,}")
        self.assertEqual(mini, 4)

    def test_dfa_dump_format(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "s.l"
            spec.write_text("%%\n[a-z]+ { return 1; }\n")
            p = run_cflex(["--check", "--quiet", "--dump-dfa", str(spec)])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("DFA: 2 states, 2 classes, 1 start conditions", p.stdout)
            self.assertIn("'a'-'z' -> 1", p.stdout)
            self.assertIn("accept=rule 0", p.stdout)

    def test_nfa_dump(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "s.l"
            spec.write_text("%%\n[a-z]+ { return 1; }\n")
            p = run_cflex(["--check", "--quiet", "--dump-nfa", str(spec)])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("NFA:", p.stdout)
            self.assertIn("ACCEPT rule 0", p.stdout)
            self.assertIn("SPLIT", p.stdout)


class TestSpecErrors(unittest.TestCase):
    def check_error(self, spec_text, needle, extra=None):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "bad.l"
            spec.write_text(spec_text)
            args = ["--check", str(spec)]
            if extra:
                args = extra + args
            p = run_cflex(args)
            self.assertEqual(p.returncode, 2, "expected spec error, got rc=%d: %s %s" %
                             (p.returncode, p.stdout, p.stderr))
            self.assertIn(needle, p.stderr)

    def test_missing_separator(self):
        self.check_error("DIGIT [0-9]\n", "missing first '%%'")

    def test_unterminated_prologue(self):
        self.check_error("%{\nint x;\n%%\na ;\n", "unterminated %{ block")

    def test_duplicate_macro(self):
        self.check_error("A a\nA b\n%%\na ;\n", "is redefined")

    def test_duplicate_start_condition(self):
        self.check_error("%x FOO\n%s FOO\n%%\na ;\n", "already declared")

    def test_unknown_start_condition(self):
        self.check_error("%%\n<NOPE>a ;\n", "unknown start condition 'NOPE'")

    def test_undefined_definition(self):
        self.check_error("%%\n{NOPE} ;\n", "undefined definition {NOPE}")

    def test_rule_without_action(self):
        self.check_error("%%\nabc\n", "has no action")

    def test_unterminated_action(self):
        self.check_error("%%\na { return 1;\n", "unterminated action block")

    def test_last_rule_inherit(self):
        self.check_error("%%\na |\n", "no rule to inherit")

    def test_unterminated_class(self):
        self.check_error("%%\n[a- ;\n", "unterminated character class")

    def test_unterminated_quote(self):
        self.check_error('%%\n"abc ;\n', "unterminated quoted string")

    def test_unbalanced_group(self):
        self.check_error("%%\n(ab ;\n", "bad pattern")

    def test_bad_repeat_range(self):
        self.check_error("%%\na{3,1} ;\n", "bad pattern")

    def test_reversed_range(self):
        self.check_error("%%\n[z-a] ;\n", "bad pattern")

    def test_bad_hex_escape(self):
        self.check_error("%%\na\\x ;\n", "bad pattern")

    def test_empty_alternative(self):
        self.check_error("%%\n(a|) ;\n", "bad pattern")

    def test_nullable_star(self):
        self.check_error("%%\na* ;\n", "matches the empty string")

    def test_nullable_question(self):
        self.check_error("%%\na? ;\n", "matches the empty string")

    def test_empty_pattern_anchor(self):
        self.check_error("%%\n^ ;\n", "matches the empty string")

    def test_unknown_posix_class(self):
        self.check_error("%%\n[[:bogus:]] ;\n", "bad pattern")

    def test_too_many_start_conditions(self):
        scc = "".join("%%x S%d\n" % i for i in range(40))
        self.check_error(scc + "%%\na ;\n", "too many start conditions")

    def test_unsupported_directive(self):
        self.check_error("%array x 10\n%%\na ;\n", "unsupported directive")

    def test_duplicate_eof_rule(self):
        self.check_error("%%\n<<EOF>> { return 1; }\n<<EOF>> { return 2; }\n",
                         "duplicate <<EOF>>")

    def test_missing_start_condition_close(self):
        self.check_error("%%\n<FOO a ;\n", "missing '>'")

    def test_line_number_in_error(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "bad.l"
            spec.write_text("%%\na ;\n[a- ;\n")
            p = run_cflex(["--check", str(spec)])
            self.assertEqual(p.returncode, 2)
            self.assertIn("bad.l:3:", p.stderr)

    def test_warning_for_unknown_option(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "w.l"
            spec.write_text("%option noyywrap frobnicate\n%%\na ;\n")
            p = run_cflex(["--check", "--quiet", "--stats", str(spec)])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("ignoring unsupported", p.stderr)
            self.assertIn("warnings: 1", p.stdout)


class TestSpecStats(unittest.TestCase):
    def test_counts(self):
        spec = (
            "%{\nint x;\n%}\n"
            "DIGIT [0-9]\n"
            "%x COMMENT\n"
            "%%\n"
            "{DIGIT}+ { return 1; }\n"
            "\"/*\" BEGIN(COMMENT);\n"
            "<COMMENT>\"*/\" BEGIN(INITIAL);\n"
            "<<EOF>> { return 0; }\n"
            "%%\nint main(void) { return 0; }\n"
        )
        d = stats_of(spec)
        self.assertEqual(d["rules"], "4")
        self.assertEqual(d["eof rules"], "1")
        self.assertEqual(d["start conditions"], "2")
        self.assertEqual(d["macros"], "1")
        self.assertEqual(d["warnings"], "0")

    def test_report_json(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "t.l"
            spec.write_text(EXAMPLES.joinpath("tokens.l").read_text())
            rep = Path(td) / "report.json"
            out = Path(td) / "out.cp"
            hdr = Path(td) / "out.hp"
            p = run_cflex([str(spec), "-o", str(out), "--header", str(hdr),
                           "--report", str(rep), "--quiet", "--stats"])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertTrue(out.is_file() and hdr.is_file() and rep.is_file())
            j = json.loads(rep.read_text())
            self.assertEqual(j["tool"], "cflex")
            self.assertEqual(j["version"], "1.0.0")
            self.assertEqual(j["rules"], 18)
            self.assertEqual(j["start_conditions"], 2)
            self.assertEqual(j["start_condition_names"], ["INITIAL", "COMMENT"])
            self.assertTrue(j["minimized"])
            self.assertLessEqual(j["dfa_states_minimized"], j["dfa_states_raw"])
            self.assertEqual(j["table_entries"],
                             j["dfa_states_minimized"] * j["char_classes"])

    def test_dump_tables(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "t.l"
            spec.write_text("%%\n[a-z]+ { return 1; }\n")
            p = run_cflex(["--check", "--quiet", "--dump-tables", str(spec)])
            self.assertEqual(p.returncode, 0, p.stderr)
            for needle in ("CF_SCANNER_NSTATES 2", "CF_SCANNER_NCLASSES 2",
                           "cf_tbl_trans[4]", "cf_tbl_ec[256]",
                           "cf_tbl_acc_off[2]", "cf_tbl_acc_cnt[2]",
                           "cf_tbl_acc_rules[", "cf_tbl_start[1]",
                           "cf_tbl_flags[1]"):
                self.assertIn(needle, p.stdout)

    def test_check_writes_nothing(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "t.l"
            spec.write_text("%%\n[a-z]+ { return 1; }\n")
            out = Path(td) / "should-not-exist.cp"
            p = run_cflex(["--check", str(spec), "-o", str(out)])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertFalse(out.exists())
            self.assertIn("spec OK", p.stdout)

    def test_default_output_name(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "hello.l"
            spec.write_text("%%\n[a-z]+ { return 1; }\n")
            p = run_cflex([str(spec), "--quiet"], cwd=td)
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertTrue((Path(td) / "hello.cp").is_file())

    def test_stdout_output(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "t.l"
            spec.write_text("%%\n[a-z]+ { return 1; }\n")
            p = run_cflex([str(spec), "-o", "-", "--quiet"])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("int cf_lex(void)", p.stdout)
            self.assertIn("static const int cf_tbl_trans", p.stdout)


KITCHEN_SINK = r'''%{
#include <stdio.h>
#include <stdlib.h>
#include "ks.hp"
static int nested = 0;
%}
DIGIT [0-9]
ID    [a-zA-Z_][a-zA-Z0-9_]*
%x BLOCK
%x STR
%s EXTRA

%%
"if"                    { return KS_IF; }
"else"                  |
"elif"                  { return KS_ELSE; }
{DIGIT}+"."{DIGIT}*     { yylval = 1; return KS_FLOAT; }
{DIGIT}+                { yylval = atol(yytext); return KS_INT; }
^"#".*$                 { return KS_COMMENT; }
"#"                     { return KS_HASH; }
"a"{2,3}                { return KS_AAA; }
{ID}                    { return KS_ID; }
"=="                    { return KS_EQ; }
"="                     { return KS_ASSIGN; }
\"                      { yy_push_state(STR); return KS_STR_OPEN; }
<STR>\"                 { yy_pop_state(); return KS_STR_CLOSE; }
<STR>\\.                { return KS_STR_ESC; }
<STR>[^\"\\]+           { return KS_STR_BODY; }
"/*"                    { nested = 0; BEGIN(BLOCK); }
<BLOCK>"/*"             { nested++; }
<BLOCK>"*/"             { if (nested > 0) { nested--; } else { BEGIN(INITIAL); } }
<BLOCK>.|\n             { }
[ \t\r\n]+              { }
<<EOF>>                 { printf("EOF-SEEN line=%d\n", yylineno); return 0; }
%%
static const char *name_of(int t) {
    switch (t) {
        case KS_IF: return "IF";
        case KS_ELSE: return "ELSE";
        case KS_FLOAT: return "FLOAT";
        case KS_INT: return "INT";
        case KS_COMMENT: return "COMMENT";
        case KS_HASH: return "HASH";
        case KS_ID: return "ID";
        case KS_EQ: return "EQ";
        case KS_ASSIGN: return "ASSIGN";
        case KS_AAA: return "AAA";
        case KS_STR_OPEN: return "STR_OPEN";
        case KS_STR_CLOSE: return "STR_CLOSE";
        case KS_STR_ESC: return "STR_ESC";
        case KS_STR_BODY: return "STR_BODY";
        default: return "?";
    }
}
int main(int argc, char **argv) {
    if (argc > 1) {
        FILE *fp = fopen(argv[1], "rb");
        if (fp != nullptr) cf_set_input(fp);
    }
    int t;
    while ((t = cf_lex()) != 0) {
        printf("%s@%d:'%.*s'", name_of(t), yylineno, yyleng, yytext);
        if (t == KS_INT || t == KS_FLOAT) printf("=%ld", yylval);
        printf("\n");
    }
    return 0;
}
'''

KS_HEADER = """#ifndef KS_HP
#define KS_HP
enum KsTok { KS_IF = 300, KS_ELSE, KS_FLOAT, KS_INT, KS_COMMENT, KS_HASH,
             KS_ID, KS_EQ, KS_ASSIGN, KS_AAA, KS_STR_OPEN, KS_STR_CLOSE,
             KS_STR_ESC, KS_STR_BODY };
#endif
"""


class TestGeneratedLexer(unittest.TestCase):
    """Generates real C+ lexers, compiles them and runs them end to end."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="cflex-e2e-")
        spec = Path(cls.tmp) / "ks.l"
        spec.write_text(KITCHEN_SINK)
        (Path(cls.tmp) / "ks.hp").write_text(KS_HEADER)
        p = run_cflex([str(spec), "-o", str(Path(cls.tmp) / "ks_lexer.cp"),
                       "--header", str(Path(cls.tmp) / "ks_lexer.hp"), "--quiet"])
        assert p.returncode == 0, p.stderr
        cls.lexer_bin = Path(cls.tmp) / "ks_lexer"
        compile_cplus(Path(cls.tmp) / "ks_lexer.cp", cls.lexer_bin)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def run_lexer(self, text):
        p = subprocess.run([str(self.lexer_bin)], input=text, capture_output=True,
                           text=True, timeout=20)
        self.assertEqual(p.returncode, 0, p.stderr)
        return p.stdout.splitlines()

    def test_keywords_and_identifiers(self):
        out = self.run_lexer("if iff ifx elif else\n")
        self.assertEqual(out, [
            "IF@1:'if'",
            "ID@1:'iff'",       # longest match: iff is longer than if
            "ID@1:'ifx'",
            "ELSE@1:'elif'",    # '|' action inherits the next rule's action
            "ELSE@1:'else'",
            "EOF-SEEN line=2",
        ])

    def test_longest_match_operators(self):
        out = self.run_lexer("= == ==")
        self.assertEqual(out, ["ASSIGN@1:'='", "EQ@1:'=='", "EQ@1:'=='",
                               "EOF-SEEN line=1"])

    def test_float_beats_int(self):
        out = self.run_lexer("12 3.25 7")
        self.assertEqual(out, ["INT@1:'12'=12", "FLOAT@1:'3.25'=1",
                               "INT@1:'7'=7", "EOF-SEEN line=1"])

    def test_repetition_rule(self):
        out = self.run_lexer("aa aaa aaaa a")
        self.assertEqual(out, ["AAA@1:'aa'", "AAA@1:'aaa'", "ID@1:'aaaa'",
                               "ID@1:'a'", "EOF-SEEN line=1"])

    def test_bol_anchor_and_eol_anchor(self):
        out = self.run_lexer("# comment line\nx# not a comment\n")
        self.assertEqual(out, ["COMMENT@1:'# comment line'", "ID@2:'x'",
                               "HASH@2:'#'", "ID@2:'not'", "ID@2:'a'",
                               "ID@2:'comment'", "EOF-SEEN line=3"])

    def test_block_comments_nested_under_longest_match(self):
        out = self.run_lexer("a /* one\ntwo /* nested */ still */ b")
        self.assertEqual(out, ["ID@1:'a'", "ID@2:'b'", "EOF-SEEN line=2"])

    def test_string_state_push_pop(self):
        out = self.run_lexer('"hi \\"there\\"" if')
        self.assertEqual(out, ["STR_OPEN@1:'\"'", "STR_BODY@1:'hi '",
                               "STR_ESC@1:'\\\"'", "STR_BODY@1:'there'",
                               "STR_ESC@1:'\\\"'", "STR_CLOSE@1:'\"'",
                               "IF@1:'if'", "EOF-SEEN line=1"])

    def test_line_numbers(self):
        out = self.run_lexer("if\n\n  else\n")
        self.assertEqual(out, ["IF@1:'if'", "ELSE@3:'else'", "EOF-SEEN line=4"])

    def test_yytext_pointer_and_lengths(self):
        out = self.run_lexer("if")
        self.assertEqual(out, ["IF@1:'if'", "EOF-SEEN line=1"])

    def test_header_is_double_includable(self):
        src = Path(self.tmp) / "double.cp"
        src.write_text('#include "ks_lexer.hp"\n#include "ks_lexer.hp"\n'
                       'int main(void) { int v = INITIAL + BLOCK + STR + EXTRA; '
                       'if (v != 6) return 1; return (int)sizeof(yytext) > 0 ? 0 : 2; }\n')
        out = Path(self.tmp) / "double"
        compile_cplus(src, out)
        p = subprocess.run([str(out)], capture_output=True, text=True, timeout=10)
        self.assertEqual(p.returncode, 0)

    def test_large_input_crosses_buffer_growth(self):
        text = "if " * 30000
        p = subprocess.run([str(self.lexer_bin)], input=text, capture_output=True,
                           text=True, timeout=60)
        self.assertEqual(p.returncode, 0, p.stderr)
        lines = p.stdout.splitlines()
        self.assertEqual(len(lines), 30001)
        self.assertEqual(lines[0], "IF@1:'if'")
        self.assertEqual(lines[-1], "EOF-SEEN line=1")

    def test_help_via_generated_args(self):
        # cf_set_input(FILE*) path: run the lexer against a file argument.
        inp = Path(self.tmp) / "input.txt"
        inp.write_text("if 1\n")
        p = subprocess.run([str(self.lexer_bin), str(inp)], capture_output=True,
                           text=True, timeout=20)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout.splitlines(),
                         ["IF@1:'if'", "INT@1:'1'=1", "EOF-SEEN line=2"])


JAM_SPEC = """%{
#include <stdio.h>
%}
%%
"ok" { return 1; }
[a-z]+ { return 2; }
" " { }
"""
JAM_MAIN = """int main(void) {
    int t;
    while ((t = cf_lex()) != 0) printf("%d:%.*s|", t, yyleng, yytext);
    return 0;
}
"""


class TestUnmatchedModes(unittest.TestCase):
    def build_variant(self, mode, tmp):
        spec = Path(tmp) / "jam.l"
        spec.write_text(JAM_SPEC + "%%\n" + JAM_MAIN)
        base = Path(tmp) / ("jam_" + mode)
        p = run_cflex([str(spec), "-o", str(base) + ".cp", "--unmatched", mode,
                       "--quiet"])
        self.assertEqual(p.returncode, 0, p.stderr)
        compile_cplus(str(base) + ".cp", str(base))
        return str(base)

    def test_error_mode_jams(self):
        with tempfile.TemporaryDirectory() as td:
            exe = self.build_variant("error", td)
            p = subprocess.run([exe], input="ok ok @", capture_output=True,
                               text=True, timeout=20)
            self.assertEqual(p.returncode, 2)
            self.assertEqual(p.stdout, "1:ok|1:ok|")
            self.assertIn("scanner jammed at line 1", p.stderr)
            self.assertIn("0x40", p.stderr)

    def test_echo_mode(self):
        with tempfile.TemporaryDirectory() as td:
            exe = self.build_variant("echo", td)
            p = subprocess.run([exe], input="ok @ ok\nok", capture_output=True,
                               text=True, timeout=20)
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertEqual(p.stdout, "1:ok|@1:ok|\n1:ok|")

    def test_skip_mode(self):
        with tempfile.TemporaryDirectory() as td:
            exe = self.build_variant("skip", td)
            p = subprocess.run([exe], input="ok\n@ok", capture_output=True,
                               text=True, timeout=20)
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertEqual(p.stdout, "1:ok|1:ok|")


class TestExampleSpecs(unittest.TestCase):
    def test_example_tokens_lexer(self):
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            shutil.copy(EXAMPLES / "tokens.l", tdp / "tokens.l")
            shutil.copy(EXAMPLES / "tokens.hp", tdp / "tokens.hp")
            p = run_cflex([str(tdp / "tokens.l"), "-o", str(tdp / "tokens_lexer.cp"),
                           "--header", str(tdp / "tokens_lexer.hp"), "--quiet"])
            self.assertEqual(p.returncode, 0, p.stderr)
            exe = compile_cplus(tdp / "tokens_lexer.cp", tdp / "tokens_lexer")
            r = subprocess.run([str(exe)],
                               input="if (x1 == 42) /* c\n*/ while (y) { x1 + 1; }\n",
                               capture_output=True, text=True, timeout=20)
            self.assertEqual(r.returncode, 0, r.stderr)
            lines = r.stdout.splitlines()
            self.assertEqual(lines[0], "IF       line=1   text='if'")
            self.assertEqual(lines[1], "LPAREN   line=1   text='('")
            self.assertIn("INT      line=1   text='42' value=42", lines)
            self.assertIn("WHILE    line=2   text='while'", lines)
            self.assertIn("LBRACE   line=2   text='{'", lines)

    def test_example_wc_lexer(self):
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            p = run_cflex([str(EXAMPLES / "wc.l"), "-o", str(tdp / "wc.cp"), "--quiet"])
            self.assertEqual(p.returncode, 0, p.stderr)
            exe = compile_cplus(tdp / "wc.cp", tdp / "wc")
            r = subprocess.run([str(exe)],
                               input="# note\nhello world\n",
                               capture_output=True, text=True, timeout=20)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("comment line 1", r.stdout)
            self.assertIn("word 2: hello", r.stdout)
            self.assertIn("word 2: world", r.stdout)
            self.assertIn("eof at line 3", r.stdout)

    def test_spec_examples_validate(self):
        for name in ("tokens.l", "wc.l"):
            p = run_cflex(["--check", "--quiet", str(EXAMPLES / name)])
            self.assertEqual(p.returncode, 0, name + ": " + p.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
