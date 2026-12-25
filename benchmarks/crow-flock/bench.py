#!/usr/bin/env python3
"""Benchmark crow-flock: C+ spatial hash grid vs C+ naive O(N^2), Node, Python and WASM.

Every number below is measured by actually running the binaries/interpreters on
this machine: the native release binary, the Node.js baseline (baseline.mjs),
the pure-Python baseline (baseline.py) and the WebAssembly module executed in
Node. 2048 boids, fixed 1/60 s step.
"""
import json
import os
import platform
import shutil
import subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games-3d", "crow-flock")
BIN = os.path.join(PROJ, "bin", "crow-flock")
WASM = os.path.join(PROJ, "bin", "flock.wasm")
HERE = os.path.dirname(os.path.abspath(__file__))
N = 2048


def run_json(cmd, timeout=300):
    out = subprocess.run(cmd, capture_output=True, text=True, check=True, timeout=timeout).stdout
    return json.loads(out.strip().splitlines()[-1])


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True)
    res = {"machine": platform.machine(), "system": platform.system(), "boids": N}

    g = run_json([BIN, "--bench", "300", "--boids", str(N)])
    res["cplus_grid"] = {"frames": g["frames"], "ms_per_frame": round(g["ms_per_frame"], 3),
                         "steps_per_sec": round(g["steps_per_sec"], 1),
                         "boid_steps_per_sec": round(g["boid_steps_per_sec"]),
                         "pair_checks_per_frame": g["pair_checks_per_frame"]}
    print(f"C+ grid    : {res['cplus_grid']['steps_per_sec']:>8.1f} steps/s  {res['cplus_grid']['ms_per_frame']:.3f} ms/frame  "
          f"({res['cplus_grid']['pair_checks_per_frame']} checks/frame)")

    nv = run_json([BIN, "--bench", "6", "--boids", str(N), "--naive"])
    res["cplus_naive"] = {"frames": nv["frames"], "ms_per_frame": round(nv["ms_per_frame"], 3),
                          "steps_per_sec": round(nv["steps_per_sec"], 1),
                          "pair_checks_per_frame": nv["pair_checks_per_frame"]}
    print(f"C+ naive   : {res['cplus_naive']['steps_per_sec']:>8.1f} steps/s  {res['cplus_naive']['ms_per_frame']:.3f} ms/frame  "
          f"({res['cplus_naive']['pair_checks_per_frame']} checks/frame)")

    node = shutil.which("node")
    if node:
        jn = run_json([node, os.path.join(HERE, "baseline.mjs"), str(N), "300"])
        res["node_baseline"] = {"frames": jn["frames"], "steps_per_sec": round(jn["steps_per_sec"], 1),
                                "boid_steps_per_sec": round(jn["boid_steps_per_sec"])}
        print(f"Node (V8)  : {res['node_baseline']['steps_per_sec']:>8.1f} steps/s")
        if os.path.exists(WASM):
            js = (
                "const fs=require('fs');const m=new WebAssembly.Module(fs.readFileSync(process.argv[1]));"
                "const e=new WebAssembly.Instance(m,{}).exports;e.flock_init(2048,0xC0FFEE11);"
                "const t0=process.hrtime.bigint();for(let i=0;i<300;i++)e.flock_step(1/60);"
                "const s=Number(process.hrtime.bigint()-t0)/1e9;"
                "console.log(JSON.stringify({steps:300,seconds:s,steps_per_sec:300/s,hash:e.flock_hash().toString(16)}));"
            )
            w = run_json([node, "-e", js, WASM])
            res["wasm_in_node"] = {"steps": w["steps"], "steps_per_sec": round(w["steps_per_sec"], 1), "hash": w["hash"]}
            print(f"WASM (node): {res['wasm_in_node']['steps_per_sec']:>8.1f} steps/s")
    py = run_json(["python3", os.path.join(HERE, "baseline.py"), str(N), "60"])
    res["python_baseline"] = {"frames": py["frames"], "steps_per_sec": round(py["steps_per_sec"], 1),
                              "boid_steps_per_sec": round(py["boid_steps_per_sec"])}
    print(f"Python     : {res['python_baseline']['steps_per_sec']:>8.1f} steps/s")

    grid = res["cplus_grid"]["steps_per_sec"]
    res["speedup_vs"] = {
        "cplus_naive": round(grid / res["cplus_naive"]["steps_per_sec"], 1),
        "node": round(grid / res["node_baseline"]["steps_per_sec"], 2) if "node_baseline" in res else None,
        "wasm_in_node": round(grid / res["wasm_in_node"]["steps_per_sec"], 2) if "wasm_in_node" in res else None,
        "python": round(grid / res["python_baseline"]["steps_per_sec"], 1),
    }
    print(json.dumps(res, indent=2))


if __name__ == "__main__":
    main()
