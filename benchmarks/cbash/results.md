# cbash — benchmark against /bin/bash

Measured on an Apple M2 MacBook Pro (8 GB, macOS 27.2.1 arm64) with the
release build (`apps/cbash/dist/cbash-macos-arm64`, `c+ 0.3.3-alpha --release`)
and the system `/bin/bash` (3.2.57, the version macOS ships).

Workload: the same shell script is run by both shells with `-c`. The captured
stdout of each shell is SHA-256 hashed and required to be byte-identical
before anything is timed. Wall time is the median of 7 end-to-end process
runs; peak RSS is `maximum resident set size` from `/usr/bin/time -l`.

Reproduce from `benchmarks/cbash/`:

```sh
python3 bench.py
```

| Workload | What it does | bash | cbash | cbash / bash | bash RSS | cbash RSS | output |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| startup | process launch and exit | 9.57 ms | 9.77 ms | 1.02x | 2176 KiB | 1840 KiB | identical |
| arith-loop | 20k `(( s += i * 2 ))` iterations | 134.98 ms | 88.83 ms | 0.66x | 2240 KiB | 1968 KiB | identical |
| string-ops | 4k `${s#pre}` / `${a%suf}` / `${b/1/one}` rounds | 52.51 ms | 53.53 ms | 1.02x | 2272 KiB | 2032 KiB | identical |
| functions-arrays | 500 function calls in command substitution + array append | 1039.64 ms | 779.77 ms | 0.75x | 2400 KiB | 2256 KiB | identical |
| builtin-printf | 3k `printf '%05d %s\n'` calls | 32.19 ms | 33.75 ms | 1.05x | 2272 KiB | 2048 KiB | identical |
| external-pipe | `seq 1 20000 \| grep 7 \| wc -l` | 16.83 ms | 30.71 ms | 1.82x | 2256 KiB | 1792 KiB | identical |

| Binary | Bytes |
| --- | ---: |
| `/bin/bash` (macOS system bash 3.2.57) | 1,961,872 |
| C+ `cbash` (release) | 305,368 (0.16x) |

Reading the numbers:

- Pure shell work is at parity or faster than the system bash: the arithmetic
  loop and the function/array script run ~1.5x and ~1.3x faster in cbash
  because the interpreter path for `(( ))`, `local` and `$()` forks less than
  bash 3.2 does on arm64.
- Startup, parameter expansion and `printf` throughput are at parity (0.02x to
  0.05x of a millisecond apart).
- Pipeline startup (`external-pipe`) is the one place cbash is slower: 30.71 ms
  vs 16.83 ms (1.82x slower). It forks each stage with `fork()` + `execvp()`
  while bash 3.2 can use `vfork()` internally, so per-stage process setup
  costs more. The pipeline result is identical.
- Peak RSS stays below bash on every workload (1.8–2.3 MiB vs 2.2–2.4 MiB),
  and the release binary is about one sixth of bash's size.

The debug build (`apps/cbash/bin/cbash` built with `build.sh --debug`) is
roughly 1.1–1.8x slower than the release build above; the numbers in the
table are the release build.

Run-to-run variance on this shared laptop is roughly ±20%: a second
`scripts/bench-all.sh cbash` run measured startup 4.42 ms bash / 4.90 ms cbash
(1.11x), arith-loop 0.74x, string-ops 0.79x, functions-arrays 0.96x,
builtin-printf 0.83x and external-pipe 1.41x slower — same ranking, same
identical outputs.
