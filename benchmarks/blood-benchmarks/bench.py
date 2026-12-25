#!/usr/bin/env python3
"""Runner for the C+ ports of anomalyco/blood-benchmarks workloads.

Measures wall-clock time and peak RSS for every workload, verifies the output
parity digest against the recorded expectation, runs each workload REPS times
(default 3) and writes results.json.

Usage:
    python3 bench.py [--reps N] [--only name,name] [--json results.json]
"""
import argparse
import hashlib
import json
import os
import platform
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.path.join(HERE, "bin")
DATA = os.path.join(HERE, "data")

EXPECT_NBODY = "a209785651d3f855b56ffcac6bce1eda49dff67124f34418aedd4ddb91c384c8"
EXPECT_SPECTRAL = "f9d5b5e3eb7657cf1bbba4cc856651864df9cd9fd9a6be9b9bc5fcbb67150deb"
EXPECT_FANNKUCH = "26f4debed9b9f8db7609e17f35756a3f72c1d85d40977a4377a1ef34ffc4d4c8"
EXPECT_MANDELBROT = "b99a2fbe6a3c46d4b5aad38ae3196b77a5cdf87e5fc09298144b56fca95bfde5"
EXPECT_BINARYTREES = "3b9e63e2b3523d282d08c35b889a2343c0ee7a24a2540ce6a41bc58f782cd7ff"
EXPECT_SMHASHER_VERIFY = "0b82b5d1f444e61d785b8b5fb1da795d61a799265a49ac5f1d85c798c11ff1bb"
EXPECT_FLOATS = "count=2000000 xor=5c110f6cea553dbc sum=a3edabd2dfc01758"
EXPECT_JSON_1 = {
    "twitter.json": "iters=1 objs=1264 arrs=1050 keys=13345 strs=4754 nums=2109 trues=345 falses=2446 nulls=1946 key_bytes=167201 str_bytes=200716 key_hash=99cf8d32550d5409 str_hash=cde930a84fa62ea4 num_bits_sum=cbef370eecc5c052",
    "citm_catalog.json": "iters=1 objs=10937 arrs=10451 keys=25869 strs=735 nums=14392 trues=0 falses=0 nulls=1263 key_bytes=204962 str_bytes=16417 key_hash=2b48d4bd8355384f str_hash=0fbf269a722240d3 num_bits_sum=d54e7c0329600000",
    "canada.json": "iters=1 objs=4 arrs=56045 keys=8 strs=4 nums=111126 trues=0 falses=0 nulls=0 key_bytes=53 str_bytes=37 key_hash=2d56511a39e7cecc str_hash=960c330f87e2642a num_bits_sum=aef80b9e01dff6f8",
    "gsoc-2018.json": "iters=1 objs=3793 arrs=0 keys=18960 strs=15168 nums=0 trues=0 falses=0 nulls=0 key_bytes=132874 str_bytes=2812941 key_hash=05bb69ef953a08e4 str_hash=f5d24d8f7d035f69 num_bits_sum=0000000000000000",
}
EXPECT_SILESIA_FNV = "ok in=211938580 out=211938580 fnv=82924ac8877fc4ef"

SILESIA_DIR = os.path.join(DATA, "silesia")
SILESIA_FILES = sorted(os.path.join(SILESIA_DIR, n) for n in os.listdir(SILESIA_DIR)) \
    if os.path.isdir(SILESIA_DIR) else []

COMP_DIRS = {
    "dump-zlib": "dump-zlib",
    "dump-zstd": "dump-zstd",
    "dump-lz4": "dump-lz4",
    "brotli-q1": "brotli-q1",
    "brotli-q6": "brotli-q6",
}


def ensure_compressed_inputs():
    """Generate the compressed dumps exactly the way the upstream run.sh does."""
    need = any(not os.path.isdir(os.path.join(DATA, d)) or not os.listdir(os.path.join(DATA, d))
               for d in COMP_DIRS.values())
    if not need:
        return
    for d in COMP_DIRS.values():
        os.makedirs(os.path.join(DATA, d), exist_ok=True)
    print("preparing compressed corpus dumps (zlib, zstd, lz4, brotli q1/q6)...", flush=True)
    cmds = [
        [os.path.join(BIN, "zlib"), "zc", "1", "6", os.path.join(DATA, "dump-zlib")] + SILESIA_FILES,
        [os.path.join(BIN, "zstd"), "c_warm", "1", "3", os.path.join(DATA, "dump-zstd")] + SILESIA_FILES,
        [os.path.join(BIN, "lz4"), "dump_c", "1", os.path.join(DATA, "dump-lz4")] + SILESIA_FILES,
        [os.path.join(BIN, "brotli"), "enc", "1", os.path.join(DATA, "brotli-q1")] + SILESIA_FILES,
        [os.path.join(BIN, "brotli"), "enc", "6", os.path.join(DATA, "brotli-q6")] + SILESIA_FILES,
    ]
    for c in cmds:
        subprocess.run(c, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)


