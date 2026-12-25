# cpostman tests

```sh
python3 -m pytest tests/cpostman -q
# or, without pytest:
python3 -m unittest discover -s tests/cpostman -t tests/cpostman -p 'test_*.py'
```

The suite builds `apps/cpostman/build.sh` (C+ + SDL3 + libcurl) unless
`CPOSTMAN_SKIP_BUILD=1` is set and `apps/cpostman/bin/cpostman` already
exists. It starts an ephemeral `127.0.0.1` test server inside the test
process, so it uses **zero external network** and no fixed port.

| Group | What it covers |
| --- | --- |
| `CliBasicsTest` | `--help`, `--version`, `--selftest` (36 built-in checks), unknown command, release binary `dist/cpostman-macos-arm64` |
| `UrlAndSnippetTest` | `url parse` (ports, defaults, fragments, query decoding, rejects `ftp://`, bad/out-of-range ports, empty URLs), `snippet` for GET, POST + basic auth + JSON body, API-key query, `--insecure`, undefined variable |
| `SendTest` | Real requests through libcurl: GET with query/headers, POST JSON + form + raw + empty body, Bearer / Basic / API-key (header and query) auth, 404/500 statuses, redirect following, HEAD, PUT/PATCH/DELETE/OPTIONS, plain-text body, pretty vs raw output, `--json` envelope; negative: refused connection, 1 s timeout on a slow route, undefined variable, every invalid option combination |
| `WorkspaceTest` | `env set/list/use` (persisted JSON), `collection list/show/run` (templates `{{baseUrl}}` / `{{token}}` expanded in URL, headers, body and auth), explicit `--env` override, history record / no-history / clear, negative: unknown collection/request/env, missing workspace, invalid workspace JSON |
| `GuiTest` (macOS) | `gui --shot FILE.png --run` writes a non-blank 1280×800 PNG and records the request in history; the real SDL3 window opens with a title containing `cpostman` (checked via System Events); unknown GUI option is rejected |

The tests run in ~15 s on an Apple Silicon MacBook Pro. GUI tests are skipped
on non-macOS hosts; all other tests are platform-independent.
