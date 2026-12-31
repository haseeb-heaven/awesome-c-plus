# cdbstudio — desktop database studio (SQLite + CSV) in Modern C+

A native desktop database manager for **SQLite** files and **CSV/TSV** files, written in
Modern C+ (safe mode) with an SDL3 window and the system SQLite engine. Browse tables,
run SQL with a result grid, edit rows inline, inspect schema and DDL, import and export
CSV/JSON, and keep a searchable query history — plus a scriptable CLI for the same engine.

![cdbstudio live window on macOS](../../docs/screenshots/cdbstudio/cdbstudio-live-window.png)

> Screenshots live in [docs/screenshots/cdbstudio](../../docs/screenshots/cdbstudio):
> `cdbstudio-live-window.png` (captured from the running macOS window),
> `cdbstudio-data.png`, `cdbstudio-sql.png`, `cdbstudio-schema.png`,
> `cdbstudio-history.png`, `cdbstudio-csv.png` (headless renders of the same UI).

## What it does

- **Connections** — opens `.db` / `.sqlite` / `.sqlite3` SQLite files (read-write, or
  read-only if the file is not writable) and `.csv` / `.tsv` / `.tab` files. A CSV file is
  loaded into an in-memory SQLite table (named after the file, types inferred as
  INTEGER / REAL / TEXT) so the full SQL surface works on it; edits mark the connection
  dirty and **Save CSV** writes the table back atomically (temp file + rename).
- **Browse tables** — sidebar lists every table and view with row + column counts; the Data
  tab is a scrollable grid with a rowid column.
- **Run SQL** — SQL editor (multi-line, cursor navigation) with **Ctrl+Enter**, **F5** or the
  **Run** button; results render in the same grid with row/column selection, scroll wheel and
  page keys; status bar shows row count and elapsed time.
- **Edit rows** — double-click a cell (or press **Enter** / **F2**) to edit inline, **Enter**
  commits (`UPDATE ... WHERE rowid = ?`), **Esc** cancels; **+ Add Row** inserts a default row,
  **- Delete Row** (or the Delete key) deletes the selected row. Views and `WITHOUT ROWID`
  tables are detected and shown read-only.
- **Schema view** — columns (cid, name, type, NOT NULL, PK, default) plus the `CREATE` DDL for
  the selected table.
- **Query history** — every statement is recorded (timestamp, ok/error, ms, rows, SQL) to
  `~/.cdbstudio/history.tsv` (override with `--history-file` or `$CDBSTUDIO_HISTORY`); the
  History tab lists it newest-first and clicking a row loads it into the editor. `--history`
  and `--clear-history` expose the same store from the CLI.
- **Export / import** — export any table or query result to CSV or JSON from the GUI or CLI;
  import CSV files into a SQLite database with type inference and duplicate-header handling.
- **Headless rendering** — `--render out.bmp` draws one frame of the real UI into an
  off-screen SDL3 surface (used by the test suite and to produce documentation images).
- **Self test** — `--selftest` runs 16 in-process engine checks (CSV parsing, type
  inference, SQLite queries, row edits, exports, history, negative cases).

## Why C+

- One ~2.9k-line Modern C+ program compiles into a single 172 KB native binary; the whole
  GUI, CSV parser, exporter, history store and CLI live in the same engine as the tests.
- C+ safe mode catches the nullable-pointer and unchecked-`fwrite` mistakes at compile time
  (both were real diagnostics while building this app), and `nullability` annotations make
  ownership explicit (`CPLUS_NULLABLE` on every pointer that can be NULL).
- The engine is one Modern C+ header (`cdb_core.hp`, which declares the `CdbConn`,
  `CdbResult`, `CdbBuf`, `CdbTableList`, `CdbColumnList` and `CdbHistList` classes with
  their methods) and the UI a second header (`cdb_gui.hp`) included into one translation
  unit, so there are no build-system layers between the C+ source and the binary.

## Compatibility matrix

Legend: ✅ supported · ⚠️ partial or with caveats · ❌ not supported (honest gap)

