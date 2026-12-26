#!/usr/bin/env python3
"""End-to-end tests for csh, the POSIX-compatible shell written in C+.

Covers the CLI, quoting and word expansion, globbing, pipelines and
redirections, heredocs, variables and export, builtins, functions, control
flow, exit codes, POSIX shell fixtures (compared against /bin/sh), and
pty-driven interactive sessions (line editing, history, completion, job
control). Zero network access.
"""
import os
import pty
import re
import select
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CSH = os.environ.get("CSH_BIN") or os.path.join(ROOT, "apps", "csh", "bin", "csh")
FIXTURES = os.path.join(HERE, "fixtures")
BASEPATH = os.environ.get("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin")


def clean_env(home=None, extra=None):
    env = {"PATH": BASEPATH, "HOME": home or tempfile.gettempdir(), "TERM": "xterm"}
    if extra:
        env.update(extra)
    return env


def run_csh(args, stdin=None, cwd=None, home=None, env_extra=None, timeout=20):
    env = clean_env(home, env_extra)
    return subprocess.run([CSH] + list(args), input=stdin, capture_output=True,
                          text=True, cwd=cwd, env=env, timeout=timeout)


def sh(code, **kw):
    return run_csh(["-c", code], **kw)


class TempDirTest(unittest.TestCase):
    def setUp(self):
        self.tmp = os.path.realpath(tempfile.mkdtemp(prefix="csh-test-"))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)


