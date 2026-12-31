# macos-launcher — fuzzy hotkey launcher

A Spotlight-style app launcher written in C+: a **prefix-indexed fuzzy matcher** over a contiguous pool of application names (scanned from `/Applications`, `/System/Applications`, and `~/Applications`), an SDL3 panel with live results. Press Return to launch the selected app.

![macos-launcher with query "chr"](../../docs/screenshots/macos-launcher/macos-launcher-query.png)

## Why C+?

The index, matcher, ranking and SDL3 panel/UI live in `src/launcher_core.cp` with its API in `src/launcher_core.hp`, compiled by the C+ driver in default checked mode (`c+ build --release`) on the C+ stdlib SDL3 facade (`stdlib/gfx_sdl3.hp`, `stdlib/input.hp`).

## How the matcher works

* **Contiguous pool** — app names and paths are stored back-to-back in one 512 KiB pool buffer; the index stores offsets, not pointers.
* **Prefix index** — apps are sorted by name, then registered in every first-character bucket of every word in their name, so "Google Chrome" is indexed under both `G` and `C`. A query only scans the bucket for its first character instead of the whole pool.
* **Scoring** (`lch_score`, higher wins):
  * exact match: 1000
  * name prefix: 800 − (length gap), +50 if the query ends on a word boundary
  * word-boundary prefix: 650 − position penalty − length gap
  * substring: 500 − position penalty − length gap
  * subsequence: 300 + boundary/adjacency bonuses − gap penalty − length gap
* Ties break by shorter name, then alphabetical. Empty query lists all apps alphabetically.

Built-in commands (modelled on davidpdrsn/blood-launcher's actions):

| Action | Queries (aliases) |
| --- | --- |
| Window: Left half / Right half / Center / Maximize | `left half`, `tile left`, `centre`, `full screen`, … |
| Toggle System Appearance | `Toggle Dark Mode`, `Toggle Light Mode`, `Toggle Theme` |
| Screen saver | `Start screen saver`, `screensaver` |
| Sleep | `Sleep computer`, `Sleep Mac` |

The window layouts move the front window through the Accessibility
`AXPosition` / `AXSize` attributes; appearance, screen saver and sleep go
through `open` / `osascript` (`src/mac_shim.m`, plain C ABI). Choices are
recorded in `~/Library/Application Support/macos-launcher/history.tsv` and
ranked first on the next query, the way the original's learned history does.

## Usage

```sh
macos-launcher                    # open the launcher; ⌥Space toggles it globally
macos-launcher --show chr         # open the panel with an initial query
macos-launcher --query chr        # headless: print ranked matches (score<TAB>name<TAB>path)
macos-launcher --query chr --json --limit 5
macos-launcher --list             # list indexed apps
macos-launcher --count            # number of indexed apps
macos-launcher --selftest         # headless ranking checks (8 checks)
macos-launcher --commands         # list built-in commands (window layouts, appearance, ...)
macos-launcher --run "left half"  # run the top match (app or command) headlessly
```

In the panel: type to filter, `↑`/`↓` to choose, `Return` to launch, `Esc` to hide, double-click to launch.

## Build

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh          # -> bin/macos-launcher and dist/macos-launcher-macos-arm64
```

Linux: `./build.sh` builds the same CLI + SDL3 panel (install SDL3 development files).
Windows: see `build.ps1` (requires SDL3 development files).

## Tests

```sh
python3 -m pytest tests/macos-launcher/test_macos_launcher.py -q    # 7 tests
```

The GUI test opens the panel with `--show calculator`, sends Return via System Events, and asserts that `Calculator.app` was launched.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 27, arm64) with `benchmarks/macos-launcher/bench.py`:

| Metric | Value |
| --- | --- |
| Release binary size | 99,664 bytes |
| Indexed apps (this machine) | 127 |
| Cold CLI query (`--query chr`, start + scan + rank) | 7.56 ms median |
| GUI cold start to window | 324 ms |
| Idle RSS | 93.1 MB |
| Idle CPU | 0.1 % |

See [benchmarks/macos-launcher/results.md](../../benchmarks/macos-launcher/results.md).
