"""Core plumbing and porcelain: init/add/status/commit/log/diff/branch/tag/..."""
import os
import stat
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cgit_util as cu  # noqa: E402


class RepoCase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = os.path.join(self.tmp.name, "repo")
        os.makedirs(self.dir)
        cu.init_repo(self.dir)
        cu.git(["config", "user.name", "Cgit Tester"], cwd=self.dir, check=True)
        cu.git(["config", "user.email", "tester@example.com"], cwd=self.dir, check=True)

    def tearDown(self):
        self.tmp.cleanup()

    def cgit(self, *args, **kw):
        return cu.run(args, self.dir, **kw)

    def commit_all(self, message):
        self.cgit("add", "-A", check=True)
        self.cgit("commit", "-m", message, check=True)


class AddStatusCommitTest(RepoCase):
    def test_full_basic_flow(self):
        cu.write_file(self.dir, "hello.txt", "hello world\n")
        os.makedirs(os.path.join(self.dir, "src"))
        cu.write_file(self.dir, "src/main.c", "int main(void){return 0;}\n")

        p = self.cgit("status", "--short")
        self.assertEqual(p.returncode, 0)
        self.assertIn("?? hello.txt", p.stdout)
        self.assertIn("?? src/main.c", p.stdout)

        self.cgit("add", ".")
        p = self.cgit("status", "--short")
        self.assertIn("A  hello.txt", p.stdout)
        self.assertIn("A  src/main.c", p.stdout)

        p = self.cgit("status")
        self.assertIn("On branch main", p.stdout)
        self.assertIn("Changes to be committed:", p.stdout)
        self.assertIn("new file:", p.stdout)

        p = self.cgit("commit", "-m", "initial commit")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("initial commit", p.stdout)
        self.assertIn("(root-commit)", p.stdout)

        p = self.cgit("status")
        self.assertIn("nothing to commit, working tree clean", p.stdout)
        p = self.cgit("status", "--short")
        self.assertEqual(p.stdout.strip(), "")

        p = self.cgit("log", "--oneline")
        self.assertEqual(p.returncode, 0)
        lines = p.stdout.strip().splitlines()
        self.assertEqual(len(lines), 1)
        self.assertTrue(lines[0].endswith(" initial commit"))
        self.assertEqual(len(lines[0].split()[0]), 7)

        p = self.cgit("ls-files")
        self.assertEqual(sorted(p.stdout.strip().splitlines()), ["hello.txt", "src/main.c"])

    def test_status_porcelain_reports_modification_and_staging(self):
        cu.write_file(self.dir, "a.txt", "one\n")
        self.commit_all("one")
        cu.write_file(self.dir, "a.txt", "two\n")
        p = self.cgit("status", "--porcelain")
        self.assertEqual(p.stdout.rstrip("\n"), " M a.txt")
        self.cgit("add", "a.txt")
        p = self.cgit("status", "--porcelain")
        self.assertEqual(p.stdout.rstrip("\n"), "M  a.txt")
        self.cgit("commit", "-m", "two", check=True)
        cu.write_file(self.dir, "new.txt", "fresh\n")
        p = self.cgit("status", "--porcelain")
        self.assertEqual(p.stdout.rstrip("\n"), "?? new.txt")

    def test_status_delete_in_worktree(self):
        cu.write_file(self.dir, "gone.txt", "bye\n")
        self.commit_all("add")
        os.unlink(os.path.join(self.dir, "gone.txt"))
        p = self.cgit("status", "--short")
        self.assertIn(" D gone.txt", p.stdout)
        p = self.cgit("status")
        self.assertIn("deleted:", p.stdout)
        self.cgit("add", "-A")
        p = self.cgit("status", "--short")
        self.assertIn("D  gone.txt", p.stdout)

    def test_commit_nothing_to_commit_returns_nonzero(self):
        p = self.cgit("commit", "-m", "empty")
        self.assertEqual(p.returncode, 1)
        cu.write_file(self.dir, "a.txt", "x\n")
        self.commit_all("first")
        p = self.cgit("commit", "-m", "again")
        self.assertEqual(p.returncode, 1)
        self.assertIn("nothing to commit", p.stderr)

    def test_commit_allow_empty_creates_new_commit(self):
        cu.write_file(self.dir, "a.txt", "x\n")
        self.commit_all("first")
        p = self.cgit("commit", "--allow-empty", "-m", "empty one")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(len(self.cgit("log", "--oneline").stdout.strip().splitlines()), 2)

    def test_commit_message_required(self):
        cu.write_file(self.dir, "a.txt", "x\n")
        self.cgit("add", "a.txt")
        p = self.cgit("commit")
        self.assertEqual(p.returncode, 128)
        self.assertIn("no commit message", p.stderr)

    def test_commit_author_override(self):
        cu.write_file(self.dir, "a.txt", "x\n")
        self.cgit("add", "a.txt")
        self.cgit("commit", "-m", "authored", "--author", "Grace Hopper <grace@navy.mil>", check=True)
        p = self.cgit("log")
        self.assertIn("Author: Grace Hopper", p.stdout)

    def test_commit_dash_a_stages_tracked_modifications(self):
        cu.write_file(self.dir, "a.txt", "one\n")
        self.commit_all("one")
        cu.write_file(self.dir, "a.txt", "two\n")
        self.cgit("commit", "-a", "-m", "auto staged", check=True)
        p = self.cgit("status", "--short")
        self.assertEqual(p.stdout.strip(), "")
        self.assertEqual(len(self.cgit("log", "--oneline").stdout.strip().splitlines()), 2)

    def test_add_missing_pathspec_fails(self):
        p = self.cgit("add", "does-not-exist.txt")
        self.assertEqual(p.returncode, 128)
        self.assertIn("did not match any files", p.stderr)

    def test_add_without_paths_reports_nothing(self):
        p = self.cgit("add")
        self.assertEqual(p.returncode, 0)
        self.assertIn("Nothing specified", p.stderr)

    def test_executable_bit_is_recorded_and_restored(self):
        path = cu.write_file(self.dir, "run.sh", "#!/bin/sh\necho hi\n")
        os.chmod(path, 0o755)
        self.commit_all("script")
        p = self.cgit("ls-files", "-s")
        self.assertIn("100755", p.stdout)
        p = cu.git(["ls-tree", "HEAD", "run.sh"], self.dir)
        self.assertIn("100755", p.stdout)
        os.chmod(path, 0o644)
        p = self.cgit("status", "--short")
        self.assertIn("M run.sh", p.stdout)
        self.cgit("restore", "run.sh", check=True)
        self.assertTrue(os.stat(path).st_mode & stat.S_IXUSR)

    def test_nested_directories_build_proper_trees(self):
        cu.write_file(self.dir, "a/b/c/deep.txt", "deep\n")
        cu.write_file(self.dir, "a/b/sibling.txt", "sib\n")
        cu.write_file(self.dir, "a/top.txt", "top\n")
        self.commit_all("nested")
        p = cu.git(["ls-tree", "-r", "--name-only", "HEAD"], self.dir, check=True)
        self.assertEqual(sorted(p.stdout.strip().splitlines()),
                         ["a/b/c/deep.txt", "a/b/sibling.txt", "a/top.txt"])
        p = cu.git(["cat-file", "-p", "HEAD^{tree}"], self.dir, check=True)
        self.assertIn("040000 tree", p.stdout)