# --------------------------------------------------------------------------
class TestCLI(TempDirTest):
    def test_help(self):
        r = run_csh(["--help"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("Usage: csh", r.stdout)
        self.assertIn("-c STRING", r.stdout)

    def test_version(self):
        r = run_csh(["--version"])
        self.assertEqual(r.returncode, 0)
        self.assertTrue(r.stdout.startswith("csh (C+ shell)"))

    def test_selftest(self):
        r = run_csh(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("0 failed", r.stdout)

    def test_unknown_option(self):
        r = run_csh(["-Z"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("invalid option", r.stderr)

    def test_missing_script(self):
        r = run_csh([os.path.join(self.tmp, "nope.sh")])
        self.assertEqual(r.returncode, 127)
        self.assertIn("No such file", r.stderr)

    def test_script_arguments(self):
        script = os.path.join(self.tmp, "args.sh")
        with open(script, "w") as f:
            f.write('echo "0=$0"; echo "n=$#"; echo "1=$1"; echo "2=$2"; echo "all=$*"\n')
        r = run_csh([script, "one", "two three"])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.splitlines(), [
            "0=" + script, "n=2", "1=one", "2=two three", "all=one two three"])

    def test_c_command_name_and_args(self):
        r = run_csh(["-c", 'echo "$0:$#:$1:$2"', "myname", "a", "b"])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "myname:2:a:b")

    def test_stdin_dash_s(self):
        r = run_csh(["-s", "x", "y"], stdin="echo $1-$2\n")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "x-y")

    def test_plain_stdin(self):
        r = run_csh([], stdin="echo from-stdin\n")
        self.assertEqual(r.stdout.strip(), "from-stdin")

    def test_shebang_execution(self):
        script = os.path.join(self.tmp, "hello.sh")
        with open(script, "w") as f:
            f.write("#!/usr/bin/env csh\necho \"shebang:$1\"\n")
        os.chmod(script, 0o755)
        bindir = os.path.dirname(CSH)
        env = clean_env(self.tmp, {"PATH": bindir + ":" + BASEPATH})
        r = subprocess.run([script, "works"], capture_output=True, text=True, env=env, timeout=20)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "shebang:works")

    def test_flags_e_u_x(self):
        r = run_csh(["-e", "-c", "false; echo no"])
        self.assertEqual(r.returncode, 1)
        self.assertEqual(r.stdout, "")
        r = run_csh(["-c", "set -x; echo traced"])
        self.assertIn("+ echo traced", r.stderr)
        self.assertEqual(r.stdout.strip(), "traced")
        r = run_csh(["-n", "-c", "echo not-run"])
        self.assertEqual(r.stdout, "")


# --------------------------------------------------------------------------
class TestQuotingAndExpansion(TempDirTest):
    def test_single_quotes(self):
        r = sh("echo 'a $HOME b `x` \"q\" \\\\ c'")
        self.assertEqual(r.stdout.strip(), 'a $HOME b `x` "q" \\\\ c')

    def test_double_quotes(self):
        r = sh('x=VAL; echo "a $x b \\"q\\" \\\\ \\$x"')
        self.assertEqual(r.stdout.strip(), 'a VAL b "q" \\ $x')

    def test_backslash_escapes(self):
        r = sh('echo a\\ b \\$x \\*')
        self.assertEqual(r.stdout.strip(), "a b $x *")

    def test_empty_quotes_are_fields(self):
        r = sh('set -- "" \'\' x; echo $#')
        self.assertEqual(r.stdout.strip(), "3")

    def test_unquoted_empty_var_disappears(self):
        r = sh('unset e; set -- $e; echo "count=$#"')
        self.assertEqual(r.stdout.strip(), "count=0")
        r = sh('unset e; set -- "$e"; echo "count=$# empty=[$1]"')
        self.assertEqual(r.stdout.strip(), "count=1 empty=[]")

    def test_parameter_operators(self):
        r = sh('u=; x=hello; printf "<%s>" "${u:-d}" "${x:-d}" "${u-d}" "${u:+a}" "${x:+a}" "${u+a}"; echo')
        self.assertEqual(r.stdout.strip(), "<d><hello><><><a><a>")
        r = sh('echo "${missing:=assigned}" "$missing"')
        self.assertEqual(r.stdout.strip(), "assigned assigned")

    def test_parameter_error_operator(self):
        r = sh('echo "${missing:?is not set}"')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("missing", r.stderr)
        r = sh('u=; echo "${u:?empty value}"')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("empty value", r.stderr)

    def test_length_and_trim(self):
        r = sh('v=hello; echo ${#v}; p=a/b/file.tar.gz; echo "${p#*/}" "${p##*/}" "${p%.*}" "${p%%.*}"')
        self.assertEqual(r.stdout.splitlines(), ["5", "b/file.tar.gz file.tar.gz a/b/file.tar a/b/file"])
        r = sh('x=abcabc; echo "${x#abc}" "${x##*b}" "${x%abc}" "${x%%b*}"')
        self.assertEqual(r.stdout.strip(), "abc c abc a")

    def test_arithmetic(self):
        r = sh('echo $((1+2*3)) $(((1+2)*3)) $((10/3)) $((10%3)) $((2<<3)) $((16>>2)) $((5&3)) $((5|2)) $((5^1))')
        self.assertEqual(r.stdout.strip(), "7 9 3 1 16 4 1 7 4")
        r = sh('a=5; echo $((a++)) $a $((++a)) $a $((a+=3)) $a $((a-=1)) $a $((a*=2)) $a')
        self.assertEqual(r.stdout.strip(), "5 6 7 7 10 10 9 9 18 18")
        r = sh('x=3; echo $(( x > 2 ? 10 : 20 )) $(( x == 3 )) $(( x != 3 )) $(( !0 )) $(( ~0 ))')
        self.assertEqual(r.stdout.strip(), "10 1 0 1 -1")
        r = sh('echo $((0x10)) $((010))')
        self.assertEqual(r.stdout.strip(), "16 8")

    def test_arithmetic_errors(self):
        r = sh('echo $((1/0))')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("division by zero", r.stderr)

    def test_command_substitution(self):
        r = sh('echo "[$(echo hi)]" "[$(printf \'a\\nb\\n\')]" "$(echo $(echo deep))"')
        self.assertEqual(r.stdout.strip(), "[hi] [a\nb] deep")
        r = sh('echo `echo backtick`')
        self.assertEqual(r.stdout.strip(), "backtick")

    def test_command_substitution_exit_status_independent(self):
        r = sh('x=$(exit 7); echo "x=[$x] status=$?"')
        self.assertEqual(r.stdout.strip(), "x=[] status=0")

    def test_tilde(self):
        r = sh('echo ~/sub', home=self.tmp)
        self.assertEqual(r.stdout.strip(), os.path.join(self.tmp, "sub"))
        r = sh('v=~/x; echo "$v"', home=self.tmp)
        self.assertEqual(r.stdout.strip(), os.path.join(self.tmp, "x"))

    def test_ifs_splitting(self):
        r = sh('IFS=:; v="a:b::c"; printf "<%s>" $v; echo')
        self.assertEqual(r.stdout.strip(), "<a><b><><c>")
        r = sh('v="  a   b  "; printf "<%s>" $v; echo')
        self.assertEqual(r.stdout.strip(), "<a><b>")
        r = sh('IFS=; v="a b"; printf "<%s>" $v; echo')
        self.assertEqual(r.stdout.strip(), "<a b>")

    def test_positional_specials(self):
        r = run_csh(["-c", 'echo "$# $1 $2"', "n", "one", "two"])
        self.assertEqual(r.stdout.strip(), "2 one two")
        r = sh('set -- "a b" c; for x in "$@"; do echo "[$x]"; done; echo "$*"')
        self.assertEqual(r.stdout.splitlines(), ["[a b]", "[c]", "a b c"])
        r = sh('set -- "a b" c; IFS=:; echo "$*"')
        self.assertEqual(r.stdout.strip(), "a b:c")
        r = sh('echo "$$" | grep -Eq "^[0-9]+$" && echo pid-ok')
        self.assertEqual(r.stdout.strip(), "pid-ok")

    def test_status_parameter(self):
        r = sh('false; echo $?; true; echo $?; (exit 42); echo $?')
        self.assertEqual(r.stdout.strip(), "1\n0\n42")

    def test_flags_parameter(self):
        r = sh('case "$-" in *x*) echo has-x;; *) echo no-x;; esac; set -x; case "$-" in *x*) echo has-x;; *) echo no-x;; esac')
        self.assertEqual(r.stdout.strip(), "no-x\nhas-x")


# --------------------------------------------------------------------------
class TestGlobbing(TempDirTest):
    def setUp(self):
        super().setUp()
        for name in ["a1.txt", "a2.txt", "b1.txt", ".hidden", "c.dat"]:
            with open(os.path.join(self.tmp, name), "w") as f:
                f.write(name)
        os.mkdir(os.path.join(self.tmp, "sub"))

    def test_star(self):
        r = sh("echo *.txt", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "a1.txt a2.txt b1.txt")

    def test_question_mark(self):
        r = sh("echo a?.txt", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "a1.txt a2.txt")

    def test_bracket_class(self):
        r = sh("echo [ab]1.txt", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "a1.txt b1.txt")
        r = sh("echo [!a]*", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "b1.txt c.dat sub")

    def test_no_match_stays_literal(self):
        r = sh("echo zzz*", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "zzz*")

    def test_dot_files_need_explicit_dot(self):
        r = sh("echo *", cwd=self.tmp)
        self.assertNotIn(".hidden", r.stdout)
        r = sh("echo .h*", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), ".hidden")

    def test_quoted_glob_is_literal(self):
        r = sh("echo '*' \"*.txt\"", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "* *.txt")

    def test_glob_in_variable(self):
        r = sh('p="*.txt"; echo $p', cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "a1.txt a2.txt b1.txt")
        r = sh('p="*.txt"; echo "$p"', cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "*.txt")

    def test_noglob_option(self):
        r = sh("set -f; echo *.txt", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "*.txt")

    def test_subdirectory_glob(self):
        open(os.path.join(self.tmp, "sub", "x.log"), "w").close()
        r = sh("echo sub/*.log", cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "sub/x.log")


