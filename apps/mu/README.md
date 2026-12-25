# mu — a thin LLM chat CLI over HTTP/SSE, in C+

`mu` is a single-binary terminal chat client for any OpenAI-compatible
`/chat/completions` SSE endpoint. It streams tokens to stdout as they arrive,
keeps recent context in a fixed-size **ring buffer**, appends every turn to a
**JSONL history file**, supports **`/clear`**, a **one-shot mode** (`mu -p`),
and an offline **`--mock`** mode that streams from an embedded SSE source
through the same parser.

## Why C+

- **~6 ms cold start, 137 KiB binary**: it feels like a shell built-in, and it
  runs on any box without an interpreter or package manager.
- **Zero dependencies for `http://`**: the HTTP/1.1 streaming client (chunked
  transfer decoding, SSE framing, JSON delta extraction, UTF-8 escape handling)
  is plain C inside a `.cp` file compiled by the C+ compiler, using C+'s
  non-nullable `nullptr` pointer rules.
- **Deterministic resource handling**: the ring buffer, request/response
  builders and SSE state are plain structs with explicit teardown; the only
  heap growth is in bounded string builders.

## Build

Requires the C+ compiler (`c+` v0.3.3-alpha, https://github.com/haseeb-heaven/c-plus).

| OS | Command | Notes |
| --- | --- | --- |
| macOS / Linux | `sh build.sh` | uses `c+` on PATH or `~/.capy/work/cplus-sdk/bin/c+`; also copies the binary to `dist/` |
| Windows | `pwsh -File build.ps1` | functional; the raw-socket transport is POSIX-only and is compiled out, so every URL (http/https) uses `curl.exe` (bundled with Windows 10+). `--mock` needs no network |
| any | `c+ build src/main.cp --release --no-werror -o bin/mu` | direct invocation; `--no-werror` keeps the FFI pointer-extent notes as warnings |

`build.sh` outputs `bin/mu`; release binary from this machine is checked in at
`dist/mu-macos-arm64` (macOS arm64 build).

## Usage

```sh
export OPENAI_API_KEY=sk-...            # or MU_API_KEY
export MU_BASE_URL=https://api.openai.com/v1   # any OpenAI-compatible base URL
export MU_MODEL=gpt-4o-mini

mu -p "Explain C+ pointers in one line."     # one-shot: streams reply, prints stats to stderr
mu                                            # interactive: type a line, get a streamed reply
mu --mock -p "hello"                          # offline: embedded mock SSE source
mu --mock --mock-reply "hi there"             # offline with a fixed reply
```

Interaction commands:

| Command | Effect |
| --- | --- |
| `/clear` | wipe the context ring buffer **and** truncate the history file |
| `/ring` | print the messages currently in the ring buffer |
| `/history` | print the history file path |
| `/model <name>` | switch the model for the rest of the session |
| `/help`, `/exit` | |

Options (`mu --help` has the full list):

| Flag | Env | Default | Meaning |
| --- | --- | --- | --- |
| `-p, --prompt <text>` | | | one-shot prompt |
| `-m, --model <name>` | `MU_MODEL` | `gpt-4o-mini` | model name |
| `-b, --base-url <url>` | `MU_BASE_URL` | `https://api.openai.com/v1` | endpoint base (appends `/chat/completions` unless present) |
| `-k, --api-key <key>` | `MU_API_KEY` then `OPENAI_API_KEY` | — | bearer token (never logged) |
| `--system <text>` | | `You are mu, a concise assistant.` | system prompt |
| `--ring <n>` | | `8` | context ring buffer capacity in messages (0 disables) |
| `--max-tokens <n>` | | `512` | `max_tokens` sent in the request |
| `--history <path>` | `MU_HISTORY` | `~/.mu/history.jsonl` | JSONL history file |
| `--no-history` | | | do not read or write history |
| `--mock`, `--mock-reply <text>` | | | offline mock SSE source |
| `--raw` | | | echo raw SSE events to stderr (stdout stays clean) |
| `--quiet` | | | suppress the `[mu] N chunks · ttft …` stats line |
| `--timeout <sec>` | | `120` | curl transport timeout |

### Harness parity (mu-harness flags)

Modelled on mameli/mu-harness (the Rust original): `--pipe` is a hermetic
one-shot (`--no-tools --no-session --no-config`) that reads the prompt from
`-p` or from stdin and writes only the reply to stdout; `--jsonl` emits
`{"type":"meta"}`, `{"type":"delta","text":...}` and `{"type":"done",...}`
events; `--session <id>` / `-c` append to `~/.config/mu-harness/sessions/<id>.jsonl`
(override the folder with `MU_SESSION_DIR`) with `meta` and `message`
records and replay earlier messages as context; `--reasoning` or a
`provider/model:high` suffix sends `reasoning_effort`; `--temperature`,
`--json-schema`, `--append-system-prompt` / `--system-prompt` (with `@file`),
`--retries` (transient HTTP 429/5xx and network errors) and `--max-turns`
round out the flag set.

```sh
cat transcript.txt | mu --pipe -p "Clean up punctuation"   # only the reply on stdout
mu --jsonl -p "hello"                                       # structured events
mu --session notes -p "first" ; mu -c -p "follow-up"        # append-only session log
mu -p "hi" --model gpt-4o:high --temperature 0.2 --retries 2
```

### Transports

- `http://…` — **raw POSIX sockets**: sends the request, decodes chunked or
  content-length bodies incrementally, feeds the SSE parser line by line, and
  stops at `data: [DONE]`. No subprocess, no dependencies.
- `https://…` — spawns `curl --config <0600 temp file>` (so the API key never
  appears in argv), reads the byte stream and feeds the **same** SSE parser.
  `MU_TRANSPORT=curl` forces this path for `http://` too.
- `--mock` — an embedded SSE producer emits the same `data: {...}` chunk events
  (role delta, content deltas, finish chunk, `[DONE]`) into the same parser, so
  tests exercise the real streaming path offline.

### History and ring buffer

The history file is JSONL, two lines per turn (`{"role":"user","content":"…"}`
and `{"role":"assistant","content":"…"}`). On start the last *ring capacity*
messages are loaded into the ring and replayed as context ahead of the new
prompt. Exchanges in RAM go into the ring and onto disk; `/clear` empties both.

## Run in the browser (WebAssembly)

Built to `web/wasm/mu.wasm` by `web/build-wasm.sh` from this same source
(`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`). The
freestanding runtime has no sockets or `curl`, so the live transports are
stubbed and the offline `--mock` mode is the one that runs in the browser.

Try it in `web/index.html`: `mu --mock -p "hello wasm"`.

## Tests

```sh
python3 tests/mu/test_mu.py -v
```

20 end-to-end tests, fully offline: the suite starts a local OpenAI-compatible
SSE server on `127.0.0.1` (chunked and content-length modes, 401 error mode)
and drives the real binary — streaming, request shape (model, `stream: true`,
system + ring messages, auth header), history replay, ring bounds, `/clear`,
interactive commands, JSON escaping of prompts, trailing-slash base URLs,
connection-refused reporting, and the mock SSE source. See
[`tests/mu/README.md`](../../tests/mu/README.md).

## Benchmark

Measured on this machine (Apple Silicon MacBook Pro, macOS 27.2.0, arm64) with
`python3 benchmarks/mu/bench.py --write` (full table in
[`benchmarks/mu/results.md`](../../benchmarks/mu/results.md)):

| Metric | mu (C+ release) | Python baseline |
| --- | ---: | ---: |
| Binary size | 337,072 B (329.2 KiB) | n/a |
| Cold start `--version` (median of 40) | 8.90 ms | 28.88 ms (`python3 -c pass`) |
| Cold start `--mock -p hi` end-to-end (median of 40) | 10.32 ms | 25.56 ms (equivalent Python script) |
| Cold start p95 | 12.91 ms | 33.97 ms |
| Mock stream 24 KB reply | 228.1 ms | 22.6 ms |
| Peak RSS (one-shot mock) | 12.0 MB | 12.6 MB |

## Modern C+

mu is written in Modern C+ (compiler default mode — no `--legacy-c`, no
`--no-werror`). Its core data structures live in [`src/mu.hp`](src/mu.hp) as C+
classes backed by the C+ stdlib; `src/main.cp` is the thin program entry.

- `string` from the C+ stdlib (`stdlib/string.hp`) is the owning RAII text
  buffer backing SSE line/data/reply state, request bodies, history lines and
  JSON escaping — replacing manual `malloc`/`realloc` buffers.
- `vector<size_t, arena>` from the CTL containers (`stdlib/ctl/vector.hp` +
  `stdlib/arena.hp`) stores the ring buffer's offset/length index lists;
  message bytes live in one stdlib string pool.
- `class Ring`, `class SseState` and (POSIX) `class Socket` provide
  constructors and `drop()` for deterministic lifetimes; the socket closes
  itself on every return path.
- Chunked transfer decoding and JSON string scanning use C+ `nullptr` and
  safe derived slices rather than unchecked pointer arithmetic.

## Layout

```
apps/mu/
  src/main.cp      thin program entry
  src/mu.hp        Modern C+ classes: buffers, SSE parser, ring, mock source, HTTP, CLI
  build.sh         macOS/Linux build
  build.ps1        Windows build (curl transport)
  run.sh           build if needed, then run
  bin/             build output (git-ignored)
```

## Screenshot

![mu terminal session — one-shot mock stream, interactive /ring and /clear](../../docs/screenshots/mu/mu-terminal.png)