| Capability | SQLite connection | CSV / TSV connection | Notes |
| --- | :---: | :---: | --- |
| Open existing database / file | ✅ | ✅ | SQLite is opened read-write, or read-only when the file is not writable; a missing SQLite file needs `--create` |
| Create a new SQLite database | ✅ | — | `--db new.db --create -q "CREATE TABLE ..."` |
| List tables and views (rows, columns) | ✅ | ✅ | views report `kind=view`, rows counted live |
| Browse table data in a grid | ✅ | ✅ | up to 5,000 rows per browse (`CDB_BROWSE_ROW_LIMIT`), truncation is shown |
| Run arbitrary SQL (multi-statement) | ✅ | ✅ | SQLite engine in memory for CSV; up to 200,000 rows per result |
| Edit a cell / insert / delete a row | ✅ | ✅ | needs a rowid; CSV edits stay in memory until **Save CSV** / `--save-csv` |
| Save CSV changes back to disk | — | ✅ | atomic rewrite; numeric fields are normalized (`129.00` → `129.0`) |
| Schema + DDL view | ✅ | ✅ | CSV shows the inferred `CREATE TABLE` |
| Import a CSV into a SQLite database | ✅ | — | `--import-csv file.csv [--table name]`; type inference over data rows |
| Export CSV / JSON (table or query) | ✅ | ✅ | CSV is RFC 4180 quoted; JSON emits numbers unquoted and NULL as `null` |
| Query history (file-backed, list/clear) | ✅ | ✅ | `~/.cdbstudio/history.tsv`, `--history`, `--clear-history` |
| Inline cell editing in the GUI | ✅ | ✅ | read-only for views, `WITHOUT ROWID` tables, and read-only files |
| Undo/redo, transactions UI | ❌ | ❌ | edits commit immediately (SQLite autocommit) |
| Multiple result tabs / multiple databases | ❌ | ❌ | one connection per window |
| ALTER TABLE / column designer UI | ❌ | ❌ | run DDL in the SQL tab instead |
| Other engines (PostgreSQL, MySQL) | ❌ | ❌ | out of scope for this issue (see `cpg` thread) |
| Large-result virtualisation | ⚠️ | ⚠️ | grids render visible rows only, but browsing caps at 5,000 rows and queries at 200,000 rows |
| Non-ASCII text in the GUI grid | ⚠️ | ⚠️ | data is stored and exported as UTF-8; the SDL3 debug font shows non-ASCII as `?` |
| Windows build | ❌ | ❌ | no published Windows C+ compiler (see `build.ps1`); same limitation as the other SDL3 apps |

## Build