# --------------------------------------------------------------------------
class TestPipelinesAndRedirects(TempDirTest):
    def test_pipeline(self):
        r = sh("printf 'b\\na\\nc\\n' | sort | head -2")
        self.assertEqual(r.stdout.strip(), "a\nb")
        r = sh("echo hello | tr a-z A-Z")
        self.assertEqual(r.stdout.strip(), "HELLO")

    def test_pipeline_status_is_last(self):
        r = sh("false | true; echo $?")
        self.assertEqual(r.stdout.strip(), "0")
        r = sh("true | false; echo $?")
        self.assertEqual(r.stdout.strip(), "1")
        r = sh("! true | false; echo $?")
        self.assertEqual(r.stdout.strip(), "0")

    def test_pipeline_runs_in_subshell(self):
        r = sh("x=1; echo hi | { read x; echo \"in=$x\"; }; echo \"out=$x\"")
        self.assertEqual(r.stdout.strip(), "in=hi\nout=1")

    def test_output_redirection_and_append(self):
        out = os.path.join(self.tmp, "out.txt")
        r = sh(f'echo first > "{out}"; echo second >> "{out}"; cat "{out}"')
        self.assertEqual(r.stdout, "first\nsecond\n")

    def test_input_redirection(self):
        inp = os.path.join(self.tmp, "in.txt")
        with open(inp, "w") as f:
            f.write("line1\nline2\n")
        r = sh(f'cat < "{inp}"')
        self.assertEqual(r.stdout, "line1\nline2\n")
        r = sh(f'wc -l < "{inp}"')
        self.assertEqual(r.stdout.strip(), "2")

    def test_stderr_redirection(self):
        r = sh('ls /definitely/not/here 2>/dev/null; echo "rc=$?"')
        self.assertRegex(r.stdout.strip(), r"^rc=[1-9][0-9]*$")
        self.assertNotEqual(r.stdout.strip(), "rc=0")
        self.assertEqual(r.stderr, "")

    def test_stderr_to_stdout(self):
        errfile = os.path.join(self.tmp, "err.txt")
        r = sh(f'ls /definitely/not/here 2>"{errfile}"; wc -c < "{errfile}"')
        self.assertNotEqual(r.stdout.strip(), "0")
        self.assertEqual(r.stderr, "")

    def test_merge_stderr_into_stdout(self):
        out = os.path.join(self.tmp, "both.txt")
        r = sh(f'{{ echo out; echo err >&2; }} > "{out}" 2>&1; cat "{out}"')
        self.assertEqual(r.stdout.splitlines(), ["out", "err"])

    def test_both_redirect(self):
        out = os.path.join(self.tmp, "both2.txt")
        r = sh(f'{{ echo o; echo e >&2; }} &> "{out}"; cat "{out}"')
        self.assertEqual(r.stdout.splitlines(), ["o", "e"])

    def test_redirect_builtin_and_compound(self):
        out = os.path.join(self.tmp, "pwd.txt")
        r = sh(f'pwd > "{out}"; cat "{out}"', cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), self.tmp)
        out2 = os.path.join(self.tmp, "loop.txt")
        r = sh(f'for i in 1 2 3; do echo $i; done > "{out2}"; cat "{out2}"')
        self.assertEqual(r.stdout.strip(), "1\n2\n3")

    def test_heredoc(self):
        r = sh("cat <<EOF\nhello\nworld\nEOF")
        self.assertEqual(r.stdout, "hello\nworld\n")
        r = sh("x=42; cat <<EOF\nvalue=$x sum=$((1+2))\nEOF")
        self.assertEqual(r.stdout, "value=42 sum=3\n")

    def test_heredoc_quoted_delimiter(self):
        r = sh("cat <<'EOF'\n$x $((1+2)) `echo hi`\nEOF")
        self.assertEqual(r.stdout, "$x $((1+2)) `echo hi`\n")

    def test_heredoc_strip_tabs(self):
        r = sh("cat <<-EOF\n\tindented\n\t\tmore\n\tEOF")
        self.assertEqual(r.stdout, "indented\nmore\n")

    def test_heredoc_multiple_in_pipeline(self):
        r = sh("cat <<A | tr a-z A-Z\none\nA\ncat <<B\ntwo\nB")
        self.assertEqual(r.stdout, "ONE\ntwo\n")

    def test_input_redirect_missing_file(self):
        r = sh("cat < /no/such/file/xyz")
        self.assertEqual(r.returncode, 1)
        self.assertIn("No such file", r.stderr)

    def test_noclobber(self):
        out = os.path.join(self.tmp, "nc.txt")
        r = sh(f'set -C; echo a > "{out}"; echo b > "{out}"; echo "rc=$?"; cat "{out}"')
        self.assertIn("rc=1", r.stdout)
        self.assertIn("a", r.stdout)
        self.assertNotIn("b", r.stdout)
        r = sh(f'set -C; echo c >| "{out}"; cat "{out}"')
        self.assertEqual(r.stdout.strip(), "c")

    def test_readwrite_redirect(self):
        f = os.path.join(self.tmp, "rw.txt")
        r = sh(f'exec 3<> "{f}"; echo hi >&3; exec 3>&-; cat "{f}"')
        self.assertEqual(r.stdout.strip(), "hi")


# --------------------------------------------------------------------------
class TestVariables(TempDirTest):
    def test_assignment_and_expansion(self):
        r = sh('x=1; y=$x$x; echo "$x $y"')
        self.assertEqual(r.stdout.strip(), "1 11")

    def test_append_assignment(self):
        r = sh('x=a; x+=b; echo "$x"')
        self.assertEqual(r.stdout.strip(), "ab")

    def test_prefix_assignment_does_not_persist(self):
        r = sh('FOO=bar sh -c \'echo "child=$FOO"\'; echo "parent=${FOO:-unset}"')
        self.assertEqual(r.stdout.strip(), "child=bar\nparent=unset")

    def test_prefix_assignment_with_builtin_does_not_persist(self):
        r = sh('FOO=tmp echo "$FOO"; echo "after=${FOO:-unset}"')
        self.assertEqual(r.stdout.strip(), "after=unset")
        r = sh('FOO=tmp sh -c \'echo "$FOO"\'; echo "after=${FOO:-unset}"')
        self.assertEqual(r.stdout.strip(), "tmp\nafter=unset")

    def test_export_visible_to_children(self):
        r = sh('export CVAR=hello; sh -c \'echo "$CVAR"\'')
        self.assertEqual(r.stdout.strip(), "hello")

    def test_export_existing_variable(self):
        r = sh('NVAR=first; export NVAR; sh -c \'echo "$NVAR"\'')
        self.assertEqual(r.stdout.strip(), "first")

    def test_unset(self):
        r = sh('x=1; unset x; echo "${x:-gone}"')
        self.assertEqual(r.stdout.strip(), "gone")
        r = sh('export EV=1; unset EV; sh -c \'echo "${EV:-gone}"\'')
        self.assertEqual(r.stdout.strip(), "gone")

    def test_readonly(self):
        r = sh('readonly RO=1; RO=2; echo "$RO"')
        self.assertEqual(r.stdout.strip(), "1")
        self.assertIn("readonly", r.stderr)

    def test_local_scope(self):
        r = sh('f() { local v=inner; echo "f=$v"; }; v=outer; f; echo "o=$v"')
        self.assertEqual(r.stdout.strip(), "f=inner\no=outer")

    def test_local_restores_unset(self):
        r = sh('f() { local fresh=1; :; }; f; echo "[${fresh:-unset}]"')
        self.assertEqual(r.stdout.strip(), "[unset]")

    def test_temporarily_restore_function_locals(self):
        r = sh('g() { local x=1; h; echo "g=$x"; }; h() { x=2; }; x=0; g; echo "top=$x"')
        self.assertEqual(r.stdout.strip(), "g=2\ntop=0")

    def test_env_inherited_by_shell(self):
        r = run_csh(["-c", 'echo "$MY_INHERITED"'], env_extra={"MY_INHERITED": "from-env"})
        self.assertEqual(r.stdout.strip(), "from-env")


