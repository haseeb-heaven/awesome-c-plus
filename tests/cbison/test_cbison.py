#!/usr/bin/env python3
"""End-to-end and unit tests for cbison, the LALR(1) parser generator.

Run with either runner:
    python3 -m pytest tests/cbison -q
    python3 -m unittest discover -s tests/cbison -t tests/cbison -p 'test_*.py'

The suite builds the cbison binary if missing, checks the CLI, conflict
reporting, grammar diagnostics and table dumps, then generates real parsers,
compiles them with the C+ compiler and runs them.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / "apps" / "cbison"
CFLEX_APP = ROOT / "apps" / "cflex"
BIN = APP / "bin" / "cbison"
CFLEX_BIN = CFLEX_APP / "bin" / "cflex"
EXAMPLES = APP / "examples"


def find_cplus():
    env = os.environ.get("CPLUS")
    if env and os.path.isfile(env):
        return env
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+"
    if sdk.is_file():
        return str(sdk)
    return shutil.which("c+")


CPLUS = find_cplus()


def ensure_built():
    if not BIN.is_file():
        subprocess.run(["bash", str(APP / "build.sh"), "--release"], check=True,
                       capture_output=True)


def ensure_cflex():
    if not CFLEX_BIN.is_file():
        subprocess.run(["bash", str(CFLEX_APP / "build.sh"), "--release"], check=True,
                       capture_output=True)


def _decode(data):
    return data.decode("utf-8", "replace")


def run_cbison(args, cwd=None, timeout=60):
    ensure_built()
    p = subprocess.run([str(BIN)] + list(args), capture_output=True,
                       cwd=cwd, timeout=timeout)
    return subprocess.CompletedProcess(p.args, p.returncode,
                                       _decode(p.stdout), _decode(p.stderr))


def compile_cplus(*sources, out, cwd=None):
    if CPLUS is None:
        raise unittest.SkipTest("C+ compiler not found")
    args = [CPLUS] + [str(s) for s in sources] + [
        "--release", "--default", "--no-werror", "--sanitize=none", "-o", str(out)]
    p = subprocess.run(args, capture_output=True, text=True, cwd=cwd, timeout=600)
    if p.returncode != 0:
        raise AssertionError("c+ build failed:\n%s\n%s" %
                             (p.stdout[-3000:], p.stderr[-3000:]))
    return out


def stats_of(grammar_text, extra=None):
    with tempfile.TemporaryDirectory(prefix="cbison-stats-") as td:
        spec = Path(td) / "g.y"
        spec.write_text(grammar_text)
        args = ["--check", "--stats", "--quiet", str(spec)]
        if extra:
            args = extra + args
        p = run_cbison(args)
        if p.returncode != 0:
            raise AssertionError("cbison failed: %s" % p.stderr)
        d = {}
        for line in p.stdout.splitlines()[1:]:
            if ": " in line:
                k, v = line.split(": ", 1)
                d[k.strip()] = v.strip()
        return d


AMBIGUOUS = """%token NUM
%%
expr: expr '+' expr | expr '*' expr | NUM ;
"""

PRECEDENCE = """%token NUM
%left '+'
%left '*'
%%
expr: expr '+' expr | expr '*' expr | NUM ;
"""

DANGLING = """%token IF THEN ELSE X
%%
stmt: IF stmt | IF stmt ELSE stmt | X ;
"""

REDUCE_REDUCE = """%%
a: x | y ;
x: 'a' ;
y: 'a' ;
"""

LR1_NOT_SLR = """%token ID
%%
s: l '=' r | r ;
l: '*' r | ID ;
r: l ;
"""


class TestCli(unittest.TestCase):
    def test_help(self):
        p = run_cbison(["--help"])
        self.assertEqual(p.returncode, 0)
        for word in ("usage: cbison", "--header", "--dump-states", "--selftest",
                     "--report", "--version"):
            self.assertIn(word, p.stdout)

    def test_version(self):
        p = run_cbison(["--version"])
        self.assertEqual(p.returncode, 0)
        self.assertTrue(p.stdout.startswith("cbison 1.0.0"))
        self.assertEqual(run_cbison(["-V"]).stdout, p.stdout)

    def test_selftest(self):
        p = run_cbison(["--selftest"])
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertRegex(p.stdout, r"cbison selftest: \d+ passed, 0 failed")
        self.assertNotIn("FAIL", p.stdout)

    def test_no_args(self):
        p = run_cbison([])
        self.assertEqual(p.returncode, 1)
        self.assertIn("no grammar file", p.stderr)

    def test_unknown_option(self):
        p = run_cbison(["--frobnicate", "g.y"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("unknown option", p.stderr)

    def test_missing_grammar(self):
        p = run_cbison(["/nonexistent/g.y"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("cannot read grammar file", p.stderr)

    def test_two_grammars_rejected(self):
        p = run_cbison(["a.y", "b.y"])
        self.assertEqual(p.returncode, 1)
        self.assertIn("more than one grammar", p.stderr)


class TestConflicts(unittest.TestCase):
    def test_ambiguous_grammar(self):
        d = stats_of(AMBIGUOUS)
        self.assertEqual(d["shift/reduce unresolved"], "4")
        self.assertEqual(d["shift/reduce resolved"], "0")
        self.assertEqual(d["states"], "7")

    def test_precedence_resolves_all(self):
        d = stats_of(PRECEDENCE)
        self.assertEqual(d["shift/reduce unresolved"], "0")
        self.assertEqual(d["shift/reduce resolved"], "4")

    def test_dangling_else(self):
        d = stats_of(DANGLING)
        self.assertEqual(d["shift/reduce unresolved"], "1")
        p = run_cbison(["--check", str(self._tmp(DANGLING))])
        self.assertIn("1 shift/reduce conflict", p.stderr)

    def test_reduce_reduce(self):
        d = stats_of(REDUCE_REDUCE)
        self.assertEqual(d["reduce/reduce unresolved"], "1")
        self.assertEqual(d["shift/reduce unresolved"], "0")

    def test_nonassoc_resolves(self):
        g = "%token NUM\n%nonassoc '<'\n%%\ne: e '<' e | NUM ;\n"
        d = stats_of(g)
        self.assertEqual(d["shift/reduce unresolved"], "0")
        self.assertEqual(d["shift/reduce resolved"], "1")

    def test_prec_override(self):
        g = ("%token NUM\n%left '+'\n%right UMINUS\n%%\n"
             "e: e '+' e | '-' e %prec UMINUS | NUM ;\n")
        d = stats_of(g)
        self.assertEqual(d["shift/reduce unresolved"], "0")
        self.assertGreaterEqual(int(d["shift/reduce resolved"]), 1)

    def test_lalr_not_slr(self):
        d = stats_of(LR1_NOT_SLR)
        self.assertEqual(d["shift/reduce unresolved"], "0")
        self.assertEqual(d["reduce/reduce unresolved"], "0")

    def test_expect_matches(self):
        g = "%expect 1\n" + DANGLING
        p = run_cbison(["--check", str(self._tmp(g))])
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_expect_mismatch_fails(self):
        g = "%expect 0\n" + DANGLING
        p = run_cbison(["--check", str(self._tmp(g))])
        self.assertEqual(p.returncode, 2)
        self.assertIn("%expect 0 but the grammar has 1 shift/reduce conflicts", p.stderr)

    def test_expect_zero_on_clean_grammar(self):
        g = "%expect 0\n" + PRECEDENCE
        p = run_cbison(["--check", str(self._tmp(g))])
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_expect_rr_mismatch(self):
        g = "%expect-rr 0\n" + REDUCE_REDUCE
        p = run_cbison(["--check", str(self._tmp(g))])
        self.assertEqual(p.returncode, 2)
        self.assertIn("%expect-rr 0", p.stderr)

    def _tmp(self, text):
        td = tempfile.mkdtemp(prefix="cbison-c-")
        self.addCleanup(shutil.rmtree, td, True)
        path = Path(td) / "g.y"
        path.write_text(text)
        return path


class TestGrammarErrors(unittest.TestCase):
    def check_error(self, text, needle):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "bad.y"
            spec.write_text(text)
            p = run_cbison(["--check", str(spec)])
            self.assertEqual(p.returncode, 2,
                             "expected grammar error, got rc=%d out=%s err=%s" %
                             (p.returncode, p.stdout, p.stderr))
            self.assertIn(needle, p.stderr)

    def test_missing_separator(self):
        self.check_error("s: 'a' ;\n", "missing first")

    def test_undefined_symbol(self):
        self.check_error("%%\ns: missing ;\n", "symbol 'missing' is used")

    def test_duplicate_token(self):
        self.check_error("%token A\n%token A\n%%\ns: A ;\n", "declared twice")

    def test_duplicate_precedence(self):
        self.check_error("%left A\n%right A\n%%\ns: A ;\n", "already has a precedence")

    def test_unknown_prec_token(self):
        self.check_error("%%\ns: 'a' %prec NOPE ;\n", "%prec symbol 'NOPE' is not a token")

    def test_unsupported_directive(self):
        self.check_error("%union { int i; }\n%%\ns: 'a' ;\n", "unsupported directive")

    def test_unterminated_prologue(self):
        self.check_error("%{\nint x;\n%%\ns: 'a' ;\n", "unterminated %{ block")

    def test_unterminated_action(self):
        self.check_error("%%\ns: 'a' { $$ = 1;\n", "unterminated action block")

    def test_missing_semicolon(self):
        self.check_error("%%\ns: 'a'\n", "unexpected end of file inside a rule")

    def test_missing_colon(self):
        self.check_error("%%\ns 'a' ;\n", "expected ':' after 's'")

    def test_unexpected_character(self):
        self.check_error("%%\ns: 'a' ;\n@\n", "unexpected character '@'")

    def test_dollar_out_of_range(self):
        self.check_error("%%\ns: 'a' { $$ = $2; } ;\n", "semantic value $2 is out of range")

    def test_dollar_zero(self):
        self.check_error("%%\ns: 'a' { $$ = $0; } ;\n", "semantic value $0 is out of range")

    def test_dollar_followed_by_garbage(self):
        self.check_error("%%\ns: 'a' { $$ = $x; } ;\n", "'$' must be followed")

    def test_location_reference_rejected(self):
        self.check_error("%%\ns: 'a' { $$ = @1; } ;\n", "location references")

    def test_typed_reference_rejected(self):
        self.check_error("%%\ns: 'a' { $$ = $<t>1; } ;\n", "typed semantic references")

    def test_start_without_rule(self):
        self.check_error("%start X\n%%\ns: 'a' ;\n", "nonterminal 'X' has no rules")

    def test_start_twice(self):
        self.check_error("%start s\n%start s\n%%\ns: 'a' ;\n", "%start given more than once")

    def test_start_needs_name(self):
        self.check_error("%start\n%%\ns: 'a' ;\n", "%start needs a nonterminal")

    def test_empty_grammar(self):
        self.check_error("%%\n", "grammar has no rules")

    def test_unknown_directive_in_rule(self):
        self.check_error("%%\ns: 'a' %bogus ;\n", "unexpected directive '%bogus' in a rule")

    def test_bad_char_literal(self):
        self.check_error("%%\ns: 'ab' ;\n", "unterminated character literal")

    def test_error_line_number(self):
        with tempfile.TemporaryDirectory() as td:
            spec = Path(td) / "bad.y"
            spec.write_text("%token A\n%%\ns: A ;\nt: missing ;\n")
            p = run_cbison(["--check", str(spec)])
            self.assertEqual(p.returncode, 2)
            self.assertIn("bad.y:4:", p.stderr)

    def test_line_comment_and_block_comment(self):
        g = "/* header comment */\n%token NUM // number\n%%\nexpr: NUM ; // one rule\n"
        p = run_cbison(["--check", "--quiet", str(self._tmp(g))])
        self.assertEqual(p.returncode, 0, p.stderr)

    def _tmp(self, text):
        td = tempfile.mkdtemp(prefix="cbison-e-")
        self.addCleanup(shutil.rmtree, td, True)
        path = Path(td) / "g.y"
        path.write_text(text)
        return path


class TestDumps(unittest.TestCase):
    def _grammar(self, text, td):
        spec = Path(td) / "g.y"
        spec.write_text(text)
        return spec

    def test_dump_states(self):
        with tempfile.TemporaryDirectory() as td:
            g = self._grammar(PRECEDENCE, td)
            p = run_cbison(["--check", "--quiet", "--dump-states", str(g)])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("state 0", p.stdout)
            self.assertIn("$accept -> . expr  [$end]", p.stdout)
            self.assertIn("expr -> . expr '+' expr", p.stdout)
            self.assertIn("shift, and go to state", p.stdout)
            self.assertIn("go to state", p.stdout)

    def test_dump_tables(self):
        with tempfile.TemporaryDirectory() as td:
            g = self._grammar(PRECEDENCE, td)
            p = run_cbison(["--check", "--quiet", "--dump-tables", str(g)])
            self.assertEqual(p.returncode, 0, p.stderr)
            for needle in ("#define CFP_NSTATES 7", "static const int cfp_action[",
                           "static const int cfp_goto[", "cfp_tok_lookup",
                           "cfp_rlen", "cfp_lhs"):
                self.assertIn(needle, p.stdout)

    def test_stats_and_tokens(self):
        with tempfile.TemporaryDirectory() as td:
            g = self._grammar("%token A B C\n%%\ns: A B C ;\n", td)
            p = run_cbison(["--check", "--quiet", "--stats", str(g)])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("rules: 1", p.stdout)
            self.assertIn("terminals: 3", p.stdout)
            self.assertIn("nonterminals: 1", p.stdout)
            self.assertIn("states: 5", p.stdout)
            out = run_cbison([str(g), "-o", "-", "--quiet"])
            self.assertEqual(out.returncode, 0, out.stderr)
            self.assertIn("#define A 258", out.stdout)
            self.assertIn("#define B 259", out.stdout)
            self.assertIn("#define C 260", out.stdout)

    def test_report_file(self):
        with tempfile.TemporaryDirectory() as td:
            g = self._grammar(AMBIGUOUS, td)
            rep = Path(td) / "g.output"
            p = run_cbison(["--check", "--quiet", "--report", str(rep), str(g)])
            self.assertEqual(p.returncode, 0, p.stderr)
            text = rep.read_text()
            self.assertIn("Grammar:", text)
            self.assertIn("Conflicts", text)
            self.assertIn("conflict: shift/reduce in state", text)
            self.assertIn("unresolved: shift wins by default", text)
            self.assertIn("Grammar rules", text)
            self.assertIn("States", text)
            self.assertIn("shift, and go to state", text)

    def test_check_writes_nothing(self):
        with tempfile.TemporaryDirectory() as td:
            g = self._grammar(PRECEDENCE, td)
            out = Path(td) / "p.cp"
            hdr = Path(td) / "p.hp"
            p = run_cbison(["--check", str(g), "-o", str(out), "--header", str(hdr)])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("grammar OK", p.stdout)
            self.assertFalse(out.exists())
            self.assertFalse(hdr.exists())

    def test_default_output_name(self):
        with tempfile.TemporaryDirectory() as td:
            g = self._grammar(PRECEDENCE, td)
            p = run_cbison([str(g), "--quiet"], cwd=td)
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertTrue((Path(td) / "g.cp").is_file())

    def test_stdout_output(self):
        with tempfile.TemporaryDirectory() as td:
            g = self._grammar(PRECEDENCE, td)
            p = run_cbison([str(g), "-o", "-", "--quiet"])
            self.assertEqual(p.returncode, 0, p.stderr)
            self.assertIn("int yyparse(void)", p.stdout)
            self.assertIn("static const int cfp_action", p.stdout)

    def test_header_contents(self):
        with tempfile.TemporaryDirectory() as td:
            g = self._grammar("%token A B\n%%\ns: A B ;\n", td)
            out = Path(td) / "p.cp"
            hdr = Path(td) / "p.hp"
            p = run_cbison([str(g), "-o", str(out), "--header", str(hdr), "--quiet"])
            self.assertEqual(p.returncode, 0, p.stderr)
            h = hdr.read_text()
            self.assertIn("#define A 258", h)
            self.assertIn("#define B 259", h)
            self.assertIn("int yyparse(void);", h)
            self.assertIn("extern long yylval;", h)
            self.assertIn("extern long cfp_result;", h)
            self.assertIn('int cfp_lex' if False else "#ifndef CBISON_", h)
            self.assertIn('#include "p.hp"', out.read_text())


class TestGeneratedCalc(unittest.TestCase):
    """The checked-in calculator example against real expressions."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="cbison-calc-")
        tdp = Path(cls.tmp)
        p = run_cbison([str(EXAMPLES / "calc.y"), "-o", str(tdp / "calc_parser.cp"),
                        "--quiet"])
        assert p.returncode == 0, p.stderr
        cls.exe = compile_cplus(tdp / "calc_parser.cp", out=tdp / "calc_parser")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def calc(self, text):
        p = subprocess.run([str(self.exe)], input=text, capture_output=True,
                           text=True, timeout=20)
        return p

    def test_precedence_and_parens(self):
        p = self.calc("2 + 3 * 4\n(2 + 3) * 4\n2 * 3 + 4 * 5\n")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout.splitlines(), ["= 14", "= 20", "= 26"])

    def test_left_associativity(self):
        p = self.calc("10 - 2 - 3\n8 / 4 / 2\n")
        self.assertEqual(p.stdout.splitlines(), ["= 5", "= 1"])

    def test_unary_minus_prec(self):
        p = self.calc("-5 + 12 / 3\n-2 * 3\n-(2 + 3)\n--4\n")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout.splitlines(), ["= -1", "= -6", "= -5", "= 4"])

    def test_division_by_zero_reported(self):
        p = self.calc("1 / 0\n")
        self.assertEqual(p.returncode, 0)
        self.assertIn("division by zero", p.stderr)
        self.assertEqual(p.stdout.splitlines(), ["= 0"])

    def test_syntax_error_exit_code(self):
        p = self.calc("1 + * 2\n")
        self.assertEqual(p.returncode, 1)
        self.assertIn("calc: syntax error at line 1", p.stderr)

    def test_syntax_error_line_number(self):
        p = self.calc("1 + 1\n2 +\n")
        self.assertEqual(p.returncode, 1)
        self.assertIn("line 2", p.stderr)

    def test_lexer_error(self):
        p = self.calc("1 + x\n")
        self.assertEqual(p.returncode, 1)
        self.assertIn("unexpected character", p.stderr)

    def test_empty_lines_ignored(self):
        p = self.calc("\n\n1+1\n")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout.splitlines(), ["= 2"])


