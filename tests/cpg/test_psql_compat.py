"""Interoperability tests with the real PostgreSQL 16 psql client.

Skipped when `psql` is not installed. These prove the wire implementation is
not merely self-consistent: an unmodified PostgreSQL client speaks to cpg.
"""
import shutil
import subprocess
import unittest

from harness import CpgServer

PSQL = shutil.which("psql")


@unittest.skipUnless(PSQL, "psql client not installed")
class PsqlCompatTests(unittest.TestCase):
    def psql(self, srv, args, env=None, input_text=None):
        e = {"PATH": "/usr/bin:/bin:/usr/local/bin:/opt/homebrew/bin", "PGSSLMODE": "disable", "PGCONNECT_TIMEOUT": "5"}
        if env:
            e.update(env)
        return subprocess.run(
            [PSQL, "-h", "127.0.0.1", "-p", str(srv.port), "-X", "-v", "ON_ERROR_STOP=1"] + args,
            capture_output=True, text=True, env=e, input=input_text, timeout=20)

    def test_psql_select_trust(self):
        with CpgServer(auth="trust") as srv:
            r = self.psql(srv, ["-U", "cpg", "-d", "cpg", "-At", "-c", "SELECT 1 + 1"])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), "2")

    def test_psql_session_script(self):
        with CpgServer(auth="trust") as srv:
            script = """
CREATE TABLE pg_people (id INT PRIMARY KEY, name TEXT, score INT);
INSERT INTO pg_people VALUES (1, 'ada', 99), (2, 'grace', 97), (3, 'linus', 90);
SELECT count(*) FROM pg_people;
BEGIN;
UPDATE pg_people SET score = 100 WHERE id = 1;
ROLLBACK;
SELECT score FROM pg_people WHERE id = 1;
SELECT name FROM pg_people WHERE score >= 95 ORDER BY score DESC;
"""
            r = self.psql(srv, ["-U", "cpg", "-d", "cpg", "-At", "-q", "-f", "-"], input_text=script)
            self.assertEqual(r.returncode, 0, r.stderr)
            lines = [l for l in r.stdout.strip().splitlines() if l]
            self.assertEqual(lines, ["3", "99", "ada", "grace"])

    def test_psql_aligned_output(self):
        with CpgServer(auth="trust") as srv:
            r = self.psql(srv, ["-U", "cpg", "-d", "cpg", "-c", "SELECT 1 AS n, 'hello' AS greeting"])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("greeting", r.stdout)
            self.assertIn("hello", r.stdout)
            self.assertRegex(r.stdout, r"\(\d+ rows?\)")

    def test_psql_md5_auth(self):
        with CpgServer(auth="md5", users=["haseeb:topsecret"]) as srv:
            r = self.psql(srv, ["-U", "haseeb", "-d", "cpg", "-At", "-c", "SELECT 'md5-ok'"], env={"PGPASSWORD": "topsecret"})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), "md5-ok")
            r = self.psql(srv, ["-U", "haseeb", "-d", "cpg", "-At", "-c", "SELECT 1"], env={"PGPASSWORD": "wrong"})
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("password authentication failed", r.stderr)

    def test_psql_scram_auth(self):
        with CpgServer(auth="scram-sha-256", users=["haseeb:topsecret"]) as srv:
            r = self.psql(srv, ["-U", "haseeb", "-d", "cpg", "-At", "-c", "SELECT 'scram-ok'"], env={"PGPASSWORD": "topsecret"})
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), "scram-ok")
            r = self.psql(srv, ["-U", "haseeb", "-d", "cpg", "-At", "-c", "SELECT 1"], env={"PGPASSWORD": "nope"})
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("password authentication failed", r.stderr)

    def test_psql_extended_prepared_statements(self):
        with CpgServer(auth="trust") as srv:
            script = """
CREATE TABLE ext_pg (id INT PRIMARY KEY, v TEXT);
INSERT INTO ext_pg VALUES (1,'one'),(2,'two');
PREPARE q (INT) AS SELECT v FROM ext_pg WHERE id = $1;
EXECUTE q(1);
EXECUTE q(2);
DEALLOCATE q;
"""
            r = self.psql(srv, ["-U", "cpg", "-d", "cpg", "-At", "-q", "-f", "-"], input_text=script)
            self.assertEqual(r.returncode, 0, r.stderr)
            lines = [l for l in r.stdout.strip().splitlines() if l and l in ("one", "two")]
            self.assertEqual(lines, ["one", "two"])

    def test_psql_reports_sqlstate_on_error(self):
        with CpgServer(auth="trust") as srv:
            r = self.psql(srv, ["-U", "cpg", "-d", "cpg", "-c", "SELECT * FROM missing_table"])
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("does not exist", r.stderr)

    def test_psql_version_query(self):
        with CpgServer(auth="trust") as srv:
            r = self.psql(srv, ["-U", "cpg", "-d", "cpg", "-At", "-c", "SHOW server_version"])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("16.0", r.stdout)


if __name__ == "__main__":
    unittest.main()
