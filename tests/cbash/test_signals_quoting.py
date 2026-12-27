"""POSIX/Bash compatibility, quoting, pipelines, job control and signal tests
for cbash.

The quoting corpus and a seeded single-quote round-trip are compared against
the system /bin/bash.  Everything runs offline.
"""
import os
import random
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CBASH = os.path.join(ROOT, "apps", "cbash", "bin", "cbash")
BASH = "/bin/bash"


def run_shell(binary, script, timeout=20):
    return subprocess.run([binary, "-c", script], capture_output=True, text=True, timeout=timeout)


POSIX_CORPUS = [
    r"""printf '%s|' 'a b' "c d" e\ f; printf '\n'""",
    r"""x='one two'; printf '%s\n' "$x" | wc -c""",
    r"""printf '%s|' a "b c" '' d; printf '\n'""",
    r"""printf '%s\n' "\$HOME" '\$HOME'""",
    r"""printf '%s\n' "a\"b" 'a'\''b'""",
    r"""printf '%s\n' "$(printf 'nested %s' "$(printf deep)")" """,
    r"""v=abc; printf '%s %s %s %s\n' "${#v}" "${v#a}" "${v%c}" "${v:-x}" """,
    r"""v=; printf '[%s][%s]\n' "${v:-def}" "${v+set}" """,
    r"""x=5; printf '%s\n' "$((x * 2 + 3))" """,
    r"""printf '%s\n' "a"b'c'd""",
    r"""f() { printf '%s:%s\n' "$1" "$#"; }; f a "b c" """,
    r"""for i in 1 2 3; do printf '%s' "$i"; done; printf '\n'""",
    r"""case "foo bar" in "foo bar") printf 'yes\n';; *) printf 'no\n';; esac""",
    r"""printf '%s\n' "${undefined:-ok}" """,
    r"""i=0; while [ $i -lt 3 ]; do i=$((i+1)); done; printf '%s\n' "$i" """,
    r"""printf '%s\n' a\;b""",
    r"""printf '%s\n' `printf backtick`""",
    r"""set -- x 'y z' ""; printf '%s:%s:%s\n' "$#" "$1" "$2" """,
    r"""printf '%s\n' "semi;colon" 'a&b' "pipe|me" """,
    "cat <<EOF\nheredoc $((1+2))\nEOF",
    r"""printf '%s\n' "$(echo hi | tr a-z A-Z)" """,
    r"""printf '%s\n' 'it'\''s' "double""quote" """,
    r"""v='a b c'; set -- $v; printf '%s-%s\n' "$#" "$2" """,
    r"""printf '%s\n' "${PWD:+set}" """,
    r"""arr=(one "two three"); printf '%s:%s\n' "${#arr[@]}" "${arr[1]}" """,
    r"""echo a{b,c}d; echo {1..3}""",
]


class BashCompatTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.path.exists(CBASH):
            raise unittest.SkipTest("cbash binary missing")

    def test_quoting_and_expansion_corpus_matches_bash(self):
        if not os.path.exists(BASH):
            self.skipTest("/bin/bash not available")
        for script in POSIX_CORPUS:
            a = run_shell(CBASH, script)
            b = run_shell(BASH, script)
            self.assertEqual((a.stdout, a.returncode), (b.stdout, b.returncode),
                             "cbash differs from bash for %r\ncbash: %r %r\nbash: %r %r"
                             % (script, a.stdout, a.stderr, b.stdout, b.stderr))

    def test_seeded_single_quoted_words_roundtrip(self):
        rng = random.Random(20261227)
        alphabet = "abcXYZ019 _-./:=@%+,!?{}[]()~^*#&;|<>'\"`\\\t"
        for _ in range(80):
            s = "".join(rng.choice(alphabet) for _ in range(rng.randint(0, 20)))
            quoted = "'" + s.replace("'", "'\\''") + "'"
            r = run_shell(CBASH, "printf '%s' " + quoted)
            self.assertEqual(r.returncode, 0, (s, r.stderr))
            self.assertEqual(r.stdout, s, s)

    def test_traps_fire_for_self_signals_and_exit(self):
        r = run_shell(CBASH, 'trap "echo caught" USR1; kill -USR1 $$; echo after')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["caught", "after"])
        r2 = run_shell(CBASH, 'trap "echo bye" EXIT; echo hi')
        self.assertEqual(r2.stdout.splitlines(), ["hi", "bye"])

    def test_background_job_kill_and_wait_status(self):
        r = run_shell(CBASH, 'sleep 5 & p=$!; kill $p; wait $p; echo st:$?')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "st:143")
        r2 = run_shell(CBASH, 'sleep 0.1 & p=$!; wait $p; echo st:$?')
        self.assertEqual(r2.stdout.strip(), "st:0")

    def test_pipeline_large_stream_and_sigpipe_with_pipefail(self):
        r = run_shell(CBASH, "i=0; while [ $i -lt 20000 ]; do echo l$i; i=$((i+1)); done | wc -l")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "20000")
        r2 = run_shell(CBASH, "set -o pipefail; yes 2>/dev/null | head -2; echo rc:$?")
        self.assertIn("rc:141", r2.stdout)
        self.assertEqual(r2.stdout.splitlines()[:2], ["y", "y"])

    def test_large_heredoc_through_pipeline(self):
        body = "\n".join("line %d with 'quotes' and \\backslash" % i for i in range(2000))
        script = "cat <<'EOF' | wc -l\n" + body + "\nEOF\n"
        r = run_shell(CBASH, script, timeout=20)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "2000")

    def test_function_output_in_pipeline_and_subshell_isolation(self):
        r = run_shell(CBASH, 'f(){ echo "$1"; }; f "a b" | cat; (x=1; echo $x); echo "x=${x:-unset}"')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["a b", "1", "x=unset"])

    def test_failed_command_and_missing_command_statuses(self):
        r = run_shell(CBASH, "false; echo $?; definitely-not-a-command-xyz 2>/dev/null; echo $?")
        self.assertEqual(r.stdout.splitlines(), ["1", "127"])
        tmp = tempfile.mkdtemp(prefix="cbash-perm-")
        try:
            f = os.path.join(tmp, "noexec.sh")
            open(f, "w").write("#!/bin/sh\necho hi\n")
            r2 = run_shell(CBASH, "%s; echo $?" % f)
            self.assertEqual(r2.stdout.splitlines()[-1], "126")
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_empty_script_and_comment_only_input(self):
        for script in ["", "# comment\n", "   \n\t\n"]:
            r = run_shell(CBASH, script)
            self.assertEqual(r.returncode, 0, (script, r.stderr))
            self.assertEqual(r.stdout, "")


if __name__ == "__main__":
    unittest.main(verbosity=2)
