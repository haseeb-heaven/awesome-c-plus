# doom-cplus benchmark results

Measured on this Apple Silicon MacBook Pro (macOS 26/27, arm64) with the
release binary built by `build.sh` (`c+ build --release`), headless mode
`--bench N` (simulation + full 960x600 software render per frame, no window).

| Frames | ms / frame | Frames per second |
| ---: | ---: | ---: |
| 300 | 5.57 | 180 |
| 600 | 5.57 | 180 |
| 1200 | 5.42 | 185 |

Run it yourself:

```sh
python3 benchmarks/doom-cplus/bench.py
```