# --------------------------------------------------------------------------
class TestBuiltins(TempDirTest):
    def test_echo_options(self):
        r = sh('echo -n "no newline"; echo " done"')
        self.assertEqual(r.stdout, "no newline done\n")
        r = sh("echo -e 'a\\tb\\nc'")
        self.assertEqual(r.stdout, "a\tb\nc\n")
        r = sh("echo 'a\\tb'")
        self.assertEqual(r.stdout, "a\\tb\n")

    def test_printf(self):
        r = sh('printf "%s|%d|%05d|%x|%X|%o|%c|%%\\n" str 42 7 255 255 8 ok')
        self.assertEqual(r.stdout, "str|42|00007|ff|FF|10|o|%\n")
        r = sh('printf "%-5s|%5s|%.3s\\n" a b hello')
        self.assertEqual(r.stdout, "a    |    b|hel\n")
        r = sh('printf "%s " one two three; echo')
        self.assertEqual(r.stdout, "one two three \n")
        r = sh('printf "%b\\n" "a\\tb"')
        self.assertEqual(r.stdout, "a\tb\n")
        r = sh('printf "%d\\n" ""')
        self.assertEqual(r.stdout, "0\n")

    def test_cd_pwd_oldpwd(self):
        sub = os.path.join(self.tmp, "sub")
        os.mkdir(sub)
        r = sh(f'cd "{sub}"; pwd; echo "old=$OLDPWD"; cd -; pwd', cwd=self.tmp)
        lines = r.stdout.splitlines()
        self.assertEqual(lines[0], sub)
        self.assertEqual(lines[1], "old=" + self.tmp)
        self.assertEqual(lines[2], self.tmp)
        self.assertEqual(lines[3], self.tmp)

    def test_cd_errors(self):
        r = sh("cd /no/such/dir")
        self.assertEqual(r.returncode, 1)
        self.assertIn("No such file", r.stderr)
        r = run_csh(["-c", "unset HOME; cd"], home="")
        self.assertEqual(r.returncode, 1)

    def test_read(self):
        r = run_csh(["-c", 'read a b; echo "a=$a b=$b"'], stdin="one two three\n")
        self.assertEqual(r.stdout.strip(), "a=one b=two three")
        r = run_csh(["-c", 'IFS=: read x y; echo "$x|$y"'], stdin="left:right:extra\n")
        self.assertEqual(r.stdout.strip(), "left|right:extra")
        r = run_csh(["-c", 'read -r line; echo "$line"'], stdin="a\\tb\n")
        self.assertEqual(r.stdout.strip(), "a\\tb")
        r = run_csh(["-c", "read v"], stdin="")
        self.assertEqual(r.returncode, 1)

    def test_test_builtin(self):
        r = sh('[ 1 -eq 1 ] && echo eq; [ 1 -ne 2 ] && echo ne; [ 2 -gt 1 ] && echo gt; [ 1 -lt 2 ] && echo lt; [ 1 -le 1 ] && echo le; [ 2 -ge 2 ] && echo ge')
        self.assertEqual(r.stdout.strip(), "eq\nne\ngt\nlt\nle\nge")
        r = sh('[ abc = abc ] && echo str-eq; [ abc != def ] && echo str-ne; [ -n abc ] && echo n; [ -z "" ] && echo z')
        self.assertEqual(r.stdout.strip(), "str-eq\nstr-ne\nn\nz")
        f = os.path.join(self.tmp, "f.txt")
        open(f, "w").write("data")
        os.mkdir(os.path.join(self.tmp, "d"))
        r = sh(f'[ -f "{f}" ] && echo file; [ -d "{self.tmp}/d" ] && echo dir; [ -s "{f}" ] && echo size; [ -r "{f}" ] && echo read; [ -e "{f}" ] && echo exists; [ ! -e "/no/xyz" ] && echo not-exists')
        self.assertEqual(r.stdout.strip(), "file\ndir\nsize\nread\nexists\nnot-exists")
        r = sh('[ 1 -eq 2 ]; echo $?; [ -n "" ]; echo $?; test a = a; echo $?')
        self.assertEqual(r.stdout.strip(), "1\n1\n0")
        r = sh('[ 1 -eq 1 -a 2 -eq 2 ] && echo and; [ 1 -eq 2 -o 2 -eq 2 ] && echo or; [ \\( 1 -eq 1 \\) ] && echo paren')
        self.assertEqual(r.stdout.strip(), "and\nor\nparen")

    def test_test_missing_bracket(self):
        r = sh("[ foo")
        self.assertEqual(r.returncode, 2)
        self.assertIn("missing", r.stderr)

    def test_exit(self):
        r = sh("exit 5")
        self.assertEqual(r.returncode, 5)
        r = sh("exit")
        self.assertEqual(r.returncode, 0)
        r = sh("false; exit")
        self.assertEqual(r.returncode, 1)
        r = sh("exit 300")
        self.assertEqual(r.returncode, 44)

    def test_shift_and_set(self):
        r = run_csh(["-c", 'echo "$#"; shift; echo "$#:$1"; shift 10; echo "rc=$?"', "n", "a", "b", "c"])
        self.assertEqual(r.stdout.strip(), "3\n2:b\nrc=1")

    def test_set_options(self):
        r = sh("set -o | grep errexit; set -e; set -o | grep errexit")
        self.assertEqual(r.stdout.strip(), "errexit off\nerrexit on")

    def test_eval(self):
        r = sh("eval 'x=41; echo $((x+1))'")
        self.assertEqual(r.stdout.strip(), "42")
        r = sh('eval echo a b c')
        self.assertEqual(r.stdout.strip(), "a b c")

    def test_source(self):
        lib = os.path.join(self.tmp, "lib.sh")
        with open(lib, "w") as f:
            f.write("libvar=from-source\necho sourced\n")
        r = sh(f'. "{lib}"; echo "$libvar"')
        self.assertEqual(r.stdout.strip(), "sourced\nfrom-source")
        r = sh(f'source "{lib}"')
        self.assertEqual(r.stdout.strip(), "sourced")
        r = sh('. /no/such/file')
        self.assertEqual(r.returncode, 1)

    def test_source_arguments_and_return(self):
        lib = os.path.join(self.tmp, "lib2.sh")
        with open(lib, "w") as f:
            f.write('echo "args:$#:$1"\nreturn 7\necho unreachable\n')
        r = sh(f'. "{lib}" one two; echo "st=$?"')
        self.assertEqual(r.stdout.strip(), "args:2:one\nst=7")

    def test_exec(self):
        r = sh("exec echo replaced")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "replaced")
        r = sh('exec sh -c "exit 3"')
        self.assertEqual(r.returncode, 3)

    def test_type_and_command(self):
        r = sh("type echo; type cd")
        self.assertIn("shell builtin", r.stdout)
        r = sh("f() { :; }; type f | grep -q function && echo func-ok")
        self.assertEqual(r.stdout.strip(), "func-ok")
        r = sh("command -v cat")
        self.assertTrue(r.stdout.strip().startswith("/"))
        r = sh("command -v nosuchcmd_xyz; echo rc=$?")
        self.assertEqual(r.stdout.strip(), "rc=1")
        r = sh("type nosuchcmd_xyz 2>/dev/null; echo rc=$?")
        self.assertEqual(r.stdout.strip(), "rc=1")

    def test_alias(self):
        r = sh("alias hi='echo hello'\nhi world\nunalias hi\ntype hi >/dev/null 2>&1; echo rc=$?")
        self.assertEqual(r.stdout.strip(), "hello world\nrc=1")
        r = sh("alias e='echo '\nalias w=world\ne w")
        self.assertEqual(r.stdout.strip(), "world")
        r = sh("alias ll='echo x'\nalias")
        self.assertEqual(r.stdout.strip(), "ll='echo x'")

    def test_umask(self):
        r = sh("umask 022; umask")
        self.assertEqual(r.stdout.strip(), "0022")

    def test_true_false_colon(self):
        r = sh("true; echo $?; false; echo $?; :; echo $?")
        self.assertEqual(r.stdout.strip(), "0\n1\n0")

    def test_times(self):
        r = sh("times")
        self.assertEqual(r.returncode, 0)
        self.assertGreaterEqual(len(r.stdout.strip().splitlines()), 2)

    def test_break_continue_outside_loop(self):
        r = sh("break")
        self.assertEqual(r.returncode, 1)
        self.assertIn("break", r.stderr)
        r = sh("continue")
        self.assertEqual(r.returncode, 1)

    def test_return_outside_function(self):
        r = sh("return 0")
        self.assertEqual(r.returncode, 1)
        self.assertIn("return", r.stderr)


