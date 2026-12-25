"""Interoperability with the real git CLI (both directions, loose and packed)."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cgit_util as cu  # noqa: E402


class InteropCase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = os.path.join(self.tmp.name, "repo")
        os.makedirs(self.dir)
        self._seed_cgit_repo()

    def tearDown(self):
        self.tmp.cleanup()

    def cgit(self, *args, **kw):
        return cu.run(args, self.dir, **kw)

    def _seed_cgit_repo(self):
        cu.init_repo(self.dir)
        cu.git(["config", "user.name", "Interop User"], cwd=self.dir, check=True)
        cu.git(["config", "user.email", "interop@example.com"], cwd=self.dir, check=True)
        cu.write_file(self.dir, "README.md", "# interop\n")
        cu.write_file(self.dir, "lib/util.cp", "fn add(a, b) { return a + b }\n")
        self.cgit("add", ".", check=True)
        self.cgit("commit", "-m", "initial commit", check=True)
        cu.write_file(self.dir, "lib/util.cp", "fn add(a, b) { return a + b }\nfn sub(a, b) { return a - b }\n")
        cu.write_file(self.dir, "docs/notes.md", "notes\n")
        self.cgit("add", ".", check=True)
        self.cgit("commit", "-m", "add sub and docs", check=True)
        self.cgit("checkout", "-b", "feature", check=True)
        cu.write_file(self.dir, "feature.txt", "feature line\n")
        self.cgit("add", ".", check=True)
        self.cgit("commit", "-m", "feature commit", check=True)
        self.cgit("checkout", "main", check=True)
        self.cgit("tag", "-a", "v1.0", "-m", "first release", check=True)


class CgitToGitTest(InteropCase):
    def test_git_fsck_accepts_cgit_objects(self):
        p = cu.git(["fsck", "--full", "--strict"], self.dir)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)

    def test_git_log_and_history_match(self):
        p = cu.git(["log", "--oneline", "main"], self.dir)
        self.assertEqual([l.split(" ", 1)[1] for l in p.stdout.strip().splitlines()],
                         ["add sub and docs", "initial commit"])
        p = cu.git(["log", "--oneline", "feature"], self.dir)
        self.assertEqual(len(p.stdout.strip().splitlines()), 3)
        p = cu.git(["show", "--stat", "feature"], self.dir)
        self.assertIn("feature.txt", p.stdout)

    def test_git_status_clean_and_ls_files(self):
        p = cu.git(["status", "--porcelain"], self.dir)
        self.assertEqual(p.stdout.strip(), "")
        p = cu.git(["ls-files"], self.dir)
        self.assertEqual(sorted(p.stdout.strip().splitlines()),
                         ["README.md", "docs/notes.md", "lib/util.cp"])

    def test_git_reads_cgit_index_and_branches(self):
        p = cu.git(["branch", "--list"], self.dir)
        self.assertIn("feature", p.stdout)
        self.assertIn("main", p.stdout)
        p = cu.git(["ls-files", "-s"], self.dir)
        self.assertIn("README.md", p.stdout)
        p = cu.git(["diff", "--cached"], self.dir)
        self.assertEqual(p.stdout.strip(), "")

    def test_git_accepts_cgit_merge_commit(self):
        self.cgit("checkout", "feature", check=True)
        cu.write_file(self.dir, "feature2.txt", "two\n")
        self.cgit("add", ".", check=True)
        self.cgit("commit", "-m", "feature two", check=True)
        self.cgit("checkout", "main", check=True)
        cu.write_file(self.dir, "main2.txt", "main two\n")
        self.cgit("add", ".", check=True)
        self.cgit("commit", "-m", "main two", check=True)
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        p = cu.git(["log", "--oneline", "--merges", "-n", "1"], self.dir)
        self.assertIn("Merge branch 'feature'", p.stdout)
        p = cu.git(["fsck", "--full"], self.dir)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(cu.git(["status", "--porcelain"], self.dir).stdout.strip(), "")
        self.assertEqual(cu.read_file(self.dir, "main2.txt"), "main two\n")

    def test_git_clone_reads_cgit_repository(self):
        dest = os.path.join(self.tmp.name, "gitclone")
        cu.git(["clone", self.dir, dest], self.tmp.name, check=True)
        self.assertEqual(cu.read_file(dest, "README.md"), "# interop\n")
        p = cu.git(["log", "--oneline"], dest)
        self.assertIn("add sub and docs", p.stdout)
        p = cu.git(["branch", "-r"], dest)
        self.assertIn("origin/feature", p.stdout)
        p = cu.git(["tag"], dest)
        self.assertIn("v1.0", p.stdout)

    def test_git_reads_cgit_annotated_tag(self):
        p = cu.git(["cat-file", "-t", "v1.0"], self.dir)
        self.assertEqual(p.stdout.strip(), "tag")
        p = cu.git(["tag", "-n1"], self.dir)
        self.assertIn("first release", p.stdout)

    def test_git_can_commit_on_top_of_cgit_index(self):
        cu.write_file(self.dir, "README.md", "# changed by git\n")
        self.cgit("add", "README.md", check=True)
        p = cu.git(["status", "--porcelain"], self.dir)
        self.assertEqual(p.stdout.strip(), "M  README.md")
        cu.git(["commit", "-m", "committed by git"], self.dir, check=True)
        p = self.cgit("log", "--oneline")
        self.assertIn("committed by git", p.stdout)
        self.assertEqual(self.cgit("status", "--short").stdout.strip(), "")


class GitToCgitTest(InteropCase):
    def setUp(self):
        super().setUp()
        # reuse the seeded repo but also create a pure git repository fixture
        self.gdir = os.path.join(self.tmp.name, "gitrepo")
        os.makedirs(self.gdir)
        cu.git_init_repo(self.gdir)
        cu.write_file(self.gdir, "a.txt", "alpha\n")
        cu.write_file(self.gdir, "pack/deep.txt", "packed\n")
        cu.git(["add", "."], self.gdir, check=True)
        cu.git(["commit", "-m", "git initial"], self.gdir, check=True)
        cu.write_file(self.gdir, "a.txt", "alpha\nbeta\n")
        cu.git(["add", "."], self.gdir, check=True)
        cu.git(["commit", "-m", "git second"], self.gdir, check=True)
        cu.git(["tag", "-a", "gtag", "-m", "git tag"], self.gdir, check=True)

    def test_cgit_reads_git_repository_state(self):
        p = cu.run(["log", "--oneline"], self.gdir)
        self.assertEqual([l.split(" ", 1)[1] for l in p.stdout.strip().splitlines()],
                         ["git second", "git initial"])
        p = cu.run(["status", "--porcelain"], self.gdir)
        self.assertEqual(p.stdout.strip(), "")
        p = cu.run(["ls-files"], self.gdir)
        self.assertEqual(sorted(p.stdout.strip().splitlines()), ["a.txt", "pack/deep.txt"])
        p = cu.run(["branch"], self.gdir)
        self.assertIn("* main", p.stdout)
        p = cu.run(["tag"], self.gdir)
        self.assertEqual(p.stdout.strip(), "gtag")
        p = cu.run(["rev-parse", "HEAD"], self.gdir)
        self.assertEqual(p.stdout.strip(), cu.git(["rev-parse", "HEAD"], self.gdir).stdout.strip())

    def test_cgit_diff_on_git_repository(self):
        cu.write_file(self.gdir, "a.txt", "alpha\nbeta\ngamma\n")
        p = cu.run(["diff"], self.gdir)
        self.assertIn("+gamma", p.stdout)
        self.assertIn("--- a/a.txt", p.stdout)

    def test_cgit_commit_on_git_repository(self):
        cu.write_file(self.gdir, "pack/deep.txt", "packed changed\n")
        cu.run(["add", "."], self.gdir, check=True)
        p = cu.run(["commit", "-m", "cgit commit on git repo"], self.gdir)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        p = cu.git(["log", "--oneline", "-n", "1"], self.gdir)
        self.assertIn("cgit commit on git repo", p.stdout)
        self.assertEqual(cu.git(["status", "--porcelain"], self.gdir).stdout.strip(), "")

    def test_cgit_reads_packed_objects_after_git_gc(self):
        # create enough history for git to delta-compress in a packfile
        lines = []
        for i in range(40):
            lines.append("line number %03d with some repeated payload text\n" % i)
            cu.write_file(self.gdir, "big.txt", "".join(lines))
            cu.git(["add", "big.txt"], self.gdir, check=True)
            cu.git(["commit", "-m", "big commit %d" % i], self.gdir, check=True)
        cu.git(["gc", "--aggressive", "--prune=now"], self.gdir, check=True)
        packdir = os.path.join(self.gdir, ".git", "objects", "pack")
        self.assertTrue(any(f.endswith(".idx") for f in os.listdir(packdir)))
        loose = os.path.join(self.gdir, ".git", "objects")
        loose_dirs = [d for d in os.listdir(loose) if len(d) == 2]
        self.assertEqual(loose_dirs, [], "git gc should have packed all loose objects")

        p = cu.run(["log", "--oneline"], self.gdir)
        lines_out = p.stdout.strip().splitlines()
        self.assertEqual(len(lines_out), 42)
        self.assertTrue(lines_out[0].endswith("big commit 39"))
        p = cu.run(["cat-file", "-p", "HEAD:big.txt"], self.gdir)
        self.assertIn("line number 039", p.stdout)
        p = cu.run(["cat-file", "-p", "HEAD~20:big.txt"], self.gdir)
        self.assertEqual(p.stdout.count("line number"), 20)
        p = cu.run(["diff", "HEAD~5", "HEAD"], self.gdir)
        self.assertIn("+line number", p.stdout)
        self.assertEqual(cu.run(["status", "--short"], self.gdir).stdout.strip(), "")

    def test_cgit_commit_into_packed_repo_is_seen_by_git(self):
        cu.git(["gc", "--aggressive", "--prune=now"], self.gdir, check=True)
        cu.write_file(self.gdir, "after-gc.txt", "new after gc\n")
        cu.run(["add", "."], self.gdir, check=True)
        cu.run(["commit", "-m", "after gc commit"], self.gdir, check=True)
        p = cu.git(["fsck", "--full"], self.gdir)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(cu.git(["status", "--porcelain"], self.gdir).stdout.strip(), "")
        self.assertIn("after gc commit", cu.git(["log", "--oneline", "-n", "1"], self.gdir).stdout)

    def test_cgit_clones_packed_git_repository(self):
        cu.git(["gc", "--aggressive", "--prune=now"], self.gdir, check=True)
        dest = os.path.join(self.tmp.name, "clone-of-packed")
        p = cu.run(["clone", self.gdir, dest], self.tmp.name)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(cu.read_file(dest, "a.txt"), "alpha\nbeta\n")
        self.assertEqual(cu.run(["status", "--short"], dest).stdout.strip(), "")


class ConflictFixtureInteropTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = os.path.join(self.tmp.name, "repo")
        os.makedirs(self.dir)
        cu.git_init_repo(self.dir)
        cu.write_file(self.dir, "conflict.txt", "base line\n")
        cu.git(["add", "."], self.dir, check=True)
        cu.git(["commit", "-m", "base"], self.dir, check=True)
        cu.git(["checkout", "-b", "theirs"], self.dir, check=True)
        cu.write_file(self.dir, "conflict.txt", "their line\n")
        cu.git(["commit", "-am", "their edit"], self.dir, check=True)
        cu.git(["checkout", "main"], self.dir, check=True)
        cu.write_file(self.dir, "conflict.txt", "our line\n")
        cu.git(["commit", "-am", "our edit"], self.dir, check=True)

    def tearDown(self):
        self.tmp.cleanup()

    def test_git_conflict_fixture_is_detected_and_resolved_by_cgit(self):
        p = cu.git(["merge", "theirs"], self.dir)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("<<<<<<<", cu.read_file(self.dir, "conflict.txt"))
        p = cu.run(["status", "--short"], self.dir)
        self.assertIn("UU conflict.txt", p.stdout)
        ls = cu.run(["ls-files", "-s"], self.dir).stdout
        self.assertIn(" 1\tconflict.txt", ls)
        self.assertIn(" 2\tconflict.txt", ls)
        self.assertIn(" 3\tconflict.txt", ls)
        p = cu.run(["commit", "-m", "blocked"], self.dir)
        self.assertEqual(p.returncode, 128)
        cu.write_file(self.dir, "conflict.txt", "resolved line\n")
        cu.run(["add", "conflict.txt"], self.dir, check=True)
        p = cu.run(["commit", "-m", "merge resolved by cgit"], self.dir)
        self.assertEqual(p.returncode, 128 if False else 0, p.stdout + p.stderr)
        parents = cu.git(["log", "--parents", "-n", "1", "--format=%H %P"], self.dir).stdout.strip().split()
        self.assertEqual(len(parents), 3, "merge commit must have two parents")
        self.assertFalse(os.path.exists(os.path.join(self.dir, ".git", "MERGE_HEAD")))
        self.assertEqual(cu.git(["status", "--porcelain"], self.dir).stdout.strip(), "")
        p = cu.git(["fsck", "--full"], self.dir)
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_cgit_conflict_resolved_and_committed_by_git(self):
        p = cu.run(["merge", "theirs"], self.dir)
        self.assertEqual(p.returncode, 1)
        self.assertIn("CONFLICT", p.stdout)
        cu.write_file(self.dir, "conflict.txt", "git resolved line\n")
        cu.git(["add", "conflict.txt"], self.dir, check=True)
        p = cu.git(["commit", "--no-edit"], self.dir)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        p = cu.run(["log", "--oneline", "-n", "1"], self.dir)
        self.assertIn("Merge branch 'theirs'", p.stdout)
        self.assertEqual(cu.run(["status", "--short"], self.dir).stdout.strip(), "")
        self.assertFalse(os.path.exists(os.path.join(self.dir, ".git", "MERGE_HEAD")))


if __name__ == "__main__":
    unittest.main()
