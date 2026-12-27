#!/usr/bin/env python3
"""cpm benchmarks: dependency resolution vs the Python reference resolver,
and package packing vs system tar.

Usage: python3 benchmarks/cpm/bench.py [--json out.json]
"""
import argparse
import hashlib
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CPM = os.path.join(ROOT, "apps", "cpm", "bin", "cpm")
REF = os.path.join(HERE, "reference_resolver.py")
ENV = dict(os.environ)
ENV["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + ENV.get("PATH", "")


def run(cmd, cwd=None):
    p = subprocess.run(cmd, cwd=cwd, env=ENV, capture_output=True, text=True)
    if p.returncode != 0:
        raise RuntimeError("%s failed (%d): %s" % (" ".join(cmd), p.returncode, p.stderr[-800:]))
    return p


def timed(cmd, cwd=None):
    t0 = time.perf_counter()
    run(cmd, cwd)
    return time.perf_counter() - t0


def make_registry(root, n_pkgs=250, n_versions=3):
    """Synthetic DAG registry: package i depends on 1-2 lower-numbered packages."""
    packages = {}
    for i in range(n_pkgs):
        name = "pkg%03d" % i
        versions = {}
        for vi in range(n_versions):
            ver = "1.%d.0" % vi
            deps = {}
            if i > 0:
                deps["pkg%03d" % (i - 1)] = "^1.0.0"
                if i > 1 and i % 5 == 0:
                    deps["pkg%03d" % (i - 2)] = ">=1.0.0, <2.0.0"
            versions[ver] = {
                "tarball": "tarballs/%s-%s.tar.gz" % (name, ver),
                "integrity": "sha256:" + hashlib.sha256(("%s-%s" % (name, ver)).encode()).hexdigest(),
                "dependencies": deps,
            }
        packages[name] = {"description": "synthetic package %d" % i, "versions": versions}
    reg = os.path.join(root, "registry")
    os.makedirs(reg, exist_ok=True)
    with open(os.path.join(reg, "index.json"), "w", encoding="utf-8") as fh:
        json.dump({"schema": 1, "packages": packages}, fh)
    app = os.path.join(root, "app")
    os.makedirs(app, exist_ok=True)
    deps = {"pkg%03d" % (n_pkgs - 1 - k) : "^1.0.0" for k in range(6)}
    with open(os.path.join(app, "cplus.json"), "w", encoding="utf-8") as fh:
        json.dump({"name": "bench-app", "version": "0.1.0", "dependencies": deps}, fh, indent=2)
    return reg, app


def versions_from_lock(path):
    data = json.load(open(path, encoding="utf-8"))
    return {p["name"]: p["version"] for p in data["packages"]}


def bench_resolve(n_pkgs, n_versions, runs):
    tmp = tempfile.mkdtemp(prefix="cpm-bench-resolve-")
    try:
        reg, app = make_registry(tmp, n_pkgs, n_versions)
        ref_out = os.path.join(tmp, "ref.lock.json")
        run([sys.executable, REF, os.path.join(reg, "index.json"), os.path.join(app, "cplus.json"), ref_out])
        ref_versions = versions_from_lock(ref_out)
        cpm_times = []
        for _ in range(runs):
            lock = os.path.join(app, "cplus.lock")
            if os.path.exists(lock):
                os.remove(lock)
            cpm_times.append(timed([CPM, "resolve", "--registry", reg], cwd=app))
        cpm_versions = versions_from_lock(os.path.join(app, "cplus.lock"))
        if cpm_versions != ref_versions:
            raise RuntimeError("cpm and reference resolver disagree")
        ref_times = [timed([sys.executable, REF, os.path.join(reg, "index.json"), os.path.join(app, "cplus.json"), ref_out]) for _ in range(runs)]
        return {
            "packages_in_registry": n_pkgs,
            "versions_per_package": n_versions,
            "packages_resolved": len(cpm_versions),
            "cpm_median_s": statistics.median(cpm_times),
            "cpm_min_s": min(cpm_times),
            "reference_median_s": statistics.median(ref_times),
            "reference_min_s": min(ref_times),
            "cpm_runs": cpm_times,
            "reference_runs": ref_times,
        }
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def make_package(root, files=60):
    os.makedirs(os.path.join(root, "src"), exist_ok=True)
    os.makedirs(os.path.join(root, "include"), exist_ok=True)
    with open(os.path.join(root, "cplus.json"), "w", encoding="utf-8") as fh:
        json.dump({"name": "benchpkg", "version": "1.0.0", "dependencies": {}}, fh, indent=2)
        fh.write("\n")
    for i in range(files):
        body = "\n".join("int func_%d_%d(int x) { return x * %d + %d; }" % (i, j, j, i) for j in range(30))
        with open(os.path.join(root, "src", "file_%03d.cp" % i), "w", encoding="utf-8") as fh:
            fh.write(body + "\n")
        with open(os.path.join(root, "include", "file_%03d.h" % i), "w", encoding="utf-8") as fh:
            fh.write("int func_%d_0(int x);\n" % i)


def bench_pack(files, runs):
    tmp = tempfile.mkdtemp(prefix="cpm-bench-pack-")
    try:
        pkg = os.path.join(tmp, "pkg")
        make_package(pkg, files)
        cpm_times = []
        for _ in range(runs):
            cpm_times.append(timed([CPM, "pack", "--out", os.path.join(tmp, "cpm.tgz")], cwd=pkg))
        tar_times = []
        for _ in range(runs):
            tar_times.append(timed(["tar", "-czf", os.path.join(tmp, "tar.tgz"), "cplus.json", "src", "include"], cwd=pkg))
        cpm_size = os.path.getsize(os.path.join(tmp, "cpm.tgz"))
        tar_size = os.path.getsize(os.path.join(tmp, "tar.tgz"))
        return {
            "files": files * 2 + 1,
            "cpm_median_s": statistics.median(cpm_times),
            "tar_median_s": statistics.median(tar_times),
            "cpm_bytes": cpm_size,
            "tar_bytes": tar_size,
        }
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", dest="json_out")
    ap.add_argument("--packages", type=int, default=250)
    ap.add_argument("--versions", type=int, default=3)
    ap.add_argument("--runs", type=int, default=7)
    args = ap.parse_args()
    if not os.path.exists(CPM):
        sys.exit("build apps/cpm first: apps/cpm/build.sh --release")
    res = bench_resolve(args.packages, args.versions, args.runs)
    pack = bench_pack(60, args.runs)
    out = {"resolve": res, "pack": pack}
    print("cpm benchmark (median of %d runs)" % args.runs)
    print("  resolve: registry %d packages x %d versions -> %d resolved" % (res["packages_in_registry"], res["versions_per_package"], res["packages_resolved"]))
    print("    cpm:       %.6f s" % res["cpm_median_s"])
    print("    reference: %.6f s (Python reference resolver)" % res["reference_median_s"])
    ratio = res["reference_median_s"] / res["cpm_median_s"]
    print("    cpm/reference: %.2fx" % ratio)
    print("  pack: %d files" % pack["files"])
    print("    cpm:       %.6f s (%d bytes)" % (pack["cpm_median_s"], pack["cpm_bytes"]))
    print("    tar -czf:  %.6f s (%d bytes)" % (pack["tar_median_s"], pack["tar_bytes"]))
    if args.json_out:
        with open(args.json_out, "w", encoding="utf-8") as fh:
            json.dump(out, fh, indent=2)


if __name__ == "__main__":
    main()