# --------------------------------------------------------------------------
class TestControlFlow(TempDirTest):
    def test_if_elif_else(self):
        r = sh('if false; then echo a; elif true; then echo b; else echo c; fi')
        self.assertEqual(r.stdout.strip(), "b")
        r = sh('if false; then echo a; fi; echo "rc=$?"')
        self.assertEqual(r.stdout.strip(), "rc=0")

    def test_for(self):
        r = sh('for x in a b "c d"; do echo "[$x]"; done')
        self.assertEqual(r.stdout.splitlines(), ["[a]", "[b]", "[c d]"])
        r = run_csh(["-c", 'for x; do echo "$x"; done', "n", "1", "2"])
        self.assertEqual(r.stdout.splitlines(), ["1", "2"])
        r = sh('for x in; do echo never; done; echo done')
        self.assertEqual(r.stdout.strip(), "done")
        r = sh('for x in *.nomatch; do echo "lit:$x"; done', cwd=self.tmp)
        self.assertEqual(r.stdout.strip(), "lit:*.nomatch")

    def test_while_and_until(self):
        r = sh('i=0; while [ $i -lt 3 ]; do echo "w$i"; i=$((i+1)); done')
        self.assertEqual(r.stdout.splitlines(), ["w0", "w1", "w2"])
        r = sh('i=0; until [ $i -ge 2 ]; do echo "u$i"; i=$((i+1)); done')
        self.assertEqual(r.stdout.splitlines(), ["u0", "u1"])

    def test_break_continue(self):
        r = sh('for i in 1 2 3 4; do [ $i -eq 2 ] && continue; [ $i -eq 4 ] && break; echo $i; done')
        self.assertEqual(r.stdout.splitlines(), ["1", "3"])
        r = sh('i=0; while true; do i=$((i+1)); [ $i -ge 2 ] && break; done; echo $i')
        self.assertEqual(r.stdout.strip(), "2")

    def test_case(self):
        r = sh('for x in apple banana cherry; do case $x in a*) echo A;; b*|c*) echo BC;; *) echo X;; esac; done')
        self.assertEqual(r.stdout.splitlines(), ["A", "BC", "BC"])
        r = sh('case "a*b" in "a*b") echo quoted-ok;; esac')
        self.assertEqual(r.stdout.strip(), "quoted-ok")
        r = sh('case abc in (a*) echo paren-ok;; esac')
        self.assertEqual(r.stdout.strip(), "paren-ok")
        r = sh('case foo in bar) echo no;; esac; echo "st=$?"')
        self.assertEqual(r.stdout.strip(), "st=0")
        r = sh('v="hello world"; case $v in "hello world") echo var-case;; esac')
        self.assertEqual(r.stdout.strip(), "var-case")

    def test_and_or_lists(self):
        r = sh('true && echo 1; false && echo 2; false || echo 3; true || echo 4')
        self.assertEqual(r.stdout.splitlines(), ["1", "3"])
        r = sh('false && echo a || echo b')
        self.assertEqual(r.stdout.strip(), "b")
        r = sh('true || false && echo c')
        self.assertEqual(r.stdout.strip(), "c")

    def test_negation(self):
        r = sh("! false; echo $?; ! true; echo $?")
        self.assertEqual(r.stdout.strip(), "0\n1")

    def test_subshell_isolation(self):
        r = sh('x=outer; (x=inner; echo "in=$x"); echo "out=$x"')
        self.assertEqual(r.stdout.strip(), "in=inner\nout=outer")
        r = sh("(exit 9); echo $?")
        self.assertEqual(r.stdout.strip(), "9")

    def test_brace_group(self):
        r = sh('{ echo a; echo b; } | tr a-z A-Z')
        self.assertEqual(r.stdout.strip(), "A\nB")
        r = sh('{ false; }; echo $?')
        self.assertEqual(r.stdout.strip(), "1")

    def test_functions(self):
        r = sh('greet() { echo "hi $1"; }; greet world; type greet >/dev/null && echo defined')
        self.assertEqual(r.stdout.strip(), "hi world\ndefined")
        r = sh('f() { return 5; }; f; echo $?')
        self.assertEqual(r.stdout.strip(), "5")
        r = sh('f() { echo "$#"; }; f a b c')
        self.assertEqual(r.stdout.strip(), "3")

    def test_function_positional_restore(self):
        r = run_csh(["-c", 'f() { echo "in:$1"; }; f x; echo "out:$1"', "n", "orig"])
        self.assertEqual(r.stdout.strip(), "in:x\nout:orig")

    def test_function_recursion(self):
        r = sh('fact() { if [ $1 -le 1 ]; then echo 1; else echo $(( $1 * $(fact $(( $1 - 1 )) ) )); fi; }; fact 6')
        self.assertEqual(r.stdout.strip(), "720")

    def test_function_value_return(self):
        r = sh('f() { echo from-function; }; x=$(f); echo "[$x]"')
        self.assertEqual(r.stdout.strip(), "[from-function]")

    def test_multi_line_compound(self):
        script = '''
if true
then
  for i in 1 2
  do
    echo "n$i"
  done
fi
'''
        r = run_csh([], stdin=script)
        self.assertEqual(r.stdout.strip(), "n1\nn2")

    def test_crlf_line_continuation(self):
        r = run_csh(["-c", "echo hello \\\nworld"])
        self.assertEqual(r.stdout.strip(), "hello world")


