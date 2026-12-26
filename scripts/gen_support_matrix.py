#!/usr/bin/env python3
"""Generate docs/PLATFORM_SUPPORT_MATRIX.md from the repository and the macOS dist binaries.

The table is derived from what the build scripts actually do, not from what the
READMEs claim: `build.sh` OS gates and flags, `build.ps1` behaviour, `web/wasm/`
outputs, committed `dist/` binaries, and `otool -L` linkage of those binaries.

Usage:
    python3 scripts/gen_support_matrix.py            # write the doc
    python3 scripts/gen_support_matrix.py --check    # exit 1 if the doc is stale
"""

from __future__ import annotations

import collections
import glob
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "docs", "PLATFORM_SUPPORT_MATRIX.md")
SKIP = {("apps", "demos"), ("apps", "tools"), ("games", "common")}


def projects():
    found = []
    for group in ("apps", "games"):
        for path in sorted(glob.glob(os.path.join(ROOT, group, "*/"))):
            name = os.path.basename(path.rstrip("/"))
            if (group, name) in SKIP:
                continue
            if os.path.exists(os.path.join(path, "build.sh")):
                found.append((group, name, path))
    return found


def build_sh_facts(path):
    script = os.path.join(path, "build.sh")
    text = open(script, encoding="utf-8", errors="replace").read() if os.path.exists(script) else ""
    flags = {
        "--no-werror": "--no-werror" in text,
        "--default": "--default" in text,
        "--strict": re.search(r"^\s*\"?\$?\{?CPLUS.*--strict", text, re.M) is not None
        or re.search(r"c\+ build[^\n]*--strict", text) is not None,
        "--sanitize=none": "--sanitize=none" in text,
    }
    gated = bool(
        re.search(r'uname -s\)"?\s*!=\s*"?Darwin"?', text)
        or re.search(r'"?\$\(uname -s\)"?\s*!=\s*"?Darwin"?', text)
    )
    return text, flags, gated


def linux_support(text, gated):
    if gated:
        return "macOS only (build.sh exits on non-Darwin)"
    low = text.lower()
    needs = []
    if "sdl3" in low:
        needs.append("SDL3")
    if "pkg-config" in low or "openssl" in low:
        needs.append("system dev libs")
    if "zlib" in low and "SDL3" not in needs:
        needs.append("zlib")
    if "/opt/homebrew" in text:
        return "source; Homebrew paths hard-coded" + (f" (+{', '.join(needs)})" if needs else "")
    if needs:
        return "source; needs " + ", ".join(needs)
    return "source-portable"


def windows_support(path):
    ps1 = os.path.join(path, "build.ps1")
    if not os.path.exists(ps1):
        return "missing"
    text = open(ps1, encoding="utf-8", errors="replace").read()
    body = "\n".join(line for line in text.splitlines() if not line.strip().startswith("#")).lower()
    builds = bool(re.search(r"&\s*\"?c\+(\.exe)?\s+build|&\s*\"?\$cplus|&\s*\"?\$c\b|\$cplus\s+build|\$c\s+build|invoke-expression", body))
    if builds:
        return "functional script (untested)"
    if re.search(r"write-host[^\n]*c\+ build", body) and re.search(r"exit\s+0", body):
        return "recipe only (exit 0, untested)"
    return "documented unsupported"


def wasm_outputs(name):
    files = glob.glob(os.path.join(ROOT, "web", "wasm", f"{name}*.wasm"))
    return ", ".join(sorted(os.path.basename(f) for f in files)) or "—"


def runtime_deps(group, name, path):
    binary = os.path.join(path, "dist", f"{name}-macos-arm64")
    if not os.path.exists(binary):
        return None
    out = subprocess.run(["otool", "-L", binary], capture_output=True, text=True).stdout
    libs = [line.strip().split(" (")[0] for line in out.splitlines()[1:]]
    return [lib for lib in libs if not lib.startswith(("/usr/lib/", "/System/"))]


