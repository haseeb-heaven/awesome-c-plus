# Contributing to the C+ Apps & Games Showcase

Thanks for helping build real applications in C+! This repository is a
showcase of 75 working projects (68 apps and 7 games) built with the
[C+ compiler](https://github.com/haseeb-heaven/c-plus). Everything here is
MIT-licensed except `games/doom-cplus`, which is GPL-2.0 (see its `LICENSE`),
and contributions are welcome.

## Ground rules

1. **Work on a branch.** `develop` is the default and integration branch. Cut
   `feature/<slug>` from `develop` and open a pull request back into `develop`.
   Never push directly to `develop`, `main` or the long-lived `feature` branch,
   and never sync `main` into `develop` — they stay independent.
2. **Real implementations only.** No stubs, no placeholders, no fabricated
   numbers. If something does not work yet, say so in the README.
3. **One project per folder.** Follow the layout and build-script contract in
   [docs/CONVENTIONS.md](docs/CONVENTIONS.md). Other projects must keep
   building and testing when yours changes.
4. **Compile with `c+`.** `.cp` sources are built with the C+ compiler
   (`c+ build file.cp --release -o bin/<name>`), never plain `cc`. Small
   Objective-C/`.m` shims are allowed where a macOS API (AppKit, WebKit,
   CoreGraphics) needs one.
5. **Don't commit secrets or scratch files.**

## Before you open a pull request

- [ ] Project builds: `cd <group>/<project> && ./build.sh --release`
      produces `bin/<project>` and prints its path.
- [ ] `scripts/test-all.sh <project>` passes on macOS.
- [ ] `benchmarks/<project>/bench.py` runs and
      `benchmarks/<project>/results.md` records the numbers actually measured
      on your machine.
- [ ] At least one screenshot in `docs/screenshots/<project>/` and referenced
      from the project README.
- [ ] Release binary committed at `<group>/<project>/dist/<project>-macos-arm64`.
- [ ] Project `README.md` covers: what it does, why C+, build/run on macOS,
      Linux and Windows, usage examples, test command, benchmark table and
      screenshots.
- [ ] `build.ps1` exists for Windows: it either builds for real or explains
      clearly (non-zero exit) why the project is not supported there yet.

## Toolchain

```sh
scripts/bootstrap-toolchain.sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
c+ --version
```

See [docs/BUILDING.md](docs/BUILDING.md) for manual installation and
troubleshooting.

## Adding a project

1. Pick the right group: `apps` or `games`.
2. Create `<group>/<project>/` with `src/`, `build.sh`, `build.ps1`,
   `README.md` (plus `run.sh` if useful).
3. Add `tests/<project>/test_*.py` and `tests/<project>/README.md`.
4. Add `benchmarks/<project>/bench.py` and `benchmarks/<project>/results.md`.
5. Add `docs/screenshots/<project>/*.png`.
6. Add `<group>/<project>/dist/<project>-macos-arm64` (built with `--release`).
7. Add the project to the table (and the screenshot gallery line) in the root
   `README.md`.

## Commit style

Commits are coherent chunks with a scope prefix:

```text
feat(<project>): add cplusdb branch/merge engine
fix(<project>): handle empty branch diff
docs(root): update project table
ci: cache the toolchain download
```

## Reporting bugs and ideas

Open an issue with the project name in the title, the command you ran, the
expected and actual output, and your OS/architecture. For C+ compiler bugs,
report them upstream at
[haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus/issues).

## License

By contributing you agree that your contributions are licensed under the
repository's [MIT License](LICENSE), except for changes inside
`games/doom-cplus`, which stays under its GPL-2.0 licence.
