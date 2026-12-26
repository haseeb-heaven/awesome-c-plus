"""Shared harness for the Fleam IDE end-to-end tests.

Drives the real binary through its headless JSON-line protocol so the same
App the SDL3 window runs is exercised without a display.
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "fleam-ide"
BIN = PROJECT / "bin" / "fleam-ide"
DEMO = PROJECT / "examples" / "fleam-demo"
SDK = pathlib.Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0"


def binary():
    if not BIN.exists():
        raise AssertionError("fleam-ide is not built; run apps/fleam-ide/build.sh or scripts/build-all.sh fleam-ide")
    return BIN


def env_with_tools():
    env = dict(os.environ)
    parts = []
    if (SDK / "bin" / "c+").exists():
        parts.append(str(SDK / "bin"))
    parts.append(str(pathlib.Path.home() / "bin"))
    parts.append("/opt/homebrew/bin")
    parts.append("/usr/local/bin")
    parts.append(env.get("PATH", ""))
    env["PATH"] = ":".join(p for p in parts if p)
    return env


class Session:
    """One `fleam-ide --headless` process."""

    def __init__(self, args=None, cwd=None, env=None):
        binary()
        cmd = [str(BIN), "--headless"] + list(args or [])
        self.proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            cwd=str(cwd) if cwd else None,
            env=env or env_with_tools(),
        )

    def cmd(self, line):
        if self.proc.poll() is not None:
            raise AssertionError("fleam-ide exited early: %s" % self.proc.returncode)
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        out = self.proc.stdout.readline()
        if not out:
            raise AssertionError("no JSON reply for %r" % line)
        return json.loads(out)

    def close(self):
        try:
            if self.proc.poll() is None:
                self.proc.stdin.write("quit\n")
                self.proc.stdin.flush()
                self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()


class TempProject:
    """A throw-away project folder."""

    def __init__(self):
        self.path = pathlib.Path(tempfile.mkdtemp(prefix="fleam-test-"))

    def write(self, rel, text):
        p = self.path / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
        return p

    def cleanup(self):
        shutil.rmtree(self.path, ignore_errors=True)


def copy_demo():
    dst = pathlib.Path(tempfile.mkdtemp(prefix="fleam-demo-")) / "fleam-demo"
    shutil.copytree(DEMO, dst)
    return dst


def have_lldb_dap():
    for cand in (
        "/Library/Developer/CommandLineTools/usr/bin/lldb-dap",
        "/Applications/Xcode.app/Contents/SharedFrameworks/LLDB.framework/Versions/A/Resources/lldb-dap",
        "/opt/homebrew/opt/llvm/bin/lldb-dap",
        "/usr/local/opt/llvm/bin/lldb-dap",
    ):
        if os.access(cand, os.X_OK):
            return True
    return shutil.which("lldb-dap") is not None
