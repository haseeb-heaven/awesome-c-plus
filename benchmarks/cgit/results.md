# cgit benchmark results

Measured with `python3 benchmarks/cgit/bench.py` on the same machine for both
tools, so the comparison is end-to-end: every number is the wall-clock time of
a real subprocess invocation (`cgit <args>` vs `git <args>`) in a fresh
temporary repository, including process start-up, object hashing, zlib
compression, index I/O and worktree scanning.

- Machine: Apple Silicon MacBook Pro (arm64), macOS 27.2.1
- Baseline: `git 2.39.1` (Homebrew), same environment (`GIT_CONFIG_NOSYSTEM=1`, no global config)
- Build: cgit 0.1.0, C+ 0.3.3-alpha `--release --sanitize=none`
- Method: `init`, `status`, `log` and `rev-parse` are the median of 3–5 runs; `add`, `commit`,
  `diff`, `merge` and `clone` are single timed runs over freshly prepared repositories.

| Workload | cgit (ms) | git (ms) | cgit / git | Notes |
| --- | ---: | ---: | ---: | --- |
| `init -b main` | 18.3 | 69.3 | 0.26x (cgit faster) | |
| `add` 100 files (~30 lines each) | 47.1 | 432.6 | 0.11x (cgit faster) | cgit compresses through zlib directly in-process |
| `commit` (100-file initial commit) | 12.4 | 99.8 | 0.12x (cgit faster) | |
| `status` clean (40 tracked files) | 144.6 | 51.0 | 2.84x slower | cgit re-hashes every tracked file instead of trusting mtime/size |
| `status` with 1 modified file | 329.5 | 54.4 | 6.06x slower | dirty files are hashed twice (index build + worktree compare) |
| `log --oneline` (20 commits, 40 files each) | 36.0 | 52.6 | 0.68x (cgit faster) | |
| `log --oneline` (100 commits, 1 file each) | 29.3 | 57.3 | 0.51x (cgit faster) | |
| `rev-parse HEAD~10` | 25.8 | 44.3 | 0.58x (cgit faster) | |
| `diff` (1200-line file, 1 line changed) | 23.8 | 36.2 | 0.66x (cgit faster) | Myers diff over lines |
| `merge` 3-way (400-line file, 2 edits) | 14.4 | 199.6 | 0.07x (cgit faster) | clean merge with a new merge commit |
| `clone` local (20 commits, 800 files) | 785.6 | 705.9 | 1.11x slower | cgit copies objects one loose object at a time (git hardlinks a pack) |

## Reading the numbers

- **cgit is faster** on operations that are dominated by writing or reading
  objects (`init`, `add`, `commit`, `log`, `rev-parse`, `diff`, `merge`) because
  it skips git's extra configuration, attribute and hook machinery.
- **cgit is slower on `status`** because the worktree comparison always
  re-hashes file contents; git uses the cached `stat()` data in the index to
  skip unchanged files. This is the main known performance gap and the first
  place to optimize (trust `mtime`/`size` when they match, like git does).
- **local `clone`** is close to git (1.11x slower): both walk the same history
  and write the same number of files, but cgit writes every object as a loose
  zlib stream rather than reusing a packfile.

## Reproduce

```sh
python3 benchmarks/cgit/bench.py          # prints the markdown table
python3 benchmarks/cgit/bench.py --json out.json
```
