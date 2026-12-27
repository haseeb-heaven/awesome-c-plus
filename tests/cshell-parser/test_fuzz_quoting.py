"""Fuzz, quoting-torture and rejection tests for cshell-parser.

Runs seeded random byte streams and fixture mutations through `--check` and
asserts the parser never crashes or hangs, plus a POSIX acceptance/rejection
corpus and pretty-printer round-trips for tricky quoting constructs.
"""
import glob
import os
import random
import subprocess
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
BIN = os.path.join(ROOT, "apps", "cshell-parser", "bin", "cshell-parser")
FIXTURES = os.path.join(HERE, "fixtures")


def run(args, data, timeout=8):
    if isinstance(data, bytes):
        data = data.decode("utf-8", "surrogateescape")
    start = time.time()
    proc = subprocess.run([BIN] + args, input=data, capture_output=True, text=True,
                          encoding="utf-8", errors="surrogateescape", timeout=timeout)
    return proc, time.time() - start


VALID_SCRIPTS = [
    "echo hello | tr a-z A-Z\n",
    "if true; then echo yes; elif false; then echo no; else echo other; fi\n",
    "while read line; do echo \"$line\"; done < file.txt\n",
    "for i in 1 2 3; do printf '%s\\n' \"$i\"; done\n",
    "case $x in a|b) echo ab;; *) echo other;; esac\n",
    "f() { echo \"$1\"; }; f 'a b'\n",
    "(cd /tmp && ls) | { read x; echo \"$x\"; }\n",
    "cat <<'EOF'\nliteral $x `cmd`\nEOF\n",
    "x=$((1 + 2 * 3)); echo $((x - 1))\n",
    "printf '%s\\n' \"a \\\"quoted\\\" b\" 'single'\\''quote'\n",
    "a=1 b=2 env | grep A\n",
    "echo preamble; { echo group; } > out.txt 2>&1\n",
    "! false && echo negated\n",
    "echo `echo nested $(echo deep)`\n",
    "exec 3>&1; echo hi >&3; exec 3>&-\n",
]

INVALID_SCRIPTS = [
    "if true; then echo yes\n",
    "for x in; do\n",
    "case x in a) echo a;;\n",
    "echo \"unterminated\n",
    "echo 'unterminated\n",
    "a &&\n",
    "| echo pipe first\n",
    "echo $(\n",
    "while do echo x; done\n",
    "if then echo x; fi\n",
    "if true; then :; elif then echo x; fi\n",
    "until do echo x; done\n",
    "{ echo missing brace\n",
    "cat <<EOF\nno terminator\n",
]

TORTURE = [
    """echo "a \\"b\\" $(printf '%s' 'c d')" && printf '%s\\n' 'it'\\''s' """,
    "cat <<'EOF'\nline $notexpanded `x` \"q\"\nEOF\n",
    "if true; then (echo x; echo y) | { read a; echo \"$a\"; }; else :; fi\n",
    "case \"$v\" in a\\ b|\"c d\") echo ok;; esac\n",
    "for x in 'a b' \"c\" $d; do echo \"$x\"; done\n",
    "echo 'line1\nline2' \"double\nquoted\"\n",
    "x=`printf '%s' \"a b\"`; echo \"$x\" | wc -c\n",
]


class FuzzQuotingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.path.exists(BIN):
            raise unittest.SkipTest("cshell-parser binary missing")

    def test_byte_fuzz_never_crashes_or_hangs(self):
        rng = random.Random(20261227)
        alphabet = b"abc 123;|&(){}<>'\"`\\$#\n\t!=*?~%@:,.-"
        for i in range(150):
            data = bytes(rng.choice(alphabet) for _ in range(rng.randint(0, 80)))
            proc, elapsed = run(["--check"], data)
            self.assertIn(proc.returncode, (0, 1),
                          "case %d rc=%d data=%r stderr=%r" % (i, proc.returncode, data, proc.stderr))
            self.assertLess(elapsed, 5.0, "case %d hung: %r" % (i, data))

    def test_mutated_fixtures_never_crash(self):
        rng = random.Random(4242)
        files = sorted(glob.glob(os.path.join(FIXTURES, "*.sh")))
        self.assertTrue(files)
        for path in files[:8]:
            original = open(path, "rb").read()
            if not original:
                continue
            for _ in range(8):
                data = bytearray(original)
                data[rng.randrange(len(data))] = rng.randrange(256)
                proc, elapsed = run(["--check"], bytes(data))
                self.assertIn(proc.returncode, (0, 1), (path, proc.returncode, proc.stderr[:120]))
                self.assertLess(elapsed, 5.0, path)

    def test_valid_posix_scripts_are_accepted(self):
        for script in VALID_SCRIPTS:
            proc, _ = run(["--check"], script)
            self.assertEqual(proc.returncode, 0,
                             "rejected valid script %r: %s" % (script, proc.stderr))

    def test_invalid_scripts_are_rejected_with_diagnostics(self):
        for script in INVALID_SCRIPTS:
            proc, _ = run(["--check"], script)
            self.assertEqual(proc.returncode, 1,
                             "accepted invalid script %r: %s" % (script, proc.stdout[:200]))
            self.assertTrue(proc.stderr.strip(), "no diagnostic for %r" % script)
            self.assertIn(":", proc.stderr, "diagnostic lacks position for %r" % script)

    def test_quoting_torture_pretty_roundtrips(self):
        for script in TORTURE:
            p1, _ = run(["--pretty"], script)
            self.assertEqual(p1.returncode, 0, (script, p1.stderr))
            p2, _ = run(["--pretty"], p1.stdout)
            self.assertEqual(p2.returncode, 0, (script, p2.stderr))
            self.assertEqual(p1.stdout, p2.stdout, "pretty not idempotent for %r" % script)
            chk, _ = run(["--check"], p1.stdout)
            self.assertEqual(chk.returncode, 0, "pretty output does not reparse for %r" % script)

    def test_deep_nesting_does_not_crash(self):
        for depth in (100, 1000):
            script = "echo $(" * depth + "true" + ")" * depth
            proc, elapsed = run(["--check"], script)
            self.assertIn(proc.returncode, (0, 1))
            self.assertLess(elapsed, 5.0)
        nested_if = "if true; then " * 100 + "echo x" + "; fi" * 100
        proc, _ = run(["--check"], nested_if)
        self.assertIn(proc.returncode, (0, 1))

    def test_tokens_mode_matches_check_error_exit(self):
        proc, _ = run(["--tokens"], "echo 'unterminated\n")
        self.assertIn(proc.returncode, (1, 2), proc.stderr)
        proc2, _ = run(["--stats"], "echo ok; echo two\n")
        self.assertEqual(proc2.returncode, 0, proc2.stderr)
        self.assertIn("tokens", proc2.stdout.lower())


if __name__ == "__main__":
    unittest.main(verbosity=2)