class IgnoreTest(RepoCase):
    def test_gitignore_patterns(self):
        cu.write_file(self.dir, ".gitignore", "*.log\nbuild/\n!important.log\ntmp/\n")
        cu.write_file(self.dir, "keep.txt", "keep\n")
        cu.write_file(self.dir, "debug.log", "log\n")
        cu.write_file(self.dir, "important.log", "keep me\n")
        cu.write_file(self.dir, "build/out.bin", "bin\n")
        cu.write_file(self.dir, "tmp/cache.dat", "cache\n")
        p = self.cgit("status", "--short")
        self.assertIn("?? keep.txt", p.stdout)
        self.assertIn("?? important.log", p.stdout)
        self.assertNotIn("debug.log", p.stdout)
        self.assertNotIn("build/", p.stdout)
        self.assertNotIn("tmp/", p.stdout)
        self.cgit("add", ".")
        p = self.cgit("ls-files")
        files = sorted(p.stdout.strip().splitlines())
        self.assertEqual(files, [".gitignore", "important.log", "keep.txt"])

    def test_ignored_file_explicitly_added_is_skipped_unless_tracked(self):
        cu.write_file(self.dir, ".gitignore", "*.tmp\n")
        cu.write_file(self.dir, "a.tmp", "x\n")
        self.cgit("add", ".", check=True)
        self.assertEqual(self.cgit("ls-files").stdout.strip(), ".gitignore")
        # a tracked file stays tracked even if it later matches an ignore rule
        cu.write_file(self.dir, "tracked.txt", "v1\n")
        self.commit_all("tracked")
        cu.write_file(self.dir, ".gitignore", "*.tmp\ntracked.txt\n")
        cu.write_file(self.dir, "tracked.txt", "v2\n")
        p = self.cgit("status", "--short")
        self.assertIn(" M tracked.txt", p.stdout)
        self.cgit("add", "tracked.txt", check=True)
        p = self.cgit("status", "--short")
        self.assertIn("M  tracked.txt", p.stdout)

    def test_nested_gitignore_is_respected(self):
        cu.write_file(self.dir, "sub/.gitignore", "*.o\n")
        cu.write_file(self.dir, "sub/x.o", "obj\n")
        cu.write_file(self.dir, "sub/x.c", "src\n")
        p = self.cgit("status", "--short")
        self.assertIn("?? sub/x.c", p.stdout)
        self.assertNotIn("x.o", p.stdout)


