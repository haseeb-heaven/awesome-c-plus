#!/usr/bin/env python3
"""Bounded, seeded CLI-argument fuzz for cgrep/cfd/cdu.

Runs each tool over pseudo-random argument vectors against a small fixture
tree and fails on a crash, timeout, unexpected exit status, or sanitizer
report. Deterministic for a given seed, so it is safe as a small CI gate.
"""
import os
import random
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.environ.get("BIN_DIR", os.path.join(ROOT, "build"))

TOKENS = [
    "", "-", "--", "-n", "-i", "-F", "-w", "-x", "-v", "-c", "-l", "-o",
    "-a", "-A", "-B", "-C", "-m", "-e", "--files", "--hidden", "--no-ignore",
    "--vimgrep", "--column", "--type-list", "-t", "-T", "-g", "-S", "-d",
    "-E", "-p", "-L", "-q", "-0", "--json", "--flat", "--paths-only",
    "--top", "--min-bytes", "--max-depth", "--block-size", "--exclude",
    "--exclude-caches", "--sort", "--bogus", "-z", "0", "1", "-1",
    "999999999999999999999999", "abc", "*.txt", "a.txt", "fx", "missing",
    "(", "[", "\\", "a", "needle",
]


def make_fixture(root):
    os.makedirs(os.path.join(root, "fx", "sub"), exist_ok=True)
    with open(os.path.join(root, "fx", "a.txt"), "w") as fh:
        fh.write("needle\nline\n")
    with open(os.path.join(root, "fx", "sub", "b.log"), "wb") as fh:
        fh.write(b"\x00needle\n")
    os.symlink("a.txt", os.path.join(root, "fx", "link"))


def main():
    seed = int(sys.argv[1]) if len(sys.argv) > 1 else 80
    rng = random.Random(seed)
    failures = 0
    checked = 0
    with tempfile.TemporaryDirectory(prefix="cplu80-fuzz-") as tmp:
        make_fixture(tmp)
        for tool in ("cgrep", "cfd", "cdu"):
            binary = os.path.join(BIN, tool)
            if not os.path.isfile(binary):
                print(f"fuzz_cli: missing {binary}", file=sys.stderr)
                return 2
            for _ in range(80):
                argv = [rng.choice(TOKENS) for _ in range(rng.randint(0, 5))]
                checked += 1
                try:
                    proc = subprocess.run(
                        [binary, *argv],
                        cwd=tmp,
                        stdin=subprocess.DEVNULL,
                        stdout=subprocess.PIPE,
                        stderr=subprocess.PIPE,
                        timeout=3,
                    )
                except subprocess.TimeoutExpired:
                    failures += 1
                    print(f"TIMEOUT {tool} {argv!r}")
                    continue
                err = proc.stderr.decode("utf-8", "replace")
                if proc.returncode not in (0, 1, 2):
                    failures += 1
                    print(f"EXIT {proc.returncode} {tool} {argv!r}: {err[:160]}")
                if "AddressSanitizer" in err or "runtime error:" in err:
                    failures += 1
                    print(f"SANITIZER {tool} {argv!r}: {err[:160]}")
    print(f"FUZZ_CLI {checked} runs {failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