MIXED_SPEC = r'''%{
#define CFP_USER_YYERROR 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const char *src = "";
static size_t pos = 0;

static long ipow(long b, long e) {
    long r = 1;
    while (e > 0) { r *= b; e--; }
    return r;
}
%}
%token NUM
%left '+'
%right '^'
%nonassoc '<'
%%
s: e                { $$ = $1; } ;
e: e '+' e          { $$ = $1 + $3; }
 | e '^' e          { $$ = ipow($1, $3); }
 | e '<' e          { $$ = $1 < $3; }
 | NUM              { $$ = $1; }
 ;
%%
long yylval = 0;
int yylineno = 1;

int yyerror(const char *msg) {
    printf("E:%s\n", msg);
    return 0;
}

int yylex(void) {
    while (src[pos] == ' ' || src[pos] == '\t')
        pos++;
    char c = src[pos];
    if (c == '\0')
        return 0;
    if (c >= '0' && c <= '9') {
        long v = 0;
        while (src[pos] >= '0' && src[pos] <= '9') {
            v = v * 10 + (src[pos] - '0');
            pos++;
        }
        yylval = v;
        return NUM;
    }
    pos++;
    return (int)(unsigned char)c;
}

int main(int argc, char **argv) {
    if (argc > 1)
        src = argv[1];
    int rc = yyparse();
    printf("rc=%d result=%ld\n", rc, cfp_result);
    return 0;
}
'''