def spec_clbg(name, binary, arg, expect_sha):
    return {
        "name": name, "group": "clbg-kernels",
        "time_cmd": [os.path.join(BIN, binary), arg],
        "parity": {"cmd": [os.path.join(BIN, binary), arg], "sha256": expect_sha},
        "notes": f"N={arg}",
    }


def spec_compression(name, group, cmd, notes, parity_cmd=None, parity_text=EXPECT_SILESIA_FNV):
    return {
        "name": name, "group": group, "time_cmd": cmd,
        "parity": {"cmd": parity_cmd or cmd, "text": parity_text},
        "notes": notes,
    }


def build_specs():
    specs = [
        spec_clbg("clbg/nbody", "nbody", "5000000", EXPECT_NBODY),
        spec_clbg("clbg/spectral-norm", "spectral_norm", "2500", EXPECT_SPECTRAL),
        spec_clbg("clbg/fannkuch-redux", "fannkuch_redux", "10", EXPECT_FANNKUCH),
        spec_clbg("clbg/mandelbrot", "mandelbrot", "4000", EXPECT_MANDELBROT),
        spec_clbg("clbg/binary-trees", "binary_trees", "16", EXPECT_BINARYTREES),
    ]
    for wl_name, args in [
        ("smhasher3-hash/16b", ["16", "40000000"]),
        ("smhasher3-hash/64b", ["64", "20000000"]),
        ("smhasher3-hash/256b", ["256", "15000000"]),
        ("smhasher3-hash/64mib", ["67108864", "128"]),
    ]:
        specs.append({
            "name": wl_name, "group": "smhasher3-hash",
            "time_cmd": [os.path.join(BIN, "smhasher3_hash"), "bench"] + args,
            "parity": {"cmd": [os.path.join(BIN, "smhasher3_hash"), "verify"],
                       "sha256": EXPECT_SMHASHER_VERIFY},
            "notes": f"bench {args[0]} {args[1]}",
        })
    specs.append({
        "name": "float-url/floats", "group": "float-url",
        "time_cmd": [os.path.join(BIN, "float_parse"), os.path.join(DATA, "floats.txt")],
        "parity": {"cmd": [os.path.join(BIN, "float_parse"), os.path.join(DATA, "floats.txt")],
                   "text": EXPECT_FLOATS},
        "notes": "floats.txt 2,000,000 lines / 32,707,230 B",
    })
    for corpus, iters in [
        ("twitter.json", "80"), ("citm_catalog.json", "30"),
        ("canada.json", "20"), ("gsoc-2018.json", "20"),
    ]:
        path = os.path.join(DATA, corpus)
        specs.append({
            "name": f"json/dom-{corpus.split('.')[0]}", "group": "json",
            "time_cmd": [os.path.join(BIN, "json_dom"), "dom", path, iters],
            "parity": {"cmd": [os.path.join(BIN, "json_dom"), "dom", path, "1"],
                       "text": EXPECT_JSON_1[corpus]},
            "notes": f"{corpus} x{iters}",
        })

    S = SILESIA_FILES
    dz = os.path.join(DATA, "dump-zlib")
    ds = os.path.join(DATA, "dump-zstd")
    dl = os.path.join(DATA, "dump-lz4")
    b1 = os.path.join(DATA, "brotli-q1")
    b6 = os.path.join(DATA, "brotli-q6")
    zlib_dec = [os.path.join(BIN, "zlib"), "zd", "1", "6", dz] + S
    zstd_dec = [os.path.join(BIN, "zstd"), "d_warm", "1", "3", ds] + S
    lz4_bd = [os.path.join(BIN, "lz4"), "bd_pre", "1", dl] + S
    lz4_fd = [os.path.join(BIN, "lz4"), "fd_pre", "1", dl] + S
    br_dec = [os.path.join(BIN, "brotli"), "d_reuse", "1", b6] + S

    specs += [
        spec_compression("zlib/compress-L1", "zlib",
                         [os.path.join(BIN, "zlib"), "zc", "1", "1", "-"] + S,
                         "Silesia-12 211.9 MB, zlib L1", zlib_dec),
        spec_compression("zlib/compress-L6", "zlib",
                         [os.path.join(BIN, "zlib"), "zc", "1", "6", "-"] + S,
                         "Silesia-12 211.9 MB, zlib L6", zlib_dec),
        spec_compression("zlib/compress-L9", "zlib",
                         [os.path.join(BIN, "zlib"), "zc", "1", "9", "-"] + S,
                         "Silesia-12 211.9 MB, zlib L9", zlib_dec),
        spec_compression("zlib/decompress", "zlib",
                         [os.path.join(BIN, "zlib"), "zd", "3", "6", dz] + S,
                         "Silesia-12 x3, zlib L6 dump", zlib_dec),
        spec_compression("zstd/compress-warm", "zstd",
                         [os.path.join(BIN, "zstd"), "c_warm", "1", "3", "-"] + S,
                         "Silesia-12 211.9 MB, libzstd L3", zstd_dec),
        spec_compression("zstd/compress-stream22", "zstd",
                         [os.path.join(BIN, "zstd"), "c_stream22", "1", "3", "-"] + S,
                         "Silesia-12 211.9 MB, libzstd windowLog 22 L3 stream", zstd_dec),
        spec_compression("zstd/decompress-warm", "zstd",
                         [os.path.join(BIN, "zstd"), "d_warm", "3", "3", ds] + S,
                         "Silesia-12 x3, libzstd L3 dump", zstd_dec),
        spec_compression("lz4/block-compress", "lz4",
                         [os.path.join(BIN, "lz4"), "bc", "3", "-"] + S,
                         "Silesia-12 x3, LZ4 block", lz4_bd),
        spec_compression("lz4/block-decompress", "lz4",
                         [os.path.join(BIN, "lz4"), "bd_pre", "10", dl] + S,
                         "Silesia-12 x10, LZ4 block dump", lz4_bd),
        spec_compression("lz4/frame-compress", "lz4",
                         [os.path.join(BIN, "lz4"), "fc", "2", "-"] + S,
                         "Silesia-12 x2, LZ4 frame", lz4_fd),
        spec_compression("lz4/frame-decompress", "lz4",
                         [os.path.join(BIN, "lz4"), "fd_pre", "5", dl] + S,
                         "Silesia-12 x5, LZ4 frame dump", lz4_fd),
        spec_compression("brotli/decode-reuse-q1", "brotli",
                         [os.path.join(BIN, "brotli"), "d_reuse", "2", b1] + S,
                         "Silesia-12 q1 x2, reuse buffer", br_dec),
        spec_compression("brotli/decode-reuse-q6", "brotli",
                         [os.path.join(BIN, "brotli"), "d_reuse", "2", b6] + S,
                         "Silesia-12 q6 x2, reuse buffer", br_dec),
        spec_compression("brotli/decode-fresh-q6", "brotli",
                         [os.path.join(BIN, "brotli"), "d_fresh", "2", b6] + S,
                         "Silesia-12 q6 x2, fresh buffer", br_dec),
    ]

    md = os.path.join(DATA, "markdown")
    for wl, dialect, doc, sha in [
        ("markdown/real-docs-cm", "commonmark", "real_docs.md", "3ab1285304e8c1c333c2e47e7aec78c4d1586045be68f324a2e65dc1ff91d211"),
        ("markdown/real-docs-gfm", "gfm", "real_docs.md", "dcef7bb9daa6e8452527e6c69b114ce44f03f93b99b5c96040d72085d7a3663b"),
        ("markdown/cm-spec-20x", "commonmark", "cm_spec_20x.md", "9e1cfb69a0f3df8d0109d92b1c046ac4216349b4fd0659bd7a21f13ea9903e22"),
        ("markdown/gfm-spec-16x", "gfm", "gfm_spec_16x.md", "0aa7f2e389d28045fd479d4e2af5fe606114ebf9023485a6a957002bd27d9553"),
    ]:
        cmd = [os.path.join(BIN, "markdown"), dialect, os.path.join(md, doc)]
        specs.append({"name": wl, "group": "markdown", "time_cmd": cmd,
                      "parity": {"cmd": cmd, "sha256": sha}, "notes": f"{doc} {dialect}"})

    yml = os.path.join(DATA, "yaml")
    for wl, doc, iters, out_line in [
        ("yaml/k8s", "k8s.yaml", "30", "ok bytes=2341080 fnv=7e7c7841165016a1"),
        ("yaml/gha", "gha.yaml", "150", "ok bytes=335558 fnv=a4d3e5046f3f7f25"),
        ("yaml/flow", "flow.yaml", "30", "ok bytes=1555847 fnv=b15c3bea3eae8e73"),
    ]:
        cmd = [os.path.join(BIN, "yaml"), iters, os.path.join(yml, doc)]
        pcmd = [os.path.join(BIN, "yaml"), "1", os.path.join(yml, doc)]
        specs.append({"name": wl, "group": "yaml", "time_cmd": cmd,
                      "parity": {"cmd": pcmd, "text": out_line},
                      "notes": f"{doc} x{iters}"})

    rx = os.path.join(DATA, "regex")
    for wl, pat, f, iters, out_line in [
        ("regex/literal-sherlock", "Sherlock", "en-sampled.txt", 1000, "514 237370218 237374330"),
        ("regex/alt7-names", "Sherlock|Holmes|Watson|Irene|Adler|Inspector|Lestrade", "en-sampled.txt", 300, "1280 573507552 573516619"),
        ("regex/ci-sherlock", "(?i)sherlock", "en-sampled.txt", 200, "523 243008883 243013067"),
        ("regex/word-ing", r"\w+ing\b", "en-sampled.txt", 40, "4518 2042559238 2042591293"),
        ("regex/email-src", r"[\w.+-]+@[\w-]+\.[\w.-]+", "rust-src-tools.txt", 10, "3 11392111 11392273"),
        ("regex/date-iso", r"[0-9]{4}-[0-9]{2}-[0-9]{2}", "rust-src-tools.txt", 25, "4 24769002 24769042"),
        ("regex/bounded-dot", "Sherlock.{0,20}Holmes", "en-sampled.txt", 250, "513 236939885 236947580"),
        ("regex/quoted-str", r'"[^"]{0,30}"', "rust-src-tools.txt", 15, "19262 74762596853 74762798710"),
    ]:
        cmd = [os.path.join(BIN, "regex"), "jit_find_all", pat, os.path.join(rx, f), str(iters)]
        pcmd = [os.path.join(BIN, "regex"), "jit_find_all", pat, os.path.join(rx, f), "1"]
        specs.append({"name": wl, "group": "regex", "time_cmd": cmd,
                      "parity": {"cmd": pcmd, "text": out_line},
                      "notes": f"{f} x{iters}"})
    return specs