Requirements: C+ compiler **0.4.0-alpha** (`c+` on `PATH` or `$CPLUS`), **SDL3** with headers
(`/opt/homebrew` on macOS, `/usr/local` or `/usr` on Linux), and the system **libsqlite3**
(part of macOS's SDK and available as `-lsqlite3` on Linux).

```sh
cd apps/cdbstudio
./build.sh                 # release build -> bin/cdbstudio (+ dist/cdbstudio-macos-arm64)
./build.sh --debug         # debug build
CPLUS=/path/to/c+ ./build.sh
```

- **macOS** — `brew install sdl3` if SDL3 is missing; `./build.sh` resolves the SDK at
  `/opt/homebrew`, `/usr/local` or `/usr`.
- **Linux** — install `libsdl3-dev` and `libsqlite3-dev`, then `./build.sh`; the release
  binary is copied to `dist/cdbstudio-linux-x86_64`.
- **Windows** — not supported yet: there is no published Windows C+ compiler binary
  (v0.4.0-alpha ships macOS arm64 / Linux x86_64). `build.ps1` explains this and exits
  non-zero; it is not a silent no-op.

Release binary: [`dist/cdbstudio-macos-arm64`](dist/cdbstudio-macos-arm64) (172 KB, standalone
apart from the system SDL3 dylib and libsqlite3).

## Usage

### Desktop GUI

```sh
./bin/cdbstudio --db shop.db              # open a SQLite database
./bin/cdbstudio --db products.csv         # open a CSV as an editable table
./bin/cdbstudio --db shop.db --query "SELECT * FROM orders WHERE status = 'paid'"
./bin/cdbstudio --db shop.db --tab schema
```

Window: 1280×850 (logical canvas 1024×680, scaled to the window).

| Area | Controls |
| --- | --- |
| Header tabs | **Data** · **SQL** · **Schema** · **History** |
| Sidebar | click a table/view to load it (the Data / Schema tabs show it) |
| Data tab grid | click a cell to select · **double-click** or **Enter**/**F2** to edit · **Enter** saves, **Esc** cancels · arrows / PgUp / PgDn / Home / End move · **Delete** deletes the selected row · mouse wheel scrolls |
| Data tab toolbar | **Reload**, **+ Add Row**, **- Delete Row**, **Save CSV** (CSV only, when modified), **Export CSV**, **Export JSON** |
| SQL tab | type SQL, **Ctrl+Enter** or **F5** or **Run** to execute; results appear below; **Export CSV/JSON** saves the current result; **Clear** empties the editor |
| Schema tab | column list and `CREATE` DDL for the selected table |
| History tab | newest first; click an entry to load it into the SQL editor; **Clear History** empties the store |
| Window | **Cmd+Q** / **Ctrl+Q** quits |

> On macOS the F5 key is often reserved for Dictation; **Ctrl+Enter** and the **Run** button
> always work.

Exports from the GUI are written to the current working directory as
`<table>-export<N>.csv` / `.json` (or `query-export<N>.*`), and the status bar shows the
exact path.

### CLI

```
cdbstudio [options] [database]

  -d, --db <path>            database or CSV file to open
      --create               create the SQLite file if it does not exist yet
  -q, --query <sql>          run SQL and print the result (multiple statements allowed)
  -f, --format <fmt>         output format: table (default) | json | csv
  -o, --out <file>           write the query result to a file instead of stdout
      --tables               list tables and views with row and column counts
      --schema [table]       show columns + DDL for one table or all tables
      --export <csv|json>    export a --query result or a --table to a file (--out)
      --table <name>         table to export or inspect
      --import-csv <file>    import a CSV file into the database (--table optional)
      --save-csv             write a CSV connection's in-memory changes back to the file
      --history              print query history (newest first, --limit N)
      --clear-history        delete the query history file
      --history-file <path>  alternate history file (also $CDBSTUDIO_HISTORY)
      --no-history           do not record this query in history
      --gui                  open the desktop GUI (default with a database)
      --render <out.bmp>     render one GUI frame off-screen to a BMP image
      --tab <data|sql|schema|history>  GUI tab to show / render
      --scale <percent>      GUI render scale for --render (default 150)
      --frames <n>           GUI: quit automatically after n frames
      --selftest             run built-in engine checks
      --version              print version
  -h, --help                 show this help
```

Exit codes: `0` ok · `1` database/SQL/render error · `2` usage error.

### Examples

```sh
# create a sample database from the bundled SQL script
cat samples/shop.sql
./bin/cdbstudio --db /tmp/shop.db --create -q "$(cat samples/shop.sql)"

# browse the catalogue and schema
./bin/cdbstudio --db /tmp/shop.db --tables
./bin/cdbstudio --db /tmp/shop.db --schema orders

# query with a join, printed as an aligned table
./bin/cdbstudio --db /tmp/shop.db -q \
  "SELECT c.name, COUNT(o.id) AS orders, ROUND(SUM(o.total),2) AS spent
   FROM customers c JOIN orders o ON o.customer_id = c.id
   GROUP BY c.id ORDER BY spent DESC"

# machine-readable output
./bin/cdbstudio --db /tmp/shop.db -q "SELECT * FROM orders WHERE status='paid'" -f json

# import a CSV, export JSON / CSV
./bin/cdbstudio --db /tmp/shop.db --import-csv samples/products.csv --table products
./bin/cdbstudio --db /tmp/shop.db --export json --query "SELECT name, city FROM customers" --out customers.json
./bin/cdbstudio --db /tmp/shop.db --export csv --table orders --out orders.csv

# open a CSV directly, edit it with SQL, and write the file back atomically
cp samples/products.csv /tmp/products.csv
./bin/cdbstudio --db /tmp/products.csv -q "UPDATE products SET stock = 5 WHERE sku = 'WDG-PRO'" --save-csv

# query history
./bin/cdbstudio --history --limit 5

# headless GUI frame (no display required)
./bin/cdbstudio --db /tmp/shop.db --tab sql --query "SELECT * FROM customers" --render /tmp/frame.bmp
```

## Tests

```sh
cd apps/cdbstudio && ./build.sh            # build first (tests also build if missing)
cd ../.. && python3 -m pytest -q tests/cdbstudio
```

**53 tests pass** (52 run by default, 1 interactive cliclick test enabled with
`CDBSTUDIO_LIVE=1`):

- **Unit / engine** — `--selftest` runs 16 in-process checks (buffer growth, numeric literal
  detection, CSV parsing with quotes/commas/newlines/CRLF/BOM, type inference, semicolon
  sniffing, catalogue + DDL, cell update/insert/delete, CSV/JSON exports, CSV write-back
  round trip, error on bad SQL, malformed CSV, duplicate table, history round trip, missing
  and corrupt database files, multi-statement scripts).
- **Integration** — SQLite and CSV connections via the CLI: formats (table / JSON / CSV),
  schema (table + JSON), exports to files, CSV import, views, multi-statement scripts,
  Unicode, NULLs and empty results, TSV sniffing, `--save-csv` write-back, query history
  (record / list / JSON / clear / limit / custom file).
- **Negative** — invalid SQL, missing database, corrupt file, unknown options, unknown
  format/export/tab, missing `--out` / source, unwritable export path, duplicate import,
  unterminated quote, ragged CSV row, empty CSV, missing CSV, missing schema table,
  read-only database rejects writes, `--save-csv` on SQLite, non-SQLite file with `.db`.
- **End-to-end GUI** — headless SDL3 software renderer: BMP header/dimensions (1536×1020 at
  150 %, 1024×680 at 100 %), palette checks (background, accent, text, error red), all four
  tabs render distinct frames, SQL result and SQL error frames differ, CSV connection frame,
  no-database frame, missing-database error frame.
- **Live window (macOS)** — launches the real SDL3 window, asserts the window title matches
  the opened database (SQLite and CSV), captures a non-blank window screenshot with
  `screencapture`. With `CDBSTUDIO_LIVE=1` and `cliclick` installed, it also clicks the
  name cell, double-clicks to edit, types a new value, presses Enter, clicks **Save CSV**,
  and asserts the CSV file on disk changed.

`tests/cdbstudio/README.md` has the details.

## Benchmarks

See [`benchmarks/cdbstudio/results.md`](../../benchmarks/cdbstudio/results.md). Headline
numbers on this Apple Silicon MacBook Pro (50,000 rows, 3.03 MB CSV, median of 5 runs):

| Benchmark | cdbstudio | Baseline | Ratio |
| --- | ---: | ---: | ---: |
| CSV import (50,000 rows into SQLite) | **71.59 ms** | `python sqlite3` `executemany` 77.90 ms | 0.92× (faster) |
| Catalogue: list tables (cold start) | **20.03 ms** | `sqlite3 .tables` 8.64 ms | 2.32× slower |
| Aggregate `GROUP BY` over 50,000 rows | **30.96 ms** | `sqlite3` CLI 25.21 ms | 1.23× slower |
| Query + JSON output (≤ 500 rows) | **21.36 ms** | `python sqlite3` + `json` 52.16 ms | 0.41× (faster) |
| Export 50,000 rows to JSON file | **79.99 ms** | `python sqlite3` + `json` 154.56 ms | 0.52× (faster) |
| CSV counted through SQL (in-memory import) | **68.47 ms** | `python csv.reader` 67.02 ms | 1.02× slower |
| CSV update + atomic write-back | **103.31 ms** | `python csv` read + rewrite 83.09 ms | 1.24× slower |
| Headless GUI frame render (1536×1020 BMP) | **34.72 ms** | — | — |
| Engine `--selftest` (16 checks) | **17.29 ms** | — | — |

```sh
python3 benchmarks/cdbstudio/bench.py --rows 50000 --repeat 5
```

## Screenshots

| Data grid (live window) | SQL editor + joined result |
| --- | --- |
| ![Data tab](../../docs/screenshots/cdbstudio/cdbstudio-live-window.png) | ![SQL tab](../../docs/screenshots/cdbstudio/cdbstudio-sql.png) |
| **Schema + DDL** | **Query history** |
| ![Schema tab](../../docs/screenshots/cdbstudio/cdbstudio-schema.png) | ![History tab](../../docs/screenshots/cdbstudio/cdbstudio-history.png) |
| **Data tab (headless render)** | **CSV file open in the SQL tab** |
| ![Data tab render](../../docs/screenshots/cdbstudio/cdbstudio-data.png) | ![CSV tab](../../docs/screenshots/cdbstudio/cdbstudio-csv.png) |

## How it is built

| File | Lines | Role |
| --- | ---: | --- |
| `src/cdb_core.hp` | 1728 | Modern C+ classes (`CdbBuf`, `CdbConn`, `CdbResult`, `CdbTableList`, `CdbColumnList`, `CdbHistList`) and the engine: CSV parser/sniffer/type inference, SQLite connection, catalogue, schema/DDL, queries, row edits, CSV/JSON export, CSV write-back, history store |
| `src/cdbstudio.hp` | 6 | Thin compatibility include that pulls in `cdb_core.hp` |
| `src/cdb_gui.hp` | 1390 | SDL3 immediate-mode UI: header tabs, sidebar, toolbar buttons, data grid with inline cell editing, SQL editor, schema view, history list, status bar, headless renderer |
| `src/cdbstudio.cp` | 794 | `main`: CLI parser, table/JSON/CSV printers, export/import/history/render commands, `--selftest` |

Design notes:

- **CSV as an in-memory SQLite table.** A CSV connection creates `:memory:`, builds a table
  with quoted identifiers and inferred column types, and binds every row with a prepared
  statement in one transaction. That gives CSV files the full SQL surface for free (joins,
  aggregates, views). `Save CSV` runs `SELECT * FROM "table"` and rewrites the file
  atomically.
- **Rowid-based editing.** Table browsing issues `SELECT rowid, * FROM "t"`; the rowid is
  shown as a dim first column and used for `UPDATE ... WHERE rowid = ?` and
  `DELETE ... WHERE rowid = ?`. When `rowid` is unavailable (views, `WITHOUT ROWID`), the
  grid falls back to a read-only result.
- **One draw routine, two targets.** `draw_frame()` renders into an SDL3 window at 1.25×
  or into an off-screen `SDL_Surface` via `SDL_CreateSoftwareRenderer` for `--render`, so the
  screenshots and the render tests exercise exactly the code the window runs.
- **History format.** `~/.cdbstudio/history.tsv` — one line per query:
  `YYYY-MM-DD HH:MM:SS \t ok \t ms \t rows \t escaped-sql` (`\n`, `\t`, `\r`, `\\` are
  backslash-escaped). It is loaded at start-up (last 500 entries) and appended on every run.

## Known gaps (honest)

- The GUI font is SDL3's built-in 8×8 debug font: ASCII only, non-ASCII data shows as `?`
  in the grid (the stored value and exports are untouched UTF-8).
- No undo/redo, no background threads (long queries block the UI), no multi-database tabs,
  no column designer or data-type editor — run DDL in the SQL tab.
- Grid browsing is capped at 5,000 rows and queries at 200,000 rows (both flags are visible
  in the UI/CLI when truncation happens).
- CSV write-back normalizes numeric formatting (e.g. `129.00` becomes `129.0`) and quotes
  only fields that need it; a CSV header row with empty names gets `col_N` placeholders and
  duplicates get `_2`, `_3` suffixes.
- F5 is handled by the app, but macOS may intercept it for Dictation; Ctrl+Enter and the Run
  button are the reliable shortcuts.
- Windows is not supported yet (no Windows C+ compiler release).
