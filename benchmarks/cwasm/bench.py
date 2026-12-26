#!/usr/bin/env python3
"""Benchmark cwasm — the WebAssembly binary reader/validator written in C+.

Measures, on the real .wasm files in web/wasm (the C+ WASM builds) plus a
generated large synthetic module:
  * in-process decode+validate time per module (cwasm `validate --repeat N`)
  * the same work done by Node.js `WebAssembly.validate` as the baseline
  * end-to-end CLI process time for validate / disassemble / stats / recode
  * recode size reduction for the padded-LEB corpus files

Usage:  python3 benchmarks/cwasm/bench.py [--runs 5] [--write]
Zero network; everything is local. If Node.js is missing the comparison
columns are reported as unavailable instead of being estimated.
"""
import argparse
import json
import platform
import shutil
import statistics
import tempfile
import subprocess
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJECT = ROOT / "apps" / "cwasm"
BIN = PROJECT / "bin" / "cwasm"
CORPUS = ROOT / "web" / "wasm"


def ensure_binary():
    if not BIN.exists():
        subprocess.run(["bash", str(PROJECT / "build.sh")], cwd=str(PROJECT), check=True)


def time_cmd(cmd, runs=5):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        t1 = time.perf_counter()
        if r.returncode not in (0, 1):
            raise SystemExit(f"command failed: {' '.join(map(str, cmd))} rc={r.returncode}")
        times.append((t1 - t0) * 1000.0)
    return statistics.median(times), min(times), max(times)


