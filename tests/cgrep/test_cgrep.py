#!/usr/bin/env python3
"""End-to-end tests for the C+ cgrep port (shared CLI-port suite)."""
import os
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PORTS = ("cgrep", "cfd", "cdu")


def ensure_built():
    for port in PORTS:
        proj = os.path.join(ROOT, "cli-devtools", port)
        if not os.path.exists(os.path.join(proj, "bin", port)):
            subprocess.run(["bash", "build.sh"], cwd=proj, check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class CgrepTests(unittest.TestCase):
    def test_e2e_suite(self):
        ensure_built()
        with tempfile.TemporaryDirectory() as bindir:
            for port in PORTS:
                os.symlink(os.path.join(ROOT, "cli-devtools", port, "bin", port),
                           os.path.join(bindir, port))
            env = dict(os.environ, CLI_BIN_DIR=bindir)
            r = subprocess.run(["sh", os.path.join(HERE, "cli_suite.sh")],
                               env=env, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True, timeout=600)
            self.assertEqual(r.returncode, 0,
                             r.stdout[-4000:] + r.stderr[-2000:])
            self.assertRegex(r.stdout, r"CLI_TOOL_TESTS \d+ \d+ 0")


if __name__ == "__main__":
    unittest.main()
