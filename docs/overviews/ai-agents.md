# Apps — AI agents

Three C+ deliverables that put an AI coding workflow on native binaries:

| Project | What it is | Highlights |
| --- | --- | --- |
| [mu](../../apps/mu/README.md) | Thin LLM chat CLI over HTTP/SSE | streams tokens, ring-buffer context, JSONL history, `/clear`, `-p` one-shot, offline `--mock` SSE source; `http://` over raw POSIX sockets, `https://` via curl config file; 20 offline tests; ~6 ms cold start |
| [macos-computer-use](../../apps/macos-computer-use/README.md) | macOS Accessibility + CoreGraphics automation CLI | `windows`, `screenshot`, `move`, `click`, `type`, `key`, `scroll`, `clipboard get|set`, `activate`; objective-C shim with plain C ABI; explicit permission errors; 14 tests against TextEdit |
| [cplus-anything](../../apps/cplus-anything/README.md) | LLM porting skill package | `SKILL.md` for porting Python/JS/TS/Ruby/Go/Rust to C+; deterministic checker CLI (44 rules → C+ port checklist); differential-test harness; worked `slugify` port with 16 passing cases; 20 tests |

Each folder has its own `README.md` (usage, build for macOS/Linux/Windows,
benchmark table, screenshots), `build.sh` + `build.ps1`, and release binary
under `<group>/<project>/dist/`. Tests live in `tests/<project>/`, benchmarks
in `benchmarks/<project>/`, screenshots in `docs/screenshots/<project>/`.
