#!/usr/bin/env python3
"""End-to-end tests for the C+ blood-tools port, including fallback shims."""
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.environ.get("CTOOLS_BIN") or os.path.join(ROOT, "cli-devtools", "ctools", "bin", "ctools")
if not os.path.isfile(BIN):
    BIN = os.path.join(ROOT, "cli-devtools", "ctools", "bin", "ctools")

passed = [0]
failed = [0]


def check(name, cond, detail=""):
    if cond:
        passed[0] += 1
    else:
        failed[0] += 1
        print(f"FAIL {name} {detail}")


def run(args, env=None):
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.run([BIN] + args, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, env=e)


def write_exec(path, content):
    with open(path, "w") as fh:
        fh.write(content)
    os.chmod(path, 0o755)


def main():
    tmp = tempfile.mkdtemp(prefix="bt-test-")
    try:
        # help/version and usage errors
        r = run(["--help"])
        check("help", r.returncode == 0 and b"blood-tools - swap everyday" in r.stdout)
        r = run(["--version"])
        check("version", r.returncode == 0 and r.stdout == b"blood-tools 0.2.1\n")
        r = run([])
        check("no-cmd", r.returncode == 2 and b"missing command" in r.stderr)
        r = run(["bogus"])
        check("bad-cmd", r.returncode == 2 and b"unknown command" in r.stderr)
        r = run(["shim", "zzz", "--dir", tmp])
        check("bad-tool", r.returncode == 2 and b"unknown tool 'zzz'" in r.stderr)

        # init snippets
        r = run(["init", "bash"])
        check("init-bash", r.returncode == 0 and
              b"command -v bgrep >/dev/null 2>&1 && alias rg='bgrep'" in r.stdout and
              b"bawk" not in r.stdout)
        r = run(["init", "zsh", "--all"])
        check("init-zsh-all", r.returncode == 0 and b"alias awk='bawk'" in r.stdout and
              b"if [[ -o interactive ]]; then" in r.stdout)
        r = run(["init", "fish", "--only", "bgrep,bawk"])
        check("init-fish-only", r.returncode == 0 and
              b"alias rg bgrep" in r.stdout and b"alias awk bawk" in r.stdout and
              b"bdu" not in r.stdout)
        r = run(["init", "tcsh"])
        check("init-bad-shell", r.returncode == 2 and b"unsupported shell" in r.stderr)
        r = run(["init"])
        check("init-no-shell", r.returncode == 2 and b"missing shell" in r.stderr)
        r = run(["init", "bash", "--all", "--only", "rg"])
        check("init-both", r.returncode == 2 and b"cannot combine" in r.stderr)
        r = run(["init", "bash", "--only", "rg,bogus"])
        check("init-bad-only", r.returncode == 2 and b"unknown tool" in r.stderr)

        # shim generation
        shim_dir = os.path.join(tmp, "shims")
        r = run(["shim", "--all", "--dir", shim_dir])
        check("shim-all", r.returncode == 0 and b"installed 5 shim(s)" in r.stdout)
        for name in ("rg", "fd", "du", "jq", "awk"):
            path = os.path.join(shim_dir, name)
            check(f"shim-{name}-exists", os.path.isfile(path))
            check(f"shim-{name}-exec", bool(os.stat(path).st_mode & stat.S_IXUSR))
            data = open(path).read()
            check(f"shim-{name}-header", "# blood-tools-shim v1" in data)
        jq_data = open(os.path.join(shim_dir, "jq")).read()
        check("shim-jq-exit3", 'elif [ "$rc" -eq 3 ]; then' in jq_data)
        rg_data = open(os.path.join(shim_dir, "rg")).read()
        check("shim-rg-aliases", "blood='bgrep'" in rg_data and "tool='rg'" in rg_data)

        # default selection and blood-name aliases
        d2 = os.path.join(tmp, "default")
        r = run(["shim", "--dir", d2])
        check("shim-default", r.returncode == 0 and
              sorted(os.listdir(d2)) == ["du", "fd", "rg"])
        d3 = os.path.join(tmp, "aliases")
        r = run(["shim", "bgrep", "bjq", "--dir", d3])
        check("shim-aliases", r.returncode == 0 and sorted(os.listdir(d3)) == ["jq", "rg"])

        # no-fallback shim has no fallback code
        d4 = os.path.join(tmp, "nofb")
        r = run(["shim", "rg", "--no-fallback", "--dir", d4])
        data = open(os.path.join(d4, "rg")).read()
        check("shim-no-fallback", r.returncode == 0 and "shim_fallback()" not in data and
              'exec "$blood_path" "$@"' in data)

        # status table and json
        log = os.path.join(tmp, "fallback.log")
        with open(log, "w") as fh:
            fh.write("2024-01-01T00:00:00Z tool=rg blood=bgrep reason=exit2\n")
            fh.write("2024-01-01T00:00:00Z tool=jq blood=bjq reason=missing\n")
        r = run(["status", "--dir", shim_dir, "--log", log])
        text = r.stdout.decode()
        check("status-table", r.returncode == 0 and
              "TOOL  BLOOD  TIER" in text and "yes              0" in text and
              "yes              1" in text and "preview" in text)
        r = run(["status", "--json", "--dir", shim_dir, "--log", log])
        check("status-json", r.returncode == 0 and b'"version": "0.2.1"' in r.stdout and
              b'"fallbacks": 1' in r.stdout and b'"shimmed": true' in r.stdout)
        r = run(["status", "--dir", shim_dir, "--log", os.path.join(tmp, "missing.log")])
        check("status-missing-log", r.returncode == 0 and b"FALLBACKS" in r.stdout)

        # installed detection from PATH
        fake_bin = os.path.join(tmp, "bin")
        os.makedirs(fake_bin)
        write_exec(os.path.join(fake_bin, "bgrep"), "#!/bin/sh\nexit 0\n")
        r = run(["status", "--json", "--dir", shim_dir, "--log", log],
                {"PATH": fake_bin + ":" + os.environ.get("PATH", "")})
        check("status-installed", r.returncode == 0 and b'"installed": true' in r.stdout)

        # unshim
        r = run(["unshim", "rg", "--dir", shim_dir])
        check("unshim-one", r.returncode == 0 and b"removed 1 shim(s)" in r.stdout and
              not os.path.exists(os.path.join(shim_dir, "rg")))
        r = run(["unshim", "--all", "--dir", shim_dir])
        check("unshim-all", r.returncode == 0 and os.listdir(shim_dir) == [])
        r = run(["unshim", "--dir", os.path.join(tmp, "does-not-exist")])
        check("unshim-missing-dir", r.returncode == 0 and b"no shim dir" in r.stderr)
        r = run(["unshim", "bogus", "--dir", shim_dir])
        check("unshim-bad-tool", r.returncode == 2 and b"unknown tool" in r.stderr)

        # shim write failure (a regular file blocks the directory)
        blocker = os.path.join(tmp, "blocker")
        with open(blocker, "w") as fh:
            fh.write("x")
        r = run(["shim", "rg", "--dir", os.path.join(blocker, "child")])
        check("shim-write-fail", r.returncode == 1 and b"cannot write" in r.stderr)

        # fallback behavior of generated shims
        fb_shim_dir = os.path.join(tmp, "fb-shims")
        run(["shim", "--all", "--dir", fb_shim_dir])
        fb_bin = os.path.join(tmp, "fb-bin")
        os.makedirs(fb_bin)
        write_exec(os.path.join(fb_bin, "bgrep"),
                   "#!/bin/sh\necho blood-err >&2\nexit 2\n")
        write_exec(os.path.join(fb_bin, "rg"),
                   "#!/bin/sh\necho real-rg \"$@\"\n")
        write_exec(os.path.join(fb_bin, "bjq"),
                   "#!/bin/sh\necho blood-err >&2\nexit 3\n")
        write_exec(os.path.join(fb_bin, "jq"),
                   "#!/bin/sh\necho real-jq \"$@\"\n")
        write_exec(os.path.join(fb_bin, "fd"),
                   "#!/bin/sh\necho real-fd \"$@\"\n")
        log2 = os.path.join(tmp, "shim.log")
        env = {
            "PATH": fb_bin + ":/usr/bin:/bin",
            "BLOOD_SHIM_LOG": log2,
        }
        r = subprocess.run([os.path.join(fb_shim_dir, "rg"), "--flag"],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        check("fallback-exit2", r.returncode == 0 and r.stdout == b"real-rg --flag\n"
              and r.stderr == b"")
        log_text = open(log2).read()
        check("fallback-log-exit2", "tool=rg blood=bgrep reason=exit2" in log_text)

        r = subprocess.run([os.path.join(fb_shim_dir, "jq"), "--bad"],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        check("fallback-jq-exit3", r.returncode == 0 and r.stdout == b"real-jq --bad\n"
              and r.stderr == b"")
        log_text = open(log2).read()
        check("fallback-log-jq", "tool=jq blood=bjq reason=exit3" in log_text)

        r = subprocess.run([os.path.join(fb_shim_dir, "fd"), "x"],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        check("fallback-missing", r.returncode == 0 and r.stdout == b"real-fd x\n")
        log_text = open(log2).read()
        check("fallback-log-missing", "tool=fd blood=bfd reason=missing" in log_text)

        env_off = dict(env)
        env_off["BLOOD_SHIM_OFF"] = "1"
        r = subprocess.run([os.path.join(fb_shim_dir, "rg"), "y"],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env_off)
        check("fallback-off", r.returncode == 0 and r.stdout == b"real-rg y\n")

        # shim where blood succeeds keeps its stderr
        ok_bin = os.path.join(tmp, "ok-bin")
        os.makedirs(ok_bin)
        write_exec(os.path.join(ok_bin, "bgrep"),
                   "#!/bin/sh\necho ok-blood\necho ok-err >&2\nexit 0\n")
        env_ok = {
            "PATH": ok_bin + ":/usr/bin:/bin",
            "BLOOD_SHIM_LOG": log2,
        }
        r = subprocess.run([os.path.join(fb_shim_dir, "rg"), "z"],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env_ok)
        check("blood-success", r.returncode == 0 and r.stdout == b"ok-blood\n"
              and r.stderr == b"ok-err\n")

        # additional CLI option branches
        extra_tmp = os.path.join(tmp, "extra")
        os.makedirs(extra_tmp)
        r = run(["init", "--only"])
        check("init-only-missing", r.returncode == 2 and b"--only needs" in r.stderr)
        r = run(["init", "bash", "--only=rg"])
        check("init-only-equals", r.returncode == 0 and b"alias rg='bgrep'" in r.stdout)
        r = run(["init", "bash", "--bogus"])
        check("init-unknown-opt", r.returncode == 2 and b"unknown option" in r.stderr)
        r = run(["init", "bash", "zsh"])
        check("init-extra-arg", r.returncode == 2 and b"unexpected argument" in r.stderr)
        r = run(["init", "bash", "--only", ""])
        check("init-empty-only", r.returncode == 2 and b"--only needs at least one tool" in r.stderr)
        r = run(["shim", "--dir"])
        check("shim-dir-missing", r.returncode == 2 and b"--dir needs" in r.stderr)
        r = run(["shim", "--dir=" + os.path.join(extra_tmp, "eq"), "rg"])
        check("shim-dir-equals", r.returncode == 0 and
              os.path.isfile(os.path.join(extra_tmp, "eq", "rg")))
        r = run(["shim", "--bogus", "--dir", extra_tmp])
        check("shim-unknown-opt", r.returncode == 2 and b"unknown option" in r.stderr)
        r = run(["unshim", "--dir"])
        check("unshim-dir-missing", r.returncode == 2 and b"--dir needs" in r.stderr)
        r = run(["unshim", "--dir=" + os.path.join(extra_tmp, "eq"), "rg"])
        check("unshim-dir-equals", r.returncode == 0 and b"removed 1" in r.stdout)
        r = run(["unshim", "--bogus", "--dir", extra_tmp])
        check("unshim-unknown-opt", r.returncode == 2 and b"unknown option" in r.stderr)
        r = run(["status", "--dir"])
        check("status-dir-missing", r.returncode == 2 and b"--dir needs" in r.stderr)
        r = run(["status", "--dir=" + extra_tmp])
        check("status-dir-equals", r.returncode == 0 and b"FALLBACKS" in r.stdout)
        r = run(["status", "--log"])
        check("status-log-missing", r.returncode == 2 and b"--log needs" in r.stderr)
        r = run(["status", "--log=" + log])
        check("status-log-equals", r.returncode == 0 and b"FALLBACKS" in r.stdout)
        r = run(["status", "--bogus"])
        check("status-unknown-opt", r.returncode == 2 and b"unexpected argument" in r.stderr)

        # default HOME paths for shim/unshim/status
        fake_home = os.path.join(tmp, "home")
        os.makedirs(fake_home)
        home_env = {"HOME": fake_home}
        r = run(["shim", "rg"], env=home_env)
        check("shim-default-home", r.returncode == 0 and
              os.path.isfile(os.path.join(fake_home, ".blood", "shims", "rg")))
        r = run(["status", "--json"], env=home_env)
        check("status-default-home", r.returncode == 0 and
              ".blood/shims" in r.stdout.decode())
        r = run(["unshim", "rg"], env=home_env)
        check("unshim-default-home", r.returncode == 0 and
              not os.path.exists(os.path.join(fake_home, ".blood", "shims", "rg")))
        r = subprocess.run([BIN, "status"], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, env={"PATH": os.environ.get("PATH", "")})
        check("status-no-home", r.returncode == 0 and b"FALLBACKS" in r.stdout)
        r = subprocess.run([BIN, "status"], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, env={"HOME": fake_home})
        check("status-no-path", r.returncode == 0 and b"FALLBACKS" in r.stdout)

        # trailing slash and nested directory creation, plus empty path
        trailing = os.path.join(extra_tmp, "slash") + "/"
        r = run(["shim", "rg", "--dir", trailing])
        check("shim-trailing-slash", r.returncode == 0 and
              os.path.isfile(os.path.join(extra_tmp, "slash", "rg")))
        nested = os.path.join(extra_tmp, "a", "b", "c")
        r = run(["shim", "rg", "--dir", nested])
        check("shim-nested-dir", r.returncode == 0)
        r = run(["shim", "rg", "--dir", ""])
        check("shim-empty-dir", r.returncode == 2 and b"no shim dir" in r.stderr)
        deep = os.path.join(blocker, "child", "grand")
        r = run(["shim", "rg", "--dir", deep])
        check("shim-deep-fail", r.returncode == 1 and b"cannot write" in r.stderr)
        r = run(["unshim", "--dir", "/no/such/bt-parent/child"])
        check("unshim-abs-missing", r.returncode == 0 and b"no shim dir" in r.stderr)

        # existing directory target causes fopen failure on one shim
        bad_dir = os.path.join(tmp, "bad-target")
        os.makedirs(os.path.join(bad_dir, "awk"))
        r = run(["shim", "awk", "--dir", bad_dir])
        check("shim-target-dir", r.returncode == 1 and b"cannot write" in r.stderr)

        # symlink-safe writes unlink a symlink target before writing, so a
        # /dev/full symlink is replaced instead of writing into the device.
        # This case only exists where /dev/full is present (Linux).
        if os.path.exists("/dev/full"):
            full_dir = os.path.join(tmp, "full-dir")
            os.makedirs(full_dir)
            os.symlink("/dev/full", os.path.join(full_dir, "rg"))
            r = run(["shim", "rg", "--dir", full_dir])
            check("shim-replaces-full-symlink",
                  r.returncode == 0 and
                  not os.path.islink(os.path.join(full_dir, "rg")))

        # quoted/backslash directory path must stay valid JSON in status --json
        quote_dir = os.path.join(tmp, 'dir"quote\\back')
        os.makedirs(quote_dir)
        r = run(["shim", "rg", "--dir", quote_dir])
        check("shim-quote-dir", r.returncode == 0)
        r = run(["status", "--json", "--dir", quote_dir])
        try:
            decoded = json.loads(r.stdout.decode())
            json_ok = decoded["dir"].endswith('dir"quote\\back')
        except ValueError:
            json_ok = False
        check("status-json-escapes-path", r.returncode == 0 and json_ok)

        # shim writes replace symlinks instead of following them
        symlink_dir = os.path.join(tmp, "symlink-dir")
        os.makedirs(symlink_dir)
        symlink_target = os.path.join(tmp, "symlink-target")
        with open(symlink_target, "w") as fh:
            fh.write("original\n")
        os.symlink(symlink_target, os.path.join(symlink_dir, "rg"))
        r = run(["shim", "rg", "--dir", symlink_dir])
        check("shim-replaces-symlink", r.returncode == 0 and
              not os.path.islink(os.path.join(symlink_dir, "rg")) and
              open(symlink_target).read() == "original\n")

        # no HOME env reports the missing shim dir like Blood
        clean_env = {"PATH": os.environ.get("PATH", "")}
        r = subprocess.run([BIN, "shim", "rg"], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, env=clean_env, cwd=tmp)
        check("shim-no-home", r.returncode == 2 and b"no shim dir" in r.stderr)
        r = subprocess.run([BIN, "unshim", "rg"], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, env=clean_env, cwd=tmp)
        check("unshim-no-home", r.returncode == 2 and b"no shim dir" in r.stderr)
        r = subprocess.run([BIN, "status"], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, env=clean_env, cwd=tmp)
        check("status-no-home-cwd", r.returncode == 0 and b"FALLBACKS" in r.stdout)
        r = subprocess.run([BIN, "status", "--json"], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, env=clean_env, cwd=tmp)
        try:
            j = json.loads(r.stdout.decode())
            json_ok = j["dir"] == "" and j["log"] == ""
        except ValueError:
            json_ok = False
        check("status-no-home-json", r.returncode == 0 and json_ok)

        # long --only token longer than local buffer
        r = run(["init", "bash", "--only", "x" * 80])
        check("init-long-only", r.returncode == 2 and b"unknown tool" in r.stderr)


        closed = subprocess.run(["sh", "-c", f"'{BIN}' --help 1>&-"],
                                stderr=subprocess.PIPE)
        check("closed-stdout", closed.returncode == 1)

        print(f"blood-tools tests: {passed[0]} passed, {failed[0]} failed")
        return 0 if failed[0] == 0 else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
