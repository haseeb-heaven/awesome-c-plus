import subprocess
import unittest
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[1]
BIN = PROJECT / "bin" / "hello"


class HelloCPlusTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(res.stdout + res.stderr)

    def test_greets_and_doubles(self):
        res = subprocess.run([str(BIN)], capture_output=True, text=True)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn("Hello, cstudio! Welcome to C+.", res.stdout)
        self.assertIn("2 * 21 = 42", res.stdout)


if __name__ == "__main__":
    unittest.main()