# --------------------------------------------------------------------------
class TestErrorsAndExitCodes(TempDirTest):
    def test_command_not_found(self):
        r = sh("definitely_not_a_command_xyz")
        self.assertEqual(r.returncode, 127)
        self.assertIn("command not found", r.stderr)

    def test_permission_denied(self):
        f = os.path.join(self.tmp, "noexec.sh")
        open(f, "w").write("#!/bin/sh\necho hi\n")
        os.chmod(f, 0o644)
        r = sh(f'"{f}"')
        self.assertEqual(r.returncode, 126)
        self.assertIn("Permission denied", r.stderr)

    def test_directory_as_command(self):
        r = sh(f'"{self.tmp}"')
        self.assertEqual(r.returncode, 126)
        self.assertIn("directory", r.stderr)

    def test_syntax_errors(self):
        for code in ["if true; then", "echo 'unterminated", "for x in 1 2; do echo $x", ";", "| echo x"]:
            r = sh(code)
            self.assertEqual(r.returncode, 2, f"code={code!r} stderr={r.stderr!r}")
            self.assertTrue(r.stderr.strip(), f"no stderr for {code!r}")

    def test_errexit(self):
        r = sh("set -e; false; echo not-reached")
        self.assertEqual(r.returncode, 1)
        self.assertEqual(r.stdout, "")
        r = sh("set -e; if false; then :; fi; echo reached")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "reached")
        r = sh("set -e; false || echo handled")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "handled")
        r = sh("set -e; ! true; echo after")
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "after")

    def test_nounset(self):
        r = sh("set -u; echo $unset_xyz; echo after")
        self.assertEqual(r.returncode, 1)
        self.assertIn("unbound variable", r.stderr)
        self.assertNotIn("after", r.stdout)
        r = sh('set -u; echo "${unset_xyz:-ok}"')
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "ok")

    def test_bad_substitution(self):
        r = sh("echo ${x:1}")
        self.assertEqual(r.returncode, 1)
        self.assertIn("bad substitution", r.stderr)

    def test_pipeline_exit_status_propagation(self):
        r = sh("sh -c 'exit 3' | cat; echo ${PIPESTATUS:-$?}")
        self.assertEqual(r.stdout.strip(), "0")

    def test_negative_number_exit(self):
        r = sh("exit -1")
        self.assertEqual(r.returncode, 255)

    def test_noexec_option(self):
        r = run_csh(["-n", "-c", "echo hi; x=1"])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, "")