MIDRULE_SPEC = r'''%{
#define CFP_USER_YYERROR 1
#include <stdio.h>
#include <string.h>
static const char *src = "ab";
static size_t pos = 0;
%}
%%
s: 'a' { $$ = 40; } 'b' { $$ = $2 + 2; } ;
%%
long yylval = 0;
int yylineno = 1;
int yyerror(const char *msg) { printf("E:%s\n", msg); return 0; }
int yylex(void) {
    char c = src[pos];
    if (c == 0) return 0;
    pos++;
    return (int)(unsigned char)c;
}
int main(void) {
    int rc = yyparse();
    printf("rc=%d result=%ld\n", rc, cfp_result);
    return 0;
}
'''

EMPTY_SPEC = r'''%{
#define CFP_USER_YYERROR 1
#include <stdio.h>
static const char *src = "";
static size_t pos = 0;
%}
%token A
%%
s: /* empty */      { $$ = 7; }
 | A s              { $$ = $2 + 1; }
 ;
%%
long yylval = 0;
int yylineno = 1;
int yyerror(const char *msg) { printf("E:%s\n", msg); return 0; }
int yylex(void) {
    char c = src[pos];
    if (c == 0) return 0;
    pos++;
    return A;
}
int main(int argc, char **argv) {
    if (argc > 1) src = argv[1];
    int rc = yyparse();
    printf("rc=%d result=%ld\n", rc, cfp_result);
    return 0;
}
'''