class DiffTest(RepoCase):
    def test_unstaged_diff_and_options(self):
        cu.write_file(self.dir, "f.txt", "alpha\nbeta\ngamma\n")
        self.commit_all("base")
        cu.write_file(self.dir, "f.txt", "alpha\nBETA\ngamma\ndelta\n")
        p = self.cgit("diff")
        self.assertEqual(p.returncode, 0)
        self.assertIn("diff --git a/f.txt b/f.txt", p.stdout)
        self.assertIn("-beta", p.stdout)
        self.assertIn("+BETA", p.stdout)
        self.assertIn("+delta", p.stdout)
        self.assertIn("@@", p.stdout)
        self.cgit("diff", "--name-only", check=True)
        self.assertEqual(self.cgit("diff", "--name-only").stdout.strip(), "f.txt")
        self.assertEqual(self.cgit("diff", "--name-status").stdout.strip(), "M\tf.txt")
        stat = self.cgit("diff", "--stat")
        self.assertIn("f.txt |", stat.stdout)
        self.assertIn("insertions(+)", stat.stdout)
        p = self.cgit("diff", "--exit-code")
        self.assertEqual(p.returncode, 1)

    def test_staged_diff_and_clean_diff(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("base")
        cu.write_file(self.dir, "f.txt", "two\n")
        p = self.cgit("diff", "--staged")
        self.assertEqual(p.stdout.strip(), "")
        self.cgit("add", "f.txt")
        p = self.cgit("diff", "--staged")
        self.assertIn("-one", p.stdout)
        self.assertIn("+two", p.stdout)
        self.assertEqual(self.cgit("diff", "--exit-code").returncode, 0)
        p = self.cgit("diff", "--cached", "--name-only")
        self.assertEqual(p.stdout.strip(), "f.txt")

    def test_added_and_deleted_files_in_diff(self):
        cu.write_file(self.dir, "keep.txt", "keep\n")
        self.commit_all("base")
        cu.write_file(self.dir, "new.txt", "hello\n")
        self.cgit("rm", "keep.txt", check=True)
        self.cgit("add", "new.txt")
        p = self.cgit("diff", "--staged")
        self.assertIn("--- /dev/null", p.stdout)
        self.assertIn("+++ b/new.txt", p.stdout)
        self.assertIn("--- a/keep.txt", p.stdout)
        self.assertIn("+++ /dev/null", p.stdout)

    def test_diff_between_revisions(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("one")
        cu.write_file(self.dir, "f.txt", "two\n")
        self.commit_all("two")
        p = self.cgit("diff", "HEAD~1", "HEAD")
        self.assertIn("-one", p.stdout)
        self.assertIn("+two", p.stdout)
        p = self.cgit("show", "HEAD")
        self.assertIn("-one", p.stdout)
        self.assertIn("+two", p.stdout)

    def test_binary_diff_reports_binary(self):
        with open(os.path.join(self.dir, "bin.dat"), "wb") as fh:
            fh.write(b"\x00\x01\x02old")
        self.commit_all("bin")
        with open(os.path.join(self.dir, "bin.dat"), "wb") as fh:
            fh.write(b"\x00\x01\x02new")
        p = self.cgit("diff")
        self.assertIn("Binary files a/bin.dat and b/bin.dat differ", p.stdout)

    def test_show_stats_and_unknown_revision(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("one")
        p = self.cgit("show", "--stat", "HEAD")
        self.assertIn("f.txt |", p.stdout)
        p = self.cgit("show", "deadbeef")
        self.assertEqual(p.returncode, 128)
        self.assertIn("bad revision", p.stderr)


class RestoreResetRmTest(RepoCase):
    def test_restore_worktree_from_index(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("base")
        cu.write_file(self.dir, "f.txt", "dirty\n")
        self.cgit("restore", "f.txt", check=True)
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "one\n")

    def test_restore_staged_unstages(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("base")
        cu.write_file(self.dir, "f.txt", "two\n")
        self.cgit("add", "f.txt")
        self.cgit("restore", "--staged", "f.txt", check=True)
        p = self.cgit("status", "--short")
        self.assertEqual(p.stdout.rstrip("\n"), " M f.txt")
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "two\n")

    def test_restore_from_source_revision(self):
        cu.write_file(self.dir, "f.txt", "v1\n")
        self.commit_all("v1")
        cu.write_file(self.dir, "f.txt", "v2\n")
        self.commit_all("v2")
        self.cgit("restore", "--source", "HEAD~1", "f.txt", check=True)
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "v1\n")

    def test_restore_requires_paths(self):
        p = self.cgit("restore")
        self.assertEqual(p.returncode, 129)

    def test_reset_mixed_unstages_all(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("base")
        cu.write_file(self.dir, "f.txt", "two\n")
        self.cgit("add", "f.txt")
        self.cgit("reset", check=True)
        p = self.cgit("status", "--short")
        self.assertEqual(p.stdout.rstrip("\n"), " M f.txt")

    def test_reset_hard_discards_changes(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("base")
        cu.write_file(self.dir, "f.txt", "two\n")
        cu.write_file(self.dir, "nested/new.txt", "new\n")
        self.cgit("reset", "--hard", "HEAD", check=True)
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "one\n")
        # like git: reset --hard restores tracked files but leaves untracked ones
        self.assertTrue(os.path.exists(os.path.join(self.dir, "nested", "new.txt")))
        self.assertIn("HEAD is now at", self.cgit("reset", "--hard", "HEAD").stdout)

    def test_reset_soft_moves_head_only(self):
        cu.write_file(self.dir, "a.txt", "one\n")
        self.commit_all("one")
        cu.write_file(self.dir, "b.txt", "two\n")
        self.commit_all("two")
        old = self.cgit("rev-parse", "HEAD").stdout.strip()
        self.cgit("reset", "--soft", "HEAD~1", check=True)
        self.assertIn("A  b.txt", self.cgit("status", "--short").stdout)
        self.assertNotEqual(self.cgit("rev-parse", "HEAD").stdout.strip(), old)

    def test_reset_paths_unstages_single_file(self):
        cu.write_file(self.dir, "a.txt", "one\n")
        cu.write_file(self.dir, "b.txt", "one\n")
        self.commit_all("base")
        cu.write_file(self.dir, "a.txt", "two\n")
        cu.write_file(self.dir, "b.txt", "two\n")
        self.cgit("add", "a.txt")
        self.cgit("add", "b.txt")
        self.cgit("reset", "--", "a.txt", check=True)
        p = self.cgit("status", "--short")
        self.assertIn("M  b.txt", p.stdout)
        self.assertIn(" M a.txt", p.stdout)

    def test_rm_cached_keeps_worktree(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("base")
        p = self.cgit("rm", "--cached", "f.txt")
        self.assertEqual(p.returncode, 0)
        self.assertTrue(os.path.exists(os.path.join(self.dir, "f.txt")))
        self.assertIn("D  f.txt", self.cgit("status", "--short").stdout)

    def test_rm_removes_worktree_file(self):
        cu.write_file(self.dir, "f.txt", "one\n")
        self.commit_all("base")
        p = self.cgit("rm", "f.txt")
        self.assertEqual(p.returncode, 0)
        self.assertFalse(os.path.exists(os.path.join(self.dir, "f.txt")))
        p = self.cgit("rm", "missing.txt")
        self.assertEqual(p.returncode, 128)


class BranchCheckoutTagTest(RepoCase):
    def setUp(self):
        super().setUp()
        cu.write_file(self.dir, "f.txt", "base\n")
        self.commit_all("base")

    def test_branch_create_list_switch(self):
        self.cgit("branch", "feature", check=True)
        p = self.cgit("branch")
        self.assertIn("* main", p.stdout)
        self.assertIn("  feature", p.stdout)
        p = self.cgit("branch", "-v")
        self.assertRegex(p.stdout, r"\* main\s+[0-9a-f]{7,} base")
        self.cgit("checkout", "feature", check=True)
        self.assertIn("* feature", self.cgit("branch").stdout)
        p = self.cgit("branch", "feature")
        self.assertEqual(p.returncode, 128)
        self.assertIn("already exists", p.stderr)

    def test_checkout_switches_worktree_content(self):
        self.cgit("checkout", "-b", "feature", check=True)
        cu.write_file(self.dir, "f.txt", "feature version\n")
        cu.write_file(self.dir, "only-feature.txt", "new\n")
        self.commit_all("feature work")
        self.cgit("checkout", "main", check=True)
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "base\n")
        self.assertFalse(os.path.exists(os.path.join(self.dir, "only-feature.txt")))
        self.assertIn("Switched to branch 'feature'", self.cgit("checkout", "feature").stdout)
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "feature version\n")
        self.assertTrue(os.path.exists(os.path.join(self.dir, "only-feature.txt")))

    def test_checkout_refuses_dirty_overwrite(self):
        self.cgit("checkout", "-b", "feature", check=True)
        cu.write_file(self.dir, "f.txt", "feature version\n")
        self.commit_all("feature")
        self.cgit("checkout", "main", check=True)
        cu.write_file(self.dir, "f.txt", "uncommitted local change\n")
        p = self.cgit("checkout", "feature")
        self.assertEqual(p.returncode, 1)
        self.assertIn("would be overwritten", p.stderr)
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "uncommitted local change\n")

    def test_checkout_unborn_branch(self):
        fresh = os.path.join(self.tmp.name, "fresh")
        os.makedirs(fresh)
        cu.init_repo(fresh)
        cu.write_file(fresh, "x.txt", "x\n")
        cu.run(["add", "."], fresh, check=True)
        cu.run(["commit", "-m", "first"], fresh, check=True)
        p = cu.run(["checkout", "-b", "dev"], fresh)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("Switched to a new branch 'dev'", p.stdout)
        self.assertIn("* dev", cu.run(["branch"], fresh).stdout)

    def test_switch_command(self):
        self.cgit("switch", "-c", "topic", check=True)
        self.assertIn("* topic", self.cgit("branch").stdout)
        self.cgit("switch", "main", check=True)
        self.assertIn("* main", self.cgit("branch").stdout)

    def test_checkout_detached_head(self):
        cu.write_file(self.dir, "f.txt", "second\n")
        self.commit_all("second")
        first = self.cgit("rev-parse", "HEAD~1").stdout.strip()
        p = self.cgit("checkout", first)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("HEAD is now at", p.stdout)
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "base\n")
        self.assertIn("HEAD detached", self.cgit("status").stdout)
        self.assertEqual(self.cgit("rev-parse", "HEAD").stdout.strip(), first)

    def test_checkout_paths_from_revision(self):
        cu.write_file(self.dir, "f.txt", "second\n")
        self.commit_all("second")
        self.cgit("checkout", "HEAD~1", "--", "f.txt", check=True)
        self.assertEqual(cu.read_file(self.dir, "f.txt"), "base\n")
        self.assertIn("M  f.txt", self.cgit("status", "--short").stdout)

    def test_branch_delete_safe_and_force(self):
        self.cgit("branch", "temp", check=True)
        self.cgit("checkout", "temp", check=True)
        cu.write_file(self.dir, "t.txt", "unmerged\n")
        self.commit_all("unmerged work")
        self.cgit("checkout", "main", check=True)
        p = self.cgit("branch", "-d", "temp")
        self.assertEqual(p.returncode, 1)
        self.assertIn("not fully merged", p.stderr)
        p = self.cgit("branch", "-D", "temp")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("Deleted branch temp", p.stdout)
        p = self.cgit("branch", "-d", "nope")
        self.assertEqual(p.returncode, 1)

    def test_tag_lightweight_and_list(self):
        self.cgit("tag", "v1.0", check=True)
        self.cgit("tag", "v1.1", "HEAD", check=True)
        p = self.cgit("tag")
        self.assertEqual(sorted(p.stdout.strip().splitlines()), ["v1.0", "v1.1"])
        self.assertEqual(self.cgit("rev-parse", "v1.0").stdout.strip(),
                         self.cgit("rev-parse", "HEAD").stdout.strip())
        p = self.cgit("tag", "-l", "v1.1")
        self.assertEqual(p.stdout.strip(), "v1.1")
        self.cgit("tag", "-d", "v1.0", check=True)
        self.assertEqual(self.cgit("tag").stdout.strip(), "v1.1")

    def test_tag_annotated_is_a_tag_object(self):
        self.cgit("tag", "-a", "v2.0", "-m", "release two", check=True)
        p = self.cgit("cat-file", "-t", "v2.0")
        self.assertEqual(p.stdout.strip(), "tag")
        p = self.cgit("cat-file", "-p", "v2.0")
        self.assertIn("tag v2.0", p.stdout)
        self.assertIn("release two", p.stdout)
        p = cu.git(["cat-file", "-t", "v2.0"], self.dir)
        self.assertEqual(p.stdout.strip(), "tag")
        p = cu.git(["tag", "-n"], self.dir)
        self.assertIn("v2.0", p.stdout)

    def test_tag_delete_missing(self):
        p = self.cgit("tag", "-d", "ghost")
        self.assertEqual(p.returncode, 1)
        self.assertIn("not found", p.stderr)

    def test_checkout_unknown_branch_fails(self):
        p = self.cgit("checkout", "no-such-branch")
        self.assertEqual(p.returncode, 1)
        self.assertIn("did not match any file(s)", p.stderr)


