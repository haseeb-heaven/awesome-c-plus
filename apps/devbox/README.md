# devbox — Developer Swiss-Army CLI in Modern C+ (port of Goose devbox)

devbox is a Modern C+ port of [awesome-goose devbox](https://github.com/haseeb-heaven/awesome-goose/blob/main/src/cli/devbox/devbox.goose) (Goose, MIT): UUIDv4/UUIDv7 generation, secure password generation, base64 encode/decode, a deterministic 64-bit hash, and file statistics in one small zero-dependency binary.

![devbox demo](../../docs/screenshots/devbox/demo.png)

## Why C+

The port keeps the original command line, output format (including ANSI colors and exit codes) and algorithms: the 64-bit hash and splitmix64 RNG are ported from the Goose stdlib, UUIDs follow RFC 9562 (v4 random, v7 monotonic timestamp + counter), and base64 matches the Goose stdlib's strict validation. The Goose original ships a macOS arm64 release binary; the C+ build is byte-identical on the deterministic commands and is 0.91x its size.

## Build and run

```sh
bash apps/devbox/build.sh            # macOS / Linux -> bin/devbox, dist/devbox-macos-arm64
apps/devbox/bin/devbox --help
```

The build script resolves `CPLUS` (or `~/.capy/work/cplus-sdk-0.4.0/bin/c+`, then `c+` on PATH) and accepts `--release` (default) or `--debug`.

Windows: `build.ps1` builds `bin/devbox.exe` with the C+ Windows SDK (`C+` compiler on PATH or `CPLUS` set). It has not been run on Windows here.

## Commands

| Command | Description |
| --- | --- |
| `devbox uuid [--v4\|--v7] [-n COUNT]` | Generate RFC 9562 UUIDs (v4 default, count 1–100) |
| `devbox pass [-l LEN] [-n COUNT] [--no-symbols]` | Generate unbiased passwords (`LEN` 4–256, default 20; count 1–50) and show entropy bits |
| `devbox b64 encode <text>` / `devbox b64 decode <text>` | Base64 encode or decode (RFC 4648, padded, strict validation) |
| `devbox hash <text>` | 64-bit Goose stdlib hash in hex (`0x…`) |
| `devbox stats <file>` | Bytes, lines, words, longest line and non-ASCII byte count |
| `devbox demo` | Showcase every tool in one colored view |
| `devbox --test` | Built-in self tests (UUIDv4/v7, Base64, password, hash, stats) |
| `devbox --no-color …` | Disable ANSI colors on any command |

Exit codes match the original: 0 on success, 1 on runtime errors (invalid base64, unreadable file), 2 on usage errors or unknown commands.

### Examples

```sh
$ devbox uuid -n 2
c2681a1a-2ed7-44e1-9b04-1cccdf18cbe2
874634f1-957a-4ca0-9b25-1b47da0738ee

$ devbox uuid --v7 -n 2
01a2c5b2-dcd7-71d9-ae0a-959f9fd7b571
01a2c5b2-dcd8-772c-8e65-d95ad815360a

$ devbox --no-color pass -l 16 --no-symbols
DyFz8rPlxjBiMJU1  (95 bits)

$ devbox --no-color b64 encode "Heaven Goose"
SGVhdmVuIEdvb3Nl

$ devbox --no-color hash "Heaven Goose"
0x01481c67903d64a2

$ devbox --no-color stats src/devbox.cp
file: src/devbox.cp

bytes: …  lines: …  words: …  max_line: …  non_ascii: 0
```

## Run in the browser (WebAssembly)

Built to `web/wasm/devbox.wasm` by `web/build-wasm.sh` from this same source
(`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`). The
virtual terminal supplies argv, the in-memory file system and stdout capture,
so `uuid`, `pass`, `b64`, `hash`, `stats` and `demo` run the real `main()`.
The shim's `getentropy()` draws from a page-clock-seeded splitmix64 stream,
so UUIDs and passwords differ between calls. Try it in `web/index.html`
(`?app=devbox`).

## Tests

```sh
python3 -m pytest tests/devbox -q
```

`tests/devbox/test_devbox.py` builds the binary if needed and drives the CLI end to end: help
text, self tests, known hash vectors, base64 round-trips/errors, UUID v4/v7 format and
monotonicity, password length/charset/entropy, file statistics, colors, exit codes, plus an
optional byte-for-byte differential check against the Goose original when it is present at
`~/.capy/work/goose-bins/devbox-macos-arm64`.

## Benchmark

Baseline: Goose `devbox` v2.2.1 macOS arm64 release binary (same program, Goose source).
Run `python3 benchmarks/devbox/bench.py`. Median of 15 end-to-end process runs:

| Workload | Goose (ms) | C+ (ms) | C+ / Goose |
| --- | ---: | ---: | ---: |
| `stats` on a 256 KiB corpus | 4.89 | 6.07 | 1.24x slower |
| `b64 encode` (512 B) | 3.94 | 3.15 | 0.80x faster |
| `uuid --v4 -n 100` | 3.80 | 3.85 | 1.01x |
| `--test` | 4.07 | 4.18 | 1.03x |

| Metric | Goose | C+ | C+ / Goose |
| --- | ---: | ---: | ---: |
| Binary size | 128,840 bytes | 117,112 bytes | 0.91x |

Full numbers: [benchmarks/devbox/results.md](../../benchmarks/devbox/results.md).