DEFAULT_ERR_SPEC = r'''%{
#include <stdio.h>
%}
%token NUM
%%
s: NUM NUM ;
%%
long yylval = 0;
int yylineno = 1;
int yylex(void) {
    static int n = 0;
    n++;
    if (n == 1) return NUM;
    return 0;
}
int main(void) {
    int rc = yyparse();
    printf("rc=%d\n", rc);
    return 0;
}
'''


class TestGeneratedParsers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="cbison-e2e-")

        def build(name, text):
            tdp = Path(cls.tmp)
            (tdp / (name + ".y")).write_text(text)
            p = run_cbison([str(tdp / (name + ".y")), "-o", str(tdp / (name + ".cp")),
                            "--quiet"])
            assert p.returncode == 0, p.stderr
            return compile_cplus(tdp / (name + ".cp"), out=tdp / name)

        cls.mixed = build("mixed", MIXED_SPEC)
        cls.midrule = build("midrule", MIDRULE_SPEC)
        cls.empty = build("empty", EMPTY_SPEC)
        cls.deferr = build("deferr", DEFAULT_ERR_SPEC)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def run_exe(self, exe, *args):
        return subprocess.run([str(exe)] + list(args), capture_output=True, text=True,
                              timeout=20)

    def test_right_associativity(self):
        p = self.run_exe(self.mixed, "2^3^2")
        self.assertEqual(p.stdout.splitlines()[-1], "rc=0 result=512")

    def test_left_and_plus(self):
        p = self.run_exe(self.mixed, "1+2+3")
        self.assertEqual(p.stdout.splitlines()[-1], "rc=0 result=6")

    def test_nonassoc_single_ok(self):
        p = self.run_exe(self.mixed, "1<2")
        self.assertEqual(p.stdout.splitlines()[-1], "rc=0 result=1")

    def test_nonassoc_chain_is_syntax_error(self):
        p = self.run_exe(self.mixed, "1<2<3")
        self.assertIn("E:syntax error", p.stdout)
        self.assertEqual(p.stdout.splitlines()[-1], "rc=1 result=0")

    def test_midrule_action_value_flow(self):
        p = self.run_exe(self.midrule)
        self.assertEqual(p.stdout.splitlines(), ["rc=0 result=42"])

    def test_empty_production(self):
        p = self.run_exe(self.empty)
        self.assertEqual(p.stdout.splitlines()[-1], "rc=0 result=7")
        p = self.run_exe(self.empty, "aaa")
        self.assertEqual(p.stdout.splitlines()[-1], "rc=0 result=10")

    def test_default_yyerror_reports_line(self):
        p = self.run_exe(self.deferr)
        self.assertEqual(p.stdout.splitlines()[-1], "rc=1")
        self.assertIn("syntax error at line 1", p.stderr)


