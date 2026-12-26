"""Transports: local clone, fetch/pull/push over file:// and smart HTTP."""
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cgit_util as cu  # noqa: E402


class LocalTransportCase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        self.origin = os.path.join(self.root, "origin")
        os.makedirs(self.origin)
        cu.init_repo(self.origin)
        cu.git(["config", "user.name", "Origin User"], cwd=self.origin, check=True)
        cu.git(["config", "user.email", "origin@example.com"], cwd=self.origin, check=True)
        cu.write_file(self.origin, "README.md", "# origin\n")
        cu.write_file(self.origin, "src/app.c", "int main(){return 0;}\n")
        cu.run(["add", "."], self.origin, check=True)
        cu.run(["commit", "-m", "origin initial"], self.origin, check=True)

    def tearDown(self):
        self.tmp.cleanup()

    def cgit(self, cwd, *args, **kw):
        return cu.run(args, cwd, **kw)


class CloneLocalTest(LocalTransportCase):
    def test_clone_local_repository(self):
        dest = os.path.join(self.root, "clone")
        p = self.cgit(self.root, "clone", self.origin, dest)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("Cloning into", p.stdout)
        self.assertEqual(cu.read_file(dest, "README.md"), "# origin\n")
        self.assertEqual(cu.read_file(dest, "src/app.c"), "int main(){return 0;}\n")
        self.assertIn("origin initial", self.cgit(dest, "log", "--oneline").stdout)
        self.assertEqual(self.cgit(dest, "status", "--short").stdout.strip(), "")
        self.assertIn("origin", self.cgit(dest, "branch", "-a").stdout)
        p = self.cgit(dest, "remote", "-v")
        self.assertIn("(fetch)", p.stdout)
        self.assertIn(self.origin, p.stdout)
        # real git must accept the cloned repository
        p = cu.git(["fsck", "--full"], dest)
        self.assertEqual(p.returncode, 0, p.stderr)
        p = cu.git(["status", "--porcelain"], dest)
        self.assertEqual(p.stdout.strip(), "")

    def test_clone_derives_directory_name(self):
        p = self.cgit(self.root, "clone", self.origin)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue(os.path.isfile(os.path.join(self.root, "origin", "README.md")))
        self.assertTrue(os.path.isdir(os.path.join(self.root, "origin", ".git")))

    def test_clone_missing_source_fails(self):
        p = self.cgit(self.root, "clone", os.path.join(self.root, "missing"), os.path.join(self.root, "x"))
        self.assertEqual(p.returncode, 128)
        self.assertIn("does not exist", p.stderr)

    def test_clone_branch_option_and_file_url(self):
        self.cgit(self.origin, "checkout", "-b", "feature", check=True)
        cu.write_file(self.origin, "feature.txt", "feature\n")
        cu.run(["add", "."], self.origin, check=True)
        cu.run(["commit", "-m", "feature work"], self.origin, check=True)
        self.cgit(self.origin, "checkout", "main", check=True)
        dest = os.path.join(self.root, "feat-clone")
        p = self.cgit(self.root, "clone", "--branch", "feature", "file://" + self.origin, dest)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue(os.path.isfile(os.path.join(dest, "feature.txt")))
        self.assertIn("* feature", self.cgit(dest, "branch").stdout)

    def test_clone_unknown_branch_fails(self):
        dest = os.path.join(self.root, "nope")
        p = self.cgit(self.root, "clone", "--branch", "ghost", self.origin, dest)
        self.assertEqual(p.returncode, 128)
        self.assertIn("not found", p.stderr)

    def test_clone_from_git_created_repository(self):
        gitdir = os.path.join(self.root, "gitmade")
        os.makedirs(gitdir)
        cu.git_init_repo(gitdir)
        cu.write_file(gitdir, "g.txt", "made by git\n")
        cu.git(["add", "."], gitdir, check=True)
        cu.git(["commit", "-m", "git commit"], gitdir, check=True)
        cu.git(["tag", "-a", "v1", "-m", "tag one"], gitdir, check=True)
        dest = os.path.join(self.root, "cgone")
        p = self.cgit(self.root, "clone", gitdir, dest)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(cu.read_file(dest, "g.txt"), "made by git\n")
        self.assertIn("git commit", self.cgit(dest, "log", "--oneline").stdout)
        self.assertIn("v1", self.cgit(dest, "tag").stdout)


