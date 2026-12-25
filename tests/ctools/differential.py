#!/usr/bin/env python3
"""Differential checks for the C+ blood-tools port against Blood 0.2.1."""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OURS = os.environ.get("CTOOLS_BIN") or os.path.join(ROOT, "cli-devtools", "ctools", "bin", "ctools")
BLOOD = os.environ.get("CTOOLS_BLOOD") or os.path.expanduser(
    "~/.capy/work/blood-bin/blood-tools-0.2.1/blood-tools"
)


def run(binary, args, env=None):
    e = os.environ.copy()
    if env:
        e.update(env)
    p = subprocess.run([binary] + args, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, env=e)
    return p.returncode, p.stdout, p.stderr


def norm(text, paths):
    s = text
    for p in sorted(paths, key=len, reverse=True):
        s = s.replace(p, "DIR")
    return s


def main():
    if not os.path.isfile(OURS) or not os.path.isfile(BLOOD):
        print("missing binary", file=sys.stderr)
        return 2
    tmp = tempfile.mkdtemp(prefix="bt-diff-")
    passed = 0
    failed = 0

    def compare(name, args, env=None):
        nonlocal passed, failed
        rb, ob, eb = run(BLOOD, args, env)
        ro, oo, eo = run(OURS, args, env)
        if rb == ro and ob == oo and eb == eo:
            passed += 1
        else:
            failed += 1
            print(f"FAIL {name}: rc {rb}/{ro}")
            if ob != oo:
                print("  blood out", ob, "ours out", oo)
            if eb != eo:
                print("  blood err", eb, "ours err", eo)

    try:
        compare("help", ["--help"])
        compare("version", ["--version"])
        compare("no-command", [])
        compare("unknown-command", ["bogus"])
        compare("unknown-tool", ["shim", "zzz", "--dir", tmp])
        for shell in ("bash", "zsh", "fish"):
            compare(f"init-{shell}", ["init", shell])
            compare(f"init-{shell}-all", ["init", shell, "--all"])
        compare("init-only", ["init", "bash", "--only", "bgrep,bawk"])
        compare("init-bad-shell", ["init", "tcsh"])
        compare("init-missing", ["init"])
        compare("init-conflict", ["init", "bash", "--all", "--only", "rg"])

        # shim file contents normalized across dirs
        bd = os.path.join(tmp, "blood-shims")
        od = os.path.join(tmp, "ours-shims")
        rb, ob, eb = run(BLOOD, ["shim", "--all", "--dir", bd])
        ro, oo, eo = run(OURS, ["shim", "--all", "--dir", od])
        ok = rb == ro and norm(ob.decode(), [os.path.realpath(bd)]) == norm(oo.decode(), [os.path.realpath(od)]) and eb == eo
        if ok:
            passed += 1
        else:
            failed += 1
            print("FAIL shim-all-output")
        for name in ("rg", "fd", "du", "jq", "awk"):
            bdat = open(os.path.join(bd, name)).read().replace(os.path.realpath(bd), "DIR")
            odat = open(os.path.join(od, name)).read().replace(os.path.realpath(od), "DIR")
            if bdat == odat:
                passed += 1
            else:
                failed += 1
                print(f"FAIL shim-file-{name}")

        # no-fallback shim
        bd2 = os.path.join(tmp, "blood-nofb")
        od2 = os.path.join(tmp, "ours-nofb")
        run(BLOOD, ["shim", "rg", "--no-fallback", "--dir", bd2])
        run(OURS, ["shim", "rg", "--no-fallback", "--dir", od2])
        bdat = open(os.path.join(bd2, "rg")).read().replace(os.path.realpath(bd2), "DIR")
        odat = open(os.path.join(od2, "rg")).read().replace(os.path.realpath(od2), "DIR")
        if bdat == odat:
            passed += 1
        else:
            failed += 1
            print("FAIL shim-no-fallback-file")

        # status table/json with normalized dirs and a log file
        log = os.path.join(tmp, "fallback.log")
        with open(log, "w") as fh:
            fh.write("2024-01-01T00:00:00Z tool=rg blood=bgrep reason=exit2\n")
        for flag in ([], ["--json"]):
            rb, ob, eb = run(BLOOD, ["status"] + flag + ["--dir", bd, "--log", log])
            ro, oo, eo = run(OURS, ["status"] + flag + ["--dir", od, "--log", log])
            nb = norm(ob.decode(), [os.path.realpath(bd)])
            no = norm(oo.decode(), [os.path.realpath(od)])
            if rb == ro and nb == no and eb == eo:
                passed += 1
            else:
                failed += 1
                print("FAIL status", flag)
                print(" blood", nb)
                print(" ours ", no)

        # unshim output and errors
        compare("unshim-bad-tool", ["unshim", "zzz"])
        compare("unshim-missing-dir", ["unshim", "--dir", os.path.join(tmp, "none")])

        print(f"blood-tools differential: {passed} matched, {failed} differed")
        return 0 if failed == 0 else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
