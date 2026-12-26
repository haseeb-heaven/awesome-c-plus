# cdbstudio tests

End-to-end tests for `apps/cdbstudio` (53 tests). They drive the built binary as a black
box; no network access and no state outside a per-test temp directory (the query history
file is redirected with `CDBSTUDIO_HISTORY`).

## Run

```sh
# from the repository root
cd apps/cdbstudio && ./build.sh          # once; the suite also builds if the binary is missing
cd ../.. && python3 -m pytest -q tests/cdbstudio

# with the unittest runner (what scripts/test-all.sh falls back to)
python3 -m unittest discover -s tests/cdbstudio -t tests/cdbstudio -p 'test_*.py'

# through the repo-wide runner
scripts/test-all.sh cdbstudio
```

Skip the build step when a binary is already present:

```sh
CDBSTUDIO_SKIP_BUILD=1 python3 -m pytest -q tests/cdbstudio
```

Enable the interactive computer-use test (needs macOS + `cliclick` + Accessibility
permission for the terminal running the suite):

```sh
CDBSTUDIO_LIVE=1 python3 -m pytest -q tests/cdbstudio -k live
```

## What is covered

| Class | Tests | What it checks |
| --- | ---: | --- |
| `CdbEngineSmokeTest` | 4 | `--version`, `--help` (all flags listed), `--selftest` (`SELFTEST PASS 16/16`), the committed release binary `dist/cdbstudio-macos-arm64` |
| `CdbSqliteIntegrationTest` | 12 | create db + insert, table/JSON/CSV output formats (numbers, NULL, quoting), `--tables` table + JSON, views, `--schema` for one/all tables, exports to CSV/JSON files, `-o` output file, `--import-csv` with quoted fields, view queries, multi-statement scripts, Unicode round-trip, NULL display and empty results |
| `CdbCsvIntegrationTest` | 6 | CSV opened as a typed table, SQL aggregation over CSV, update without `--save-csv` leaves the file alone, update + `--save-csv` rewrites it, insert/delete round trip, `.tsv` delimiter sniffing |
| `CdbHistoryTest` | 3 | queries recorded (ok + error), `--history` table and JSON, `--clear-history`, `--no-history`, `--limit`, `--history-file` |
| `CdbNegativeTest` | 17 | invalid SQL, missing/corrupt database, unknown options/formats/tabs, export argument validation, unwritable paths, duplicate import, unterminated quote / ragged / empty / missing CSV, missing schema table, read-only database, `--save-csv` on SQLite, non-SQLite file with `.db` |
| `CdbRenderE2ETest` | 7 | headless SDL3 software renders: BMP signature + 1536×1020 (150 %) / 1024×680 (100 %), palette checks (background, accent, light text, error red), SQL result vs error frames, four distinct tab frames, CSV connection frame, no-database frame, missing-database error frame |
| `CdbLiveGuiTest` | 4 | macOS only: real window title matches the opened SQLite/CSV path, non-blank `screencapture` screenshot, and (with `CDBSTUDIO_LIVE=1`) a cliclick-driven edit → Enter → Save CSV round trip that is verified on disk |

The engine's unit-level checks (16) run in-process through `bin/cdbstudio --selftest`
(buffer growth, numeric literals, CSV parser edge cases, type inference, schema/DDL,
row edits, exports, CSV write-back, history, malformed inputs, multi-statement scripts).

## Requirements

- macOS arm64 (live-window tests) or Linux (CLI + headless render tests).
- SDL3 for the binary; `screencapture` and System Events (Automation/Accessibility) for the
  live-window tests. If System Events is not permitted the live tests fail with a clear
  window-title mismatch; the rest of the suite is unaffected.
- `cliclick` for the optional interactive test.
