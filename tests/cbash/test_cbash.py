"""End-to-end tests for cbash, the Bash-inspired shell written in Modern C+.

Unit-level checks run through the binary's built-in --selftest; integration,
end-to-end, negative and interactive (pty) tests run the real binary.
"""
import os
import pty
import select
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cbash"
BIN = PROJECT / "bin" / "cbash"


def ensure_built():
    if BIN.exists():
        return
    r = subprocess.run(["bash", str(PROJECT / "build.sh"), "--debug"],
                       cwd=str(PROJECT), capture_output=True, text=True)
    if r.returncode != 0 or not BIN.exists():
        raise RuntimeError("build failed:\n" + r.stdout + r.stderr)


def sh(script, args=None, stdin=None, env=None, cwd=None, timeout=20):
    """Runs `cbash -c <script>` and returns CompletedProcess."""
    cmd = [str(BIN), "-c", script]
    if args:
        cmd.extend(args)
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.run(cmd, input=stdin, capture_output=True, text=True,
                          env=e, cwd=cwd, timeout=timeout)


def sh_stdin(script, env=None, cwd=None, timeout=20):
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.run([str(BIN)], input=script, capture_output=True,
                          text=True, env=e, cwd=cwd, timeout=timeout)


class CbashTestBase(unittest.TestCase):
    maxDiff = None

    @classmethod
    def setUpClass(cls):
        ensure_built()

    def out(self, script, **kw):
        r = sh(script, **kw)
        self.assertEqual(r.returncode, 0, f"script failed: {script!r}\n"
                                           f"stdout={r.stdout!r}\nstderr={r.stderr!r}")
        return r.stdout

    def rc(self, script, **kw):
        return sh(script, **kw).returncode


