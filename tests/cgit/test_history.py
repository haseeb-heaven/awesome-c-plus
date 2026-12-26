"""Merging: fast-forward, three-way, conflicts and conflict resolution."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cgit_util as cu  # noqa: E402


class MergeCase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = os.path.join(self.tmp.name, "repo")
        os.makedirs(self.dir)
        cu.init_repo(self.dir)
        cu.git(["config", "user.name", "Merge Tester"], cwd=self.dir, check=True)
        cu.git(["config", "user.email", "merge@example.com"], cwd=self.dir, check=True)
        cu.write_file(self.dir, "shared.txt", "line1\nline2\nline3\nline4\nline5\n")
        cu.write_file(self.dir, "base.txt", "base\n")
        self.commit_all("base")

    def tearDown(self):
        self.tmp.cleanup()

    def cgit(self, *args, **kw):
        return cu.run(args, self.dir, **kw)

    def commit_all(self, message):
        self.cgit("add", "-A", check=True)
        self.cgit("commit", "-m", message, check=True)

    def make_branch(self, name, edits, message):
        self.cgit("checkout", "-b", name, check=True)
        for rel, content in edits.items():
            cu.write_file(self.dir, rel, content)
        if edits:
            self.commit_all(message)
        self.cgit("checkout", "main", check=True)

    def parents_of(self, rev):
        out = self.cgit("log", "--parents", "-n", "1", rev).stdout.strip().splitlines()
        header = out[0].split()
        assert header[0] == "commit", out
        return header[2:]


class FastForwardTest(MergeCase):
    def test_fast_forward_merge(self):
        self.make_branch("feature", {"feature.txt": "feature work\n"}, "feature commit")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("Fast-forward", p.stdout)
        self.assertEqual(cu.read_file(self.dir, "feature.txt"), "feature work\n")
        self.assertEqual(self.cgit("rev-parse", "HEAD").stdout.strip(),
                         self.cgit("rev-parse", "feature").stdout.strip())
        self.assertIn("feature.txt", self.cgit("ls-files").stdout)

    def test_already_up_to_date(self):
        p = self.cgit("merge", "main")
        self.assertEqual(p.returncode, 0)
        self.assertIn("Already up to date.", p.stdout)

    def test_fast_forward_refuses_dirty_worktree(self):
        self.make_branch("feature", {"shared.txt": "feature changed\n"}, "change shared")
        cu.write_file(self.dir, "shared.txt", "local dirty edit\n")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 1)
        self.assertIn("would be overwritten", p.stderr)
        self.assertEqual(cu.read_file(self.dir, "shared.txt"), "local dirty edit\n")

    def test_merge_unknown_branch(self):
        p = self.cgit("merge", "ghost")
        self.assertEqual(p.returncode, 128)
        self.assertIn("does not point to a commit", p.stderr)


class ThreeWayMergeTest(MergeCase):
    def test_clean_three_way_merge_creates_merge_commit(self):
        self.make_branch(
            "feature",
            {"shared.txt": "line1\nline2\nline3\nline4\nline5-feature\n", "feature.txt": "new file\n"},
            "feature edits",
        )
        cu.write_file(self.dir, "shared.txt", "line1-main\nline2\nline3\nline4\nline5\n")
        self.commit_all("main edits")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("Merge made by", p.stdout)
        self.assertEqual(cu.read_file(self.dir, "shared.txt"),
                         "line1-main\nline2\nline3\nline4\nline5-feature\n")
        self.assertEqual(cu.read_file(self.dir, "feature.txt"), "new file\n")
        parents = self.parents_of("HEAD")
        self.assertEqual(len(parents), 2)
        self.assertIn("Merge branch 'feature'", self.cgit("log", "-n", "1").stdout)
        self.assertEqual(self.cgit("status", "--short").stdout.strip(), "")

    def test_merge_commit_message_override(self):
        self.make_branch("feature", {"a.txt": "a\n"}, "a")
        cu.write_file(self.dir, "b.txt", "b\n")
        self.commit_all("b")
        self.cgit("merge", "-m", "custom merge message", "feature", check=True)
        self.assertIn("custom merge message", self.cgit("log", "-n", "1").stdout)

    def test_identical_changes_on_both_sides_merge_cleanly(self):
        self.make_branch("feature", {"shared.txt": "same change on both\n"}, "theirs same")
        cu.write_file(self.dir, "shared.txt", "same change on both\n")
        self.commit_all("ours same")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(cu.read_file(self.dir, "shared.txt"), "same change on both\n")

    def test_unrelated_histories_are_refused(self):
        other = os.path.join(self.tmp.name, "other")
        os.makedirs(other)
        cu.init_repo(other)
        cu.write_file(other, "o.txt", "other\n")
        cu.run(["add", "."], other, check=True)
        cu.run(["commit", "-m", "other root"], other, check=True)
        self.cgit("remote", "add", "other", other, check=True)
        self.cgit("fetch", "other", check=True)
        p = self.cgit("merge", "refs/remotes/other/main")
        self.assertEqual(p.returncode, 128)
        self.assertIn("unrelated histories", p.stderr)


class ConflictTest(MergeCase):
    def _conflicting_branches(self):
        self.make_branch("feature", {"shared.txt": "line1\nline2-theirs\nline3\nline4\nline5\n"}, "theirs")
        cu.write_file(self.dir, "shared.txt", "line1\nline2-ours\nline3\nline4\nline5\n")
        self.commit_all("ours")

    def test_conflict_writes_markers_and_stages(self):
        self._conflicting_branches()
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 1)
        self.assertIn("CONFLICT", p.stdout)
        self.assertIn("Automatic merge failed", p.stdout)
        content = cu.read_file(self.dir, "shared.txt")
        self.assertIn("<<<<<<< HEAD", content)
        self.assertIn("line2-ours", content)
        self.assertIn("=======", content)
        self.assertIn("line2-theirs", content)
        self.assertIn(">>>>>>> feature", content)
        status = self.cgit("status", "--short").stdout
        self.assertIn("UU shared.txt", status)
        self.assertTrue(os.path.exists(os.path.join(self.dir, ".git", "MERGE_HEAD")))
        # committing is blocked until resolved
        p = self.cgit("commit", "-m", "should fail")
        self.assertEqual(p.returncode, 128)
        self.assertIn("unmerged", p.stderr)
        ls = self.cgit("ls-files", "-s").stdout
        self.assertIn(" 1\tshared.txt", ls)
        self.assertIn(" 2\tshared.txt", ls)
        self.assertIn(" 3\tshared.txt", ls)

    def test_resolve_conflict_and_commit_merge(self):
        self._conflicting_branches()
        self.cgit("merge", "feature")
        cu.write_file(self.dir, "shared.txt", "line1\nline2-resolved\nline3\nline4\nline5\n")
        self.cgit("add", "shared.txt", check=True)
        status = self.cgit("status", "--short").stdout
        self.assertIn("M  shared.txt", status)
        self.assertNotIn("UU", status)
        p = self.cgit("commit", "-m", "resolve conflict")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.dir, ".git", "MERGE_HEAD")))
        self.assertEqual(len(self.parents_of("HEAD")), 2)
        self.assertIn("resolve conflict", self.cgit("log", "--oneline", "-n", "1").stdout)
        self.assertEqual(cu.read_file(self.dir, "shared.txt"), "line1\nline2-resolved\nline3\nline4\nline5\n")

    def test_non_conflicting_lines_in_same_file_merge(self):
        self.make_branch("feature", {"shared.txt": "line1\nline2\nline3\nline4\nline5-theirs\n"}, "theirs")
        cu.write_file(self.dir, "shared.txt", "line1-ours\nline2\nline3\nline4\nline5\n")
        self.commit_all("ours")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(cu.read_file(self.dir, "shared.txt"),
                         "line1-ours\nline2\nline3\nline4\nline5-theirs\n")

    def test_add_add_conflict(self):
        self.make_branch("feature", {"new.txt": "theirs\n"}, "theirs add")
        cu.write_file(self.dir, "new.txt", "ours\n")
        self.commit_all("ours add")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 1)
        content = cu.read_file(self.dir, "new.txt")
        self.assertIn("<<<<<<< HEAD", content)
        self.assertIn("=======", content)

    def test_modify_delete_conflict(self):
        self.cgit("checkout", "-b", "feature", check=True)
        self.cgit("rm", "base.txt", check=True)
        self.cgit("commit", "-m", "delete base", check=True)
        self.cgit("checkout", "main", check=True)
        cu.write_file(self.dir, "base.txt", "modified on main\n")
        self.commit_all("modify base")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 1)
        self.assertIn("CONFLICT", p.stdout)
        self.assertIn("UU base.txt", self.cgit("status", "--short").stdout)
        self.assertEqual(cu.read_file(self.dir, "base.txt"), "modified on main\n")

    def test_binary_conflict_keeps_ours(self):
        with open(os.path.join(self.dir, "blob.bin"), "wb") as fh:
            fh.write(b"\x00\x01base")
        self.commit_all("add binary")
        self.cgit("checkout", "-b", "feature", check=True)
        with open(os.path.join(self.dir, "blob.bin"), "wb") as fh:
            fh.write(b"\x00\x01theirs")
        self.commit_all("theirs binary")
        self.cgit("checkout", "main", check=True)
        with open(os.path.join(self.dir, "blob.bin"), "wb") as fh:
            fh.write(b"\x00\x01ours")
        self.commit_all("ours binary")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 1)
        with open(os.path.join(self.dir, "blob.bin"), "rb") as fh:
            self.assertEqual(fh.read(), b"\x00\x01ours")
        self.assertIn("UU blob.bin", self.cgit("status", "--short").stdout)

    def test_their_new_file_appears_after_merge(self):
        self.make_branch("feature", {"docs/guide.md": "# Guide\n"}, "docs")
        cu.write_file(self.dir, "main-only.txt", "x\n")
        self.commit_all("main file")
        p = self.cgit("merge", "feature")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(cu.read_file(self.dir, "docs/guide.md"), "# Guide\n")
        self.assertEqual(cu.read_file(self.dir, "main-only.txt"), "x\n")


if __name__ == "__main__":
    unittest.main()
