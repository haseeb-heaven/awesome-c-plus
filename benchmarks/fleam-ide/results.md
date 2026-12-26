# Fleam IDE benchmarks

Measured on this machine (Apple Silicon MacBook Pro, macOS 26, arm64) with the
release build of `apps/fleam-ide/bin/fleam-ide` (321 KB):

```
python3 benchmarks/fleam-ide/bench.py --json /tmp/fleam-bench.json
```

Every number below comes from that run. Editing, find and index timings go
through the real engine over the `--headless` JSON-lines protocol (one command
per line, one JSON reply per command), so they include the protocol round trip
and are an upper bound for what the SDL3 event loop sees in process.

| Metric | Result |
| --- | --- |
| Cold start, headless CLI (`--exec`, median of 5) | 8.5 ms |
| Built-in selftest (87 assertions, median of 5) | 19.4 ms |
| Insert line + Enter round trip (2,000 ops) | 479 µs / op |
| Undo round trip (2,000 undos) | 56 µs / op |
| Index a 20,000-line file (775 KB) | 8.3 ms |
| Find next match (400 calls on that file) | 1.28 ms / call |
| Replace all — 400 hits in 20,000 lines | 4.0 ms |
| Index a 200-file project (400 symbols) | 13.5 ms |
| Completion query (50 calls, after index) | 0.06 ms |
| Compiler diagnostics behind F7 (`c+ check`, 1 error) | 985 ms |
| GUI idle RSS (window open on the demo project) | 80.7 MB |
| Release binary size | 321 KB |

## Reading the numbers

- The editor core is small and allocation-light: a keystroke costs a few
  hundred microseconds including the JSON round trip, and undo is a snapshot
  swap at ~56 µs, so redo/undo stays interactive on the files the demo opens.
- Find scans the whole document per call (no index): 1.3 ms on a 775 KB file is
  well under a 16 ms frame. Replace-all rewrites the buffer once per hit and
  then snapshots once, which is why 400 replacements cost one find pass plus
  edits (4 ms total).
- Project indexing is single pass over `.cp`/`.hp` files with a brace-depth
  symbol scanner: 200 files in 13.5 ms means popping open a folder is
  effectively instant, and completions are served from memory at 60 µs.
- The 985 ms check is the C+ compiler itself (`c+ check` spawns clang), not the
  IDE; the IDE's share is a process spawn plus parsing stderr.
- The 80 MB RSS is SDL3 plus the software renderer's 1440x900 window surface
  and system font atlas, not the document.

## Baseline

The baseline is the original **Fleam** (`anartz/Blood-Ide`), a Blood program
that shells out to `blood lsp` and renders a TUI. It cannot be built and run on
this machine (no Blood GUI/TUI runtime stack installed), so no direct head-to-
head numbers are reported here. The functional comparison — what the original
Fleam offers and what this port does — lives in
[apps/fleam-ide/README.md](../../apps/fleam-ide/README.md).