# --------------------------------------------------------------------------
class TestPOSIXFixtures(TempDirTest):
    def _run_fixture(self, name, args):
        fixture = os.path.join(FIXTURES, name)
        expected_path = os.path.join(FIXTURES, name[:-3] + ".expected")
        with open(expected_path) as f:
            expected = f.read()
        r = run_csh([fixture] + args, cwd=self.tmp, home=self.tmp)
        self.assertEqual(r.stdout, expected, f"{name} differs from expected\nstderr: {r.stderr}")
        self.assertEqual(r.returncode, 0, f"{name} exit code\nstderr: {r.stderr}")

    def test_fixture_quoting(self):
        self._run_fixture("quoting.sh", [])

    def test_fixture_expansions(self):
        self._run_fixture("expansions.sh", [])

    def test_fixture_control(self):
        self._run_fixture("control.sh", ["a", "b"])

    def test_fixture_builtins(self):
        d = os.path.join(self.tmp, "work")
        os.mkdir(d)
        self._run_fixture("builtins.sh", [d])

    def test_fixture_exitcodes(self):
        self._run_fixture("exitcodes.sh", [])

    def test_fixture_io(self):
        d = os.path.join(self.tmp, "io")
        os.mkdir(d)
        self._run_fixture("io.sh", [d])

    def test_fixtures_match_bin_sh(self):
        """Run every fixture through /bin/sh and csh and compare outputs."""
        for name, args in [("quoting.sh", []), ("expansions.sh", []), ("control.sh", ["a", "b"]),
                           ("exitcodes.sh", [])]:
            fixture = os.path.join(FIXTURES, name)
            r1 = run_csh([fixture] + args, cwd=self.tmp, home=self.tmp)
            r2 = subprocess.run(["/bin/sh", fixture] + args, capture_output=True, text=True,
                                cwd=self.tmp, timeout=20)
            self.assertEqual(r1.stdout, r2.stdout, f"{name}: csh vs /bin/sh")
            self.assertEqual(r1.returncode, r2.returncode, f"{name}: exit code")


# --------------------------------------------------------------------------
ANSI_RE = re.compile(rb"\x1b\[[0-9;?]*[A-Za-z]")


def strip_ansi(data):
    data = ANSI_RE.sub(b"", data)
    return data.replace(b"\r", b"")


class Interactive:
    """A csh instance connected to a pseudo-terminal."""

    def __init__(self, csh_bin, cwd, env_extra=None):
        env = clean_env(cwd)
        env.update({"PS1": "csh$ ", "PS2": "csh> ", "TERM": "xterm"})
        if env_extra:
            env.update(env_extra)
        pid, fd = pty.fork()
        if pid == 0:
            os.chdir(cwd)
            os.execve(csh_bin, [csh_bin, "-i"], env)
        self.pid = pid
        self.fd = fd
        self.raw = b""

    def read(self, timeout=0.3):
        out = b""
        end = time.time() + timeout
        while time.time() < end:
            r, _, _ = select.select([self.fd], [], [], 0.05)
            if r:
                try:
                    d = os.read(self.fd, 65536)
                except OSError:
                    break
                if not d:
                    break
                out += d
                self.raw += d
                end = time.time() + 0.05
        return out

    def text(self):
        return strip_ansi(self.raw).decode("utf-8", "replace")

    def wait_for(self, needle, timeout=6.0):
        end = time.time() + timeout
        while time.time() < end:
            if needle in self.text():
                return True
            self.read(0.1)
        raise AssertionError(f"timed out waiting for {needle!r}; output so far:\n{self.text()[-1500:]}")

    def send(self, data):
        if isinstance(data, str):
            data = data.encode()
        os.write(self.fd, data)

    def sendline(self, line):
        self.send(line + "\r")

    def wait_prompt(self, timeout=6.0, prompt="csh$ "):
        """Wait until the prompt is the trailing text on the terminal."""
        end = time.time() + timeout
        idle_since = None
        while time.time() < end:
            self.read(0.05)
            if self.text().endswith(prompt):
                if idle_since is None:
                    idle_since = time.time()
                elif time.time() - idle_since > 0.05:
                    return True
            else:
                idle_since = None
        raise AssertionError(f"prompt not seen; output:\n{self.text()[-1500:]}")

    def run(self, line, timeout=6.0):
        self.sendline(line)
        self.wait_prompt(timeout=timeout)

    def close(self):
        try:
            self.send("exit\r")
        except OSError:
            pass
        status = None
        end = time.time() + 2.0
        while time.time() < end:
            self.read(0.05)
            pid, st = os.waitpid(self.pid, os.WNOHANG)
            if pid == self.pid:
                status = st
                break
        if status is None:
            try:
                os.kill(self.pid, signal.SIGKILL)
            except OSError:
                pass
            end = time.time() + 1.0
            while time.time() < end:
                self.read(0.05)
                pid, st = os.waitpid(self.pid, os.WNOHANG)
                if pid == self.pid:
                    status = st
                    break
            if status is None:
                try:
                    os.waitpid(self.pid, 0)
                except OSError:
                    pass
        try:
            os.close(self.fd)
        except OSError:
            pass


