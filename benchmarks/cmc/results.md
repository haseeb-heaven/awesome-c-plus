# cmc benchmark results

Measured on this Apple Silicon MacBook Pro (arm64, macOS 27.x) with the release build `apps/cmc/bin/cmc` (C+ 0.3.3-alpha, `--release --default --sanitize=none`), 254000 bytes. Reproduce with `python3 benchmarks/cmc/bench.py --write`.

## 1. Frame render + diff write (240-entry directory, cursor moves every frame)

| Terminal | Frames | Render+diff ms/frame | Diff fps | Diff bytes/frame | Full redraw ms/frame | Full fps | Full bytes/frame | Bytes ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 80x24 | 1000 | 0.017 | 58903.2 | 197.8 | 0.024 | 41271.2 | 3821.2 | 5.2% |
| 120x40 | 1000 | 0.040 | 25045.7 | 376.9 | 0.089 | 11251.4 | 9316.4 | 4.0% |
| 200x60 | 1000 | 0.117 | 8512.3 | 573.1 | 0.366 | 2733.4 | 19063.2 | 3.0% |

The diff writer emits only the rows/cells that changed since the previous frame; a navigation keystroke costs a few hundred bytes instead of re-emitting the whole screen, and the diff path is faster than a full redraw at every size.

## 2. Directory listing (5,000 files, sorted by name)

| Metric | Value |
| --- | ---: |
| Entries listed | 5000 |
| Listing + sort | 33.784 ms/iteration |
| Throughput | 147998 entries/s |
| `ls -la` on the same directory (reference) | 68.789 ms |

## 3. File copy (32 MiB)

| Implementation | ms/run | MiB/s |
| --- | ---: | ---: |
| cmc `fs_copy_file` (128 KiB buffer, mtime preserved) | 171.93 | 186.1 |
| system `cp` (reference) | 196.31 | 163.0 |

cmc's copy loop runs at 186.1 MiB/s vs 163.0 MiB/s for system `cp`.

## 4. Startup (process spawn to first frame, text snapshot 120x40)

| Command | Median wall time |
| --- | ---: |
| `cmc --snapshot` | 7.45 ms |
| `ls -la` (reference) | 41.46 ms |

## Method

- `--bench render` renders the full TUI into the cell grid, then diffs it against the previous frame (`present`), 1000 frames per size; the full-redraw baseline invalidates the previous frame every iteration.
- `--bench list` reloads and re-sorts the 5,000-entry directory 50 times.
- `--bench copy` copies a 32 MiB file five times into the right panel's directory.
- Startup and the `ls`/`cp` references use medians over 9 (`ls`) / 3 (`cp`) runs.
- No network; all fixtures are created under a temporary directory.