def run_measured(cmd):
    """Run cmd once (stdout discarded), returning (wall_s, peak_rss_bytes)."""
    t0 = time.perf_counter()
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    _, status, ru = os.wait4(p.pid, 0)
    wall = time.perf_counter() - t0
    rss = ru.ru_maxrss
    if sys.platform != "darwin":
        rss *= 1024
    if status != 0:
        raise RuntimeError(f"command failed ({status}): {cmd}")
    return wall, rss


def check_parity(spec):
    parity = spec["parity"]
    out = subprocess.run(parity["cmd"], stdout=subprocess.PIPE, check=True).stdout
    if "sha256" in parity:
        got = hashlib.sha256(out).hexdigest()
        ok = got == parity["sha256"]
        detail = got
    else:
        got = out.decode("utf-8", "replace").strip()
        ok = got == parity["text"]
        detail = got
    return ok, detail


def median(xs):
    s = sorted(xs)
    n = len(s)
    if n % 2:
        return s[n // 2]
    return (s[n // 2 - 1] + s[n // 2]) / 2.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reps", type=int, default=3)
    ap.add_argument("--only", default="")
    ap.add_argument("--json", default=os.path.join(HERE, "results.json"))
    args = ap.parse_args()

    ensure_compressed_inputs()
    specs = build_specs()
    if args.only:
        wanted = [w.strip() for w in args.only.split(",") if w.strip()]
        specs = [s for s in specs if any(w in s["name"] for w in wanted)]

    results = []
    for spec in specs:
        ok, detail = check_parity(spec)
        if not ok:
            print(f"PARITY FAIL {spec['name']}: got {detail!r}", file=sys.stderr)
            sys.exit(1)
        run_measured(spec["time_cmd"])  # warmup
        walls, rsss = [], []
        for _ in range(args.reps):
            w, r = run_measured(spec["time_cmd"])
            walls.append(w)
            rsss.append(r)
        row = {
            "name": spec["name"],
            "group": spec["group"],
            "notes": spec["notes"],
            "reps": args.reps,
            "wall_ms": [round(w * 1000, 2) for w in walls],
            "median_ms": round(median(walls) * 1000, 2),
            "min_ms": round(min(walls) * 1000, 2),
            "peak_rss_mib": round(max(rsss) / (1024 * 1024), 2),
            "parity": "PASS",
        }
        results.append(row)
        print(f"  {row['name']:<28} median {row['median_ms']:>9.2f} ms   "
              f"min {row['min_ms']:>9.2f} ms   peak RSS {row['peak_rss_mib']:>6.2f} MiB", flush=True)

    doc = {
        "host": {
            "machine": platform.machine(),
            "cpu": subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"],
                                  capture_output=True, text=True).stdout.strip()
                   if sys.platform == "darwin" else platform.processor(),
            "os": platform.platform(),
            "python": platform.python_version(),
        },
        "compiler": "c+ 0.3.3-alpha (Safe mode, --release -O3)",
        "results": results,
    }
    with open(args.json, "w") as f:
        json.dump(doc, f, indent=2)
    print(f"wrote {args.json}")


if __name__ == "__main__":
    main()
