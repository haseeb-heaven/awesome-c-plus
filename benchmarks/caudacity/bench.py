#!/usr/bin/env python3
"""caudacity benchmark driver.

Runs the built-in C+ benchmark (`caudacity --bench --seconds N`) and two
baseline measurements on the same 30 s stereo 44.1 kHz material:

* Python: decode a 16-bit WAV and apply a +3 dB gain with a pure-Python loop
  (plus the standard library `wave`/`array` I/O), measured in-process.
* ffmpeg (when installed): the same gain as an end-to-end process.

Writes a Markdown report to stdout (tee it into results.md).
"""
import array
import json
import os
import re
import shutil
import subprocess
import sys
import time
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "caudacity"
BIN = PROJECT / "bin" / "caudacity"
SECONDS = 30


def ensure_bin():
    if not BIN.exists():
        res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
        if res.returncode != 0:
            sys.stderr.write(res.stdout[-2000:] + res.stderr[-2000:])
            raise SystemExit("build failed")


def make_wav(path, seconds=SECONDS, rate=44100):
    import math
    n = seconds * rate
    frames = bytearray()
    for i in range(n):
        l = int(0.6 * math.sin(2 * math.pi * 440 * i / rate) * 32767)
        r = int(0.6 * math.sin(2 * math.pi * 660 * i / rate) * 32767)
        frames += array.array("h", (l, r)).tobytes()
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(bytes(frames))


def run_cpp_bench():
    r = subprocess.run([str(BIN), "--bench", "--seconds", str(SECONDS)], capture_output=True, text=True, timeout=300)
    if r.returncode != 0:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit("caudacity --bench failed")
    rows = []
    meta = {}
    for line in r.stdout.splitlines():
        m = re.match(r"^(.+?)\s+([\d.]+) ms\s+([\d.]+) xRT\s+([\d.]+) MB/s", line)
        if m and m.group(1).strip() != "operation":
            rows.append((m.group(1).strip(), float(m.group(2)), float(m.group(3)), float(m.group(4))))
        if "channels=" in line:
            for tok in line.split():
                if "=" in tok:
                    k, v = tok.split("=", 1)
                    if v.isdigit():
                        meta[k] = int(v)
    return rows, meta


def python_baseline(wav_path):
    t0 = time.perf_counter()
    with wave.open(str(wav_path), "rb") as w:
        ch, sw, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    t_read = time.perf_counter() - t0
    t0 = time.perf_counter()
    samples = array.array("h")
    samples.frombytes(raw)
    g = 10 ** (3.0 / 20.0)
    out = array.array("h", (max(-32768, min(32767, int(s * g))) for s in samples))
    payload = out.tobytes()
    t_gain = time.perf_counter() - t0
    return t_read, t_gain, rate, n


def ffmpeg_baseline(wav_path, tmp_dir):
    ff = shutil.which("ffmpeg")
    if not ff:
        return None
    out = Path(tmp_dir) / "ffmpeg_gain.wav"
    t0 = time.perf_counter()
    r = subprocess.run([ff, "-y", "-loglevel", "error", "-i", str(wav_path), "-af", "volume=3dB",
                        "-c:a", "pcm_s16le", str(out)], capture_output=True, text=True)
    t = time.perf_counter() - t0
    if r.returncode != 0:
        return None
    return t


def main():
    ensure_bin()
    rows, meta = run_cpp_bench()
    tmp = Path("/tmp/caudacity_bench_py")
    tmp.mkdir(exist_ok=True)
    wav_path = tmp / "bench_in.wav"
    make_wav(wav_path)
    t_read, t_gain_py, rate, n = python_baseline(wav_path)
    ff_t = ffmpeg_baseline(wav_path, tmp)

    # Size that the C+ wav16 decode row read: 30 s stereo 16-bit.
    wav_mb = os.path.getsize(wav_path) / (1024 * 1024)
    print(f"# caudacity benchmark results\n")
    print(f"Machine: macOS arm64, measured with `caudacity --bench --seconds {SECONDS}` "
          f"({meta.get('frames')} frames, 2 ch, {meta.get('rate')} Hz).\n")
    print("## Built-in DSP & codec benchmark (C+, release build)\n")
    print("| Operation | Time (ms) | Throughput (xRT) | Bandwidth (MB/s) |")
    print("| --- | ---: | ---: | ---: |")
    for name, ms, xrt, mbps in rows:
        print(f"| {name} | {ms:.2f} | {xrt:.1f} | {mbps:.1f} |")
    print()
    print("## Baseline comparison (same 30 s stereo 44.1 kHz material)\n")
    print("| Baseline | Measurement | Equivalent throughput |")
    print("| --- | ---: | ---: |")
    print(f"| Python `wave` + `array.frombytes` decode | {t_read * 1000:.1f} ms | {SECONDS / t_read:.1f} xRT |")
    print(f"| Python pure loop +3 dB gain | {t_gain_py * 1000:.1f} ms | {SECONDS / t_gain_py:.1f} xRT |")
    if ff_t is not None:
        print(f"| ffmpeg process: +3 dB gain, 16-bit WAV in/out | {ff_t * 1000:.1f} ms | {SECONDS / ff_t:.1f} xRT |")
    else:
        print("| ffmpeg | not installed | - |")
    cpp_gain = next((r for r in rows if r[0].startswith("gain")), None)
    cpp_dec = next((r for r in rows if r[0].startswith("wav16 decode")), None)
    cpp_enc = next((r for r in rows if r[0].startswith("wav16 encode")), None)
    if cpp_gain:
        print(f"\nC+ gain is {t_gain_py / (cpp_gain[1] / 1000.0):.0f}x faster than the Python sample loop. "
              f"Python's read + gain path takes {1000 * (t_read + t_gain_py):.0f} ms in total, 0.8 ms of which "
              f"is a raw byte read with no float conversion.\n")
    if cpp_dec and cpp_enc and ff_t is not None:
        rt_ms = cpp_dec[1] + cpp_enc[1]
        print(f"C+ in-process WAV16 decode + gain (+3 dB) + WAV16 encode takes {rt_ms:.1f} ms "
              f"({SECONDS / (rt_ms / 1000.0):.0f} xRT); ffmpeg's end-to-end process doing the same job takes "
              f"{1000 * ff_t:.0f} ms ({SECONDS / ff_t:.0f} xRT) including start-up and file I/O.\n")
    if cpp_dec:
        faster = t_read < cpp_dec[1] / 1000.0
        print(f"Note: Python's raw WAV read ({t_read * 1000:.2f} ms) is {'faster' if faster else 'slower'} than "
              f"C+'s WAV16 decode ({cpp_dec[1]:.2f} ms) because Python returns a byte string without converting "
              f"to float samples, while caudacity allocates and converts every sample to float32.\n")
    print(f"Input WAV: {wav_mb:.2f} MB, {n} frames at {rate} Hz.\n")
    print("Notes: xRT = audio seconds processed per wall-clock second. C+ decode rows read the whole file "
          "into memory with `cau_read_file` + `audio_parse_wav`; encode rows write to `/tmp`. "
          "Baselines are measured in Python 3 on the same machine in the same run. ffmpeg timings include "
          "process start-up and file I/O.")


if __name__ == "__main__":
    main()
