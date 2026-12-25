#!/usr/bin/env python3
"""Pure-Python boids + spatial hash baseline (same algorithm as flock_core.h).

Usage: python3 baseline.py [boids] [frames]
Prints a JSON line with wall time and steps/sec so bench.py can compare it
with the C+ native and WebAssembly builds.
"""
import json
import math
import sys
import time

W, H = 1280.0, 800.0
CELL, GW, GH = 32.0, 40, 25
PERCEPT, SEP = 28.0, 10.0


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 2048
    frames = int(sys.argv[2]) if len(sys.argv) > 2 else 30
    rng = [0xC0FFEE11]

    def rnd():
        x = rng[0]
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        rng[0] = x & 0xFFFFFFFF
        return rng[0]

    px, py, vx, vy = [], [], [], []
    for _ in range(n):
        px.append((rnd() & 0xFFFF) / 65536.0 * W)
        py.append((rnd() & 0xFFFF) / 65536.0 * H)
        a = (rnd() & 0xFFFF) / 65536.0 * 2 * math.pi
        sp = 35.0 + (rnd() & 0xFFFF) / 65536.0 * 30.0
        vx.append(math.cos(a) * sp)
        vy.append(math.sin(a) * sp)

    buckets = [[] for _ in range(GW * GH)]
    t0 = time.perf_counter()
    steps = 0
    for _ in range(frames):
        for b in buckets:
            b.clear()
        for i in range(n):
            cx = min(GW - 1, int(px[i] / CELL))
            cy = min(GH - 1, int(py[i] / CELL))
            buckets[cy * GW + cx].append(i)
        nax = [0.0] * n
        nay = [0.0] * n
        for i in range(n):
            kx = px[i]
            ky = py[i]
            kvx = vx[i]
            kvy = vy[i]
            cx = min(GW - 1, int(kx / CELL))
            cy = min(GH - 1, int(ky / CELL))
            sx = sy = alx = aly = cohx = cohy = 0.0
            nb = 0
            for oy in (-1, 0, 1):
                gy = (cy + oy) % GH
                row = gy * GW
                for ox in (-1, 0, 1):
                    gx = (cx + ox) % GW
                    for j in buckets[row + gx]:
                        if j == i:
                            continue
                        dx = px[j] - kx
                        dy = py[j] - ky
                        if dx > W * 0.5:
                            dx -= W
                        elif dx < -W * 0.5:
                            dx += W
                        if dy > H * 0.5:
                            dy -= H
                        elif dy < -H * 0.5:
                            dy += H
                        d2 = dx * dx + dy * dy
                        if d2 > PERCEPT * PERCEPT or d2 < 1e-6:
                            continue
                        nb += 1
                        alx += vx[j]
                        aly += vy[j]
                        cohx += dx
                        cohy += dy
                        if d2 < SEP * SEP:
                            inv = 1.0 / d2
                            sx -= dx * inv
                            sy -= dy * inv
            if nb:
                invn = 1.0 / nb
                nax[i] = sx * 24.0 + (alx * invn - kvx) * 1.35 + cohx * invn * 0.55
                nay[i] = sy * 24.0 + (aly * invn - kvy) * 1.35 + cohy * invn * 0.55
        dt = 1.0 / 60.0
        for i in range(n):
            x = vx[i] + nax[i] * dt
            y = vy[i] + nay[i] * dt
            sp = math.hypot(x, y)
            if sp > 92.0:
                x, y = x / sp * 92.0, y / sp * 92.0
            elif sp < 34.0:
                x, y = x / sp * 34.0, y / sp * 34.0
            vx[i], vy[i] = x, y
            px[i] = (px[i] + x * dt) % W
            py[i] = (py[i] + y * dt) % H
        steps += 1
    dt_all = time.perf_counter() - t0
    print(json.dumps({"impl": "python", "boids": n, "frames": steps, "seconds": dt_all,
                      "steps_per_sec": steps / dt_all, "boid_steps_per_sec": steps * n / dt_all}))


if __name__ == "__main__":
    main()