class TestCli(CbashTestBase):
    def test_help(self):
        r = subprocess.run([str(BIN), "--help"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertIn("Usage: cbash", r.stdout)
        self.assertIn("--selftest", r.stdout)

    def test_version(self):
        r = subprocess.run([str(BIN), "--version"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertTrue(r.stdout.startswith("cbash "))
        self.assertIn("C+", r.stdout)

    def test_selftest_unit(self):
        r = subprocess.run([str(BIN), "--selftest"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("0 failed", r.stdout)
        self.assertNotIn("FAIL:", r.stdout)

    def test_dump_ast(self):
        r = subprocess.run([str(BIN), "--dump-ast", "-c", "echo hi | cat && true"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertIn("pipe", r.stdout)
        self.assertIn("andor", r.stdout)

    def test_command_string(self):
        self.assertEqual(self.out("echo via-c"), "via-c\n")

    def test_script_file_with_args(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "s.sh"
            p.write_text("echo \"script:$1:$2:$#:$0\"\n")
            r = subprocess.run([str(BIN), str(p), "a", "b"],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0)
            self.assertEqual(r.stdout, f"script:a:b:2:{p}\n")

    def test_stdin_script(self):
        r = sh_stdin("echo from-stdin\nx=4\necho x=$x\n")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, "from-stdin\nx=4\n")

    def test_exit_code(self):
        self.assertEqual(self.rc("exit 7"), 7)
        self.assertEqual(self.rc("exit 0"), 0)
        self.assertEqual(self.rc("echo ok; exit 3"), 3)

    def test_unknown_option(self):
        r = subprocess.run([str(BIN), "--bogus"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)
        self.assertIn("invalid option", r.stderr)

    def test_missing_script(self):
        r = subprocess.run([str(BIN), "/nonexistent/cbash_script_xyz"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn("No such file", r.stderr)

    def test_parse_error_exit_status(self):
        r = sh("if true; then")
        self.assertEqual(r.returncode, 2)
        self.assertIn("syntax error", r.stderr)

    def test_noexec_flag(self):
        r = subprocess.run([str(BIN), "-n", "-c", "echo should-not-run"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, "")


class TestQuoting(CbashTestBase):
    def test_echo_basic(self):
        self.assertEqual(self.out("echo hello world"), "hello world\n")

    def test_echo_n(self):
        self.assertEqual(self.out("echo -n no-newline"), "no-newline")

    def test_echo_e(self):
        self.assertEqual(self.out('echo -e "a\\tb\\nc"'), "a\tb\nc\n")

    def test_single_quotes(self):
        self.assertEqual(self.out("echo 'a  b $HOME `x`'"), "a  b $HOME `x`\n")

    def test_double_quotes(self):
        self.assertEqual(self.out('x=42; echo "v=$x end"'), "v=42 end\n")

    def test_backslash_escape(self):
        self.assertEqual(self.out('echo a\\ b'), "a b\n")

    def test_ansi_c_quotes(self):
        self.assertEqual(self.out("printf '%s' $'a\\tb'"), "a\tb")

    def test_quote_concat(self):
        self.assertEqual(self.out("echo a'b'c\"d\""), "abcd\n")

    def test_empty_arg_preserved(self):
        self.assertEqual(self.out('set -- "" a; echo $#:$1:$2'), "2::a\n")


class TestVariables(CbashTestBase):
    def test_assignment_and_expansion(self):
        self.assertEqual(self.out("x=hello; echo $x ${x}"), "hello hello\n")

    def test_append_scalar(self):
        self.assertEqual(self.out("x=a; x+=b; echo $x"), "ab\n")

    def test_quoted_assign_no_split(self):
        self.assertEqual(self.out('x="a b c"; echo "$x"'), "a b c\n")

    def test_export_visible_to_child(self):
        self.assertEqual(self.out("export CB_VAR=hello; sh -c 'echo $CB_VAR'"),
                         "hello\n")

    def test_unexported_not_in_child(self):
        # use printenv so it works under bash/sh too
        r = sh("CB_LOCAL=1; printenv CB_LOCAL; echo rc=$?")
        self.assertIn("rc=1", r.stdout)

    def test_unset(self):
        self.assertEqual(self.out("x=1; unset x; echo \"[${x-unset}]\"[UNSET]"),
                         "[unset][UNSET]\n")

    def test_readonly(self):
        r = sh("readonly R=1; R=2; echo $R")
        self.assertEqual(r.stdout, "1\n")
        self.assertIn("readonly", r.stderr)

    def test_special_params(self):
        r = sh("echo $# $0 $1", args=["a", "b"])
        self.assertEqual(r.stdout, "1 a b\n")
        self.assertEqual(self.out("echo $0"), "cbash\n")
        r = sh('set -- x y z; echo "$#" "$1" "$3" "$@"')
        self.assertEqual(r.stdout, "3 x z x y z\n")
        self.assertEqual(self.out("true; echo $?"), "0\n")
        self.assertEqual(self.out("false; echo $?"), "1\n")
        self.assertEqual(self.out("echo $$ | grep -E '^[0-9]+$' | wc -l").strip(),
                         "1")

    def test_declare_integer(self):
        self.assertEqual(self.out("declare -i n=3+4; echo $n"), "7\n")

    def test_ifs_splitting(self):
        self.assertEqual(self.out("IFS=:; x='a:b:c'; for w in $x; do echo $w; done"),
                         "a\nb\nc\n")

    def test_global_var_modified_in_function(self):
        self.assertEqual(self.out("g() { x=changed; }; x=orig; g; echo $x"),
                         "changed\n")


class TestParamExpansion(CbashTestBase):
    def oute(self, expr):
        return self.out(f'x="hello world"; u=; echo "{expr}"').rstrip("\n")

    def test_default_ops(self):
        self.assertEqual(self.oute("${unsetv:-fallback}"), "fallback")
        self.assertEqual(self.oute("${u:-empty}"), "empty")
        self.assertEqual(self.oute("${u-empty}"), "")
        self.assertEqual(self.oute("${u:+yes}"), "")
        self.assertEqual(self.oute("${x:+yes}"), "yes")

    def test_assign_op(self):
        self.assertEqual(self.out("echo ${newvar:=set}:$newvar"), "set:set\n")

    def test_error_op(self):
        r = sh("echo ${missing:?custom message}")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("custom message", r.stderr)

    def test_length(self):
        self.assertEqual(self.oute("${#x}"), "11")

    def test_substring(self):
        self.assertEqual(self.oute("${x:0:5}"), "hello")
        self.assertEqual(self.oute("${x:6}"), "world")
        self.assertEqual(self.oute("${x: -5}"), "world")

    def test_prefix_suffix_removal(self):
        self.assertEqual(self.oute("${x#hello }"), "world")
        self.assertEqual(self.oute("${x%% *}"), "hello")
        self.assertEqual(self.oute("${x%ld}"), "hello wor")
        self.assertEqual(self.out("f=a/b/c.txt; echo ${f##*/} ${f%/*}"),
                         "c.txt a/b\n")

    def test_replacement(self):
        self.assertEqual(self.out('x=banana; echo "${x//a/o}"'), "bonono\n")
        self.assertEqual(self.out('x=banana; echo "${x/a/o}"'), "bonana\n")
        self.assertEqual(self.out('x=banana; echo "${x/#b/B}"'), "Banana\n")
        self.assertEqual(self.out('x=banana; echo "${x/%a/A}"'), "bananA\n")

    def test_case_conversion(self):
        self.assertEqual(self.out('x="hi there"; echo "${x^^}|${x^}|${x,,}"'),
                         "HI THERE|Hi there|hi there\n")

    def test_indirect(self):
        self.assertEqual(self.out("ref=target; target=value; echo ${!ref}"),
                         "value\n")

    def test_prefix_names(self):
        out = self.out("CB_T1=1; CB_T2=2; echo ${!CB_T*}")
        self.assertIn("CB_T1", out)
        self.assertIn("CB_T2", out)

    def test_dollar_at_quoted_counts(self):
        self.assertEqual(self.out('set -- "a b" c; f() { echo $#; }; f "$@"'),
                         "2\n")

    def test_unquoted_empty_removed(self):
        self.assertEqual(self.out('u=; f() { echo $#; }; f $u; f "$u"'), "0\n1\n")


class TestArrays(CbashTestBase):
    def test_indexed_literal(self):
        self.assertEqual(self.out("a=(one two three); echo ${a[0]} ${a[2]}"),
                         "one three\n")

    def test_all_and_count(self):
        self.assertEqual(self.out('a=(x y z); echo "${a[@]}" ${#a[@]}'),
                         "x y z 3\n")

    def test_negative_index(self):
        self.assertEqual(self.out("a=(x y z); echo ${a[-1]}"), "z\n")

    def test_assign_element_and_grow(self):
        self.assertEqual(self.out('a=(1 2); a[3]=4; echo "${a[@]}|${#a[@]}"'),
                         "1 2 4|4\n")

    def test_append(self):
        self.assertEqual(self.out('a=(a b); a+=(c d); echo "${a[@]}"'),
                         "a b c d\n")

    def test_slice(self):
        self.assertEqual(self.out('a=(a b c d e); echo "${a[@]:1:3}"'),
                         "b c d\n")

    def test_keys(self):
        self.assertEqual(self.out('a=(x y z); echo "${!a[@]}"'), "0 1 2\n")

    def test_associative(self):
        self.assertEqual(
            self.out('declare -A m; m[one]=1; m[two]=2; echo ${m[one]} ${m[two]} ${#m[@]}'),
            "1 2 2\n")

    def test_assoc_keys(self):
        out = self.out('declare -A m; m[alpha]=1; m[beta]=2; echo "${!m[@]}"')
        self.assertEqual(sorted(out.split()), ["alpha", "beta"])

    def test_array_in_double_quotes_preserves_words(self):
        self.assertEqual(
            self.out('a=("a b" c); f() { echo $#; }; f "${a[@]}"'), "2\n")

    def test_unset_element(self):
        self.assertEqual(self.out('a=(1 2 3); unset "a[1]"; echo "${#a[@]}"'),
                         "3\n")


class TestBraceExpansion(CbashTestBase):
    def test_list(self):
        self.assertEqual(self.out("echo a{b,c}d"), "abd acd\n")

    def test_range(self):
        self.assertEqual(self.out("echo {1..5}"), "1 2 3 4 5\n")

    def test_range_step(self):
        self.assertEqual(self.out("echo {0..10..2}"), "0 2 4 6 8 10\n")

    def test_reverse_range(self):
        self.assertEqual(self.out("echo {3..1}"), "3 2 1\n")

    def test_char_range(self):
        self.assertEqual(self.out("echo {a..d}"), "a b c d\n")

    def test_cartesian(self):
        self.assertEqual(self.out("echo {a,b}{1,2}"), "a1 a2 b1 b2\n")

    def test_nested(self):
        self.assertEqual(self.out("echo {a,{b,c}}"), "a b c\n")

    def test_no_expansion_when_quoted(self):
        self.assertEqual(self.out("echo \"{a,b}\""), "{a,b}\n")

    def test_no_comma_single_item(self):
        self.assertEqual(self.out("echo {a}"), "{a}\n")


class TestArithmetic(CbashTestBase):
    def test_precedence(self):
        self.assertEqual(self.out("echo $((1 + 2 * 3)) $(((1+2)*3))"), "7 9\n")

    def test_division_modulo(self):
        self.assertEqual(self.out("echo $((7/2)) $((7%2))"), "3 1\n")

    def test_power(self):
        self.assertEqual(self.out("echo $((2**10))"), "1024\n")

    def test_bitwise(self):
        self.assertEqual(self.out("echo $((5&3)) $((5|2)) $((5^1)) $((1<<3)) $((16>>2))"),
                         "1 7 4 8 4\n")

    def test_comparisons_and_logic(self):
        self.assertEqual(self.out("echo $((3<5)) $((3>5)) $((2==2)) $((1&&0)) $((0||1))"),
                         "1 0 1 0 1\n")

    def test_ternary(self):
        self.assertEqual(self.out("echo $((1 ? 10 : 20)) $((0 ? 10 : 20))"),
                         "10 20\n")

    def test_assignment_ops(self):
        self.assertEqual(self.out("x=5; echo $((x += 3)) $x; echo $((x *= 2)) $x"),
                         "8 8\n16 16\n")

    def test_increment(self):
        self.assertEqual(self.out("i=1; echo $((i++)) $i $((++i)) $i"),
                         "1 2 3 3\n")

    def test_arith_command_status(self):
        self.assertEqual(self.rc("(( 1 < 2 ))"), 0)
        self.assertEqual(self.rc("(( 2 < 1 ))"), 1)

    def test_arith_command_side_effect(self):
        self.assertEqual(self.out("i=0; while (( i < 3 )); do (( i++ )); done; echo $i"),
                         "3\n")

    def test_arith_with_vars(self):
        self.assertEqual(self.out("a=4; b=3; echo $((a*b+1))"), "13\n")

    def test_var_value_used_as_expression(self):
        self.assertEqual(self.out("x=2+3; echo $((x*2))"), "10\n")

    def test_base_numbers(self):
        self.assertEqual(self.out("echo $((0x10)) $((010)) $((2#1010))"),
                         "16 8 10\n")

    def test_divide_by_zero(self):
        r = sh("echo $((1/0))")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("division by 0", r.stderr)

    def test_arith_syntax_error(self):
        r = sh("echo $((1 + ))")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("arithmetic", r.stderr)


class TestConditionals(CbashTestBase):
    def test_string_eq_pattern(self):
        self.assertEqual(self.out('[[ "hello" == hel* ]] && echo m'), "m\n")
        self.assertEqual(self.rc('[[ "hello" != hel* ]]'), 1)

    def test_string_compare(self):
        self.assertEqual(self.out('[[ b > a && a < b ]] && echo ord'), "ord\n")

    def test_numeric(self):
        self.assertEqual(self.out("x=5; [[ $x -gt 3 && $x -le 5 ]] && echo num"),
                         "num\n")

    def test_file_tests(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "f.txt"
            p.write_text("hi")
            self.assertEqual(self.out(f'[[ -f "{p}" && -s "{p}" && -r "{p}" ]] && echo yes'),
                             "yes\n")
            self.assertEqual(self.out(f'[[ -d "{td}" ]] && echo dir'), "dir\n")
            self.assertEqual(self.rc(f'[[ -e "{td}/nope" ]]'), 1)

    def test_negation_and_grouping(self):
        self.assertEqual(self.out("[[ ! -e /nonexistent_xyz && ( 1 -eq 1 || 2 -eq 3 ) ]] && echo ok"),
                         "ok\n")

    def test_regex_match(self):
        self.assertEqual(self.out('[[ "abc123" =~ ^[a-z]+[0-9]+$ ]] && echo rx'),
                         "rx\n")
        self.assertEqual(self.rc('[[ "123" =~ ^[a-z]+$ ]]'), 1)

    def test_test_builtin(self):
        self.assertEqual(self.out("[ 1 -lt 2 ] && echo a; [ -z \"\" ] && echo b; "
                                  "test -n x && echo c; [ \"a\" = b ] || echo d"),
                         "a\nb\nc\nd\n")

    def test_nounset_caret(self):
        self.assertEqual(self.out("[[ -v x ]] || echo unset; x=1; [[ -v x ]] && echo set"),
                         "unset\nset\n")

    def test_variable_arith_in_cond(self):
        self.assertEqual(self.out("x=10; [[ x -eq 10 ]] && echo eq"), "eq\n")


class TestFunctions(CbashTestBase):
    def test_definition_and_call(self):
        self.assertEqual(self.out("greet() { echo hi \"$1\"; }; greet there"),
                         "hi there\n")

    def test_function_keyword(self):
        self.assertEqual(self.out("function f { echo kw; }; f"), "kw\n")

    def test_return_value(self):
        self.assertEqual(self.out("f() { return 42; }; f; echo $?"), "42\n")

    def test_local_shadowing(self):
        self.assertEqual(self.out("x=out; f() { local x=in; echo $x; }; f; echo $x"),
                         "in\nout\n")

    def test_local_new_var_removed_after_return(self):
        self.assertEqual(self.out("f() { local tmp=1; }; f; echo \"[${tmp-unset}]\"[x]"),
                         "[unset][x]\n")

    def test_recursion(self):
        script = ("fact() { if (( $1 <= 1 )); then echo 1; else local n=$1; "
                  "local r=$(fact $((n-1))); echo $((n*r)); fi; }; fact 6")
        self.assertEqual(self.out(script), "720\n")

    def test_positional_args(self):
        self.assertEqual(self.out("f() { echo $# $1 $3; }; f a b c d"),
                         "4 a c\n")

    def test_nested_calls_local_restore(self):
        self.assertEqual(
            self.out("a=1; f() { local a=2; g; echo f=$a; }; g() { echo g=$a; a=3; }; f; echo o=$a"),
            "g=2\nf=3\no=1\n")

    def test_local_only_in_function(self):
        r = sh("local x=1")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("local", r.stderr)

    def test_return_outside_function(self):
        r = sh("return 1")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("return", r.stderr)


class TestPrintfRead(CbashTestBase):
    def test_printf_strings(self):
        self.assertEqual(self.out('printf "%s-%s\\n" a b'), "a-b\n")

    def test_printf_numbers(self):
        self.assertEqual(self.out('printf "%05d|%x|%-4s|%.2f\\n" 42 255 hi 3.14159'),
                         "00042|ff|hi  |3.14\n")

    def test_printf_recycles_format(self):
        self.assertEqual(self.out('printf "%s\\n" a b c'), "a\nb\nc\n")

    def test_printf_b_and_q(self):
        self.assertEqual(self.out('printf "%b" "x\\ty\\n"'), "x\ty\n")
        self.assertEqual(self.out('printf "%q\\n" "a b"'), "'a b'\n")

    def test_printf_escapes(self):
        # single quotes keep the backslashes for printf itself
        self.assertEqual(self.out("printf 'a\\nb\\t\\\\\\n'"), "a\nb\t\\\n")

    def test_printf_percent(self):
        self.assertEqual(self.out('printf "100%%\\n"'), "100%\n")

    def test_printf_invalid_number(self):
        r = sh('printf "%d\\n" abc; echo rc=$?')
        self.assertIn("rc=1", r.stdout)
        self.assertIn("invalid number", r.stderr)

    def test_read_line(self):
        self.assertEqual(self.out('echo "value 1" | { read -r a b; echo "$a|$b"; }'),
                         "value|1\n")

    def test_read_multiple_words(self):
        self.assertEqual(self.out('echo "a b c d" | { read -r x y; echo "$x/$y"; }'),
                         "a/b c d\n")

    def test_read_reply_default(self):
        self.assertEqual(self.out('echo hello | { read -r; echo "[$REPLY]"; }'),
                         "[hello]\n")

    def test_read_array(self):
        self.assertEqual(
            self.out('IFS=: read -ra parts <<< "a:b:c"; echo "${#parts[@]}:${parts[2]}"'),
            "3:c\n")

    def test_read_eof_status(self):
        self.assertEqual(self.out("read x < /dev/null; echo $?"), "1\n")

    def test_read_delimiter(self):
        self.assertEqual(self.out('printf "ab:cd" | { read -r -d : x; echo "$x"; }'),
                         "ab\n")


class TestHereAndSubst(CbashTestBase):
    def test_here_string(self):
        self.assertEqual(self.out('cat <<< "hello here"'), "hello here\n")

    def test_here_string_expands(self):
        self.assertEqual(self.out('x=7; cat <<< "v=$x"'), "v=7\n")

    def test_heredoc_expanding(self):
        n = self.out('cat <<EOF\nline $((1+1)) ${HOME:+home}\nEOF')
        self.assertEqual(n, "line 2 home\n")

    def test_heredoc_quoted_delimiter(self):
        out = self.out("cat <<'EOF'\nliteral $HOME `x`\nEOF\n")
        self.assertEqual(out, "literal $HOME `x`\n")

    def test_heredoc_multiline(self):
        out = self.out("cat <<END\na\nb\nEND\n")
        self.assertEqual(out, "a\nb\n")

    def test_heredoc_strip_tabs(self):
        out = self.out("cat <<-END\n\t\tindented\n\tEND\n")
        self.assertEqual(out, "indented\n")

    def test_command_substitution(self):
        self.assertEqual(self.out("echo [$(echo sub)]"), "[sub]\n")
        self.assertEqual(self.out("echo [`echo bq`]"), "[bq]\n")

    def test_cmdsubst_strips_trailing_newlines(self):
        self.assertEqual(self.out('printf "[%s]" "$(printf "a\\n\\n\\n")"'), "[a]")

    def test_cmdsubst_nested(self):
        self.assertEqual(self.out('echo "$(echo "$(echo deep)")"'), "deep\n")

    def test_cmdsubst_status(self):
        self.assertEqual(self.out("x=$(exit 5); echo $?"), "5\n")

    def test_arithmetic_substitution(self):
        self.assertEqual(self.out("echo $((6*7))"), "42\n")


class TestProcessSubstitution(CbashTestBase):
    def test_input_process_subst(self):
        self.assertEqual(self.out("cat <(echo ps-in)"), "ps-in\n")

    def test_diff_process_subst(self):
        self.assertEqual(self.out("diff <(printf 'a\\n') <(printf 'a\\n') && echo same"),
                         "same\n")
        self.assertEqual(self.rc("diff <(printf 'a\\n') <(printf 'b\\n')"), 1)

    def test_output_process_subst(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "got.txt"
            script = (f'echo written > >(cat > "{p}"); '
                      f'i=0; while [ ! -s "{p}" ] && [ $i -lt 100 ]; do sleep 0.05; (( i++ )); done; '
                      f'cat "{p}"')
            self.assertEqual(self.out(script), "written\n")

    def test_while_read_from_procsubst(self):
        self.assertEqual(
            self.out('while read -r l; do echo "L:$l"; done < <(printf "x\\ny\\n")'),
            "L:x\nL:y\n")


class TestPipelines(CbashTestBase):
    def test_simple_pipeline(self):
        self.assertEqual(self.out("echo hello | tr a-z A-Z"), "HELLO\n")

    def test_three_stage_pipeline(self):
        self.assertEqual(self.out("printf 'c\\na\\nb\\n' | sort | head -2"),
                         "a\nb\n")

    def test_pipeline_status_last(self):
        self.assertEqual(self.out("false | true; echo $?"), "0\n")

    def test_pipefail(self):
        self.assertEqual(self.out("set -o pipefail; false | true; echo $?"), "1\n")

    def test_negate_pipeline(self):
        self.assertEqual(self.out("if ! false; then echo neg; fi"), "neg\n")

    def test_stdin_redirect(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "in.txt"
            p.write_text("redirected\n")
            self.assertEqual(self.out(f"cat < {p}"), "redirected\n")

    def test_output_and_append_redirect(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "out.txt"
            self.assertEqual(self.out(f'echo one > {p}; echo two >> {p}; cat {p}'),
                             "one\ntwo\n")

    def test_stderr_redirect(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "err.txt"
            r = sh(f'ls /nonexistent_xyz 2> {p}; echo rc=$?; wc -c < {p}')
            rc_line = r.stdout.strip().splitlines()[0]
            self.assertTrue(rc_line.startswith("rc="), rc_line)
            self.assertNotEqual(rc_line, "rc=0")
            self.assertNotEqual(r.stdout.strip().splitlines()[-1], "0")

    def test_stderr_to_stdout(self):
        r = sh('ls /nonexistent_xyz 2>&1 | wc -l')
        self.assertGreaterEqual(int(r.stdout.strip()), 1)

    def test_both_redirect(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "both.txt"
            self.out(f'ls /nope_xyz &> {p}; wc -l < {p} | tr -d " "')
            content = p.read_text()
            self.assertIn("nope_xyz", content)

    def test_group_redirect(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "group.txt"
            out = self.out(f'{{ echo a; echo b; }} > {p}; cat {p}')
            self.assertEqual(out, "a\nb\n")

    def test_subshell_isolated_vars(self):
        self.assertEqual(self.out("x=outer; (x=inner; echo $x); echo $x"),
                         "inner\nouter\n")

    def test_background_jobs(self):
        self.assertEqual(self.out("sleep 0.05 & wait; echo done"), "done\n")

    def test_background_pid(self):
        out = self.out('sleep 0.05 & p=$!; case "$p" in ""|0) echo bad;; *) echo ok;; esac; wait')
        self.assertEqual(out, "ok\n")


class TestControlFlow(CbashTestBase):
    def test_if_elif_else(self):
        script = ('for v in 1 2 3; do if [[ $v == 1 ]]; then echo one; '
                  'elif [[ $v == 2 ]]; then echo two; else echo other; fi; done')
        self.assertEqual(self.out(script), "one\ntwo\nother\n")

    def test_while(self):
        self.assertEqual(self.out("i=0; while (( i < 3 )); do echo $i; (( i++ )); done"),
                         "0\n1\n2\n")

    def test_until(self):
        self.assertEqual(self.out("i=0; until (( i >= 2 )); do echo $i; (( i++ )); done"),
                         "0\n1\n")

    def test_for_list(self):
        self.assertEqual(self.out("for x in a b c; do echo -n $x; done; echo"),
                         "abc\n")

    def test_for_args(self):
        self.assertEqual(self.out("set -- p q; for v; do echo $v; done"), "p\nq\n")

    def test_for_arith(self):
        self.assertEqual(self.out("for ((i=0;i<3;i++)); do echo -n $i; done; echo"),
                         "012\n")

    def test_case(self):
        script = ('for w in apple banana cherry; do case $w in a*) echo A;; '
                  'b*|c*) echo BC;; *) echo other;; esac; done')
        self.assertEqual(self.out(script), "A\nBC\nBC\n")

    def test_case_fallthrough(self):
        self.assertEqual(self.out("case x in x) echo one;& y) echo two;; esac"),
                         "one\ntwo\n")

    def test_case_retest(self):
        self.assertEqual(self.out("case abc in a*) echo start;;& *c) echo end;; esac"),
                         "start\nend\n")

    def test_break_continue(self):
        script = ('for i in 1 2 3 4 5; do if [[ $i == 2 ]]; then continue; fi; '
                  'if [[ $i == 4 ]]; then break; fi; echo $i; done')
        self.assertEqual(self.out(script), "1\n3\n")

    def test_break_two_levels(self):
        script = ('for i in 1 2; do for j in a b; do echo $i$j; break 2; done; done; echo done')
        self.assertEqual(self.out(script), "1a\ndone\n")

    def test_and_or_chains(self):
        self.assertEqual(self.out("true && echo a || echo b; false && echo c || echo d"),
                         "a\nd\n")

    def test_subshell_group(self):
        self.assertEqual(self.out("{ echo x; echo y; } | wc -l | tr -d ' '"), "2\n")

    def test_continue_in_while(self):
        self.assertEqual(
            self.out("i=0; n=0; while (( i < 5 )); do (( i++ )); if (( i == 3 )); then continue; fi; (( n++ )); done; echo $n"),
            "4\n")


class TestGlobbing(CbashTestBase):
    def test_star(self):
        with tempfile.TemporaryDirectory() as td:
            for n in ["a.txt", "b.txt", "c.md"]:
                (Path(td) / n).write_text("x")
            self.assertEqual(self.out("echo *.txt", cwd=td), "a.txt b.txt\n")

    def test_question_mark(self):
        with tempfile.TemporaryDirectory() as td:
            for n in ["a1", "a2", "ab"]:
                (Path(td) / n).write_text("x")
            self.assertEqual(self.out("echo a?", cwd=td), "a1 a2 ab\n")
            self.assertEqual(self.out("echo a[0-9]", cwd=td), "a1 a2\n")

    def test_no_match_literal(self):
        with tempfile.TemporaryDirectory() as td:
            self.assertEqual(self.out("echo nomatch_*.xyz", cwd=td),
                             "nomatch_*.xyz\n")

    def test_nullglob(self):
        with tempfile.TemporaryDirectory() as td:
            self.assertEqual(self.out("shopt -s nullglob; a=(nomatch_*); echo ${#a[@]}",
                                      cwd=td), "0\n")

    def test_quoted_glob_not_expanded(self):
        with tempfile.TemporaryDirectory() as td:
            (Path(td) / "x.txt").write_text("1")
            self.assertEqual(self.out('echo "*.txt"', cwd=td), "*.txt\n")

    def test_dotfiles_hidden(self):
        with tempfile.TemporaryDirectory() as td:
            (Path(td) / ".hidden").write_text("1")
            (Path(td) / "vis").write_text("1")
            self.assertEqual(self.out("echo *", cwd=td), "vis\n")
            self.assertEqual(self.out("echo .h*", cwd=td), ".hidden\n")


class TestTrapsAndOptions(CbashTestBase):
    def test_exit_trap(self):
        self.assertEqual(self.out('trap "echo bye" EXIT; echo hi'), "hi\nbye\n")

    def test_err_trap(self):
        r = sh('trap "echo ERRTRAP" ERR; false; echo after')
        self.assertIn("ERRTRAP", r.stdout)
        self.assertIn("after", r.stdout)

    def test_debug_trap(self):
        r = sh('trap "echo DBG" DEBUG; echo one')
        self.assertIn("DBG", r.stdout)
        self.assertIn("one", r.stdout)

    def test_signal_trap(self):
        r = sh('trap "echo caught" USR1; kill -USR1 $$; echo after')
        self.assertIn("caught", r.stdout)
        self.assertIn("after", r.stdout)

    def test_trap_print_and_reset(self):
        self.assertEqual(self.out('trap "echo hi" INT; trap -p | head -1'),
                         "trap -- 'echo hi' 2\n")
        self.assertEqual(self.out('trap "echo hi" INT; trap - INT; trap -p | wc -l | tr -d " "'),
                         "0\n")

    def test_errexit(self):
        r = sh("set -e; false; echo notreached")
        self.assertEqual(r.returncode, 1)
        self.assertNotIn("notreached", r.stdout)

    def test_errexit_off_in_condition(self):
        self.assertEqual(self.out("set -e; if false; then echo a; else echo b; fi; echo c"),
                         "b\nc\n")

    def test_nounset(self):
        r = sh("set -u; echo $UNDEFINED_XYZ; echo after")
        self.assertEqual(r.returncode, 1)
        self.assertIn("unbound variable", r.stderr)
        self.assertNotIn("after", r.stdout)

    def test_xtrace(self):
        r = sh("set -x; echo traced")
        self.assertIn("+ echo traced", r.stderr)
        self.assertIn("traced", r.stdout)

    def test_dollar_dash(self):
        self.assertIn("e", self.out("set -e; echo $-"))


class TestBuiltins(CbashTestBase):
    def test_cd_pwd(self):
        with tempfile.TemporaryDirectory() as td:
            real = os.path.realpath(td)
            self.assertEqual(self.out(f'cd "{real}"; pwd'), real + "\n")

    def test_cd_dash(self):
        with tempfile.TemporaryDirectory() as td:
            real = os.path.realpath(td)
            out = self.out(f'cd "{real}"; cd /; cd -; pwd')
            self.assertEqual(out, f"{real}\n{real}\n")

    def test_cd_error(self):
        r = sh("cd /nonexistent_xyz_dir")
        self.assertEqual(r.returncode, 1)
        self.assertIn("No such file", r.stderr)

    def test_pushd_popd_dirs(self):
        with tempfile.TemporaryDirectory() as td:
            real = os.path.realpath(td)
            out = self.out(f'pushd "{real}" > /dev/null; dirs | tr " " "\\n" | head -1')
            self.assertEqual(out.strip(), real)
            self.assertEqual(self.out(f'pushd "{real}" > /dev/null; popd > /dev/null; pwd'),
                             os.path.realpath(os.getcwd()) + "\n")

    def test_shift(self):
        self.assertEqual(self.out('set -- a b c; shift; echo "$@"; shift 2; echo "$#"'),
                         "b c\n0\n")

    def test_eval(self):
        self.assertEqual(self.out('x=5; eval "y=\\$x; echo y=\\$y"'), "y=5\n")

    def test_source(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "lib.sh"
            p.write_text("libvar=sourced\nlibfn() { echo fn:$1; }\n")
            self.assertEqual(
                self.out(f'. "{p}"; echo $libvar; libfn z'), "sourced\nfn:z\n")

    def test_alias(self):
        self.assertEqual(
            self.out('shopt -s expand_aliases; alias say="echo aliased"; say yes'),
            "aliased yes\n")
        self.assertEqual(self.out('shopt -s expand_aliases; alias a="echo x"; unalias a; alias'),
                         "")

    def test_type_and_command(self):
        out = self.out("type echo; command -v echo; type -t echo")
        self.assertIn("builtin", out)
        self.assertEqual(out.strip().splitlines()[-1], "builtin")

    def test_let(self):
        self.assertEqual(self.out('a=2; let "b = a + 3"; echo $b; let "a == 2" && echo eq'),
                         "5\neq\n")

    def test_mapfile(self):
        self.assertEqual(
            self.out("printf 'x\\ny\\nz\\n' | { mapfile -t arr; echo \"${#arr[@]} ${arr[2]}\"; }"),
            "3 z\n")

    def test_getopts(self):
        script = ('set -- -a -b val rest; while getopts "ab:" o; do case $o in '
                  'a) echo A;; b) echo "B=$OPTARG";; esac; done')
        self.assertEqual(self.out(script), "A\nB=val\n")

    def test_complete_and_compgen(self):
        self.assertEqual(self.out('complete -W "alpha beta gamma" mycmd; complete -p'),
                         "complete -W 'alpha beta gamma' mycmd\n")
        self.assertEqual(self.out('compgen -W "one two three" t'), "two\nthree\n")

    def test_umask(self):
        self.assertEqual(self.out("umask 022; umask"), "0022\n")

    def test_printf_via_builtin(self):
        self.assertEqual(self.out('printf "%s|%s\\n" a b'), "a|b\n")

    def test_history_builtin(self):
        self.assertEqual(self.out("history | wc -l | tr -d ' '"), "0\n")

    def test_random(self):
        out = self.out("echo $RANDOM $RANDOM")
        parts = out.split()
        self.assertEqual(len(parts), 2)
        self.assertTrue(all(p.isdigit() for p in parts))

    def test_export_print(self):
        out = self.out("export CB_TEST_EXPORT=zz; export -p | grep CB_TEST_EXPORT")
        self.assertIn("CB_TEST_EXPORT", out)

    def test_unset_function(self):
        self.assertEqual(self.out("f() { echo f; }; unset -f f; type f 2>/dev/null || echo gone"),
                         "gone\n")


class TestNegatives(CbashTestBase):
    def test_command_not_found(self):
        r = sh("no_such_command_xyz")
        self.assertEqual(r.returncode, 127)
        self.assertIn("command not found", r.stderr)

    def test_syntax_error_forms(self):
        for bad in ["if; then fi", "for x in; do", "while true; do", "echo 'unterminated",
                    "case x in", "echo $((1+", "[[ -f ] ]"]:
            r = sh(bad)
            self.assertNotEqual(r.returncode, 0, f"expected failure for {bad!r}")
            self.assertTrue(r.stderr.strip(), f"expected stderr for {bad!r}")

    def test_redirect_missing_file(self):
        r = sh("cat < /nonexistent_file_xyz")
        self.assertEqual(r.returncode, 1)
        self.assertIn("No such file", r.stderr)

    def test_redirect_permission(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "ro.txt"
            p.write_text("x")
            os.chmod(p, 0o444)
            try:
                if os.geteuid() != 0:
                    r = sh(f'echo hi > "{p}"')
                    self.assertNotEqual(r.returncode, 0)
            finally:
                os.chmod(p, 0o644)

    def test_bad_substitution(self):
        r = sh("x=abc; echo ${x!}")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("bad substitution", r.stderr)

    def test_printf_missing_format(self):
        r = sh("printf")
        self.assertEqual(r.returncode, 2)

    def test_readonly_array_assign(self):
        r = sh("readonly a=1; a=2")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("readonly", r.stderr)

    def test_invalid_arith_in_for(self):
        r = sh("for ((i=0;i<;i++)); do echo x; done")
        self.assertNotEqual(r.returncode, 0)

    def test_shift_too_far(self):
        r = sh("set -- a; shift 5")
        self.assertEqual(r.returncode, 1)
        self.assertIn("shift count", r.stderr)

    def test_cd_no_home(self):
        r = sh("unset HOME; cd", env={"HOME": ""})
        self.assertEqual(r.returncode, 1)


class TestScriptCorpus(CbashTestBase):
    def test_fizzbuzz(self):
        script = ('for ((i=1;i<=15;i++)); do '
                  'if (( i % 15 == 0 )); then echo FizzBuzz; '
                  'elif (( i % 3 == 0 )); then echo Fizz; '
                  'elif (( i % 5 == 0 )); then echo Buzz; else echo $i; fi; done')
        self.assertEqual(
            self.out(script).splitlines(),
            ["1", "2", "Fizz", "4", "Buzz", "Fizz", "7", "8", "Fizz",
             "Buzz", "11", "Fizz", "13", "14", "FizzBuzz"])

    def test_array_sort_and_sum(self):
        script = ('nums=(5 3 9 1 7); sorted=$(printf "%s\\n" "${nums[@]}" | sort -n); '
                  'sum=0; for n in $sorted; do (( sum += n )); done; '
                  'echo "$sorted" | tr "\\n" " "; echo "sum=$sum"')
        self.assertEqual(self.out(script), "1 3 5 7 9 sum=25\n")

    def test_word_count_pipeline(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "data.txt"
            p.write_text("the quick brown fox\njumps over the lazy dog\nthe end\n")
            out = self.out(f'tr -cs "[:alpha:]" "\\n" < {p} | grep -v "^$" | sort | uniq -c | sort -rn | head -1')
            self.assertIn("the", out)
            self.assertIn("3", out)

    def test_function_library(self):
        script = '''
join() {
  local sep="$1"; shift
  local out=""
  local first=1
  for part in "$@"; do
    if (( first )); then out="$part"; first=0; else out="$out$sep$part"; fi
  done
  printf "%s\\n" "$out"
}
join , a b c
join - x y
'''
        self.assertEqual(self.out(script), "a,b,c\nx-y\n")

    def test_recursive_fibonacci(self):
        script = ('fib() { local n=$1; if (( n < 2 )); then echo $n; return; fi; '
                  'local a=$(fib $((n-1))); local b=$(fib $((n-2))); echo $((a+b)); }; fib 10')
        self.assertEqual(self.out(script), "55\n")

    def test_assoc_word_lookup(self):
        script = ('declare -A pop; pop[uk]=67; pop[fr]=68; pop[de]=83; '
                  'for k in uk fr de; do echo "$k=${pop[$k]}"; done')
        self.assertEqual(self.out(script), "uk=67\nfr=68\nde=83\n")

    def test_script_from_file(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "corpus.sh"
            p.write_text('#!/usr/bin/env cbash\nset -e\nsquare() { echo $(( $1 * $1 )); }\n'
                         'for n in 2 4 6; do square $n; done\n')
            r = subprocess.run([str(BIN), str(p)], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout, "4\n16\n36\n")


class TestInteractive(CbashTestBase):
    """Interactive tests drive the shell through a real pty."""

    def spawn(self, extra_args=None, env_extra=None):
        home = tempfile.mkdtemp(prefix="cbash_pty_")
        env = dict(os.environ)
        env["HOME"] = home
        env["TERM"] = "xterm-256color"
        env["PS1"] = "CB> "
        env.pop("PROMPT_COMMAND", None)
        if env_extra:
            env.update(env_extra)
        argv = [str(BIN), "-i", "--norc"] + (extra_args or [])
        pid, fd = pty.fork()
        if pid == 0:
            os.chdir(home)
            os.execve(argv[0], argv, env)
        proc = PtyProc(pid, fd, home)
        return proc

    def test_prompt_and_command(self):
        p = self.spawn()
        try:
            p.send("echo hi\r")
            p.wait_for("hi\r\n")
            self.assertIn("CB> ", p.buf)
        finally:
            p.close()

    def test_prompt_expansion(self):
        p = self.spawn(env_extra={"PS1": "[\\u:\\W]\\$ "})
        try:
            p.wait_for("]")
            self.assertIn("[", p.buf)
            self.assertIn("]", p.buf)
            self.assertIn("]$", p.buf)   # \u and \$ expanded
        finally:
            p.close()

    def test_prompt_command_substitution(self):
        p = self.spawn(env_extra={"PS1": "$(echo dyn)> "})
        try:
            p.wait_for("dyn> ")
            self.assertIn("dyn> ", p.buf)
        finally:
            p.close()

    def test_prompt_command_var(self):
        p = self.spawn(env_extra={"PROMPT_COMMAND": "echo pc-ran"})
        try:
            p.wait_for("pc-ran")
            self.assertIn("pc-ran", p.buf)
        finally:
            p.close()

    def test_continuation_prompt(self):
        p = self.spawn(env_extra={"PS2": "MORE> "})
        try:
            p.send("if true; then\r")
            p.wait_for("MORE> ")
            p.send("echo multi\r")
            p.wait_for("MORE> ")
            p.send("fi\r")
            p.wait_for("multi\r\n")
            self.assertIn("multi\r\n", p.buf)
        finally:
            p.close()

    def test_history_recall_and_file(self):
        p = self.spawn()
        try:
            p.send("echo hist-one\r")
            p.wait_for("hist-one\r\n")
            p.send("\x1b[A")          # Up arrow recalls the line
            time.sleep(0.15)
            p.send("\r")
            p.wait_for("hist-one\r\n", count=2)
            self.assertGreaterEqual(p.buf.count("hist-one\r\n"), 2)
            p.send("exit\r")
            time.sleep(0.2)
            histfile = Path(p.home) / ".cbash_history"
            self.assertTrue(histfile.exists())
            self.assertIn("echo hist-one", histfile.read_text())
        finally:
            p.close()

    def test_history_down(self):
        p = self.spawn()
        try:
            p.send("echo first\r")
            p.wait_for("first\r\n")
            p.send("echo second\r")
            p.wait_for("second\r\n")
            p.send("\x1b[A")
            time.sleep(0.1)
            p.send("\x1b[A")
            time.sleep(0.1)
            p.send("\x1b[B")
            time.sleep(0.1)
            p.send("\r")
            p.wait_for("second\r\n", count=2)
            self.assertGreaterEqual(p.buf.count("second\r\n"), 2)
        finally:
            p.close()

    def test_tab_completion_command(self):
        p = self.spawn()
        try:
            p.send("ech\t")
            time.sleep(0.2)
            p.send("tab-ok\r")
            p.wait_for("tab-ok\r\n")
            self.assertIn("tab-ok\r\n", p.buf)
        finally:
            p.close()

    def test_tab_completion_file(self):
        p = self.spawn()
        try:
            (Path(p.home) / "uniquefile.txt").write_text("1")
            p.send("ls unique\t")
            time.sleep(0.2)
            p.send("\r")
            p.wait_for("uniquefile.txt")
            self.assertIn("uniquefile.txt", p.buf)
        finally:
            p.close()

    def test_programmable_completion(self):
        p = self.spawn()
        try:
            p.send("complete -W \"alpha beta\" mytool\r")
            p.wait_for("mytool")
            p.send("mytool al\t")
            time.sleep(0.2)
            p.send("\r")
            p.wait_for("alpha")
            self.assertIn("alpha", p.buf)
        finally:
            p.close()

    def test_editing_ctrl_a_e_k(self):
        p = self.spawn()
        try:
            p.send("world")
            p.send("\x01")        # Ctrl-A (start of line)
            p.send("echo ")
            p.send("\x05")        # Ctrl-E (end of line)
            p.send("\r")
            p.wait_for("world\r\n")
            self.assertIn("world\r\n", p.buf)
        finally:
            p.close()

    def test_ctrl_u_and_ctrl_w(self):
        p = self.spawn()
        try:
            p.send("junk text echo ok")
            # Ctrl-W removes "ok", Ctrl-W removes "echo", type again
            p.send("\x17\x17echo ok")
            p.send("\r")
            p.wait_for("ok\r\n")
            self.assertIn("ok\r\n", p.buf)
        finally:
            p.close()

    def test_ctrl_c_cancels_line(self):
        p = self.spawn()
        try:
            p.send("echo should-not-run")
            time.sleep(0.1)
            p.send("\x03")        # Ctrl-C
            p.wait_for("^C")
            p.send("echo alive\r")
            p.wait_for("alive\r\n")
            self.assertNotIn("should-not-run\r\n", p.buf)
            self.assertIn("alive\r\n", p.buf)
        finally:
            p.close()

    def test_backspace_and_arrows(self):
        p = self.spawn()
        try:
            p.send("echo hellp")
            p.send("\x7f")        # backspace removes p
            p.send("o")
            p.send("\r")
            p.wait_for("hello\r\n")
            self.assertIn("hello\r\n", p.buf)
        finally:
            p.close()

    def test_history_builtin_lists(self):
        p = self.spawn()
        try:
            p.send("echo one\r")
            p.wait_for("one\r\n")
            p.send("history\r")
            time.sleep(0.2)
            self.assertIn("echo one", p.buf)
        finally:
            p.close()

    def test_variable_completion(self):
        p = self.spawn()
        try:
            p.send("MY_UNIQUE_VAR=5\r")
            time.sleep(0.1)
            p.send("echo $MY_UNIQ\t")
            time.sleep(0.2)
            p.send("\r")
            p.wait_for("5\r\n")
            self.assertIn("5\r\n", p.buf)
        finally:
            p.close()


class PtyProc:
    def __init__(self, pid, fd, home):
        self.pid = pid
        self.fd = fd
        self.home = home
        self.buf = ""

    def send(self, s):
        os.write(self.fd, s.encode())

    def pump(self, secs=0.05):
        end = time.time() + secs
        while time.time() < end:
            r, _, _ = select.select([self.fd], [], [], 0.02)
            if r:
                try:
                    d = os.read(self.fd, 65536)
                except OSError:
                    return
                if not d:
                    return
                self.buf += d.decode("utf-8", "replace")

    def wait_for(self, needle, count=1, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            self.pump(0.05)
            if self.buf.count(needle) >= count:
                return True
        raise AssertionError(f"timeout waiting for {needle!r}; buffer tail: {self.buf[-400:]!r}")

    def close(self):
        try:
            self.send("exit\r")
        except OSError:
            pass
        end = time.time() + 2.0
        while time.time() < end:
            self.pump(0.05)
            done, _ = os.waitpid(self.pid, os.WNOHANG)
            if done:
                break
        else:
            try:
                os.kill(self.pid, 9)
            except OSError:
                pass
            try:
                os.waitpid(self.pid, 0)
            except OSError:
                pass
        try:
            os.close(self.fd)
        except OSError:
            pass
        shutil.rmtree(self.home, ignore_errors=True)


if __name__ == "__main__":
    ensure_built()
    unittest.main(verbosity=2)
