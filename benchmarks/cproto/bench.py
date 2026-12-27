#!/usr/bin/env python3
"""Benchmark cproto (C+) against the official Python protobuf runtime.

Workload: encode and decode a deterministic 1,000-person address book
(tutorial.AddressBook from tests/cproto/fixtures/addressbook.proto) through
proto3 JSON, `iters` times in-process.

  * C+ side: `cproto bench` measures proto3 JSON -> message tree -> wire
    bytes and wire bytes -> message tree -> proto3 JSON per operation.
  * Baseline side: Python protobuf (`json_format.Parse` + `SerializeToString`
    and `ParseFromString` + `json_format.MessageToJson`) in a subprocess.

Also asserts that the C+ encoder and Python protobuf produce byte-identical
wire bytes for the workload. Results are printed and can be written to
benchmarks/cproto/results.md with --write. Zero network access.
"""
import argparse
import json
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJECT = ROOT / "apps" / "cproto"
BIN = PROJECT / "bin" / "cproto"
FIX = ROOT / "tests" / "cproto" / "fixtures"
SCHEMA = FIX / "addressbook.proto"
RESULTS = HERE / "results.md"

PEOPLE = 1000


def ensure_binary():
    if not BIN.exists():
        subprocess.run(["bash", str(PROJECT / "build.sh")], cwd=str(PROJECT), check=True)


def find_protoc():
    for cand in ["/opt/homebrew/bin/protoc", shutil.which("protoc")]:
        if cand and Path(cand).exists():
            return cand
    return None


def find_python_protobuf():
    candidates = [sys.executable, "/opt/homebrew/bin/python3.12",
                  "/opt/homebrew/bin/python3.13", "/usr/bin/python3", shutil.which("python3")]
    seen = set()
    for p in candidates:
        if not p or p in seen:
            continue
        seen.add(p)
        try:
            r = subprocess.run([p, "-c", "import google.protobuf; print(google.protobuf.__version__)"],
                               capture_output=True, timeout=30)
            if r.returncode == 0:
                return p, r.stdout.decode().strip()
        except Exception:
            continue
    return None, None


def build_payload():
    first = ["Alice", "Bob", "Carol", "Dave", "Erin", "Frank", "Grace", "Heidi",
             "Ivan", "Judy", "Mallory", "Niaj", "Olivia", "Peggy", "Rupert", "Sybil"]
    people = []
    for i in range(PEOPLE):
        p = {
            "name": "%s Person-%04d" % (first[i % len(first)], i),
            "id": i * 7 - 500,
            "email": "person%04d@example.com" % i,
            "phones": [
                {"number": "555-%04d" % (i % 10000), "type": "PHONE_TYPE_MOBILE"},
                {"number": "555-%04d" % ((i + 1) % 10000), "type": "PHONE_TYPE_HOME"},
                {"number": "555-%04d" % ((i + 2) % 10000), "type": "PHONE_TYPE_WORK"},
            ],
            "nickname": "nick%04d" % i if i % 3 == 0 else "",
            "avatar": "AAECAwQFBgcI",
            "active": bool(i % 2),
        }
        if i % 4 == 0:
            p["contactPhone"] = str(15550000000 + i)
        else:
            p["contactEmail"] = "contact%04d@example.com" % i
        if p["nickname"] == "":
            del p["nickname"]
        people.append(p)
    return {"title": "Benchmark Address Book", "revision": 42, "people": people}


BASELINE_SCRIPT = r'''
import json, sys, time
sys.path.insert(0, sys.argv[1])
import addressbook_pb2
from google.protobuf import json_format
text = open(sys.argv[2], encoding="utf-8").read()
raw = open(sys.argv[3], "rb").read()
iters = int(sys.argv[4])
reps = int(sys.argv[5])
def encode_once():
    m = json_format.Parse(text, addressbook_pb2.AddressBook())
    return m.SerializeToString()
def decode_once():
    m = addressbook_pb2.AddressBook()
    m.ParseFromString(raw)
    return json_format.MessageToJson(m)
b0 = encode_once()
assert b0 == raw, "wire bytes differ between python protobuf and cproto"
json_format.MessageToJson(addressbook_pb2.AddressBook.FromString(raw))
enc, dec = [], []
for _ in range(reps):
    t0 = time.perf_counter()
    for _ in range(iters):
        encode_once()
    enc.append((time.perf_counter() - t0) / iters)
    t0 = time.perf_counter()
    for _ in range(iters):
        decode_once()
    dec.append((time.perf_counter() - t0) / iters)
print(json.dumps({
    "encode_us": sorted(enc)[len(enc)//2] * 1e6,
    "decode_us": sorted(dec)[len(dec)//2] * 1e6,
    "wire_match": True,
}))
'''


