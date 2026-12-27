"""POSIX-compatibility, quoting, pipeline and signal tests for csh.

Compares a corpus of quoting/expansion cases against /bin/sh, runs a seeded
quoting round-trip property test and exercises large pipelines and signal
exit statuses.  No network access.
"""
import os
import random
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CSH = os.path.join(ROOT, "apps", "csh", "bin", "csh")
SH = "/bin/sh"


def run_shell(binary, script, timeout=20):
    env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": tempfile.gettempdir(), "TERM": "xterm"}
    return subprocess.run([binary, "-c", script], capture_output=True, text=True,
                          env=env, timeout=timeout)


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
]


class PosixCompatTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.path.exists(CSH):
            raise unittest.SkipTest("csh binary missing")

    def test_quoting_corpus_matches_posix_sh(self):
        self.assertTrue(os.path.exists(SH), "/bin/sh is required")
        for script in POSIX_CORPUS:
            a = run_shell(CSH, script)
            b = run_shell(SH, script)
            self.assertEqual((a.stdout, a.returncode), (b.stdout, b.returncode),
                             "csh differs from /bin/sh for %r\ncsh: %r %r\nsh: %r %r"
                             % (script, a.stdout, a.stderr, b.stdout, b.stderr))

    def test_seeded_single_quoted_words_roundtrip(self):
        rng = random.Random(20261227)
        alphabet = "abcXYZ019 _-./:=@%+,!?{}[]()~^*#&;|<>'\"`\\\t"
        for _ in range(80):
            s = "".join(rng.choice(alphabet) for _ in range(rng.randint(0, 20)))
            quoted = "'" + s.replace("'", "'\\''") + "'"
            script = "printf '%s' " + quoted
            for binary in (CSH, SH):
                r = run_shell(binary, script)
                self.assertEqual(r.returncode, 0, (binary, s, r.stderr))
                self.assertEqual(r.stdout, s, (binary, s))

    def test_signal_exit_status_is_128_plus_signal(self):
        cases = [("TERM", 143), ("INT", 130), ("KILL", 137)]
        for sig, code in cases:
            script = 'sh -c "kill -%s \\$\\$"; echo $?' % sig
            r = run_shell(CSH, script)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), str(code), (sig, r.stdout, r.stderr))

    def test_large_pipeline_streams_without_deadlock(self):
        script = ("i=0; while [ $i -lt 20000 ]; do echo l$i; i=$((i+1)); done"
                  " | cat | wc -l")
        r = run_shell(CSH, script, timeout=20)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "20000")

    def test_writer_receives_sigpipe_when_reader_closes(self):
        script = ("i=0; while [ $i -lt 100000 ]; do echo l$i; i=$((i+1)); done"
                  " | head -3")
        r = run_shell(CSH, script, timeout=10)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["l0", "l1", "l2"])

    def test_large_heredoc_preserves_lines(self):
        body = "\n".join("line %d with 'quotes' and \\backslash" % i for i in range(3000))
        script = "cat <<'EOF' | wc -l\n" + body + "\nEOF\n"
        r = run_shell(CSH, script, timeout=20)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "3000")

    def test_signal_trap_reports_documented_gap(self):
        r = run_shell(CSH, 'trap "echo caught" EXIT; echo done')
        self.assertIn("not supported", r.stderr)
        self.assertEqual(r.stdout.strip(), "done")

    def test_command_not_found_and_not_executable_statuses(self):
        tmp = tempfile.mkdtemp(prefix="csh-perm-")
        try:
            f = os.path.join(tmp, "noexec.sh")
            open(f, "w").write("#!/bin/sh\necho hi\n")
            r = run_shell(CSH, "definitely-not-a-command-xyz; echo rc=$?")
            self.assertIn("rc=127", r.stdout)
            r2 = run_shell(CSH, "%s; echo rc=$?" % f)
            self.assertIn("rc=126", r2.stdout)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_empty_script_and_comment_only_input(self):
        for script in ["", "# just a comment\n", "   \n\t\n"]:
            r = run_shell(CSH, script)
            self.assertEqual(r.returncode, 0, (script, r.stderr))
            self.assertEqual(r.stdout, "")


if __name__ == "__main__":
    unittest.main(verbosity=2)