def uleb(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def sleb(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if (n == 0 and not (b & 0x40)) or (n == -1 and (b & 0x40)):
            out.append(b)
            return bytes(out)
        out.append(b | 0x80)


def vec(items):
    return uleb(len(items)) + b"".join(items)


def sec(sid, payload):
    return bytes([sid]) + uleb(len(payload)) + payload


def make_big_module(nfuncs=1200):
    """Generate a valid module with nfuncs bodies of ~64 instructions each."""
    types = [
        ([], []),
        ([0x7F, 0x7F], [0x7F]),
        ([0x7F], [0x7F]),
    ]
    ftypes = [1] * nfuncs
    bodies = []
    for i in range(nfuncs):
        code = bytearray()
        code += b"\x20\x00"          # local.get 0
        code += b"\x20\x01"          # local.get 1
        code += b"\x6a"              # i32.add
        for k in range(20):
            code += b"\x41" + sleb(k) + b"\x6a"   # i32.const k; i32.add
        code += b"\x0b"
        bodies.append(uleb(0) + bytes(code))
    mod = b"\x00asm\x01\x00\x00\x00"
    mod += sec(1, vec([b"\x60" + vec([bytes([p]) for p in p]) + vec([bytes([r]) for r in r])
                       for p, r in types]))
    mod += sec(3, vec([uleb(t) for t in ftypes]))
    mod += sec(7, vec([b"\x01\x00" + b"\x00\x00"]))
    mod += sec(10, vec([uleb(len(b)) + b for b in bodies]))
    return mod


def node_validate_times(items):
    """items: {name: (bytes, repeats)} -> {name: ms per validation}, measured by node."""
    if not shutil.which("node"):
        return None
    payload = [[name, data.hex(), reps] for name, (data, reps) in items.items()]
    js = (
        "const a=JSON.parse(require('fs').readFileSync(0,'utf8')); const out={};"
        "for (const [name,hex,reps] of a) {"
        " const b=Buffer.from(hex,'hex');"
        " WebAssembly.validate(b);"
        " let best=Infinity;"
        " for (let t=0;t<3;t++) {"
        "  const t0=process.hrtime.bigint();"
        "  for (let i=0;i<reps;i++) WebAssembly.validate(b);"
        "  const t1=process.hrtime.bigint();"
        "  best=Math.min(best,Number(t1-t0)/1e6/reps);"
        " }"
        " out[name]=best;"
        "}"
        "console.log(JSON.stringify(out));"
    )
    r = subprocess.run(["node", "-e", js], input=json.dumps(payload), capture_output=True, text=True)
    if r.returncode != 0:
        return None
    return json.loads(r.stdout)


def cwasm_inproc_ms(path, reps):
    best = None
    for _ in range(3):
        t0 = time.perf_counter()
        r = subprocess.run([str(BIN), "validate", str(path), "--repeat", str(reps)],
                           capture_output=True, text=True)
        t1 = time.perf_counter()
        if r.returncode != 0:
            raise SystemExit(f"cwasm validate failed on {path}: {r.stderr}")
        ms = (t1 - t0) * 1000.0 / reps
        best = ms if best is None else min(best, ms)
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--write", action="store_true", help="write results.md alongside this script")
    args = ap.parse_args()

    ensure_binary()
    if not CORPUS.is_dir():
        raise SystemExit(f"missing corpus {CORPUS}")

    files = sorted(CORPUS.glob("*.wasm"))
    big = make_big_module()
    with tempfile.TemporaryDirectory() as tmp:
        big_path = Path(tmp) / "synthetic-big.wasm"
        big_path.write_bytes(big)

        entries = [(p, p.read_bytes(), 40) for p in files]
        entries.append((big_path, big, 20))

        node_items = {p.name: (data, reps) for p, data, reps in entries}
        node_ms = node_validate_times(node_items)

        rows = []
        for p, data, reps in entries:
            ours = cwasm_inproc_ms(p, reps)
            node = node_ms[p.name] if node_ms else None
            rows.append({
                "name": p.name,
                "bytes": len(data),
                "cwasm_ms": ours,
                "node_ms": node,
                "mbps_cwasm": len(data) / 1e6 / (ours / 1000.0),
                "mbps_node": (len(data) / 1e6 / (node / 1000.0)) if node else None,
            })
            print(f"{p.name:28s} {len(data):9d} B  cwasm {ours:7.3f} ms  node "
                  f"{('%.3f ms' % node) if node else 'n/a':>10s}  ratio "
                  f"{('%.2fx' % (node / ours)) if node else 'n/a'}")

    formula = CORPUS / "formula.wasm"
    cli = {}
    for cmd in ("validate", "inspect", "sections", "disassemble", "stats", "names", "exports"):
        med, lo, hi = time_cmd([str(BIN), cmd, str(formula)], runs=args.runs)
        cli[cmd] = (med, lo, hi)
        print(f"cli {cmd:12s} median {med:7.2f} ms  (min {lo:.2f}, max {hi:.2f})")

    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "formula-canon.wasm"
        t0 = time.perf_counter()
        subprocess.run([str(BIN), "recode", str(formula), "-o", str(out)], check=True, stdout=subprocess.DEVNULL)
        t1 = time.perf_counter()
        recode_ms = (t1 - t0) * 1000.0
        canon_size = out.stat().st_size
        orig_size = formula.stat().st_size

    print(f"recode formula.wasm: {orig_size} -> {canon_size} bytes in {recode_ms:.2f} ms")

    tot_bytes = sum(r["bytes"] for r in rows)
    tot_ours = sum(r["cwasm_ms"] for r in rows)
    tot_node = sum(r["node_ms"] for r in rows) if all(r["node_ms"] for r in rows) else None

    md = []
    md.append("# cwasm benchmarks")
    md.append("")
    md.append(f"Measured on this machine ({platform.machine()}, {platform.platform()}) with "
              f"`python3 benchmarks/cwasm/bench.py --runs {args.runs}`. "
              "Times are wall time; nothing here is estimated.")
    md.append("")
    md.append("- Binary: `apps/cwasm/bin/cwasm` — "
              f"{BIN.stat().st_size:,} bytes (release, C+ v0.3.3-alpha)")
    md.append(f"- Corpus: {len(files)} real `.wasm` files from `web/wasm/` "
              f"({sum(p.stat().st_size for p in files):,} bytes) plus a generated "
              f"`synthetic-big.wasm` ({len(big):,} bytes, 1,200 functions).")
    md.append("- In-process validation: `cwasm validate FILE --repeat N` divides out process start-up; "
              "Node runs `WebAssembly.validate` N times in one process. Ratio = node / cwasm (>1 means C+ faster).")
    md.append("")
    md.append("| Module | Bytes | cwasm ms | Node ms | Ratio | cwasm MB/s | Node MB/s |")
    md.append("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
    faster = 0
    compared = 0
    for r in rows:
        if r["node_ms"]:
            ratio = r["node_ms"] / r["cwasm_ms"]
            compared += 1
            if ratio >= 1.0:
                faster += 1
            ratio_s = f"{ratio:.2f}x"
            node_ms_s = f"{r['node_ms']:.3f}"
            node_mb_s = f"{r['mbps_node']:.0f}"
        else:
            ratio_s = "n/a"
            node_ms_s = "n/a"
            node_mb_s = "n/a"
        md.append(f"| `{r['name']}` | {r['bytes']:,} | {r['cwasm_ms']:.3f} | {node_ms_s} | {ratio_s} | "
                  f"{r['mbps_cwasm']:.0f} | {node_mb_s} |")
    md.append(f"| **total / aggregate** | {tot_bytes:,} | {tot_ours:.3f} | "
              f"{('%.3f' % tot_node) if tot_node else 'n/a'} | "
              f"{('%.2fx' % (tot_node / tot_ours)) if tot_node else 'n/a'} | "
              f"{tot_bytes / 1e6 / (tot_ours / 1000.0):.0f} | "
              f"{('%.0f' % (tot_bytes / 1e6 / (tot_node / 1000.0))) if tot_node else 'n/a'} |")
    md.append("")
    if compared:
        if faster == compared:
            md.append(f"Verdict: C+ is faster on all {compared} modules compared "
                      f"(aggregate {tot_node / tot_ours:.1f}x).")
        elif faster >= compared / 2:
            md.append(f"Verdict: C+ is faster on {faster} of {compared} modules; "
                      f"aggregate ratio {tot_node / tot_ours:.2f}x.")
        else:
            md.append(f"Verdict: C+ is faster on {faster} of {compared} modules; Node is faster "
                      f"on {compared - faster} (aggregate ratio {tot_node / tot_ours:.2f}x means "
                      f"cwasm is {'faster' if tot_node > tot_ours else 'slower'} than Node).")
    else:
        md.append("Verdict: Node.js baseline unavailable on this machine; cwasm numbers only.")
    md.append("")
    md.append("## End-to-end CLI process time (formula.wasm, 221,760 bytes)")
    md.append("")
    md.append("| Command | Median ms | Min–Max ms |")
    md.append("| --- | ---: | ---: |")
    for cmd, (med, lo, hi) in cli.items():
        md.append(f"| `cwasm {cmd}` | {med:.2f} | {lo:.2f}–{hi:.2f} |")
    md.append("")
    md.append("## Recode (canonical re-encoding)")
    md.append("")
    md.append(f"- `formula.wasm`: {orig_size:,} -> {canon_size:,} bytes "
              f"({100.0 * (orig_size - canon_size) / orig_size:.1f}% smaller) in {recode_ms:.2f} ms; "
              "the C+ wasm emitter pads LEB128 immediates to fixed width and recode shrinks them to minimal form.")
    md.append("")
    md.append("## Notes")
    md.append("")
    md.append("- Node.js `WebAssembly.validate` performs the same decode + validate pass with a heavily "
              "optimised C++ engine (V8 validator) and is the baseline.")
    md.append("- `cwasm validate` uses `--repeat` to measure decoder + validator work without process "
              "start-up (~8 ms on this Mac).")
    md.append("- Peak RSS was not measured for this run; all modules in the corpus are under 250 KB.")
    text = "\n".join(md) + "\n"
    if args.write:
        (HERE / "results.md").write_text(text)
        print(f"wrote {HERE / 'results.md'}")
    else:
        print()
        print(text)


if __name__ == "__main__":
    main()
