"""End-to-end CLI tests for the psql-like `cpg` client."""
import json
import os
import pty
import select
import subprocess
import tempfile
import time
import unittest

from harness import CpgServer, ensure_built, run_cli


class CliTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = CpgServer().start()

    @classmethod
    def tearDownClass(cls):
        cls.server.cleanup()

    def conn_args(self):
        return ["-h", "127.0.0.1", "-p", str(self.server.port), "-U", "cpg"]

    def test_version(self):
        r = run_cli(["--version"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("cpg 1.0.0", r.stdout)

    def test_help(self):
        r = run_cli(["--help"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("USAGE", r.stdout)
        self.assertIn("serve", r.stdout)
        self.assertIn("--selftest", r.stdout)

    def test_unknown_option(self):
        r = run_cli(["--definitely-not-an-option"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)

    def test_single_command_table_output(self):
        r = run_cli(self.conn_args() + ["-c", "SELECT 1 AS one, 'two' AS two"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("one", r.stdout)
        self.assertIn("two", r.stdout)
        self.assertIn("1", r.stdout)
        lines = r.stdout.strip().splitlines()
        self.assertIn("+", lines[1])
        self.assertRegex(lines[1], r"^-+(\+-+)+$")

    def test_csv_output(self):
        r = run_cli(self.conn_args() + ["--csv", "-c", "SELECT 1 AS a, 'x,y' AS b"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip().splitlines(), ["a,b", '1,"x,y"'])

    def test_json_output(self):
        r = run_cli(self.conn_args() + ["--json", "-c", "SELECT 1 AS a, NULL::INT AS b"])
        # note: :: cast is unsupported; use plain NULL
        r = run_cli(self.conn_args() + ["--json", "-c", "SELECT 1 AS a, NULL AS b"])
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertEqual(data, [{"a": "1", "b": None}])

    def test_tuples_only_output(self):
        r = run_cli(self.conn_args() + ["--tuples-only", "-c", "SELECT 1 AS a UNION"])
        self.assertNotEqual(r.returncode, 0)
        r = run_cli(self.conn_args() + ["--tuples-only", "-c", "SELECT 7 AS a"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "7")

    def test_sql_error_exit_code(self):
        r = run_cli(self.conn_args() + ["-c", "SELECT * FROM no_such_table"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("ERROR:", r.stderr)
        self.assertIn("does not exist", r.stderr)

    def test_multiple_commands(self):
        r = run_cli(self.conn_args() + ["-c", "CREATE TABLE IF NOT EXISTS cli_t (id INT)", "-c", "INSERT INTO cli_t VALUES (3)", "-c", "SELECT count(*) FROM cli_t"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("count", r.stdout)
        self.assertRegex(r.stdout, r"(?m)^\s*1\s*$")
        run_cli(self.conn_args() + ["-c", "DROP TABLE cli_t"])

    def test_file_input(self):
        with tempfile.NamedTemporaryFile("w", suffix=".sql", delete=False) as f:
            f.write("CREATE TABLE file_t (id INT, name TEXT);\nINSERT INTO file_t VALUES (1, 'a'), (2, 'b');\nSELECT name FROM file_t ORDER BY id;\n")
            path = f.name
        try:
            r = run_cli(self.conn_args() + ["-f", path])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("a", r.stdout)
            self.assertIn("b", r.stdout)
            run_cli(self.conn_args() + ["-c", "DROP TABLE file_t"])
        finally:
            os.unlink(path)

    def test_missing_file(self):
        r = run_cli(self.conn_args() + ["-f", "/nonexistent/xx.sql"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("could not open", r.stderr)

    def test_stdin_script(self):
        r = run_cli(self.conn_args() + ["--tuples-only"], input_text="SELECT 2 + 2 AS sum;\n")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "4")

    def test_connection_refused(self):
        r = run_cli(["-h", "127.0.0.1", "-p", "1", "-c", "SELECT 1"], timeout=10)
        self.assertEqual(r.returncode, 1)
        self.assertIn("could not connect", r.stderr)

    def test_bad_host(self):
        r = run_cli(["-h", "no-such-host.invalid", "-p", "5432", "-c", "SELECT 1"], timeout=20)
        self.assertEqual(r.returncode, 1)

    def test_timing_flag(self):
        r = run_cli(self.conn_args() + ["--timing", "-c", "SELECT 1"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Time:", r.stderr)

    def test_interactive_meta_commands(self):
        binary = ensure_built()
        c = self.server.connect()
        c.simple("DROP TABLE IF EXISTS meta_t")
        c.simple("CREATE TABLE meta_t (id INT PRIMARY KEY, label TEXT)")
        c.close()
        pid, fd = pty.fork()
        if pid == 0:
            args = [binary] + self.conn_args()
            os.execv(binary, args)
        out = b""
        def read_some(wait=0.4):
            nonlocal out
            end = time.time() + wait
            while time.time() < end:
                r, _, _ = select.select([fd], [], [], 0.05)
                if fd in r:
                    try:
                        chunk = os.read(fd, 4096)
                    except OSError:
                        break
                    if not chunk:
                        break
                    out += chunk
        read_some(0.6)
        os.write(fd, b"\\dt\n")
        read_some(0.5)
        os.write(fd, b"\\d meta_t\n")
        read_some(0.5)
        os.write(fd, b"SELECT 'interactive-ok' AS msg;\n")
        read_some(0.5)
        os.write(fd, b"\\q\n")
        read_some(0.5)
        _, status = os.waitpid(pid, 0)
        text = out.decode("utf-8", "replace")
        self.assertIn("meta_t", text)
        self.assertIn("PRIMARY KEY", text)
        self.assertIn("interactive-ok", text)
        self.assertIn("connected to", text)
        os.close(fd)
        run_cli(self.conn_args() + ["-c", "DROP TABLE meta_t"])


if __name__ == "__main__":
    unittest.main()