class TestInteractive(TempDirTest):
    def spawn(self, **kw):
        s = Interactive(CSH, self.tmp, kw.get("env_extra"))
        self.addCleanup(s.close)
        s.wait_prompt()
        return s

    def test_prompt_and_command(self):
        s = self.spawn()
        s.run("echo interactive-ok")
        self.assertIn("interactive-ok", s.text())

    def test_exit_status_from_interactive(self):
        s = self.spawn()
        s.run("false")
        s.run('echo "st=$?"')
        self.assertIn("st=1", s.text())

    def test_backspace_editing(self):
        s = self.spawn()
        s.send("echo hix\x7f\r")
        s.wait_prompt()
        self.assertIn("hi\n", s.text())

    def test_cursor_left_insert(self):
        s = self.spawn()
        s.send("echo ac\x1b[D\x1b[Db\r")  # move left twice -> before 'a'? adjust below
        s.wait_prompt()
        # "ac" with cursor moved left twice inserts b at start -> "bac"
        self.assertIn("bac", s.text())

    def test_ctrl_a_and_ctrl_e(self):
        s = self.spawn()
        s.send("\x01echo ctrl-ok\x05\r")
        s.wait_prompt()
        self.assertIn("ctrl-ok", s.text())

    def test_ctrl_u_clears_line(self):
        s = self.spawn()
        s.send("garbage text\x15echo clean-ok\r")
        s.wait_prompt()
        t = s.text()
        self.assertIn("clean-ok", t)
        self.assertNotIn("garbage: command not found", t)

    def test_ctrl_k_kills_to_end(self):
        s = self.spawn()
        # type "echo keepREMOVE", move left 6, ctrl-k, enter
        s.send("echo keepREMOVE\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D\x0b\r")
        s.wait_prompt()
        self.assertIn("keep\n", s.text())

    def test_history_up_down(self):
        s = self.spawn()
        s.run("echo first-hist")
        s.send("\x1b[A\r")  # up arrow recalls previous command
        s.wait_prompt()
        self.assertGreaterEqual(s.text().count("first-hist"), 3)

    def test_ctrl_c_cancels_line(self):
        s = self.spawn()
        s.send("echo should-not-run\x03")
        s.wait_prompt()
        self.assertNotIn("should-not-run\n", s.text())
        s.run("echo recovered")
        self.assertIn("recovered", s.text())

    def test_ctrl_c_interrupts_command(self):
        s = self.spawn()
        s.sendline("sleep 30")
        time.sleep(0.3)
        s.send("\x03")
        s.wait_prompt(timeout=5)
        self.assertIn("csh$ ", s.text())

    def test_ctrl_d_exits(self):
        s = Interactive(CSH, self.tmp)
        s.wait_prompt()
        s.send("\x04")
        end = time.time() + 3
        done = False
        while time.time() < end:
            pid, st = os.waitpid(s.pid, os.WNOHANG)
            if pid == s.pid:
                done = True
                break
            s.read(0.1)
        self.assertTrue(done, "csh did not exit on Ctrl-D")
        os.close(s.fd)

    def test_tab_completion_file(self):
        with open(os.path.join(self.tmp, "alpha-unique.txt"), "w") as f:
            f.write("alpha-content\n")
        s = self.spawn()
        s.run(f'cd "{self.tmp}"')
        s.send("cat al\t\r")
        s.wait_prompt()
        self.assertIn("alpha-content", s.text())

    def test_tab_completion_command(self):
        s = self.spawn()
        s.send("ech\t tabbed\r")
        s.wait_prompt()
        self.assertIn("tabbed", s.text())

    def test_tab_completion_directory(self):
        os.mkdir(os.path.join(self.tmp, "compl-dir"))
        with open(os.path.join(self.tmp, "compl-dir", "inner.txt"), "w") as f:
            f.write("inner-data\n")
        s = self.spawn()
        s.run(f'cd "{self.tmp}"')
        s.send("cat compl\tinner.txt\r")
        s.wait_prompt()
        self.assertIn("inner-data", s.text())

    def test_ps2_continuation(self):
        s = self.spawn()
        s.send("for i in 1 2\r")
        s.wait_for("csh> ", timeout=3)
        s.send("do echo loop$i\r")
        s.wait_for("csh> ", timeout=3)
        s.send("done\r")
        s.wait_prompt()
        t = s.text()
        self.assertIn("loop1", t)
        self.assertIn("loop2", t)

    def test_ps2_quote_continuation(self):
        s = self.spawn()
        s.send("echo 'unterminated\r")
        s.wait_for("csh> ", timeout=3)
        s.send("continued'\r")
        s.wait_prompt()
        self.assertIn("unterminated", s.text())
        self.assertIn("continued", s.text())

    def test_heredoc_interactive(self):
        s = self.spawn()
        s.send("cat <<EOF\r")
        s.wait_for("csh> ", timeout=3)
        s.send("body-line\r")
        s.send("EOF\r")
        s.wait_prompt()
        self.assertIn("body-line", s.text())

    def test_job_control_background_and_jobs(self):
        s = self.spawn()
        s.sendline("sleep 5 &")
        s.wait_prompt()
        s.sendline("jobs")
        s.wait_prompt()
        t = s.text()
        self.assertIn("sleep 5", t)
        self.assertIn("Running", t)
        s.sendline("wait")
        # wait until sleep returns and prompt
        s.wait_prompt(timeout=8)

    def test_job_control_stop_bg_fg(self):
        s = self.spawn()
        s.sendline("sleep 30")
        time.sleep(0.3)
        s.send("\x1a")  # Ctrl-Z
        s.wait_for("Stopped", timeout=5)
        s.wait_prompt()
        s.sendline("jobs")
        s.wait_prompt()
        self.assertIn("Stopped", s.text())
        s.sendline("bg")
        s.wait_prompt()
        s.sendline("jobs")
        s.wait_prompt()
        t = s.text()
        self.assertRegex(t, r"(Running[^\n]*sleep 30|sleep 30[^\n]*Running)")
        # bring to foreground and interrupt
        s.sendline("fg")
        time.sleep(0.3)
        s.send("\x03")
        s.wait_prompt(timeout=5)
        s.run("echo after-job")

    def test_fg_with_job_spec(self):
        s = self.spawn()
        s.sendline("sleep 30 &")
        s.wait_prompt()
        s.sendline("fg %1")
        time.sleep(0.3)
        s.send("\x03")
        s.wait_prompt(timeout=5)
        s.run("echo spec-ok")
        self.assertIn("spec-ok", s.text())

    def test_history_file_persistence(self):
        hist = os.path.join(self.tmp, "histfile")
        s = Interactive(CSH, self.tmp, {"HISTFILE": hist})
        s.wait_prompt()
        s.run("echo persisted-command")
        s.close()
        self.assertTrue(os.path.exists(hist))
        with open(hist) as f:
            self.assertIn("echo persisted-command", f.read())

    def test_prompt_expansion(self):
        other_home = os.path.join(self.tmp, "elsewhere")
        os.mkdir(other_home)
        s = Interactive(CSH, self.tmp, {"PS1": r"\w\$ ", "HOME": other_home})
        try:
            end = time.time() + 3
            while time.time() < end and self.tmp not in strip_ansi(s.raw).decode():
                s.read(0.1)
            self.assertIn(self.tmp, strip_ansi(s.raw).decode())
        finally:
            s.close()


if __name__ == "__main__":
    if not os.path.exists(CSH):
        sys.stderr.write(f"csh binary not found at {CSH}; run apps/csh/build.sh first\n")
        sys.exit(1)
    unittest.main(verbosity=2)
