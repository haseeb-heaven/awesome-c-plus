#!/usr/bin/env python3
"""Pure-Python cloth solver baseline for sewing-pattern.

Port of the same 24x16 SoA Verlet solver (384 particles, 1,418 constraints,
8 Gauss-Seidel iterations, 1/60 s step) from apps-desktop/sewing-pattern.
Usage: sewing_cloth_py.py --bench N
"""
import math
import sys
import time


class Cloth:
    def __init__(self, cols=24, rows=16, spacing=28.0, iterations=8):
        self.cols, self.rows = cols, rows
        self.iterations = iterations
        n = cols * rows
        self.n = n
        self.px = [0.0] * n
        self.py = [0.0] * n
        self.ox = [0.0] * n
        self.oy = [0.0] * n
        self.pinned = [0] * n
        margin = 40.0
        for r in range(rows):
            for col in range(cols):
                i = r * cols + col
                self.px[i] = margin + col * spacing
                self.py[i] = margin + r * spacing
                self.ox[i] = self.px[i]
                self.oy[i] = self.py[i]
        for h in (0, cols // 2, cols - 1):
            self.pinned[h] = 1
        self.floor_y = margin + (rows - 1) * spacing + 96.0
        self.ca, self.cb, self.crest, self.cstiff = [], [], [], []

        def add(a, b, stiff):
            dx = self.px[b] - self.px[a]
            dy = self.py[b] - self.py[a]
            self.ca.append(a)
            self.cb.append(b)
            self.crest.append(math.sqrt(dx * dx + dy * dy))
            self.cstiff.append(stiff)

        for r in range(rows):
            for c in range(cols):
                ci = r * cols + c
                if c + 1 < cols:
                    add(ci, ci + 1, 0.92)
                if r + 1 < rows:
                    add(ci, ci + cols, 0.92)
        for r in range(rows - 1):
            for c in range(cols - 1):
                si = r * cols + c
                add(si, si + cols + 1, 0.35)
                add(si + 1, si + cols, 0.35)
        self.nc = len(self.ca)
        self.time = 0.0
        self.steps = 0
        self.wind = 0.0
        self.wind_base = 35.0

    def step(self, dt):
        px, py, ox, oy, pinned = self.px, self.py, self.ox, self.oy, self.pinned
        dt2 = dt * dt
        base = self.wind_base * (0.65 + 0.35 * math.sin(self.time * 1.7))
        ax_base = base + self.wind
        for i in range(self.n):
            if pinned[i]:
                ox[i] = px[i]
                oy[i] = py[i]
                continue
            ax = ax_base * (0.6 + 0.4 * math.sin(self.time * 3.1 + i * 0.11))
            vx = (px[i] - ox[i]) * 0.985
            vy = (py[i] - oy[i]) * 0.985
            ox[i] = px[i]
            oy[i] = py[i]
            px[i] += vx + ax * dt2
            py[i] += vy + 900.0 * dt2
        ca, cb, crest, cstiff = self.ca, self.cb, self.crest, self.cstiff
        nc = self.nc
        floor_y = self.floor_y
        for _ in range(self.iterations):
            for k in range(nc):
                a = ca[k]
                b = cb[k]
                dx = px[b] - px[a]
                dy = py[b] - py[a]
                d2 = dx * dx + dy * dy
                d = math.sqrt(d2)
                if d < 1e-6:
                    continue
                diff = (d - crest[k]) / d * cstiff[k]
                wa = 0.0 if pinned[a] else 1.0
                wb = 0.0 if pinned[b] else 1.0
                wsum = wa + wb
                if wsum <= 0.0:
                    continue
                ka = diff * (wa / wsum)
                kb = diff * (wb / wsum)
                if wa > 0.0:
                    px[a] += dx * ka
                    py[a] += dy * ka
                if wb > 0.0:
                    px[b] -= dx * kb
                    py[b] -= dy * kb
            for i in range(self.n):
                if pinned[i]:
                    continue
                if py[i] > floor_y:
                    py[i] = floor_y
                    ox[i] = px[i] + (ox[i] - px[i]) * 0.55
        self.time += dt
        self.steps += 1


def main():
    steps = 2000
    if "--bench" in sys.argv:
        steps = int(sys.argv[sys.argv.index("--bench") + 1])
    c = Cloth()
    dt = 1.0 / 60.0
    t0 = time.perf_counter()
    for _ in range(steps):
        c.step(dt)
    elapsed = time.perf_counter() - t0
    print(f"steps={steps} total_ms={elapsed * 1000.0:.2f} "
          f"us_per_step={elapsed * 1e6 / steps:.2f} "
          f"steps_per_sec={steps / elapsed:.1f} "
          f"particles={c.n} constraints={c.nc}")


if __name__ == "__main__":
    main()
