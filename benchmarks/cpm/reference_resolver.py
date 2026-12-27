#!/usr/bin/env python3
"""Reference Python resolver used as the baseline for the cpm benchmark.

It reads the same registry index and project manifest as `cpm resolve`, runs
the same backtracking search with semver ranges, and writes a lockfile-like
JSON document. No third-party packages are used.
"""
import json
import re
import sys


def parse_version(v):
    m = re.match(r"^(\d+)(?:\.(\d+))?(?:\.(\d+))?(?:-([0-9A-Za-z.-]+))?$", v.strip())
    if not m:
        raise ValueError("bad version " + v)
    return (int(m.group(1)), int(m.group(2) or 0), int(m.group(3) or 0), m.group(4) or "")


def cmp_version(a, b):
    pa, pb = parse_version(a), parse_version(b)
    for x, y in zip(pa[:3], pb[:3]):
        if x != y:
            return -1 if x < y else 1
    if pa[3] == pb[3]:
        return 0
    if pa[3] == "":
        return 1
    if pb[3] == "":
        return -1
    return -1 if pa[3] < pb[3] else 1


def parse_partial(text):
    parts = text.strip().split("-", 1)
    nums = parts[0].split(".")
    wild = []
    vals = []
    for i in range(3):
        if i < len(nums) and nums[i] not in ("x", "X", "*"):
            vals.append(int(nums[i]))
            wild.append(False)
        else:
            vals.append(0)
            wild.append(i >= len(nums) or nums[i] in ("x", "X", "*"))
    pre = parts[1] if len(parts) > 1 else ""
    return vals, wild, len(nums), pre


def satisfies(version, rng):
    v_pre = version.split("-", 1)[1] if "-" in version else ""
    if v_pre and "-" not in rng:
        return False
    for branch in rng.split("||"):
        ok = True
        toks = []
        cur = ""
        for ch in branch.replace(",", " "):
            cur += ch
        toks = cur.split()
        # join a bare operator with the following version
        merged = []
        i = 0
        while i < len(toks):
            if toks[i] in (">=", "<=", ">", "<", "^", "~", "=") and i + 1 < len(toks):
                merged.append(toks[i] + toks[i + 1])
                i += 2
            else:
                merged.append(toks[i])
                i += 1
        for tok in merged:
            if not match_one(version, tok):
                ok = False
                break
        if ok:
            return True
    return False


def match_one(version, tok):
    if tok in ("*", "x", "X", "any", "latest"):
        return True
    op = ""
    for prefix in (">=", "<=", "^", "~", ">", "<", "="):
        if tok.startswith(prefix):
            op = prefix
            tok = tok[len(prefix):]
            break
    vals, wild, count, _pre = parse_partial(tok)
    base = "%d.%d.%d" % (vals[0], vals[1], vals[2])
    if op == "=":
        if wild[0]:
            return True
        if wild[1]:
            return parse_version(version)[0] == vals[0]
        if wild[2]:
            pv = parse_version(version)
            if pv[0] != vals[0]:
                return False
            if count >= 2 and pv[1] != vals[1]:
                return False
            return True
        return cmp_version(version, base) == 0
    if op == ">=":
        return cmp_version(version, base) >= 0
    if op == ">":
        return cmp_version(version, base) > 0
    if op == "<=":
        return cmp_version(version, base) <= 0
    if op == "<":
        return cmp_version(version, base) < 0
    if op == "^":
        if cmp_version(version, base) < 0:
            return False
        if vals[0] > 0:
            upper = "%d.0.0" % (vals[0] + 1)
        elif count >= 2 and vals[1] > 0:
            upper = "0.%d.0" % (vals[1] + 1)
        elif count >= 3:
            upper = "0.%d.%d" % (vals[1], vals[2] + 1)
        elif count >= 2:
            upper = "0.%d.0" % (vals[1] + 1)
        else:
            upper = "%d.0.0" % (vals[0] + 1)
        return cmp_version(version, upper) < 0
    if op == "~":
        if cmp_version(version, base) < 0:
            return False
        if count >= 2:
            upper = "%d.%d.0" % (vals[0], vals[1] + 1)
        else:
            upper = "%d.0.0" % (vals[0] + 1)
        return cmp_version(version, upper) < 0
    return False


def resolve(index, manifest):
    packages = index["packages"]
    selected = {}
    fail = [None]

    def solve(reqs, pos):
        if pos >= len(reqs):
            return True
        name, rng, requester = reqs[pos]
        if name in selected:
            ver = selected[name]
            if satisfies(ver, rng):
                return solve(reqs, pos + 1)
            fail[0] = "version conflict on %s: %s does not satisfy %s" % (name, ver, rng)
            return False
        pkg = packages.get(name)
        if not pkg:
            fail[0] = "package '%s' not found in registry (required by %s)" % (name, requester)
            return False
        versions = sorted(pkg["versions"].keys(), key=lambda v: parse_version(v), reverse=True)
        for ver in versions:
            if not satisfies(ver, rng):
                continue
            selected[name] = ver
            entry = pkg["versions"][ver]
            new_reqs = list(reqs)
            for dn, dr in (entry.get("dependencies") or {}).items():
                new_reqs.append((dn, dr, "%s %s" % (name, ver)))
            if solve(new_reqs, pos + 1):
                return True
            del selected[name]
        fail[0] = "no version of %s satisfies %s (required by %s)" % (name, rng, requester)
        return False

    root = "%s %s" % (manifest["name"], manifest["version"])
    reqs = [(n, r, root) for n, r in (manifest.get("dependencies") or {}).items()]
    if not solve(reqs, 0):
        raise RuntimeError(fail[0])
    pkgs = []
    for name in sorted(selected):
        ver = selected[name]
        entry = packages[name]["versions"][ver]
        pkgs.append(
            {
                "name": name,
                "version": ver,
                "source": entry.get("tarball", ""),
                "integrity": entry.get("integrity", ""),
                "dependencies": entry.get("dependencies") or {},
            }
        )
    return {"lockfile_version": 1, "packages": pkgs}


def main(argv):
    index = json.load(open(argv[1], encoding="utf-8"))
    manifest = json.load(open(argv[2], encoding="utf-8"))
    result = resolve(index, manifest)
    with open(argv[3], "w", encoding="utf-8") as fh:
        json.dump(result, fh, indent=2)
        fh.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
