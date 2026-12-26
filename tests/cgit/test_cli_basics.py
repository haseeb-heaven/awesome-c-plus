"""cgit CLI contract: --help, --version, --selftest and negative cases."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cgit_util as cu  # noqa: E402


class CliBasicsTest(unittest.TestCase):
    def setUp(self):
        cu.ensure_built()
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def test_version(self):
        p = cu.run(["--version"], self.dir)
        self.assertEqual(p.returncode, 0)
        self.assertIn("cgit version 0.1.0", p.stdout)

    def test_help_lists_every_command(self):
        p = cu.run(["--help"], self.dir)
        self.assertEqual(p.returncode, 0)
        for cmd in ["init", "add", "status", "commit", "log", "diff", "branch", "checkout",
                    "merge", "restore", "reset", "tag", "clone", "push", "pull", "fetch",
                    "remote", "cat-file", "rev-parse", "fsck", "--selftest"]:
            self.assertIn(cmd, p.stdout, "help text must mention %s" % cmd)

    def test_no_args_prints_usage_and_fails(self):
        p = cu.run([], self.dir)
        self.assertEqual(p.returncode, 1)
        self.assertIn("usage: cgit", p.stdout)

    def test_selftest_passes(self):
        p = cu.run(["--selftest"], self.dir)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("0 failed", p.stdout)
        self.assertNotIn("not ok", p.stdout)

    def test_unknown_command_is_rejected(self):
        p = cu.run(["frobnicate"], self.dir)
        self.assertEqual(p.returncode, 1)
        self.assertIn("is not a cgit command", p.stderr)

    def test_operations_outside_a_repository_fail(self):
        for args in (["status"], ["log"], ["add", "."], ["commit", "-m", "x"], ["branch"]):
            p = cu.run(args, self.dir)
            self.assertNotEqual(p.returncode, 0, "expected failure for %s" % args)
            self.assertIn("not a git repository", p.stderr)

    def test_dash_c_runs_in_another_directory(self):
        cu.init_repo(os.path.join(self.dir, "proj"))
        p = cu.run(["-C", os.path.join(self.dir, "proj"), "status"], self.dir)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("On branch main", p.stdout)

    def test_dash_c_missing_directory_fails(self):
        p = cu.run(["-C", os.path.join(self.dir, "nope"), "status"], self.dir)
        self.assertEqual(p.returncode, 128)
        self.assertIn("cannot change to", p.stderr)

    def test_init_in_nested_new_directory(self):
        target = os.path.join(self.dir, "deep", "er", "repo")
        p = cu.run(["init", target], self.dir)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertTrue(os.path.isdir(os.path.join(target, ".git", "objects")))
        self.assertTrue(os.path.isfile(os.path.join(target, ".git", "HEAD")))

    def test_init_bare_and_default_branch(self):
        bare = os.path.join(self.dir, "bare.git")
        p = cu.run(["init", "--bare", "-b", "trunk", bare], self.dir)
        self.assertEqual(p.returncode, 0, p.stderr)
        with open(os.path.join(bare, "HEAD"), "r") as fh:
            self.assertEqual(fh.read().strip(), "ref: refs/heads/trunk")
        self.assertTrue(os.path.isdir(os.path.join(bare, "objects", "pack")))

    def test_unknown_option_is_rejected(self):
        cu.init_repo(self.dir)
        p = cu.run(["status", "--bogus"], self.dir)
        self.assertEqual(p.returncode, 129)
        self.assertIn("unknown option", p.stderr)


if __name__ == "__main__":
    unittest.main()