def render():
    rows = projects()
    data = []
    dep_counts = collections.Counter()
    for group, name, path in rows:
        text, flags, gated = build_sh_facts(path)
        deps = runtime_deps(group, name, path)
        if deps:
            for dep in deps:
                dep_counts[dep] += 1
        data.append(
            {
                "group": group,
                "name": name,
                "dist": os.path.exists(os.path.join(path, "dist", f"{name}-macos-arm64")),
                "flags": flags,
                "linux": linux_support(text, gated),
                "windows": windows_support(path),
                "wasm": wasm_outputs(name),
                "deps": deps,
            }
        )

    total = len(data)
    dist = sum(1 for d in data if d["dist"])
    win = collections.Counter(d["windows"] for d in data)
    flag_counts = {flag: sum(1 for d in data if d["flags"][flag]) for flag in ("--no-werror", "--default", "--strict", "--sanitize=none")}
    mac_only = [d["name"] for d in data if d["linux"].startswith("macOS only")]
    wasm = [d["name"] for d in data if d["wasm"] != "—"]
    non_system = [d["name"] for d in data if d["deps"]]

    lines = []
    a = lines.append
    a("# Platform Support Matrix")
    a("")
    a("Generated from the repository by `scripts/gen_support_matrix.py` — do not edit by hand;")
    a("re-run the script after touching a `build.sh`, `build.ps1`, `web/wasm/` or a `dist/` binary.")
    a("")
    a(f"- **Projects:** {total} ({sum(1 for d in data if d['group'] == 'apps')} under `apps/`, {sum(1 for d in data if d['group'] == 'games')} under `games/`).")
    a(f"- **macOS arm64:** {dist}/{total} have a committed `dist/<project>-macos-arm64` release build.")
    a(f"- **Linux:** only {', '.join(f'`{n}`' for n in mac_only)} are blocked by a Darwin gate in `build.sh`; every other script is source-portable or needs the documented dev libraries. No Linux binary is built or tested by this repository's default CI, so Linux support is *source-level*, not verified release output — except for the assets listed on the current GitHub release.")
    a(f"- **Windows:** no Windows C+ compiler exists for v0.3.3-alpha, so no Windows binary is shipped. `build.ps1`: {win.get('functional script (untested)', 0)} functional (untested), {win.get('recipe only (exit 0, untested)', 0)} print a build recipe and exit 0 without building, {win.get('documented unsupported', 0)} documented unsupported, {win.get('missing', 0)} missing.")
    a(f"- **WASM:** {len(wasm)} browser builds — {', '.join(f'`{n}`' for n in wasm)} (see `web/build-wasm.sh`). These go through the lowering-only pipeline: C+ static analysis and `--strict` do not run on the WASM path.")
    a(f"- **Runtime linkage:** {dist - len(non_system)}/{dist} committed macOS binaries link only system libraries; {len(non_system)} link Homebrew libraries (table below).")
    a("")
    a("## Build flags actually used by `build.sh`")
    a("")
    a("| Flag | Scripts | Meaning |")
    a("| --- | ---: | --- |")
    a(f"| `--no-werror` | {flag_counts['--no-werror']} | Warnings are non-fatal for this build (the compiler's `[CPLUS-*]` diagnostics become warnings). |")
    a(f"| `--default` | {flag_counts['--default']} | Explicit DEFAULT mode (report proven errors; warn on unverified operations). |")
    a(f"| `--strict` | {flag_counts['--strict']} | Fail-closed mode is not used by any build script. |")
    a(f"| `--sanitize=none` | {flag_counts['--sanitize=none']} | Drops the dynamic sanitizer runtime so binaries run without a matching LLVM dylib. |")
    a("")
    a("See [SAFETY_GUARANTEES.md](SAFETY_GUARANTEES.md) for what these flags do and do not guarantee.")
    a("")
    a("## Matrix")
    a("")
    a("| Project | Group | macOS arm64 dist | Linux (source) | Windows (`build.ps1`) | WASM | Non-system macOS runtime deps |")
    a("| --- | --- | --- | --- | --- | --- | --- |")
    for d in data:
        deps = ", ".join(f"`{os.path.basename(x)}`" for x in d["deps"]) if d["deps"] else "—"
        a(f"| `{d['name']}` | {d['group']} | {'yes' if d['dist'] else 'no'} | {d['linux']} | {d['windows']} | {d['wasm']} | {deps} |")
    a("")
    a("## Homebrew libraries linked by committed macOS binaries")
    a("")
    if dep_counts:
        a("| Library | Binaries |")
        a("| --- | ---: |")
        for lib, count in dep_counts.most_common():
            a(f"| `{lib}` | {count} |")
    else:
        a("None — every committed binary links only system libraries.")
    a("")
    a("Install the libraries the windowed apps need with `brew install sdl3`; the OpenSSL/libcurl and")
    a("UBSan runtime lines are specific to the projects listed above (see the matrix).")
    a("")
    return "\n".join(lines) + "\n"


def main():
    doc = render()
    if "--check" in sys.argv:
        current = open(OUT, encoding="utf-8").read() if os.path.exists(OUT) else ""
        if current != doc:
            print(f"{OUT} is stale; run python3 scripts/gen_support_matrix.py", file=sys.stderr)
            sys.exit(1)
        print("platform support matrix is up to date")
        return
    with tempfile.NamedTemporaryFile("w", delete=False, encoding="utf-8", dir=os.path.dirname(OUT)) as handle:
        handle.write(doc)
        temp = handle.name
    os.replace(temp, OUT)
    print(f"wrote {os.path.relpath(OUT, ROOT)}")


if __name__ == "__main__":
    main()