class PushPullTest(LocalTransportCase):
    def setUp(self):
        super().setUp()
        self.bare = os.path.join(self.root, "remote.git")
        cu.git(["init", "--bare", "-b", "main", self.bare], self.root, check=True)
        self.work = os.path.join(self.root, "work")
        self.cgit(self.root, "clone", self.bare, self.work, check=True)
        cu.git(["config", "user.name", "Work User"], cwd=self.work, check=True)
        cu.git(["config", "user.email", "work@example.com"], cwd=self.work, check=True)

    def test_push_to_bare_remote_and_clone_back(self):
        cu.write_file(self.work, "new.txt", "pushed content\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "first push", check=True)
        p = self.cgit(self.work, "push", "origin", "main")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("main -> main", p.stdout)
        self.assertEqual(cu.git(["rev-parse", "refs/heads/main"], self.bare, check=True).stdout.strip(),
                         self.cgit(self.work, "rev-parse", "HEAD").stdout.strip())
        p = cu.git(["fsck", "--full"], self.bare)
        self.assertEqual(p.returncode, 0, p.stderr)
        dest = os.path.join(self.root, "second")
        p = self.cgit(self.root, "clone", self.bare, dest)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(cu.read_file(dest, "new.txt"), "pushed content\n")

    def test_push_everything_up_to_date(self):
        cu.write_file(self.work, "a.txt", "a\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "a", check=True)
        self.cgit(self.work, "push", check=True)
        p = self.cgit(self.work, "push")
        self.assertEqual(p.returncode, 0)
        self.assertIn("Everything up-to-date", p.stdout)

    def test_push_non_fast_forward_rejected_then_forced(self):
        cu.write_file(self.work, "a.txt", "a\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "a", check=True)
        self.cgit(self.work, "push", check=True)
        # another clone pushes a different commit
        other = os.path.join(self.root, "other")
        self.cgit(self.root, "clone", self.bare, other, check=True)
        cu.git(["config", "user.name", "Other"], cwd=other, check=True)
        cu.git(["config", "user.email", "other@example.com"], cwd=other, check=True)
        cu.write_file(other, "b.txt", "b\n")
        self.cgit(other, "add", ".", check=True)
        self.cgit(other, "commit", "-m", "other work", check=True)
        self.cgit(other, "push", check=True)
        # our work now diverges
        cu.write_file(self.work, "c.txt", "c\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "our work", check=True)
        p = self.cgit(self.work, "push")
        self.assertEqual(p.returncode, 1)
        self.assertIn("rejected", p.stderr)
        p = self.cgit(self.work, "push", "--force")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(cu.git(["rev-parse", "refs/heads/main"], self.bare).stdout.strip(),
                         self.cgit(self.work, "rev-parse", "HEAD").stdout.strip())

    def test_push_rejects_http_remote(self):
        self.cgit(self.work, "remote", "add", "web", "https://example.invalid/repo.git", check=True)
        p = self.cgit(self.work, "push", "web", "main")
        self.assertEqual(p.returncode, 128)
        self.assertIn("push over HTTP is not supported", p.stderr)

    def test_pull_fast_forward_and_three_way(self):
        cu.write_file(self.work, "one.txt", "one\n")
        cu.write_file(self.work, "two.txt", "line1\nline2\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "base", check=True)
        self.cgit(self.work, "push", check=True)

        second = os.path.join(self.root, "second")
        self.cgit(self.root, "clone", self.bare, second, check=True)
        cu.git(["config", "user.name", "Second"], cwd=second, check=True)
        cu.git(["config", "user.email", "second@example.com"], cwd=second, check=True)

        # second commits and pushes: work pulls a fast-forward
        cu.write_file(second, "one.txt", "one-updated\n")
        self.cgit(second, "add", ".", check=True)
        self.cgit(second, "commit", "-m", "second change", check=True)
        self.cgit(second, "push", check=True)
        p = self.cgit(self.work, "pull")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("Fast-forward", p.stdout)
        self.assertEqual(cu.read_file(self.work, "one.txt"), "one-updated\n")

        # now both sides commit different files: work pulls a true merge
        cu.write_file(self.work, "work.txt", "from work\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "work file", check=True)
        cu.write_file(second, "second2.txt", "from second\n")
        self.cgit(second, "add", ".", check=True)
        self.cgit(second, "commit", "-m", "second file", check=True)
        self.cgit(second, "push", check=True)
        p = self.cgit(self.work, "pull")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("Merge made by", p.stdout)
        self.assertEqual(cu.read_file(self.work, "second2.txt"), "from second\n")
        self.assertEqual(cu.read_file(self.work, "work.txt"), "from work\n")
        header = self.cgit(self.work, "log", "--parents", "-n", "1").stdout.strip().splitlines()[0].split()
        self.assertEqual(len(header), 4)  # commit + two parents

    def test_pull_reports_conflicts(self):
        cu.write_file(self.work, "c.txt", "base\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "base", check=True)
        self.cgit(self.work, "push", check=True)
        second = os.path.join(self.root, "second")
        self.cgit(self.root, "clone", self.bare, second, check=True)
        cu.git(["config", "user.name", "Second"], cwd=second, check=True)
        cu.git(["config", "user.email", "second@example.com"], cwd=second, check=True)
        cu.write_file(second, "c.txt", "theirs\n")
        self.cgit(second, "add", ".", check=True)
        self.cgit(second, "commit", "-m", "theirs", check=True)
        self.cgit(second, "push", check=True)
        cu.write_file(self.work, "c.txt", "ours\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "ours", check=True)
        p = self.cgit(self.work, "pull")
        self.assertEqual(p.returncode, 1)
        self.assertIn("CONFLICT", p.stdout)
        content = cu.read_file(self.work, "c.txt")
        self.assertIn("<<<<<<< HEAD", content)
        self.assertIn(">>>>>>>", content)

    def test_fetch_updates_tracking_refs(self):
        cu.write_file(self.work, "x.txt", "x\n")
        self.cgit(self.work, "add", ".", check=True)
        self.cgit(self.work, "commit", "-m", "x", check=True)
        self.cgit(self.work, "push", check=True)
        second = os.path.join(self.root, "second")
        self.cgit(self.root, "clone", self.bare, second, check=True)
        cu.git(["config", "user.name", "Second"], cwd=second, check=True)
        cu.git(["config", "user.email", "second@example.com"], cwd=second, check=True)
        cu.write_file(second, "y.txt", "y\n")
        self.cgit(second, "add", ".", check=True)
        self.cgit(second, "commit", "-m", "y", check=True)
        self.cgit(second, "push", check=True)
        p = self.cgit(self.work, "fetch")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("origin/main", p.stdout)
        self.assertEqual(self.cgit(self.work, "rev-parse", "origin/main").stdout.strip(),
                         self.cgit(second, "rev-parse", "HEAD").stdout.strip())
        self.assertIn("behind", self.cgit(self.work, "status").stdout)

    def test_push_to_non_bare_checked_out_branch_is_refused(self):
        work2 = os.path.join(self.root, "work2")
        self.cgit(self.root, "clone", self.origin, work2, check=True)
        cu.git(["config", "user.name", "Work Two"], cwd=work2, check=True)
        cu.git(["config", "user.email", "w2@example.com"], cwd=work2, check=True)
        cu.write_file(work2, "z.txt", "z\n")
        self.cgit(work2, "add", ".", check=True)
        self.cgit(work2, "commit", "-m", "z", check=True)
        p = self.cgit(work2, "push", "origin", "main")
        self.assertEqual(p.returncode, 1)
        self.assertIn("refusing to update checked out branch", p.stderr)

    def test_remote_list_and_remove(self):
        p = self.cgit(self.work, "remote", "-v")
        self.assertIn("origin", p.stdout)
        self.assertIn(self.bare, p.stdout)
        self.cgit(self.work, "remote", "add", "backup", "/tmp/nowhere.git", check=True)
        self.assertIn("backup", self.cgit(self.work, "remote").stdout)
        self.cgit(self.work, "remote", "remove", "backup", check=True)
        self.assertNotIn("backup", self.cgit(self.work, "remote").stdout)


class _GitHttpBackendHandler(BaseHTTPRequestHandler):
    project_root = ""
    backend = ""
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):  # silence test output
        pass

    def _serve(self):
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length) if length else b""
        path, _, query = self.path.partition("?")
        env = dict(os.environ)
        env.update(
            {
                "GIT_PROJECT_ROOT": self.project_root,
                "GIT_HTTP_EXPORT_ALL": "1",
                "PATH_INFO": path,
                "QUERY_STRING": query,
                "REQUEST_METHOD": self.command,
                "CONTENT_TYPE": self.headers.get("Content-Type", ""),
                "CONTENT_LENGTH": str(length),
                "REMOTE_ADDR": "127.0.0.1",
                "GIT_PROTOCOL": self.headers.get("Git-Protocol", ""),
            }
        )
        proc = subprocess.run([self.backend], input=body, capture_output=True, env=env)
        raw = proc.stdout
        head, _, payload = raw.partition(b"\r\n\r\n")
        status = 200
        headers = []
        for line in head.split(b"\r\n"):
            if line.lower().startswith(b"status:"):
                status = int(line.split()[1])
            elif b":" in line:
                k, v = line.split(b":", 1)
                headers.append((k.decode().strip(), v.decode().strip()))
        self.send_response(status)
        for k, v in headers:
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self):
        self._serve()

    def do_POST(self):
        self._serve()


class SmartHttpTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.root = cls.tmp.name
        backend = os.path.join(cu.git(["--exec-path"], cls.root, check=True).stdout.strip(), "git-http-backend")
        if not os.path.isfile(backend):
            raise unittest.SkipTest("git-http-backend not available on this machine")
        cls.backend = backend
        src = os.path.join(cls.root, "src")
        os.makedirs(src)
        cu.git_init_repo(src)
        cu.write_file(src, "hello.txt", "hello over http\n")
        cu.write_file(src, "dir/model.txt", "model\n")
        cu.git(["add", "."], src, check=True)
        cu.git(["commit", "-m", "http initial"], src, check=True)
        cu.git(["tag", "v1"], src, check=True)
        cls.bare = os.path.join(cls.root, "srv", "project.git")
        os.makedirs(os.path.dirname(cls.bare))
        cu.git(["clone", "--bare", src, cls.bare], cls.root, check=True)
        handler = type("Handler", (_GitHttpBackendHandler,), {"project_root": os.path.join(cls.root, "srv"),
                                                              "backend": backend})
        cls.server = ThreadingHTTPServer(("127.0.0.1", 0), handler)
        cls.port = cls.server.server_address[1]
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()
        cls.url = "http://127.0.0.1:%d/project.git" % cls.port

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.tmp.cleanup()

    def test_clone_over_smart_http(self):
        dest = os.path.join(self.root, "http-clone")
        p = cu.run(["clone", self.url, dest], self.root)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(cu.read_file(dest, "hello.txt"), "hello over http\n")
        self.assertEqual(cu.read_file(dest, "dir/model.txt"), "model\n")
        self.assertIn("http initial", cu.run(["log", "--oneline"], dest).stdout)
        self.assertEqual(cu.run(["status", "--short"], dest).stdout.strip(), "")
        self.assertIn("v1", cu.run(["tag"], dest).stdout)
        p = cu.git(["fsck", "--full"], dest)
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_clone_http_missing_repository_fails(self):
        dest = os.path.join(self.root, "missing-clone")
        p = cu.run(["clone", "http://127.0.0.1:%d/nope.git" % self.port, dest], self.root)
        self.assertEqual(p.returncode, 128)
        self.assertIn("fatal:", p.stderr)

    def test_clone_http_branch_selection(self):
        dest = os.path.join(self.root, "branch-clone")
        p = cu.run(["clone", "--branch", "main", self.url, dest], self.root)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue(os.path.isfile(os.path.join(dest, "hello.txt")))


if __name__ == "__main__":
    unittest.main()