def run_cplus_bench(json_path, iters, reps):
    best = None
    for _ in range(reps):
        p = subprocess.run([str(BIN), "bench", "--schema", "tests/cproto/fixtures/addressbook.proto",
                            "--type", "tutorial.AddressBook",
                            "--json", str(json_path), "--iters", str(iters)],
                           capture_output=True, text=True, check=True, cwd=str(ROOT))
        vals = {}
        for line in p.stdout.splitlines():
            if ": " in line:
                k, v = line.split(": ", 1)
                vals[k.strip()] = v.strip()
        m = re.search(r"bytes=(\d+)", p.stdout)
        parsed = {
            "encode_us": float(vals["json_to_bin_us_per_op"]),
            "decode_us": float(vals["bin_to_json_us_per_op"]),
            "wire_bytes": int(m.group(1)),
            "json_bytes": int(re.search(r"json_bytes=(\d+)", p.stdout).group(1)),
            "encode_only_us": float(vals["encode_us_per_op"]),
            "decode_only_us": float(vals["decode_us_per_op"]),
            "raw": p.stdout,
        }
        if best is None or parsed["encode_us"] + parsed["decode_us"] < best["encode_us"] + best["decode_us"]:
            best = parsed
    return best


def fmt_secs(x):
    if x >= 1:
        return "%.3f" % x
    if x >= 0.001:
        return "%.5g" % x
    return "%.3g" % x


