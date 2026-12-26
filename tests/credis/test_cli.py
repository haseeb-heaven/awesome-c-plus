#!/usr/bin/env python3
"""CLI-level tests for the credis binary: flags, exit codes, selftest, negative cases."""
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from resp import BIN, ensure_built  # noqa: E402


class CliTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def run_cli(self, *args, timeout=60):
        return subprocess.run([BIN] + list(args), capture_output=True, text=True, timeout=timeout)

    def test_help(self):
        r = self.run_cli("--help")
        self.assertEqual(r.returncode, 0)
        self.assertIn("Usage: credis", r.stdout)
        self.assertIn("--port", r.stdout)
        self.assertIn("--appendonly", r.stdout)
        self.assertIn("--selftest", r.stdout)
        r2 = self.run_cli("-h")
        self.assertEqual(r2.returncode, 0)

    def test_version(self):
        r = self.run_cli("--version")
        self.assertEqual(r.returncode, 0)
        self.assertIn("credis 1.0.0", r.stdout)
        self.assertIn("RESP2/RESP3", r.stdout)

    def test_selftest(self):
        r = self.run_cli("--selftest", timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        lines = [ln for ln in r.stdout.splitlines() if ln.startswith("ok ") or ln.startswith("not ok")]
        self.assertGreater(len(lines), 25)
        self.assertFalse([ln for ln in lines if ln.startswith("not ok")], r.stdout)
        self.assertIn("# passed", r.stdout)

    def test_unknown_option(self):
        r = self.run_cli("--bogus")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)

    def test_missing_directory(self):
        r = self.run_cli("--port", "0", "--dir", "/nonexistent/credis-dir-xyz")
        self.assertEqual(r.returncode, 1)
        self.assertIn("does not exist", r.stderr)

    def test_bad_appendfsync(self):
        r = self.run_cli("--appendfsync", "sometimes")
        self.assertEqual(r.returncode, 2)
        self.assertIn("appendfsync", r.stderr)

    def test_bad_databases(self):
        r = self.run_cli("--databases", "0")
        self.assertEqual(r.returncode, 2)
        self.assertIn("databases", r.stderr)
        r = self.run_cli("--databases", "9999")
        self.assertEqual(r.returncode, 2)

    def test_port_already_in_use(self):
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        s.listen(1)
        port = s.getsockname()[1]
        d = tempfile.mkdtemp(prefix="credis-cli-")
        try:
            r = self.run_cli("--port", str(port), "--dir", d)
            self.assertEqual(r.returncode, 1)
            self.assertIn("cannot listen", r.stderr)
        finally:
            s.close()
            shutil.rmtree(d, ignore_errors=True)

    def test_port_zero_prints_actual_port(self):
        d = tempfile.mkdtemp(prefix="credis-cli-")
        p = subprocess.Popen([BIN, "--port", "0", "--dir", d], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            line = p.stdout.readline()
            self.assertIn("listening on 127.0.0.1:", line)
            port = int(line.rsplit(":", 1)[1].split()[0])
            self.assertGreater(port, 0)
            s = socket.create_connection(("127.0.0.1", port), timeout=2)
            s.sendall(b"*1\r\n$4\r\nPING\r\n")
            self.assertEqual(s.recv(16), b"+PONG\r\n")
            s.close()
        finally:
            p.terminate()
            p.wait(timeout=5)
            shutil.rmtree(d, ignore_errors=True)

    def test_verbose_flag_accepted(self):
        d = tempfile.mkdtemp(prefix="credis-cli-")
        p = subprocess.Popen([BIN, "--port", "0", "--dir", d, "--verbose"], stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, text=True)
        try:
            line = p.stdout.readline()
            self.assertIn("listening on", line)
        finally:
            p.terminate()
            p.wait(timeout=5)
            shutil.rmtree(d, ignore_errors=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
