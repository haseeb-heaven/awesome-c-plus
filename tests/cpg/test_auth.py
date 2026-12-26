"""Authentication tests: trust, md5, SCRAM-SHA-256 (positive + negative)."""
import subprocess
import unittest

from harness import CpgServer, PgError, ensure_built, run_cli


class AuthTests(unittest.TestCase):
    def test_trust_accepts_any_user(self):
        with CpgServer(auth="trust") as srv:
            c = srv.connect(user="anybody")
            self.assertEqual(c.scalar("SELECT 1"), "1")
            c.close()

    def test_md5_valid_password(self):
        with CpgServer(auth="md5", users=["alice:s3cret"]) as srv:
            c = srv.connect(user="alice", password="s3cret")
            self.assertEqual(c.scalar("SELECT 1"), "1")
            c.close()
            with self.assertRaises(PgError) as ctx:
                srv.connect(user="bob", password="other")  # unknown user must fail even with password
            self.assertEqual(ctx.exception.code, "28P01")

    def test_md5_wrong_password_rejected(self):
        with CpgServer(auth="md5", users=["alice:s3cret"]) as srv:
            with self.assertRaises(PgError) as ctx:
                srv.connect(user="alice", password="wrong")
            self.assertEqual(ctx.exception.code, "28P01")
            self.assertIn("password authentication failed", ctx.exception.message)

    def test_md5_unknown_user_rejected(self):
        with CpgServer(auth="md5", users=["alice:s3cret"]) as srv:
            with self.assertRaises(PgError) as ctx:
                srv.connect(user="carol", password="s3cret")
            self.assertEqual(ctx.exception.code, "28P01")

    def test_scram_valid_password(self):
        with CpgServer(auth="scram-sha-256", users=["alice:s3cret", "bob:hunter2"]) as srv:
            c = srv.connect(user="alice", password="s3cret")
            self.assertEqual(c.scalar("SELECT 'scram-ok'"), "scram-ok")
            c.close()
            c = srv.connect(user="bob", password="hunter2")
            self.assertEqual(c.scalar("SELECT 2"), "2")
            c.close()

    def test_scram_wrong_password_rejected(self):
        with CpgServer(auth="scram-sha-256", users=["alice:s3cret"]) as srv:
            with self.assertRaises(PgError) as ctx:
                srv.connect(user="alice", password="s3creT")
            self.assertEqual(ctx.exception.code, "28P01")

    def test_scram_unknown_user_rejected(self):
        with CpgServer(auth="scram-sha-256", users=["alice:s3cret"]) as srv:
            with self.assertRaises(PgError) as ctx:
                srv.connect(user="mallory", password="s3cret")
            self.assertEqual(ctx.exception.code, "28P01")

    def test_md5_password_with_colon_and_special_chars(self):
        with CpgServer(auth="md5", users=["alice:p:a:s:s"]) as srv:
            c = srv.connect(user="alice", password="p:a:s:s")
            self.assertEqual(c.scalar("SELECT 1"), "1")
            c.close()

    def test_server_refuses_auth_without_users(self):
        binary = ensure_built()
        r = subprocess.run([binary, "serve", "--auth", "md5", "--port", "0", "--data", "/tmp/cpg-auth-test-nousers"],
                           capture_output=True, text=True, timeout=10)
        self.assertEqual(r.returncode, 2)
        self.assertIn("--user", r.stderr)

    def test_server_refuses_unknown_auth_method(self):
        binary = ensure_built()
        r = subprocess.run([binary, "serve", "--auth", "ldap", "--port", "0"], capture_output=True, text=True, timeout=10)
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown auth method", r.stderr)

    def test_cli_against_md5_server(self):
        ensure_built()
        with CpgServer(auth="md5", users=["alice:s3cret"]) as srv:
            r = run_cli(["-h", "127.0.0.1", "-p", str(srv.port), "-U", "alice", "-c", "SELECT 42"],
                        env={"CPGPASSWORD": "s3cret"})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("42", r.stdout)
            r = run_cli(["-h", "127.0.0.1", "-p", str(srv.port), "-U", "alice", "-c", "SELECT 42"],
                        env={"CPGPASSWORD": "bad"})
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("authentication failed", r.stderr)

    def test_cli_against_scram_server(self):
        ensure_built()
        with CpgServer(auth="scram-sha-256", users=["alice:s3cret"]) as srv:
            r = run_cli(["-h", "127.0.0.1", "-p", str(srv.port), "-U", "alice", "-c", "SELECT 'cli-scram'"],
                        env={"CPGPASSWORD": "s3cret"})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("cli-scram", r.stdout)
            r = run_cli(["-h", "127.0.0.1", "-p", str(srv.port), "-U", "alice", "-c", "SELECT 1"],
                        env={"CPGPASSWORD": "wrong"})
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("authentication failed", r.stderr)

    def test_show_auth_method(self):
        with CpgServer(auth="scram-sha-256", users=["a:b"]) as srv:
            c = srv.connect(user="a", password="b")
            self.assertEqual(c.scalar("SHOW auth_method"), "scram-sha-256")
            c.close()
        with CpgServer(auth="md5", users=["a:b"]) as srv:
            c = srv.connect(user="a", password="b")
            self.assertEqual(c.scalar("SHOW auth_method"), "md5")
            c.close()


if __name__ == "__main__":
    unittest.main()