class LogAndPlumbingTest(RepoCase):
    def setUp(self):
        super().setUp()
        for i in range(4):
            cu.write_file(self.dir, "counter.txt", "value %d\n" % i)
            self.commit_all("commit %d" % i)

    def test_log_formats(self):
        p = self.cgit("log", "--oneline")
        lines = p.stdout.strip().splitlines()
        self.assertEqual(len(lines), 4)
        self.assertTrue(lines[0].endswith("commit 3"))
        self.assertTrue(lines[-1].endswith("commit 0"))

        p = self.cgit("log", "-n", "2")
        self.assertEqual(p.stdout.count("\nAuthor:"), 2)
        self.assertIn("Author: Test Author <author@example.com>", p.stdout)
        self.assertIn("    commit 3", p.stdout)

        p = self.cgit("log", "--stat", "-n", "1")
        self.assertIn("counter.txt |", p.stdout)

        p = self.cgit("log", "--oneline", "HEAD~2")
        self.assertEqual(len(p.stdout.strip().splitlines()), 2)

        p = self.cgit("log", "--parents", "--oneline", "-n", "1")
        parts = p.stdout.strip().split()
        self.assertEqual(len(parts[0]), 7)
        self.assertEqual(len(parts[1]), 7)

    def test_log_stat_counts(self):
        p = self.cgit("log", "--stat", "-n", "1")
        self.assertIn("1 file(s) changed, 1 insertions(+), 1 deletions(-)", p.stdout)

    def test_log_unknown_rev(self):
        p = self.cgit("log", "not-a-rev")
        self.assertEqual(p.returncode, 128)
        self.assertIn("unknown revision", p.stderr)

    def test_cat_file_modes(self):
        self.assertEqual(self.cgit("cat-file", "-t", "HEAD").stdout.strip(), "commit")
        self.assertEqual(self.cgit("cat-file", "-t", "HEAD^{tree}" if False else "HEAD").stdout.strip(), "commit")
        blob = cu.git(["rev-parse", "HEAD:counter.txt"], self.dir).stdout.strip()
        self.assertEqual(self.cgit("cat-file", "-t", blob).stdout.strip(), "blob")
        self.assertEqual(self.cgit("cat-file", "-s", blob).stdout.strip(), "8")
        self.assertEqual(self.cgit("cat-file", "-p", blob).stdout, "value 3\n")
        p = self.cgit("cat-file", "-e", blob)
        self.assertEqual(p.returncode, 0)
        p = self.cgit("cat-file", "-t", "deadbeefdeadbeefdeadbeefdeadbeefdeadbeef")
        self.assertEqual(p.returncode, 128)

    def test_rev_parse_expressions(self):
        head = self.cgit("rev-parse", "HEAD").stdout.strip()
        self.assertEqual(len(head), 40)
        self.assertEqual(self.cgit("rev-parse", "main").stdout.strip(), head)
        first = self.cgit("rev-parse", "HEAD~3").stdout.strip()
        self.assertNotEqual(head, first)
        self.assertEqual(self.cgit("rev-parse", "HEAD~1").stdout.strip(),
                         cu.git(["rev-parse", "HEAD~1"], self.dir).stdout.strip())
        self.assertEqual(self.cgit("rev-parse", "HEAD^").stdout.strip(),
                         cu.git(["rev-parse", "HEAD^"], self.dir).stdout.strip())
        self.assertEqual(self.cgit("rev-parse", "--short", "HEAD").stdout.strip(), head[:7])
        self.assertEqual(self.cgit("rev-parse", head[:10]).stdout.strip(), head)
        p = self.cgit("rev-parse", "nope")
        self.assertEqual(p.returncode, 128)

    def test_hash_object_matches_git(self):
        cu.write_file(self.dir, "payload.txt", "content to hash\n")
        mine = self.cgit("hash-object", "payload.txt", check=True).stdout.strip()
        theirs = cu.git(["hash-object", "payload.txt"], self.dir, check=True).stdout.strip()
        self.assertEqual(mine, theirs)
        self.assertNotIn(mine, cu.git(["cat-file", "--batch-all-objects", "--batch-check=%(objectname)"], self.dir).stdout)
        written = self.cgit("hash-object", "-w", "payload.txt", check=True).stdout.strip()
        self.assertEqual(written, theirs)
        self.assertIn(written, cu.git(["cat-file", "--batch-all-objects", "--batch-check=%(objectname)"], self.dir).stdout)
        p = self.cgit("hash-object", "missing.txt")
        self.assertEqual(p.returncode, 128)

    def test_fsck_ok_and_corruption_detected(self):
        p = self.cgit("fsck")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("0 errors", p.stdout)
        # corrupt one loose object
        head = self.cgit("rev-parse", "HEAD").stdout.strip()
        obj = os.path.join(self.dir, ".git", "objects", head[:2], head[2:])
        with open(obj, "wb") as fh:
            fh.write(b"not a zlib stream at all")
        p = self.cgit("fsck")
        self.assertEqual(p.returncode, 1)
        self.assertIn("error", p.stderr)

    def test_ls_files_stage_format(self):
        p = self.cgit("ls-files", "-s")
        self.assertEqual(p.stdout.strip(), "100644 %s 0\tcounter.txt" % cu.git(["rev-parse", "HEAD:counter.txt"], self.dir).stdout.strip())


if __name__ == "__main__":
    unittest.main()