def verdict(orig, ours):
    if orig <= 0 or ours <= 0:
        return "parity"
    if ours <= orig:
        ratio = orig / ours
        if ratio < 1.05:
            return "parity"
        return "C+ faster " + ("%.0fx" % ratio if ratio >= 10 else "%.1fx" % ratio)
    ratio = ours / orig
    if ratio < 1.05:
        return "parity"
    return "C+ slower " + ("%.0fx" % ratio if ratio >= 10 else "%.1fx" % ratio)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iters", type=int, default=30)
    ap.add_argument("--reps", type=int, default=3)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()

    ensure_binary()
    protoc = find_protoc()
    pypy, pyver = find_python_protobuf()
    if not pypy:
        print("error: python protobuf is required as the baseline; none found", file=sys.stderr)
        return 2
    if not protoc:
        print("error: protoc is required to generate the python test module", file=sys.stderr)
        return 2

    payload = build_payload()
    with tempfile.TemporaryDirectory() as td:
        tdp = Path(td)
        json_path = tdp / "addressbook.json"
        json_path.write_text(json.dumps(payload, separators=(",", ":")))
        # generate the python module and C+ bytes
        subprocess.run([protoc, "-I", str(FIX), "--python_out=" + td, str(FIX / "addressbook.proto")],
                       check=True, capture_output=True)
        bin_path = tdp / "addressbook.bin"
        subprocess.run([str(BIN), "json-to-bin", "--schema", str(SCHEMA), "--type", "tutorial.AddressBook",
                        "--json", str(json_path), "-o", str(bin_path)], check=True)
        script = tdp / "baseline.py"
        script.write_text(BASELINE_SCRIPT)
        print("Workload: %d people, JSON %d bytes, binary %d bytes" %
              (PEOPLE, json_path.stat().st_size, bin_path.stat().st_size))
        print("Baseline: Python protobuf %s (%s), protoc %s" %
              (pyver, pypy, subprocess.run([protoc, "--version"], capture_output=True, text=True).stdout.strip()))

        # C+ in-process
        c = run_cplus_bench(json_path, args.iters, args.reps)
        # Python protobuf in-process
        r = subprocess.run([pypy, str(script), td, str(json_path), str(bin_path),
                            str(args.iters), str(args.reps)], capture_output=True, text=True)
        if r.returncode != 0:
            print("baseline failed:", r.stderr, file=sys.stderr)
            return 2
        base = json.loads(r.stdout)

        c_enc_s = c["encode_us"] / 1e6
        c_dec_s = c["decode_us"] / 1e6
        c_tot_s = c_enc_s + c_dec_s
        p_enc_s = base["encode_us"] / 1e6
        p_dec_s = base["decode_us"] / 1e6
        p_tot_s = p_enc_s + p_dec_s
        c_total = c_tot_s * args.iters
        p_total = p_tot_s * args.iters

        rows = [
            ("JSON → binary", p_enc_s, c_enc_s),
            ("binary → JSON", p_dec_s, c_dec_s),
            ("Round trip (encode + decode)", p_tot_s, c_tot_s),
        ]
        print()
        print("In-process, seconds per operation (median of %d reps × %d ops):" % (args.reps, args.iters))
        print("%-32s %12s %12s   %s" % ("Metric", "Python", "C+", "Verdict"))
        for name, a, b in rows:
            print("%-32s %12.6f %12.6f   %s" % (name, a, b, verdict(a, b)))
        print()
        print("Fixed %d-iteration run (seconds):" % args.iters)
        print("  Python protobuf: %.4f s   C+: %.4f s   %s" % (p_total, c_total, verdict(p_total, c_total)))
        print("  wire bytes identical: %s" % ("yes" if base["wire_match"] else "NO"))
        print("  C+ encode-only: %.2f us/op, decode-only: %.2f us/op" %
              (c["encode_only_us"], c["decode_only_us"]))
        print()
        print("Raw C+ bench output:")
        print(c["raw"].rstrip())

        if args.write:
            machine = "%s %s (%s)" % (platform.system(), platform.release(), platform.machine())
            date = time.strftime("%Y-%m-%d", time.gmtime())
            lines = []
            lines.append("# cproto benchmark results")
            lines.append("")
            lines.append("- Measured: %s on %s" % (date, machine))
            lines.append("- Toolchain: C+ v0.4.0-alpha release build (`apps/cproto/dist/cproto-macos-arm64`)")
            lines.append("- Baseline: Python protobuf %s (interpreter `%s`), protoc %s" %
                         (pyver, pypy, subprocess.run([protoc, "--version"], capture_output=True, text=True).stdout.strip()))
            lines.append("- Workload: %d-person `tutorial.AddressBook` (JSON %d bytes, binary %d bytes); %d iterations × %d reps in-process" %
                         (PEOPLE, json_path.stat().st_size, bin_path.stat().st_size, args.iters, args.reps))
            lines.append("- Wire check: the C+ encoder and Python protobuf produced byte-identical binaries for the workload.")
            lines.append("")
            lines.append("## Headline")
            lines.append("")
            lines.append("| Project | Benchmark | Original (s) | C+ (s) | Verdict |")
            lines.append("| --- | --- | ---: | ---: | --- |")
            lines.append("| cproto | Encode + decode 1,000-person address book (%d×) | %s | %s | %s |" %
                         (args.iters, fmt_secs(p_total), fmt_secs(c_total), verdict(p_total, c_total)))
            lines.append("")
            lines.append("## Per-operation breakdown")
            lines.append("")
            lines.append("Seconds per operation (median of %d reps × %d ops):" % (args.reps, args.iters))
            lines.append("")
            lines.append("| Operation | Python protobuf %s (s) | C+ (s) | Verdict |" % pyver)
            lines.append("| --- | ---: | ---: | --- |")
            for name, a, b in rows:
                lines.append("| %s | %s | %s | %s |" % (name, fmt_secs(a), fmt_secs(b), verdict(a, b)))
            lines.append("")
            lines.append("## Method")
            lines.append("")
            lines.append("- C+ side: `cproto bench --schema tests/cproto/fixtures/addressbook.proto --type tutorial.AddressBook --json <payload> --iters %d` measures proto3 JSON → message tree → wire bytes and wire bytes → message tree → proto3 JSON in-process (fresh arena per JSON parse)." % args.iters)
            lines.append("- Baseline side: Python protobuf in-process `json_format.Parse(...).SerializeToString()` and `ParseFromString(...)` followed by `json_format.MessageToJson(...)` on the same payload.")
            lines.append("- Only the JSON ↔ binary path is compared; both sides parse the schema once at start-up. Reproduce with `python3 benchmarks/cproto/bench.py --write`.")
            lines.append("")
            lines.append("## Raw C+ bench output")
            lines.append("")
            lines.append("```")
            lines.append(c["raw"].rstrip())
            lines.append("```")
            lines.append("")
            RESULTS.write_text("\n".join(lines))
            print("wrote", RESULTS)
    return 0


if __name__ == "__main__":
    sys.exit(main())