class TestJsonIntegration(unittest.TestCase):
    """cbison builds the JSON parser, cflex builds its lexer, together they validate."""

    @classmethod
    def setUpClass(cls):
        ensure_cflex()
        cls.tmp = tempfile.mkdtemp(prefix="cbison-json-")
        tdp = Path(cls.tmp)
        p = run_cbison([str(EXAMPLES / "json.y"), "-o", str(tdp / "json_parser.cp"),
                        "--header", str(tdp / "json_parser.hp"), "--quiet"])
        assert p.returncode == 0, p.stderr
        p = subprocess.run([str(CFLEX_BIN), str(EXAMPLES / "json.l"), "-o",
                            str(tdp / "json_lexer.cp"), "--header",
                            str(tdp / "json_lexer.hp"), "--quiet"],
                           capture_output=True, text=True, timeout=60)
        assert p.returncode == 0, p.stderr
        (tdp / "json_check.cp").write_text(
            '#include "json_parser.cp"\n#include "json_lexer.cp"\n')
        cls.exe = compile_cplus(tdp / "json_check.cp", out=tdp / "json_check")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def check(self, text):
        return subprocess.run([str(self.exe)], input=text, capture_output=True,
                              text=True, timeout=20)

    def test_scalar_values(self):
        self.assertEqual(self.check("42").stdout.strip(), "valid JSON: 1 values")
        self.assertEqual(self.check("true").stdout.strip(), "valid JSON: 1 values")
        self.assertEqual(self.check("null").stdout.strip(), "valid JSON: 1 values")
        self.assertEqual(self.check('"hello"').stdout.strip(), "valid JSON: 1 values")

    def test_objects_and_arrays(self):
        p = self.check('{"a": [1, 2, true], "b": null}')
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout.strip(), "valid JSON: 8 values")
        self.assertEqual(self.check("[]").stdout.strip(), "valid JSON: 1 values")
        self.assertEqual(self.check("{}").stdout.strip(), "valid JSON: 1 values")
        p = self.check('[[[[1]]], {}, {"x": {"y": false}}]')
        self.assertEqual(p.stdout.strip(), "valid JSON: 11 values")

    def test_number_forms(self):
        for num in ("-12", "3.25", "1e10", "6.02e+23", "0"):
            p = self.check(num)
            self.assertEqual(p.returncode, 0, num)
            self.assertEqual(p.stdout.strip(), "valid JSON: 1 values")

    def test_whitespace_and_multiline(self):
        p = self.check('{\n  "a": [\n    1,\n    2\n  ]\n}\n')
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout.strip(), "valid JSON: 5 values")

    def test_invalid_documents(self):
        for bad in ('{"a": [1, 2, }', '{"a" 1}', '[1, 2', 'tru', '{"a":}',
                    '[1,,2]'):
            p = self.check(bad)
            self.assertEqual(p.returncode, 1, bad)
            self.assertIn("syntax error", p.stderr, bad)
            self.assertNotIn("valid JSON", p.stdout, bad)

    def test_missing_colon_error_line(self):
        p = self.check("{\n  \"a\" 1\n}\n")
        self.assertEqual(p.returncode, 1)
        self.assertIn("line 2", p.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
