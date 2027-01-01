# C+ Apps & Games Showcase

![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)
![C+](https://img.shields.io/badge/C%2B-v0.4.0--alpha-6e40c9.svg)
![Projects: 93](https://img.shields.io/badge/projects-93-brightgreen.svg)

![Release: v2.0.0](https://img.shields.io/badge/release-v2.0.0-blue.svg)
![Platform: macOS arm64 release | Linux and Windows source](https://img.shields.io/badge/platform-macOS%20release%20%7C%20Linux%20%26%20Windows%20source-lightgrey.svg)

Real-world CLI tools, desktop apps, AI utilities and games built in **C+** —
a C-compatible language with compiler- and runtime-assisted safety checks for
supported patterns (experimental alpha; **not memory-safe in every situation**)
from [haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus). See
[Safety guarantees](#safety-guarantees) below.

Every project here is a real, working implementation, not a stub. All 93
projects ship an end-to-end test suite, a measured benchmark and screenshots,
and 88 of them commit a release build under `dist/` (`cmemprof` is built by its
`build.sh`). See [Platform support](docs/PLATFORM_SUPPORT_MATRIX.md) for the
per-project matrix.

**⬇️ [Download v2.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v2.0.0)**
— prebuilt release archives (`.tar.gz`, preserving the executable bit) plus
`SHA256SUMS.txt`. The exact asset list is in [Download / Releases](#download--releases).

**Jump to:** [Download](#download--releases) · [Projects & screenshots](#projects--screenshots) ·
[Benchmarks](#benchmarks) · [Build, test, benchmark](#build-test-benchmark)

## Download / Releases

**Prebuilt binaries are attached to [Release v2.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v2.0.0)**,
compiled in **release** mode with C+ v0.4.0-alpha: 79 macOS arm64 archives and
75 Linux x86_64 archives. Four macOS-only apps (`cbrowser`, `cobs`,
`macos-computer-use`, `macos-launcher`) have no Linux archive; `cody`,
`sewing-pattern` and `theos-reader` ship their headless core on Linux and are
listed as optional in `scripts/release-matrix.json`. The table below lists the release's actual assets; see
[docs/PLATFORM_SUPPORT_MATRIX.md](docs/PLATFORM_SUPPORT_MATRIX.md) for how each
project builds on macOS, Linux and Windows.

Each binary ships inside a `.tar.gz` (for example `uq-macos-arm64.tar.gz`).
GitHub release assets are plain downloads that always arrive as mode `0644`, so
a raw binary fails with `permission denied` until it is made executable; a
`.tar.gz` stores the Unix mode, so extracting it gives a ready-to-run file.

<!-- release-table:start -->
| Attached to [v2.0.0](https://github.com/haseeb-heaven/awesome-c-plus/releases/tag/v2.0.0) | Assets |
| --- | --- |
| macOS arm64 project binaries (79) | [catatui](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/catatui-macos-arm64.tar.gz) · [caudacity](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/caudacity-macos-arm64.tar.gz) · [cawk](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cawk-macos-arm64.tar.gz) · [cbash](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cbash-macos-arm64.tar.gz) · [cbison](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cbison-macos-arm64.tar.gz) · [cblender](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cblender-macos-arm64.tar.gz) · [cbrowser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cbrowser-macos-arm64.tar.gz) · [ccoreutils](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ccoreutils-macos-arm64.tar.gz) · [ccplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ccplus-macos-arm64.tar.gz) · [ccurl](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ccurl-macos-arm64.tar.gz) · [cdbstudio](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cdbstudio-macos-arm64.tar.gz) · [cdu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cdu-macos-arm64.tar.gz) · [cduck](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cduck-macos-arm64.tar.gz) · [cedit](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cedit-macos-arm64.tar.gz) · [celf](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/celf-macos-arm64.tar.gz) · [cemacs](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cemacs-macos-arm64.tar.gz) · [cfd](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cfd-macos-arm64.tar.gz) · [cflex](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cflex-macos-arm64.tar.gz) · [cformat](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cformat-macos-arm64.tar.gz) · [cgdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cgdb-macos-arm64.tar.gz) · [cgimp](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cgimp-macos-arm64.tar.gz) · [cgit](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cgit-macos-arm64.tar.gz) · [cgrep](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cgrep-macos-arm64.tar.gz) · [chaproxy](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/chaproxy-macos-arm64.tar.gz) · [chtop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/chtop-macos-arm64.tar.gz) · [cinkscape](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cinkscape-macos-arm64.tar.gz) · [cjq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cjq-macos-arm64.tar.gz) · [ckafka](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ckafka-macos-arm64.tar.gz) · [cleveldb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cleveldb-macos-arm64.tar.gz) · [clsp](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/clsp-macos-arm64.tar.gz) · [cmc](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cmc-macos-arm64.tar.gz) · [cmemcached](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cmemcached-macos-arm64.tar.gz) · [cmemprof](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cmemprof-macos-arm64.tar.gz) · [cnginx](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cnginx-macos-arm64.tar.gz) · [cobs](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cobs-macos-arm64.tar.gz) · [cody](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cody-macos-arm64.tar.gz) · [cpg](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpg-macos-arm64.tar.gz) · [cpip](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpip-macos-arm64.tar.gz) · [cplus-anything](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cplus-anything-macos-arm64.tar.gz) · [cplusdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cplusdb-macos-arm64.tar.gz) · [cpm](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpm-macos-arm64.tar.gz) · [cpostman](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpostman-macos-arm64.tar.gz) · [cprof](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cprof-macos-arm64.tar.gz) · [cprometheus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cprometheus-macos-arm64.tar.gz) · [cproto](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cproto-macos-arm64.tar.gz) · [cpython](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpython-macos-arm64.tar.gz) · [credis](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/credis-macos-arm64.tar.gz) · [crsync](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/crsync-macos-arm64.tar.gz) · [csh](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/csh-macos-arm64.tar.gz) · [cshell-parser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cshell-parser-macos-arm64.tar.gz) · [csql-parser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/csql-parser-macos-arm64.tar.gz) · [csqlite](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/csqlite-macos-arm64.tar.gz) · [cssh](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cssh-macos-arm64.tar.gz) · [cstudio](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cstudio-macos-arm64.tar.gz) · [ctmux](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ctmux-macos-arm64.tar.gz) · [ctools](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ctools-macos-arm64.tar.gz) · [ctreesitter](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ctreesitter-macos-arm64.tar.gz) · [cvi](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cvi-macos-arm64.tar.gz) · [cwasm](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cwasm-macos-arm64.tar.gz) · [cwget](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cwget-macos-arm64.tar.gz) · [cwireshark](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cwireshark-macos-arm64.tar.gz) · [cwriter](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cwriter-macos-arm64.tar.gz) · [doom-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/doom-cplus-macos-arm64.tar.gz) · [fleam-ide](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/fleam-ide-macos-arm64.tar.gz) · [formula-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/formula-cplus-macos-arm64.tar.gz) · [last-drop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/last-drop-macos-arm64.tar.gz) · [macos-computer-use](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/macos-computer-use-macos-arm64.tar.gz) · [macos-launcher](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/macos-launcher-macos-arm64.tar.gz) · [maze-3d](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/maze-3d-macos-arm64.tar.gz) · [mu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/mu-macos-arm64.tar.gz) · [pacman](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/pacman-macos-arm64.tar.gz) · [retro-maze-3d](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/retro-maze-3d-macos-arm64.tar.gz) · [rivet-actors](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/rivet-actors-macos-arm64.tar.gz) · [sewing-pattern](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/sewing-pattern-macos-arm64.tar.gz) · [snake](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/snake-macos-arm64.tar.gz) · [stillroom-backend](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/stillroom-backend-macos-arm64.tar.gz) · [theos-reader](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/theos-reader-macos-arm64.tar.gz) · [tic-tac-toe](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/tic-tac-toe-macos-arm64.tar.gz) · [uq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/uq-macos-arm64.tar.gz) |
| Linux x86_64 project binaries (75) | [catatui](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/catatui-linux-x86_64.tar.gz) · [caudacity](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/caudacity-linux-x86_64.tar.gz) · [cawk](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cawk-linux-x86_64.tar.gz) · [cbash](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cbash-linux-x86_64.tar.gz) · [cbison](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cbison-linux-x86_64.tar.gz) · [cblender](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cblender-linux-x86_64.tar.gz) · [ccoreutils](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ccoreutils-linux-x86_64.tar.gz) · [ccplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ccplus-linux-x86_64.tar.gz) · [ccurl](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ccurl-linux-x86_64.tar.gz) · [cdbstudio](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cdbstudio-linux-x86_64.tar.gz) · [cdu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cdu-linux-x86_64.tar.gz) · [cduck](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cduck-linux-x86_64.tar.gz) · [cedit](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cedit-linux-x86_64.tar.gz) · [celf](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/celf-linux-x86_64.tar.gz) · [cemacs](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cemacs-linux-x86_64.tar.gz) · [cfd](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cfd-linux-x86_64.tar.gz) · [cflex](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cflex-linux-x86_64.tar.gz) · [cformat](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cformat-linux-x86_64.tar.gz) · [cgdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cgdb-linux-x86_64.tar.gz) · [cgimp](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cgimp-linux-x86_64.tar.gz) · [cgit](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cgit-linux-x86_64.tar.gz) · [cgrep](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cgrep-linux-x86_64.tar.gz) · [chaproxy](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/chaproxy-linux-x86_64.tar.gz) · [chtop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/chtop-linux-x86_64.tar.gz) · [cinkscape](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cinkscape-linux-x86_64.tar.gz) · [cjq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cjq-linux-x86_64.tar.gz) · [ckafka](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ckafka-linux-x86_64.tar.gz) · [cleveldb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cleveldb-linux-x86_64.tar.gz) · [clsp](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/clsp-linux-x86_64.tar.gz) · [cmc](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cmc-linux-x86_64.tar.gz) · [cmemcached](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cmemcached-linux-x86_64.tar.gz) · [cmemprof](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cmemprof-linux-x86_64.tar.gz) · [cnginx](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cnginx-linux-x86_64.tar.gz) · [cody](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cody-linux-x86_64.tar.gz) · [cpg](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpg-linux-x86_64.tar.gz) · [cpip](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpip-linux-x86_64.tar.gz) · [cplus-anything](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cplus-anything-linux-x86_64.tar.gz) · [cplusdb](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cplusdb-linux-x86_64.tar.gz) · [cpm](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpm-linux-x86_64.tar.gz) · [cpostman](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpostman-linux-x86_64.tar.gz) · [cprof](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cprof-linux-x86_64.tar.gz) · [cprometheus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cprometheus-linux-x86_64.tar.gz) · [cproto](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cproto-linux-x86_64.tar.gz) · [cpython](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cpython-linux-x86_64.tar.gz) · [credis](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/credis-linux-x86_64.tar.gz) · [crsync](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/crsync-linux-x86_64.tar.gz) · [csh](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/csh-linux-x86_64.tar.gz) · [cshell-parser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cshell-parser-linux-x86_64.tar.gz) · [csql-parser](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/csql-parser-linux-x86_64.tar.gz) · [csqlite](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/csqlite-linux-x86_64.tar.gz) · [cssh](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cssh-linux-x86_64.tar.gz) · [cstudio](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cstudio-linux-x86_64.tar.gz) · [ctmux](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ctmux-linux-x86_64.tar.gz) · [ctools](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ctools-linux-x86_64.tar.gz) · [ctreesitter](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/ctreesitter-linux-x86_64.tar.gz) · [cvi](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cvi-linux-x86_64.tar.gz) · [cwasm](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cwasm-linux-x86_64.tar.gz) · [cwget](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cwget-linux-x86_64.tar.gz) · [cwireshark](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cwireshark-linux-x86_64.tar.gz) · [cwriter](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/cwriter-linux-x86_64.tar.gz) · [doom-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/doom-cplus-linux-x86_64.tar.gz) · [fleam-ide](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/fleam-ide-linux-x86_64.tar.gz) · [formula-cplus](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/formula-cplus-linux-x86_64.tar.gz) · [last-drop](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/last-drop-linux-x86_64.tar.gz) · [maze-3d](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/maze-3d-linux-x86_64.tar.gz) · [mu](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/mu-linux-x86_64.tar.gz) · [pacman](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/pacman-linux-x86_64.tar.gz) · [retro-maze-3d](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/retro-maze-3d-linux-x86_64.tar.gz) · [rivet-actors](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/rivet-actors-linux-x86_64.tar.gz) · [sewing-pattern](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/sewing-pattern-linux-x86_64.tar.gz) · [snake](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/snake-linux-x86_64.tar.gz) · [stillroom-backend](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/stillroom-backend-linux-x86_64.tar.gz) · [theos-reader](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/theos-reader-linux-x86_64.tar.gz) · [tic-tac-toe](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/tic-tac-toe-linux-x86_64.tar.gz) · [uq](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/uq-linux-x86_64.tar.gz) |
| Checksums | [SHA256SUMS-linux-x86_64.txt](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/SHA256SUMS-linux-x86_64.txt) · [SHA256SUMS-macos-arm64.txt](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/SHA256SUMS-macos-arm64.txt) · [SHA256SUMS.txt](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/SHA256SUMS.txt) — SHA-256 for every archive |
| Toolchain records | [TOOLCHAIN-linux-x86_64.txt](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/TOOLCHAIN-linux-x86_64.txt) · [TOOLCHAIN-macos-arm64.txt](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/TOOLCHAIN-macos-arm64.txt) — compiler version and host used for the build |
| SBOM | [sbom.cdx.json](https://github.com/haseeb-heaven/awesome-c-plus/releases/download/v2.0.0/sbom.cdx.json) — CycloneDX 1.5 software bill of materials |
<!-- release-table:end -->

### How to run a release binary

GitHub and browser downloads strip the executable bit, so a raw binary lands as
`-rw-r--r--`. Make it executable and run it in one line:

```sh
chmod +x ./name-macos-arm64 && ./name-macos-arm64
```

```sh
# 1. download the archive (or grab the binary from <group>/<project>/dist/ in a checkout)
gh release download v2.0.0 -R haseeb-heaven/awesome-c-plus -p 'uq-macos-arm64.tar.gz'

# 2. verify the checksum, then extract (the archive keeps the executable bit)
gh release download v2.0.0 -R haseeb-heaven/awesome-c-plus -p 'SHA256SUMS.txt'
shasum -a 256 -c SHA256SUMS.txt --ignore-missing
tar -xzf uq-macos-arm64.tar.gz

# 3. chmod +x is a safe no-op after tar, and required if you grabbed a raw binary;
#    also clear Gatekeeper's quarantine flag if needed
chmod +x uq-macos-arm64
xattr -d com.apple.quarantine uq-macos-arm64 2>/dev/null || true

# 4. run it
./uq-macos-arm64 --help
```

Most CLI tools and demos link only the system library
(`/usr/lib/libSystem.B.dylib`). 26 of the 78 committed macOS binaries link a
Homebrew library — install those before running the affected project:

| Library | Projects (committed `dist/` binaries) | Install |
| --- | --- | --- |
| `libSDL3.0.dylib` | 27 windowed apps and games: `calculator`, `caudacity`, `cblender`, `cdbstudio`, `cedit`, `cgimp`, `cinkscape`, `cobs`, `cody`, `cpostman`, `cstudio`, `cwriter`, `doom-cplus`, `e-journal`, `fleam-ide`, `formula-cplus`, `last-drop`, `macos-launcher`, `maze-3d`, `pacman`, `pixel-studio`, `pomodoro`, `retro-maze-3d`, `sewing-pattern`, `snake`, `theos-reader`, `tic-tac-toe` | `brew install sdl3` |
| `openssl@4` (`libssl`, `libcrypto`) | `ccurl`, `cnginx`, `cssh` | `brew install openssl@4` |
| `libcurl` | `cpostman` | `brew install curl` |
| GTK4 + GtkSourceView 5 (`libgtk-4`, `libgtksourceview-5`) | `code-editor` (the only GTK4 app) | `brew install gtk4 gtksourceview` |

The exact per-project list is generated in
[docs/PLATFORM_SUPPORT_MATRIX.md](docs/PLATFORM_SUPPORT_MATRIX.md). Because the
dylib paths are absolute `/opt/homebrew/...` paths, binaries that link them are
not portable to other machines without the same Homebrew prefix.

Release binaries are built with `--release --sanitize=none`: the compiler's
own runtime checks stay enabled, while the dynamic UBSan dylib is dropped so
they run without Homebrew LLVM. The committed `dist/` binaries and the GitHub
release assets are built separately (the release is regenerated from a tag/CI
run), so do not assume they are byte-identical. The GUI apps and games open a
native macOS window; the other projects are CLI tools — `--help` lists their
commands, and the windowed binaries also accept `--selftest` to run headless.

## Safety guarantees

C+ v0.4.0-alpha is an **experimental alpha and not memory-safe in every
situation** — the compiler's own [LIMITATIONS.md](https://github.com/haseeb-heaven/c-plus/blob/main/docs/LIMITATIONS.md)
says so. It provides compiler- and runtime-assisted checks for supported
patterns: nullability diagnostics, RAII/`drop()` cleanup, known-extent bounds
checks, managed allocations and out-parameter escape analysis. It has no borrow
checker or lifetimes, raw pointers carry no metadata, and C interop is trusted
by default.

In this showcase:

- 54 of 78 `build.sh` scripts pass `--no-werror` (unverified-operation
  diagnostics are warnings there), 39 pass `--default`, and **none** uses
  `--strict`.
- Six macOS applications include Objective-C shims (3,479 lines) compiled by
  Clang outside the C+ analyser.
- The browser WASM builds use a lowering-only pipeline that skips C+ static
  analysis.

Read [docs/SAFETY_GUARANTEES.md](docs/SAFETY_GUARANTEES.md) for the full list of
what is and is not checked, and
[docs/audit/SAFETY_GUARANTEES.md](docs/audit/SAFETY_GUARANTEES.md) for the
probes behind it.

## Why C+

- **C compatibility, zero friction.** `.cp` sources include standard C headers
  unmodified; `sizeof`, struct layouts, unions, raw pointers and the C ABI are
  strictly preserved, so any C library (raylib, libc, OS frameworks) is a direct
  call away.
- **Compile- and run-time checks for supported patterns.** C+ adds
  deterministic RAII/`drop()` cleanup, nullability annotations, array bounds
  checks and a static analyser on top of C, and still compiles through the host
  Clang/LLVM backend to native binaries. It is a pragmatic step up from C, not
  a borrow-checked language — see [Safety guarantees](#safety-guarantees).
- **Built for real apps, not just demos.** These 93 projects exercise the
  language across parsers, databases, servers, TUIs, native macOS apps, games
  and WebAssembly — with numbers to prove they hold up.
- **Optional zero-heap stdlib.** When you want C++-style containers
  (`std::vector`, `std::map`, `std::string`, spans) or arena/datastack memory
  policies, the C+ SDK ships them without requiring the C++ ABI.

## Blood CLI ports

Six tools ported from the [Blood](https://github.com/anomalyco/blood) CLI suite to Modern C+ — source, build scripts, tests, differential checks and digest-checked benchmarks live in this repository:

| Port | Blood original | Source + build | Tests | Differential check | Measured comparison |
| --- | --- | --- | --- | --- | --- |
| **[cawk](apps/cawk/README.md)** | bawk 0.1.3 | `apps/cawk/src/`, `apps/cawk/build.sh` / `build.ps1` | `tests/cawk/test_cawk.py` | `tests/cawk/differential.py` | 15.72 ms vs 22.06 ms (1.40x faster) |
| **[cjq](apps/cjq/README.md)** | bjq 0.1.2 | `apps/cjq/src/`, `apps/cjq/build.sh` / `build.ps1` | `tests/cjq/test_cjq.py` | `tests/cjq/differential.py` | 22.27 ms vs 43.56 ms (1.96x faster) |
| **[ctools](apps/ctools/README.md)** | blood-tools 0.2.1 | `apps/ctools/src/`, `apps/ctools/build.sh` / `build.ps1` | `tests/ctools/test_ctools.py` | `tests/ctools/differential.py` | 9.55 ms vs 52.51 ms (5.5x faster) |
| **[cgrep](apps/cgrep/README.md)** | bgrep 0.1.9 | `apps/cgrep/src/`, `apps/cgrep/build.sh` / `build.ps1` | `tests/cgrep/test_cgrep.py`, `tests/cli-ports/run_cli_tests.sh` | Blood output digest in the benchmark harness | 22.15 ms vs 21.65 ms (1.02x slower) |
| **[cfd](apps/cfd/README.md)** | bfd 0.1.5 | `apps/cfd/src/`, `apps/cfd/build.sh` / `build.ps1` | `tests/cfd/test_cfd.py`, `tests/cli-ports/run_cli_tests.sh` | Blood output digest in the benchmark harness | 9.77 ms vs 10.83 ms (1.11x faster) |
| **[cdu](apps/cdu/README.md)** | bdu 0.1.3 | `apps/cdu/src/`, `apps/cdu/build.sh` / `build.ps1` | `tests/cdu/test_cdu.py`, `tests/cli-ports/run_cli_tests.sh` | Blood output digest in the benchmark harness | 8.92 ms vs 10.12 ms (1.13x faster) |

The benchmark harness is [`benchmarks/cli-ports/`](benchmarks/cli-ports/README.md) (`gen_corpus.py`, `measure.py`, `bench.py`, `run_suite.sh`): both binaries run the same generated corpus and must produce byte-identical output before timing. Combined numbers are in [`benchmarks/cli-ports/results.md`](benchmarks/cli-ports/results.md), per-port details in `benchmarks/<port>/results.md`.

## Projects & screenshots

93 projects — 82 under `apps/` and 11 under `games/`. Every card links to the
project README and shows its screenshot (when one exists) beside the one-line
description and headline benchmark verdict (full numbers in
[Benchmarks](#benchmarks)). All 93 ship an end-to-end test suite and a measured
benchmark; 92 commit a macOS release build under `dist/` (`cmemprof` builds
through its `build.sh`), and 92 have screenshots (`cplus-browser-agent` adds its
window capture with the Wave 1 paint stream).

### Languages, parsers & compilers

| Project | Screenshot |
| --- | --- |
| **[apps/cpython](apps/cpython/README.md)** — Zero-copy C+ Python parser and AST<br><sub>Parse 793-line Python file · **C+ faster 1.5x**</sub> | <img src="docs/screenshots/cpython/ast-output.png" width="360" alt="cpython screenshot"> |
| **[apps/ccplus](apps/ccplus/README.md)** — C11/C17 compiler frontend in Modern C+: preprocessor, lexer, parser, type checker, diagnostics, JSON/IR/C emitters<br><sub>Check 9,341-line C corpus · **C+ faster 5.1x**</sub> | <img src="docs/screenshots/ccplus/ast-output.png" width="360" alt="ccplus screenshot"> |
| **[apps/cflex](apps/cflex/README.md)** — Lex/flex-style lexer generator: regex → NFA → DFA → minimized DFA → C+ lexer<br><sub>Generate lexer from 160-rule spec · **C+ slower 6.4x**</sub> | <img src="docs/screenshots/cflex/session.png" width="360" alt="cflex screenshot"> |
| **[apps/cbison](apps/cbison/README.md)** — Yacc/bison-style LALR(1) parser generator: grammar → LALR tables → C+ parser<br><sub>LALR(1) table build, 189 rules · **C+ faster 2.2x**</sub> | <img src="docs/screenshots/cbison/session.png" width="360" alt="cbison screenshot"> |
| **[apps/cshell-parser](apps/cshell-parser/README.md)** — POSIX shell lexer, parser, AST and pretty-printer<br><sub>Parse 320 KiB shell corpus · **C+ slower 2.1x**</sub> | <img src="docs/screenshots/cshell-parser/session.png" width="360" alt="cshell-parser screenshot"> |
| **[apps/csql-parser](apps/csql-parser/README.md)** — SQL lexer, parser, AST and pretty-printer (SQLite / DuckDB / PostgreSQL core)<br><sub>Parse 263 KiB SQL corpus · **C+ faster 16x**</sub> | <img src="docs/screenshots/csql-parser/session.png" width="360" alt="csql-parser screenshot"> |
| **[apps/ctreesitter](apps/ctreesitter/README.md)** — Incremental syntax parsing framework: grammar DSL → parser, CST with byte ranges, query API for highlights/symbols; JSON and C subset grammars<br><sub>Full JSON parse, 872 KB · **C+ slower 4.2x**</sub> | <img src="docs/screenshots/ctreesitter/session.png" width="360" alt="ctreesitter screenshot"> |
| **[apps/clsp](apps/clsp/README.md)** — Language Server Protocol framework in Modern C+: JSON-RPC 2.0 stdio transport, dispatcher, LSP server with JSON and C+ sample analyzers<br><sub>Check 2.10 MB JSON · **C+ slower 1.4x**</sub> | <img src="docs/screenshots/clsp/session.png" width="360" alt="clsp screenshot"> |
| **[apps/cwasm](apps/cwasm/README.md)** — WebAssembly binary reader, validator and dissector in Modern C+: all sections, LEB128, core + SIMD instruction decoding, spec stack-typing validator, WAT-like disassembly, name section, canonical recode<br><sub>Validate 1 MB wasm corpus · **C+ slower 3.0x**</sub> | <img src="docs/screenshots/cwasm/validate-corpus.png" width="360" alt="cwasm screenshot"> |

### Databases & storage

| Project | Screenshot |
| --- | --- |
| **[apps/cplusdb](apps/cplusdb/README.md)** — Single-file Git-style branching database with branch / diff / merge / restore<br><sub>Stage 200 records · **C+ slower 4.5x**</sub> | <img src="docs/screenshots/cplusdb/session.png" width="360" alt="cplusdb screenshot"> |
| **[apps/csqlite](apps/csqlite/README.md)** — Embedded single-file relational SQL database: pager + rollback journal, B+tree, SQL DDL/DML, transactions, prepared-statement C API, CLI & REPL<br><sub>5,000 rowid point lookups · **C+ faster 3.1x**</sub> | <img src="docs/screenshots/csqlite/session.png" width="360" alt="csqlite screenshot"> |
| **[apps/cleveldb](apps/cleveldb/README.md)** — Embedded LSM-tree ordered key-value database (WAL, skip-list memtable, Bloom-filtered SSTables, leveled compaction, snapshots, iterators)<br><sub>Bulk load 100,000 keys · **C+ slower 2.0x**</sub> | <img src="docs/screenshots/cleveldb/session.png" width="360" alt="cleveldb screenshot"> |
| **[apps/cduck](apps/cduck/README.md)** — Columnar analytical SQL engine over CSV and Parquet (subset): vectorized execution, joins, GROUP BY/HAVING, window functions, EXPLAIN, CLI + embeddable C library<br><sub>Hash-join aggregation, 200k rows · **C+ faster 2.2x**</sub> | <img src="docs/screenshots/cduck/session.png" width="360" alt="cduck screenshot"> |
| **[apps/cpg](apps/cpg/README.md)** — PostgreSQL-inspired client-server database: v3 wire protocol, MVCC snapshot isolation, B-tree indexes, WAL, md5/SCRAM auth, psql-like CLI<br><sub>5,000-row aggregate scan · **C+ slower 5.9x**</sub> | <img src="docs/screenshots/cpg/session.png" width="360" alt="cpg screenshot"> |
| **[apps/credis](apps/credis/README.md)** — Redis-compatible in-memory data server (RESP2/RESP3, strings, lists, hashes, sets, zsets, expiry, pub/sub, MULTI/EXEC, snapshot + AOF)<br><sub>SET, 100k ops via redis-benchmark · **C+ slower 1.8x**</sub> | <img src="docs/screenshots/credis/benchmark.png" width="360" alt="credis screenshot"> |
| **[apps/cdbstudio](apps/cdbstudio/README.md)** — Desktop database studio for SQLite and CSV files: browse tables, run SQL, edit rows, schema/DDL, export CSV/JSON, query history (SDL3 GUI + CLI)<br><sub>Query + JSON output, 500 rows · **C+ faster 2.4x**</sub> | <img src="docs/screenshots/cdbstudio/cdbstudio-live-window.png" width="360" alt="cdbstudio screenshot"> |

### Servers, networking & sync

| Project | Screenshot |
| --- | --- |
| **[apps/rivet-actors](apps/rivet-actors/README.md)** — Durable realtime actor runtime<br><sub>2,000 sends, one connection · **C+ slower 1.5x**</sub> | <img src="docs/screenshots/rivet-actors/session.png" width="360" alt="rivet-actors screenshot"> |
| **[apps/stillroom-backend](apps/stillroom-backend/README.md)** — Minimal HTTP server<br><sub>5,000 sequential GETs · **C+ faster 1.7x**</sub> | <img src="docs/screenshots/stillroom-backend/routes.png" width="360" alt="stillroom-backend screenshot"> |
| **[apps/cprometheus](apps/cprometheus/README.md)** — Prometheus-compatible collector: scrapes endpoints, in-memory TSDB, PromQL subset, HTTP API, web UI<br><sub>Parse exposition of 10,000 samples · **C+ faster 11x**</sub> | <img src="docs/screenshots/cprometheus/webui.png" width="360" alt="cprometheus screenshot"> |
| **[apps/cproto](apps/cproto/README.md)** — Protocol Buffers (proto3) compiler and runtime: .proto parser, JSON descriptor, wire encode/decode, JSON ↔ binary, C+ codegen (encode/decode/accessors)<br><sub>JSON ↔ binary, 1,000-person address book · **C+ faster 14x**</sub> | <img src="docs/screenshots/cproto/session.png" width="360" alt="cproto screenshot"> |
| **[apps/ccurl](apps/ccurl/README.md)** — HTTP/1.1 client library and curl-like CLI (TLS via OpenSSL, gzip/deflate, cookies, chunked, multipart, keep-alive)<br><sub>HTTPS GET /hello (median) · **C+ faster 2.3x**</sub> | <img src="docs/screenshots/ccurl/session.png" width="360" alt="ccurl screenshot"> |
| **[apps/cmemcached](apps/cmemcached/README.md)** — memcached-compatible in-memory cache server (text protocol, expiry, slab-class LRU eviction)<br><sub>Pipelined SET, 20,000 ops · **C+ faster 1.5x**</sub> | <img src="docs/screenshots/cmemcached/cmemcached-session.png" width="360" alt="cmemcached screenshot"> |
| **[apps/chaproxy](apps/chaproxy/README.md)** — HTTP + TCP load balancer: weighted round-robin / least-connections, active health checks, retries, timeouts, path routing, stats endpoint<br><sub>2,000 proxied requests · **C+ slower 3.2x**</sub> | <img src="docs/screenshots/chaproxy/session.png" width="360" alt="chaproxy screenshot"> |
| **[apps/cnginx](apps/cnginx/README.md)** — HTTP/1.1 server and reverse proxy (static, gzip, ranges, TLS, upstream pools)<br><sub>1,000 requests, 8 connections · **C+ faster 2.3x**</sub> | <img src="docs/screenshots/cnginx/terminal.png" width="360" alt="cnginx screenshot"> |
| **[apps/ckafka](apps/ckafka/README.md)** — Single-binary event-streaming system (Kafka subset): partitioned topics, append-only log segments with offset indexes, consumer groups with offset commits, retention, framed binary TCP protocol, CLI producer/consumer/admin<br><sub>Produce 100k x 256 B (vs raw file append) · **C+ slower 36x**</sub> | <img src="docs/screenshots/ckafka/session.png" width="360" alt="ckafka screenshot"> |
| **[apps/cwireshark](apps/cwireshark/README.md)** — Network packet analyzer: pcap/pcapng, live BPF/AF_PACKET capture, Ethernet/IP/TCP/UDP/ICMP/ARP/DNS/HTTP/TLS dissection, Wireshark-style display filters, three-pane TUI, TCP stream follow, statistics<br><sub>Dissect + table, 200k packets · **C+ slower 16x**</sub> | <img src="docs/screenshots/cwireshark/tui-main.png" width="360" alt="cwireshark screenshot"> |
| **[apps/crsync](apps/crsync/README.md)** — rsync-style incremental file synchronizer: rolling weak checksum + SHA-256 block signatures, sender/receiver protocol over local or ssh (push + pull), perms/times, `--dry-run`, `--delete`, excludes<br><sub>64 MiB file, 64-byte edit · **C+ slower 5.1x**</sub> | <img src="docs/screenshots/crsync/session.png" width="360" alt="crsync screenshot"> |
| **[apps/cwget](apps/cwget/README.md)** — Download manager in Modern C+: segmented parallel downloads, Range resume, retries, mirrors, progress bar, queue files, SHA-256 check<br><sub>Resume 8 MiB download · **C+ faster 2.6x**</sub> | <img src="docs/screenshots/cwget/session.png" width="360" alt="cwget screenshot"> |
| **[apps/cpostman](apps/cpostman/README.md)** — API development studio: SDL3 HTTP client with collections, environments, auth helpers, history and curl export<br><sub>Send one request end-to-end · **C+ slower 1.8x**</sub> | <img src="docs/screenshots/cpostman/studio.png" width="360" alt="cpostman screenshot"> |
| **[apps/cssh](apps/cssh/README.md)** — SSH-2 client and transport in Modern C+ (curve25519, ed25519, AES-GCM, SFTP lite, ProxyJump)<br><sub>Connect + auth + exec · **C+ faster 1.4x**</sub> | <img src="docs/screenshots/cssh/session.png" width="360" alt="cssh screenshot"> |

### Terminal tools & CLI utilities

| Project | Screenshot |
| --- | --- |
| **[apps/cgit](apps/cgit/README.md)** — Git-compatible version control in Modern C+: SHA-1 objects, packfiles, v2 index, diff, 3-way merge, clone/push/pull<br><sub>add 100 files · **C+ faster 9.2x**</sub> | <img src="docs/screenshots/cgit/session.png" width="360" alt="cgit screenshot"> |
| **[apps/cformat](apps/cformat/README.md)** — Token-based C+ source formatter: K&R/Allman braces, spacing, width wrapping, alignment, `--check`/`--diff`/in-place, `// fmt off`<br><sub>Format 4,083-line C+ corpus · **C+ faster 22x**</sub> | <img src="docs/screenshots/cformat/session.png" width="360" alt="cformat screenshot"> |
| **[apps/cmemprof](apps/cmemprof/README.md)** — Memory profiler and leak checker: C+ allocation interposer (`DYLD_INSERT_LIBRARIES` / `LD_PRELOAD`), leak stacks, double-free and quarantine use-after-free detection, heap timeline text / JSON / SVG, filters, `--selftest`<br><sub>Analyse 303k-event trace vs Python reference · **C+ faster 6.4x**</sub> | <img src="docs/screenshots/cmemprof/leaks-report.png" width="360" alt="cmemprof screenshot"> |
| **[apps/cprof](apps/cprof/README.md)** — Sampling CPU profiler for C+ programs: timer-thread Mach sampling, frame-pointer unwinding, Mach-O symbolisation, inclusive/exclusive time, call tree, folded stacks, JSON and a built-in SVG flame graph<br><sub>Profile a running 1 s C+ workload (vs macOS `sample`) · **C+ faster 4.9x**</sub> | <img src="docs/screenshots/cprof/profile-text.png" width="360" alt="cprof screenshot"> |
| **[apps/catatui](apps/catatui/README.md)** — Terminal UI toolkit with a double-buffered cell grid<br><sub>200x60 frame diff, 2,000 frames · **C+ faster 1.6x**</sub> | <img src="docs/screenshots/catatui/dashboard.png" width="360" alt="catatui screenshot"> |
| **[apps/cpm](apps/cpm/README.md)** — Package manager for C+: `cplus.json` manifest, semver resolution with backtracking, `cplus.lock` with SHA-256 integrity, local + HTTP registries, verified `vendor/cache` installs, pack/publish, explain<br><sub>Resolve 250-package registry · **C+ faster 4.9x**</sub> | <img src="docs/screenshots/cpm/session.png" width="360" alt="cpm screenshot"> |
| **[apps/cpip](apps/cpip/README.md)** — Fast pip-like installer using a local wheel cache<br><sub>Install 3.74 MB wheel, warm cache · **C+ faster 1.4x**</sub> | <img src="docs/screenshots/cpip/session.png" width="360" alt="cpip screenshot"> |
| **[apps/uq](apps/uq/README.md)** — Zero-dependency YAML / JSON / XML / TOML converter<br><sub>Convert 13 MB JSON to JSON · **C+ faster 1.4x**</sub> | <img src="docs/screenshots/uq/session.png" width="360" alt="uq screenshot"> |
| **[apps/cgrep](apps/cgrep/README.md)** — rg-compatible recursive search in Modern C+ (port of Blood bgrep)<br><sub>Literal search 10 MiB tree · **C+ slower 1.6x**</sub> | <img src="docs/screenshots/cgrep/session.png" width="360" alt="cgrep screenshot"> |
| **[apps/cfd](apps/cfd/README.md)** — fd-compatible file finder in Modern C+ (port of Blood bfd)<br><sub>Walk + filter 2,000 files · **C+ slower 1.4x**</sub> | <img src="docs/screenshots/cfd/session.png" width="360" alt="cfd screenshot"> |
| **[apps/cdu](apps/cdu/README.md)** — Disk-usage analyzer in Modern C+ (port of Blood bdu)<br><sub>Disk usage on tree · **C+ slower 1.2x**</sub> | <img src="docs/screenshots/cdu/session.png" width="360" alt="cdu screenshot"> |
| **[apps/cjq](apps/cjq/README.md)** — JSON query/filter engine in Modern C+ (port of Blood bjq)<br><sub>Filter 60k JSON objects · **C+ faster 2.0x**</sub> | <img src="docs/screenshots/cjq/session.png" width="360" alt="cjq screenshot"> |
| **[apps/cawk](apps/cawk/README.md)** — AWK interpreter in Modern C+ (port of Blood bawk)<br><sub>Field sum over 400k TSV rows · **C+ faster 1.4x**</sub> | <img src="docs/screenshots/cawk/session.png" width="360" alt="cawk screenshot"> |
| **[apps/ctools](apps/ctools/README.md)** — PATH shim/alias switcher for the Blood CLI suite in Modern C+ (port of blood-tools)<br><sub>Install all shims · **C+ faster 5.5x**</sub> | <img src="docs/screenshots/ctools/session.png" width="360" alt="ctools screenshot"> |
| **[apps/cmc](apps/cmc/README.md)** — Midnight Commander-style dual-pane terminal file manager: viewer, editor, archive browsing, copy / move / mkdir / delete<br><sub>List 5,000 files · **C+ faster 2.0x**</sub> | <img src="docs/screenshots/cmc/panels.png" width="360" alt="cmc screenshot"> |
| **[apps/cbash](apps/cbash/README.md)** — Bash-inspired shell in Modern C+ (parser, expansion, pipelines, traps, interactive line editor)<br><sub>20k arithmetic loop · **C+ faster 1.5x**</sub> | <img src="docs/screenshots/cbash/session.png" width="360" alt="cbash screenshot"> |
| **[apps/csh](apps/csh/README.md)** — POSIX-compatible shell in Modern C+ — lexer/parser/AST, word expansion, globbing, pipelines, redirections and heredocs, functions, job control, interactive line editing<br><sub>Parse 5,000-line script (-n) · **C+ faster 16x**</sub> | <img src="docs/screenshots/csh/session.png" width="360" alt="csh screenshot"> |
| **[apps/ctmux](apps/ctmux/README.md)** — Terminal multiplexer in Modern C+: sessions, windows, split panes, PTY per pane, scrollback + copy mode, detach/attach<br><sub>capture-screen round trip · **C+ faster 1.5x**</sub> | <img src="docs/screenshots/ctmux/two-panes.png" width="360" alt="ctmux screenshot"> |
| **[apps/chtop](apps/chtop/README.md)** — Interactive process monitor in Modern C+: live table, sort, tree, filter, threads, signal menu; libproc + /proc backends<br><sub>Snapshot 120x40 end to end · **C+ faster 5.0x**</sub> | <img src="docs/screenshots/chtop/chtop-main.png" width="360" alt="chtop screenshot"> |
| **[apps/devbox](apps/devbox/README.md)** — Developer Swiss-Army CLI in Modern C+ (port of Goose devbox): UUIDv4/v7, passwords, base64, 64-bit hash, file stats<br><sub>stats 256 KiB corpus · **C+ slower 1.2x**</sub> | <img src="docs/screenshots/devbox/demo.png" width="360" alt="devbox screenshot"> |
| **[apps/sysbench](apps/sysbench/README.md)** — CPU & memory micro-benchmark suite in Modern C+ (port of Goose sysbench): prime sieve, Mandelbrot, quicksort, memory hash, ANSI report + JSON<br><sub>Quick suite end-to-end · **C+ slower 1.3x**</sub> | <img src="docs/screenshots/sysbench/quick.png" width="360" alt="sysbench screenshot"> |
| **[apps/sysmon](apps/sysmon/README.md)** — Real-time terminal system monitor in Modern C+ (port of Goose sysmon): CPU sparkline, RAM/swap, disks, process table, Cyber Dark + Nord themes<br><sub>Telemetry sample + summary (--once) · **parity**</sub> | <img src="docs/screenshots/sysmon/live.png" width="360" alt="sysmon screenshot"> |
| **[apps/ccoreutils](apps/ccoreutils/README.md)** — 30 core Unix file, text and process utilities in one Modern C+ multicall binary<br><sub>ls -1 on 1,000 files · **C+ faster 2.8x**</sub> | <img src="docs/screenshots/ccoreutils/session.png" width="360" alt="ccoreutils screenshot"> |
| **[apps/celf](apps/celf/README.md)** — ELF64 reader, writer and inspection utilities: header / sections / segments / symbols / relocations / dynamic / notes / strings / hex dump / check, minimal Linux executable and relocatable-object writer, byte and entry-point patching<br><sub>sections on 796 KB ELF · **C+ faster 9.2x**</sub> | <img src="docs/screenshots/celf/session.png" width="360" alt="celf screenshot"> |
| **[apps/cedit](apps/cedit/README.md)** — FullBleed-style Markdown editor (SDL3): source/split/preview modes, live Markdown highlighting, find & replace with match case, heading outline, themes, slash commands, HTML export<br><sub>headless render / feature self-test only (no benchmark table)</sub> | <img src="docs/screenshots/cedit/preview.png" width="360" alt="cedit screenshot"> |
| **[apps/cplus-anything](apps/cplus-anything/README.md)** — LLM porting skill: scripts + `SKILL.md` for translating code to idiomatic C+<br><sub>Scan 120-file Python tree · **C+ slower 3.4x**</sub> | <img src="docs/screenshots/cplus-anything/cplus-anything-terminal.png" width="360" alt="cplus-anything screenshot"> |
| **[apps/mu](apps/mu/README.md)** — Thin LLM HTTP/SSE streaming CLI chat client<br><sub>Cold start --version · **C+ faster 6.0x**</sub> | <img src="docs/screenshots/mu/mu-terminal.png" width="360" alt="mu screenshot"> |
| **[apps/macos-computer-use](apps/macos-computer-use/README.md)** — macOS Accessibility / CoreGraphics automation CLI<br><sub>Full-display screenshot · **C+ slower 1.1x**</sub> | <img src="docs/screenshots/macos-computer-use/cli-terminal.png" width="360" alt="macos-computer-use screenshot"> |
| **[apps/cplus-browser-agent](apps/cplus-browser-agent/README.md)** — Headless browser and static scraper in Modern C+ (port of Blood blood-browser): HTTP/1.1 fetch, HTML parser, CSS cascade, layout and paint, PNG screenshot, text / links / metadata / markdown extraction<br><sub>14-page html + text + crawl vs blood-browser · **C+ slower 1.9x**</sub> | |
| **[apps/cplus-browser](apps/cplus-browser/README.md)** — Tiny browser engine in Modern C+ (port of Falco): HTML parser, CSS cascade, layout (block/inline/flex/grid/table/float), software canvas, SVG, fonts, JS and HTTP — headless PNG render + interactive window<br><sub>14-page render to PNG vs Falco · **C+ slower 2.4x**</sub> | <img src="docs/screenshots/cplus-browser/fixture-render.png" width="360" alt="cplus-browser fixture render screenshot"> |

### Editors, IDEs & desktop apps

| Project | Screenshot |
| --- | --- |
| **[apps/cody](apps/cody/README.md)** — Code editor in Modern C+: tabs (drag reorder), workspace tree, regex find/replace, line operations, syntax highlighting, indent detection, bracket matching, go-to-line, command palette, themes, preferences screen, atomic save + backup, session restore, piece-table buffer — SDL3 GUI + headless CLI + **browser WASM** (Play at `web/index.html?app=cody`)<br><sub>Case-insensitive match count, 5 MB · **C+ slower 1.3x**</sub> | <img src="docs/screenshots/cody/cody-editor.png" width="360" alt="cody screenshot"> |
| **[apps/code-editor](apps/code-editor/README.md)** — GTK4 + GtkSourceView code editor in Modern C+: tabs, file explorer, C+ and six more language definitions, line numbers, undo/redo, find & replace, go-to-line, status bar, shortcuts, light/dark themes, 59-check selftest — native GTK4 window + **browser WASM** (Play at `web/index.html?app=code-editor`)<br><sub>Case-insensitive match count, 5 MB · **C+ faster 1.02x** (parity)</sub> | <img src="docs/screenshots/code-editor/editor-dark.png" width="360" alt="code-editor screenshot"> |
| **[apps/fleam-ide](apps/fleam-ide/README.md)** — Full SDL3 desktop IDE for C+ / Blood in Modern C+ (port of anartz/Blood-Ide): tabs, explorer, find/replace, completion, hover, go-to-definition, LSP, diagnostics, lldb-dap debugger, run/test, themes, i18n<br><sub>Index 200-file project · `0.013 s`</sub> | <img src="docs/screenshots/fleam-ide/01-editor.png" width="360" alt="fleam-ide screenshot"> |
| **[apps/cemacs](apps/cemacs/README.md)** — Emacs-style extensible terminal editor: buffers, windows, keymaps, major/minor modes, incremental search, dired, C+ mini-language init scripting<br><sub>Startup · **C+ faster 76x**</sub> | <img src="docs/screenshots/cemacs/cemacs-editing.png" width="360" alt="cemacs screenshot"> |
| **[apps/cstudio](apps/cstudio/README.md)** — Native SDL3 development studio (IDE): explorer, tabbed highlighted editor, outline, find/replace, pty terminal, build/test runner, compiler diagnostics, LLDB debugger, LSP client/server, themes<br><sub>Project search over 206 kB · **C+ slower 1.4x**</sub> | <img src="docs/screenshots/cstudio/editor.png" width="360" alt="cstudio screenshot"> |
| **[apps/cvi](apps/cvi/README.md)** — Vim-inspired modal terminal editor (modes, motions, operators, text objects, registers, marks, undo, search/substitute, ex commands, buffers, splits, syntax highlighting)<br><sub>Open 10,000-line file, quit · **C+ faster 3.8x**</sub> | <img src="docs/screenshots/cvi/main.png" width="360" alt="cvi screenshot"> |
| **[apps/cgdb](apps/cgdb/README.md)** — Terminal debugger frontend for LLDB: source view, breakpoints, stepping, locals/stack/registers/memory panes<br><sub>Start-up to breakpoint · **parity**</sub> | <img src="docs/screenshots/cgdb/tui-local.png" width="360" alt="cgdb screenshot"> |
| **[apps/cbrowser](apps/cbrowser/README.md)** — Native AppKit + WebKit browser (CBrowser): tabs, history, bookmarks, downloads, private windows, JS dialogs, error/TLS pages, find-in-page, per-site zoom, settings, session restore<br><sub>--selftest (39 checks) · `0.020 s`</sub> | <img src="docs/screenshots/cbrowser/cbrowser-local.png" width="360" alt="cbrowser screenshot"> |
| **[apps/macos-launcher](apps/macos-launcher/README.md)** — Fuzzy hotkey app launcher<br><sub>Cold CLI fuzzy query over 127 apps · `0.00702 s`</sub> | <img src="docs/screenshots/macos-launcher/macos-launcher-query.png" width="360" alt="macos-launcher screenshot"> |
| **[apps/theos-reader](apps/theos-reader/README.md)** — Production desktop reader: mmap text + Markdown/HTML/EPUB import, pagination, TOC, search, persisted bookmarks/highlights, library, themes, macOS menus<br><sub>Open + index 2.2 MB book · **C+ faster 2.3x**</sub> | <img src="docs/screenshots/theos-reader/theos-reader.png" width="360" alt="theos-reader screenshot"> |
| **[apps/sewing-pattern](apps/sewing-pattern/README.md)** — Cloth simulation and pattern layout tool<br><sub>20,000-step cloth simulation · `7.21 s`</sub> | <img src="docs/screenshots/sewing-pattern/sewing-pattern.png" width="360" alt="sewing-pattern screenshot"> |
| **[apps/cobs](apps/cobs/README.md)** — Screen recorder and RTMP broadcaster (ScreenCaptureKit capture, VideoToolbox H.264, own MP4 muxer + inspector, SDL3 GUI)<br><sub>4 s 1920x1200 screen capture · **C+ faster 1.2x**</sub> | <img src="docs/screenshots/cobs/gui-recording.png" width="360" alt="cobs screenshot"> |
| **[apps/cwriter](apps/cwriter/README.md)** — Rich-text document editor: headings, bold/italic/underline, lists, tables, images, find/replace, undo/redo, pagination, print preview, Markdown/HTML/RTF/`.cwd` import-export (SDL3)<br><sub>Markdown to HTML, 189 KB · **C+ faster 46x**</sub> | <img src="docs/screenshots/cwriter/cwriter-window.png" width="360" alt="cwriter screenshot"> |
| **[apps/caudacity](apps/caudacity/README.md)** — Waveform audio editor + CLI converter (WAV/AIFF/MP3, DSP effects, SDL3 UI)<br><sub>30 s stereo +3 dB gain · **C+ faster 2288x**</sub> | <img src="docs/screenshots/caudacity/gui-editor.png" width="360" alt="caudacity screenshot"> |
| **[apps/cgimp](apps/cgimp/README.md)** — Layered raster image editor: selection, brushes, transforms, filters, undo/redo, PNG/JPEG/BMP IO — SDL3 GUI + headless CLI + **browser WASM** (Play at `web/index.html?app=cgimp`)<br><sub>Gaussian blur sigma=3, 1920x1080 · **C+ faster 28x**</sub> | <img src="docs/screenshots/cgimp/cgimp-browser.png" width="360" alt="cgimp browser editor screenshot"> |
| **[apps/cblender](apps/cblender/README.md)** — 3D modelling and rendering studio: mesh primitives, extrude / bevel / chamfer editing, transforms, materials, lights, camera, OBJ import/export, undo/redo, software viewport (shaded / wireframe) and BVH ray tracer to PNG<br><sub>Ray trace 96x72 vs Python reference · **C+ faster 2310x**</sub> | <img src="docs/screenshots/cblender/cblender-editor.png" width="360" alt="cblender screenshot"> |
| **[apps/cinkscape](apps/cinkscape/README.md)** — Vector editor and SVG rasteriser: SVG parse/render (paths, fills, strokes, transforms, text), node editing, Bezier pen, shapes, selection/move/scale, snapping, layers, undo/redo, SVG + PNG export, SDL3 GUI + CLI<br><sub>Rasterise logo.svg to 480x320 PNG · **C+ faster 3.2x**</sub> | <img src="docs/screenshots/cinkscape/cinkscape-editor.png" width="360" alt="cinkscape screenshot"> |
| **[apps/calculator](apps/calculator/README.md)** — Desktop calculator ported from awesome-goose: responsive 4×5 grid, HiDPI SDL3 canvas, colour-coded slate/amber/emerald/crimson buttons, mouse + keyboard, chained arithmetic, `%`, `+/-`, backspace, div-by-zero recovery<br><sub>200 rendered frames · `0.6 ms`/frame</sub> | <img src="docs/screenshots/calculator/calculator.png" width="200" alt="calculator screenshot"> |
| **[apps/pomodoro](apps/pomodoro/README.md)** — Focus timer & stopwatch ported from awesome-goose: Focus/Short/Long/Watch modes, anti-aliased progress ring, session tracker, synthesized sine-chord chime, HiDPI<br><sub>300 rendered frames · `0.6 ms`/frame</sub> | <img src="docs/screenshots/pomodoro/pomodoro.png" width="240" alt="pomodoro screenshot"> |
| **[apps/e-journal](apps/e-journal/README.md)** — Local-first journal ported from awesome-goose: two-pane notebook, search + tag pills, four themes, undo multi-line editor, atomic JSON storage, backup export/import<br><sub>300 rendered frames · `2.4 ms`/frame</sub> | <img src="docs/screenshots/e-journal/e-journal.png" width="360" alt="e-journal screenshot"> |
| **[apps/pixel-studio](apps/pixel-studio/README.md)** — Pixel-art & sprite studio ported from awesome-goose: 16×16/24×24 canvas, brush/eraser/bucket/eyedropper, mirror-X, grid, 16-level undo/redo, live preview, 16-colour palette, RGB sliders, PNG/PPM export, Goose mascot preset<br><sub>300 rendered frames · `1.9 ms`/frame</sub> | <img src="docs/screenshots/pixel-studio/pixel-studio.png" width="360" alt="pixel-studio screenshot"> |

### Games

| Project | Screenshot |
| --- | --- |
| **[games/doom-cplus](games/doom-cplus/README.md)** — Real DOOM Episode 1 shareware in Modern C+ (ported from R44VC0RP/bloom), SDL3 desktop + browser WASM (Play at `web/index.html?app=doom`)<br><sub>1,000 E1M1 tics · `0.821 s`</sub> | <img src="docs/screenshots/doom-cplus/doom-e1m1-gameplay.png" width="360" alt="doom-cplus screenshot"> |
| **[apps/tic-tac-toe](apps/tic-tac-toe/README.md)** — SDL3 + WASM tic-tac-toe: drawn board, animated X/O strokes, mouse + keyboard, Easy / Medium / Impossible (perfect minimax) AI and scoreboard<br><sub>200 Impossible-AI games · `0.356 s`</sub> | <img src="docs/screenshots/tic-tac-toe/tic-tac-toe-gui.png" width="360" alt="tic-tac-toe screenshot"> |
| **[games/formula-cplus](games/formula-cplus/README.md)** — 3D Formula Blood in Modern C+ (port of robzilla1738/Formula-Blood): 5 B-L-O-O-D circuits, 20 cars, 10 teams, pit stops, championship<br><sub>300 frames, Dominion circuit · `2.86 s`</sub> | <img src="docs/screenshots/formula-cplus/formula-bastion.png" width="360" alt="formula-cplus screenshot"> |
| **[games/snake](games/snake/README.md)** — Classic grid snake (native SDL3 + WASM canvas)<br><sub>headless render / feature self-test only (no benchmark table)</sub> | <img src="games/snake/snake-wasm.png" width="360" alt="snake screenshot"> |
| **[games/maze-3d](games/maze-3d/README.md)** — First-person 16×16 raycast maze (native SDL3 + WASM canvas)<br><sub>headless render / feature self-test only (no benchmark table)</sub> | <img src="games/maze-3d/maze3d-wasm.png" width="360" alt="maze-3d screenshot"> |
| **[games/retro-maze-3d](games/retro-maze-3d/README.md)** — GameBoy-green first-person maze with title, stamina and timer<br><sub>headless render / feature self-test only (no benchmark table)</sub> | <img src="games/retro-maze-3d/retro-maze-wasm.png" width="360" alt="retro-maze-3d screenshot"> |
| **[games/pacman](games/pacman/README.md)** — Faithful port of floooh/pacman.c: 28×31 maze with wall collisions, ghost house, tunnel, Blinky/Pinky/Inky/Clyde AI, frightened mode, fruit, lives and levels (native SDL3 + WASM)<br><sub>900 frames at 672x864 · `0.159 s`</sub> | <img src="games/pacman/pacman-wasm.png" width="360" alt="pacman screenshot"> |
| **[games/neon-breakout](games/neon-breakout/README.md)** — Faithful port of awesome-goose Neon Breakout: 6×10 neon brick grid (2-hit armored top rows), angle paddle physics, combo scoring, ball trail, sparks, demo AI — SDL3 desktop + browser WASM (Play at `web/index.html?app=neon-breakout`)<br><sub>900 frames at 800x600 · `0.568 s`</sub> | <img src="docs/screenshots/neon-breakout/gameplay.png" width="360" alt="neon-breakout screenshot"> |
| **[games/sky-dash](games/sky-dash/README.md)** — Faithful port of awesome-goose Sky Dash: synthwave rooftop endless runner with double-jump, slide, drones, lasers, shield, coin arcs and parallax skyline — SDL3 desktop + browser WASM (Play at `web/index.html?app=sky-dash`)<br><sub>900 frames at 960x540 · `0.356 s`</sub> | <img src="docs/screenshots/sky-dash/gameplay.png" width="360" alt="sky-dash screenshot"> |
| **[games/super-goose](games/super-goose/README.md)** — Faithful port of awesome-goose Super Goose Bros: 4 worlds (112×15 tile maps), checkpoints, persistent JSON save/resume, feather power-up, patrolling foes, stomp bounce — SDL3 desktop + browser WASM (Play at `web/index.html?app=super-goose`)<br><sub>900 frames at 960x540 · `0.095 s`</sub> | <img src="docs/screenshots/super-goose/gameplay.png" width="360" alt="super-goose screenshot"> |
| **[games/last-drop](games/last-drop/README.md)** — 3D arena slingshot port of rohit's Last Drop (buildwithblood.com): blood flood heightfield, heartbeat ring, three bosses and a procedural soundtrack (native SDL3 + WASM)<br><sub>1200 frames at 960x600 · 10.93 ms/frame (91.5 fps)</sub> | <img src="docs/screenshots/last-drop/last-drop-flood.png" width="360" alt="last-drop screenshot"> |
| **[games/voxel-runner](games/voxel-runner/README.md)** — 3D endless cyber-highway runner, faithful port of Goose `voxel_runner`: one OpenGL 3.3 batched draw, GLSL directional/fog lighting, lane steering, jump gravity, pickups, procedural SFX — SDL3 desktop + browser WASM software rasteriser (Play at `web/index.html?app=voxel-runner`)<br><sub>3600 demo frames at 960x600 · 0.90 ms/frame (1113 fps)</sub> | <img src="docs/screenshots/voxel-runner/gameplay.png" width="360" alt="voxel-runner screenshot"> |

## Run in the browser (WASM)

`web/index.html` is a self-contained showcase page: **11 games** render to a
canvas (formula-cplus, snake, maze-3d, retro-maze-3d, pacman,
**neon-breakout**, **sky-dash**, **super-goose**, **voxel-runner** (3D,
software-rasterised), **tic-tac-toe** — mouse hover/click plus keyboard and
minimax AI — and **doom-cplus**, the real DOOM Episode 1 with FM-synth audio)
with keyboard, swipe, on-screen D-pad and pointer input, **2 code editors** render to a
canvas (**cody** — a piece-table document, find & replace with regex, syntax
highlighting, line operations, indent detection and bracket matching — and
**code-editor** — the GTK4 editor's shared core: tabs, find & replace,
go-to-line, undo/redo, syntax colours for seven languages, save-to-download),
**1 image editor** renders to a canvas (**cgimp** — brush/pencil/eraser/fill,
rect and lasso selection, crop, filters, layers, undo/redo and PNG export),
and **8 CLI/TUI tools** run behind a
small terminal (uq, cpython, cplusdb, mu --mock, cpip, devbox, sysbench, and
sysmon, whose TUI also renders live from a simulated wasm-sandbox telemetry
feed). Every
`.wasm` under `web/wasm/` is compiled from the same Modern C+ sources as the
native binaries — `c+ --emit-c`, then `clang --target=wasm32 -nostdlib` with
the freestanding mini-libc in `web/wasm_shim/` (no emscripten, no wasi-sdk).
The gallery at `web/showcase/index.html` deep-links every browser build with
`web/index.html?app=<id>`; DOOM is at `web/index.html?app=doom`.

The formula-cplus canvas entry is the full **3D Formula Blood** port
(`games/formula-cplus`): the same `game.hp` / `ui.hp` / `render.hp` /
`physics.hp` sources as the SDL3 desktop binary, lowered without the SDL3
window/audio layer and driven by keyboard input in the browser (W/S
throttle/brake, A/D steer, Shift boost, C camera, P pit, R reset, Esc pause).

▶ **[Play neon-breakout in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=neon-breakout)** — the 800x600 neon brick breaker: launch with Space, steer with A/D or the arrows.

▶ **[Play sky-dash in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=sky-dash)** — the synthwave rooftop endless runner: Space/W/Up to jump and double-jump, S/Down to slide.

▶ **[Play super-goose in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=super-goose)** — the four-world Mario-style platformer: run with A/D or arrows, jump with Space, pick a world with 1-4.

▶ **[Play voxel-runner in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=voxel-runner)** — the 3D cyber-highway runner, drawn by a software rasteriser that matches the desktop OpenGL lighting and fog.

▶ **[Play cgimp in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=cgimp)** — the raster image editor: the shared `cgimp_doc.hp` core (layers, selections, stroke engine, filters, geometry, undo/redo) compiled to wasm; load the bundled landscape sample, paint, select, filter, add layers and **Export PNG**.

▶ **[Play cody in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=cody)** — the code editor: the shared `cody_engine.hp` core (piece-table buffer, undo/redo, find & replace with regex, highlighting, line operations, indent detection, bracket matching) compiled to wasm; type in the editor, search, toggle a line comment, switch tabs.

▶ **[Play code-editor in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=code-editor)** — the GTK4 editor's shared core (`editor_core.hp`: TextBuffer, grouped UndoHistory, literal TextSearch, LanguageMap and the line SyntaxHighlighter) compiled to wasm; type, search with `Ctrl+F`/`Ctrl+H`, jump with `Ctrl+G`, undo and save to a download.

▶ **[Play devbox in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=devbox)** — the developer Swiss-army CLI: `uuid`, `pass`, `b64`, `hash`, `stats` (on the terminal's virtual file system) and `demo`, running its real `main()` in the wasm terminal.

▶ **[Play sysbench in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=sysbench)** — the CPU & memory benchmark suite: prime sieve, Mandelbrot, quicksort and memory hash as a colourised ANSI report or `--json` (`--quick` for the small sizes).

▶ **[Play sysmon in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=sysmon)** — the system monitor TUI: the live view drives the real TUI frame API at 1 Hz with theme/sort/pause/scroll keys; the wasm sandbox has no kernel, so the telemetry probe reports a simulated 4-core `wasm-sandbox` machine. `--once`, `--ansi-dump` and `--test` run in the terminal tab.

▶ **[Play doom-cplus in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=doom)** — or open the [showcase gallery](https://haseeb-heaven.github.io/awesome-c-plus/showcase/) and click **Run in browser**. DOOM's shareware `doom1.wad` is shipped as a static asset at
`web/wasm/doom1.wad` and fetched by the page (so the wasm stays 66 KB); the
player therefore needs an HTTP server rather than `file://` for DOOM.
Controls: `WASD` / arrows to move and turn, `Ctrl` / `Enter` to fire and
confirm, `Space` to use, `Tab` for the automap — press `Enter` on the title
screen, pick a skill and `Enter` again to start E1M1.

```sh
open web/index.html                    # other targets work from disk (file://)
python3 -m http.server 8000 -d web     # serve over http (required for DOOM's WAD fetch)
web/build-wasm.sh                      # rebuild web/wasm/*.wasm + bundle.js
web/build-wasm.sh snake pacman doom    # rebuild selected targets only
python3 -m unittest tests/wasm/test_wasm.py -v
node tests/wasm/smoke.mjs              # instantiate every module, render frames
node tests/showcase/test_showcase.mjs  # gallery manifest + links
```


## Benchmarks

Seconds for the headline benchmark of each project, measured on this Apple Silicon
MacBook Pro (arm64, macOS) with the C+ v0.4.0-alpha release build. **Original** is the
baseline named in each project's results table; **—** marks a project benchmarked
against its own workload (no baseline measured). The project name links to the full
table, method and baseline details.

| Project | Benchmark | Original (s) | C+ (s) | Verdict |
| --- | --- | ---: | ---: | --- |
| **[catatui](benchmarks/catatui/results.md)** | 200x60 frame diff, 2,000 frames | 14.2 | 8.81 | C+ faster 1.6x |
| **[caudacity](benchmarks/caudacity/results.md)** | 30 s stereo +3 dB gain | 2.59 | 0.00113 | C+ faster 2288x |
| **[cawk](benchmarks/cawk/results.md)** | Field sum over 400k TSV rows | 0.0221 | 0.0157 | C+ faster 1.4x |
| **[cbash](benchmarks/cbash/results.md)** | 20k arithmetic loop | 0.135 | 0.089 | C+ faster 1.5x |
| **[cbison](benchmarks/cbison/results.md)** | LALR(1) table build, 189 rules | 0.025 | 0.011 | C+ faster 2.2x |
| **[cblender](benchmarks/cblender/results.md)** | Ray trace 96x72 vs Python reference | 17.1 | 0.0074 | C+ faster 2310x |
| **[cbrowser](benchmarks/cbrowser/results.md)** | --selftest (39 checks) | — | 0.020 | — |
| **[ccoreutils](benchmarks/ccoreutils/results.md)** | ls -1 on 1,000 files | 0.032 | 0.011 | C+ faster 2.8x |
| **[ccplus](benchmarks/ccplus/results.md)** | Check 9,341-line C corpus | 2.76 | 0.539 | C+ faster 5.1x |
| **[ccurl](benchmarks/ccurl/results.md)** | HTTPS GET /hello (median) | 0.056 | 0.024 | C+ faster 2.3x |
| **[cdbstudio](benchmarks/cdbstudio/results.md)** | Query + JSON output, 500 rows | 0.052 | 0.021 | C+ faster 2.4x |
| **[cdu](benchmarks/cdu/results.md)** | Disk usage on tree | 0.01012 | 0.00892 | C+ faster 1.1x |
| **[cduck](benchmarks/cduck/results.md)** | Hash-join aggregation, 200k rows | 0.853 | 0.390 | C+ faster 2.2x |
| **[celf](benchmarks/celf/results.md)** | sections on 796 KB ELF | 0.087 | 0.00943 | C+ faster 9.2x |
| **[cemacs](benchmarks/cemacs/results.md)** | Startup | 0.043 | 0.00057 | C+ faster 76x |
| **[cfd](benchmarks/cfd/results.md)** | Walk + filter 2,000 files | 0.01083 | 0.00977 | C+ faster 1.1x |
| **[cflex](benchmarks/cflex/results.md)** | Generate lexer from 160-rule spec | 0.030 | 0.192 | C+ slower 6.4x |
| **[cformat](benchmarks/cformat/results.md)** | Format 4,083-line C+ corpus | 0.856 | 0.038 | C+ faster 22x |
| **[cgdb](benchmarks/cgdb/results.md)** | Start-up to breakpoint | 0.434 | 0.443 | parity |
| **[cgimp](benchmarks/cgimp/results.md)** | Gaussian blur sigma=3, 1920x1080 | 7.77 | 0.276 | C+ faster 28x |
| **[cgit](benchmarks/cgit/results.md)** | add 100 files | 0.433 | 0.047 | C+ faster 9.2x |
| **[cgrep](benchmarks/cgrep/results.md)** | Literal search 10 MiB tree | 0.02165 | 0.02215 | parity |
| **[chaproxy](benchmarks/chaproxy/results.md)** | 2,000 proxied requests | 0.356 | 1.13 | C+ slower 3.2x |
| **[chtop](benchmarks/chtop/results.md)** | Snapshot 120x40 end to end | 0.060 | 0.012 | C+ faster 5.0x |
| **[cinkscape](benchmarks/cinkscape/results.md)** | Rasterise logo.svg to 480x320 PNG | 0.076 | 0.024 | C+ faster 3.2x |
| **[cjq](benchmarks/cjq/results.md)** | Filter 60k JSON objects | 0.0436 | 0.0223 | C+ faster 2.0x |
| **[ckafka](benchmarks/ckafka/results.md)** | Produce 100k x 256 B (vs raw file append) | 0.062 | 2.22 | C+ slower 36x |
| **[cleveldb](benchmarks/cleveldb/results.md)** | Bulk load 100,000 keys | 0.370 | 0.740 | C+ slower 2.0x |
| **[clsp](benchmarks/clsp/results.md)** | Check 2.10 MB JSON | 0.091 | 0.127 | C+ slower 1.4x |
| **[cmc](benchmarks/cmc/results.md)** | List 5,000 files | 0.069 | 0.034 | C+ faster 2.0x |
| **[cmemcached](benchmarks/cmemcached/results.md)** | Pipelined SET, 20,000 ops | 0.126 | 0.084 | C+ faster 1.5x |
| **[cmemprof](benchmarks/cmemprof/results.md)** | Analyse 303k-event trace vs Python reference | 0.177 | 0.0277 | C+ faster 6.4x |
| **[cnginx](benchmarks/cnginx/results.md)** | 1,000 requests, 8 connections | 0.508 | 0.222 | C+ faster 2.3x |
| **[cobs](benchmarks/cobs/results.md)** | 4 s 1920x1200 screen capture | 5.36 | 4.57 | C+ faster 1.2x |
| **[cpg](benchmarks/cpg/results.md)** | 5,000-row aggregate scan | 0.000214 | 0.00126 | C+ slower 5.9x |
| **[cpip](benchmarks/cpip/results.md)** | Install 3.74 MB wheel, warm cache | 0.083 | 0.060 | C+ faster 1.4x |
| **[cplus-anything](benchmarks/cplus-anything/results.md)** | Scan 120-file Python tree | 0.009 | 0.031 | C+ slower 3.4x |
| **[cplus-browser](benchmarks/cplus-browser/results.md)** | 14-page render to PNG vs Falco | 0.3826 | 0.9365 | C+ slower 2.4x |
| **[cplus-browser-agent](benchmarks/cplus-browser-agent/results.md)** | 14-page html + text + crawl vs blood-browser | 0.1755 | 0.3282 | C+ slower 1.9x |
| **[cplusdb](benchmarks/cplusdb/results.md)** | Stage 200 records | 5.06 | 23.0 | C+ slower 4.5x |
| **[cpm](benchmarks/cpm/results.md)** | Resolve 250-package registry | 0.0464 | 0.00940 | C+ faster 4.9x |
| **[cpostman](benchmarks/cpostman/results.md)** | Send one request end-to-end | 0.016 | 0.028 | C+ slower 1.8x |
| **[cprof](benchmarks/cprof/results.md)** | Profile a running 1 s C+ workload (vs macOS sample) | 4.91 | 1.01 | C+ faster 4.9x |
| **[cprometheus](benchmarks/cprometheus/results.md)** | Parse exposition of 10,000 samples | 2.40 | 0.218 | C+ faster 11x |
| **[cproto](benchmarks/cproto/results.md)** | Encode + decode 1,000-person address book (30×) | 2.017 | 0.14823 | C+ faster 14x |
| **[cpython](benchmarks/cpython/results.md)** | Parse 793-line Python file | 0.00349 | 0.00226 | C+ faster 1.5x |
| **[credis](benchmarks/credis/results.md)** | SET, 100k ops via redis-benchmark | 0.486 | 0.859 | C+ slower 1.8x |
| **[crsync](benchmarks/crsync/results.md)** | 64 MiB file, 64-byte edit | 0.885 | 4.50 | C+ slower 5.1x |
| **[csh](benchmarks/csh/results.md)** | Parse 5,000-line script (-n) | 0.108 | 0.0069 | C+ faster 16x |
| **[cshell-parser](benchmarks/cshell-parser/results.md)** | Parse 320 KiB shell corpus | 0.062 | 0.133 | C+ slower 2.1x |
| **[csql-parser](benchmarks/csql-parser/results.md)** | Parse 263 KiB SQL corpus | 0.147 | 0.00924 | C+ faster 16x |
| **[csqlite](benchmarks/csqlite/results.md)** | 5,000 rowid point lookups | 0.041 | 0.013 | C+ faster 3.1x |
| **[cssh](benchmarks/cssh/results.md)** | Connect + auth + exec | 0.139 | 0.101 | C+ faster 1.4x |
| **[cstudio](benchmarks/cstudio/results.md)** | Project search over 206 kB | 0.010 | 0.015 | C+ slower 1.4x |
| **[ctmux](benchmarks/ctmux/results.md)** | capture-screen round trip | 0.00985 | 0.00652 | C+ faster 1.5x |
| **[ctools](benchmarks/ctools/results.md)** | Install all shims | 0.0525 | 0.00955 | C+ faster 5.5x |
| **[ctreesitter](benchmarks/ctreesitter/results.md)** | Full JSON parse, 872 KB | 0.013 | 0.053 | C+ slower 4.2x |
| **[cvi](benchmarks/cvi/results.md)** | Open 10,000-line file, quit | 0.023 | 0.00605 | C+ faster 3.8x |
| **[cwasm](benchmarks/cwasm/results.md)** | Decode + validate 1 MB wasm corpus | 0.00320 | 0.00949 | C+ slower 3.0x |
| **[cwget](benchmarks/cwget/results.md)** | Resume 8 MiB download | 0.169 | 0.065 | C+ faster 2.6x |
| **[cwireshark](benchmarks/cwireshark/results.md)** | Dissect + table, 200k packets | 0.043 | 0.698 | C+ slower 16x |
| **[cwriter](benchmarks/cwriter/results.md)** | Markdown to HTML, 189 KB | 7.19 | 0.157 | C+ faster 46x |
| **[devbox](benchmarks/devbox/results.md)** | stats on a 256 KiB corpus | 0.00489 | 0.00607 | C+ slower 1.2x |
| **[doom-cplus](benchmarks/doom-cplus/results.md)** | 1,000 E1M1 tics | — | 0.821 | — |
| **[fleam-ide](benchmarks/fleam-ide/results.md)** | Index 200-file project | — | 0.013 | — |
| **[formula-cplus](benchmarks/formula-cplus/results.md)** | 300 frames, Dominion circuit | — | 2.86 | — |
| **[macos-computer-use](benchmarks/macos-computer-use/results.md)** | Full-display screenshot | 0.428 | 0.475 | C+ slower 1.1x |
| **[macos-launcher](benchmarks/macos-launcher/results.md)** | Cold CLI fuzzy query over 127 apps | — | 0.00702 | — |
| **[mu](benchmarks/mu/results.md)** | Cold start --version | 0.018 | 0.00295 | C+ faster 6.0x |
| **[neon-breakout](benchmarks/neon-breakout/results.md)** | 900-frame demo at 800x600 | — | 0.568 | — |
| **[pacman](benchmarks/pacman/results.md)** | 900 frames at 672x864 | — | 0.159 | — |
| **[rivet-actors](benchmarks/rivet-actors/results.md)** | 2,000 sends, one connection | 0.094 | 0.142 | C+ slower 1.5x |
| **[sewing-pattern](benchmarks/sewing-pattern/results.md)** | 20,000-step cloth simulation | — | 7.21 | — |
| **[sky-dash](benchmarks/sky-dash/results.md)** | 900-frame demo at 960x540 | — | 0.356 | — |
| **[code-editor](benchmarks/code-editor/results.md)** | Case-insensitive match count, 5 MB | 0.00520 | 0.00512 | C+ faster 1.02x |
| **[cody](benchmarks/cody/results.md)** | Case-insensitive match count, 5 MB | 0.00558 | 0.00723 | C+ slower 1.3x |
| **[stillroom-backend](benchmarks/stillroom-backend/results.md)** | 5,000 sequential GETs | 1.20 | 0.714 | C+ faster 1.7x |
| **[super-goose](benchmarks/super-goose/results.md)** | 900-frame demo at 960x540 | — | 0.095 | — |
| **[sysbench](benchmarks/sysbench/results.md)** | Quick suite end-to-end | 0.01362 | 0.01819 | C+ slower 1.3x |
| **[sysmon](benchmarks/sysmon/results.md)** | Telemetry sample + summary (`--once`) | 0.07334 | 0.07166 | parity |
| **[theos-reader](benchmarks/theos-reader/results.md)** | Open + index 2.2 MB book | 0.03159 | 0.01393 | C+ faster 2.3x |
| **[tic-tac-toe](benchmarks/tic-tac-toe/results.md)** | 200 Impossible-AI games | — | 0.356 | — |
| **[uq](benchmarks/uq/results.md)** | Convert 13 MB JSON to JSON | 0.945 | 0.661 | C+ faster 1.4x |
| **[calculator](benchmarks/calculator/results.md)** | 600 rendered frames (headless) | — | 0.566 | — |
| **[pomodoro](benchmarks/pomodoro/results.md)** | 600 rendered frames with ring (headless) | — | 0.605 | — |
| **[e-journal](benchmarks/e-journal/results.md)** | 600 rendered journal frames (headless) | — | 2.761 | — |
| **[pixel-studio](benchmarks/pixel-studio/results.md)** | 300 rendered editor frames (headless) | — | 1.901 | — |
| **[voxel-runner](benchmarks/voxel-runner/results.md)** | 3600 demo frames at 960x600 | — | 0.90 | — |

The [blood-benchmarks](benchmarks/blood-benchmarks/README.md) suite (42 workloads ported from
anomalyco/blood-benchmarks) is a separate cross-language benchmark set, not a project;
see its README for per-suite tables.

## Build, test, benchmark

Requires the C+ compiler (v0.4.0-alpha) and Python 3. On macOS and Linux:

```sh
# 1. install the toolchain into ~/.capy/work/cplus-sdk-0.4.0 (idempotent)
scripts/bootstrap-toolchain.sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"

# 2. build every project (release) — or build one:
scripts/build-all.sh
cd apps/uq && ./build.sh --release

# 3. run the end-to-end tests
scripts/test-all.sh

# 4. run the benchmarks
scripts/bench-all.sh
```

Each `build.sh` honors `CPLUS=/path/to/c+` and writes its binary to
`bin/<project>` (release builds also land in `<group>/<project>/dist/`). All three `*-all.sh` scripts accept project names to filter
(`scripts/build-all.sh uq mu`), log to `build/logs/`, and print an ok/failed
summary.

**Windows:** each project ships a `build.ps1` (functional or clearly marked
unsupported for that OS API). See [docs/BUILDING.md](docs/BUILDING.md) for the
platform note — C+ v0.4.0-alpha publishes Windows compiler zips, but they are
untested by this repository's CI.

Full instructions (toolchain download, single project, tests without pytest,
troubleshooting) are in [docs/BUILDING.md](docs/BUILDING.md). The layout and
build-script contract are in [docs/CONVENTIONS.md](docs/CONVENTIONS.md).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for the branch model (`feature/<slug>`
→ `develop`), the project checklist, and the conventions every PR is held to.

## Security

Report vulnerabilities privately through GitHub's **Security → Report a
vulnerability** flow — see [SECURITY.md](SECURITY.md) for scope and response
times. The current supply-chain posture and open items are in
[docs/audit/SECURITY_AUDIT.md](docs/audit/SECURITY_AUDIT.md).

## License

[MIT](LICENSE) © Haseeb Mir, except `games/doom-cplus`, which is GPL-2.0 (see
its [LICENSE](games/doom-cplus/LICENSE)).
