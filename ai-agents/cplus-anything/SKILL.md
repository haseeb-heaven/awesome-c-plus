---
name: cplus-anything
description: Port a function or module from Python, JavaScript, TypeScript, Ruby, Go or Rust into idiomatic C+ (safe slices instead of raw pointers, arenas, drop() cleanup), then prove the port with a differential test. Use when asked to translate dynamic-language or managed-language code into C+ for the haseeb-heaven/c-plus toolchain (c+ v0.3.3-alpha).
---

# cplus-anything — port code to C+ without losing safety or behavior

C+ is C with compiler-assisted safety: non-nullable pointers by default,
bounds-checked indexing, deterministic `class` + `drop()` cleanup, checked
`*_s` Safe-C helpers, arena/datastack allocation, and a C ABI. A good port is
not a transliteration of the source language's idioms — it is the same
behavior expressed with C+'s ownership and bounds rules.

This skill ships two executable tools and a worked example:

| Path | What it does |
| --- | --- |
| `src/main.cp` → `bin/cplus-anything` | Deterministic checker: scans source files for hazards and prints a **C+ port checklist** (markdown / text / JSON). |
| `scripts/difftest.py` | Differential-test harness: runs the original Python function and the C+ port on the same cases and compares outputs. |
| `examples/slugify/` | Worked example: `slugify.py` → `slugify.cp` with 16 diff-tested cases. |

## Workflow

1. **Inventory the hazards.** Run the checker on every source file and read the checklist it emits:

   ```sh
   bin/cplus-anything scan --format markdown path/to/module.py > port-checklist.md
   bin/cplus-anything scan --format json --fail-on high path/to/module.py   # CI gate
   ```

   Each finding names a rule (`PY-SLICE`, `GO-DEFER`, `RS-UNSAFE`, ...), the
   line, and the C+ replacement. Decide each one explicitly — do not silently
   drop behavior.

2. **Pin the boundary.** Write the C+ function signature first:
   - inputs are `const` values or `slice<T>` views (pointer + length), never
     bare `T*` + separate `int n`;
   - outputs go through out-parameters or a result struct;
   - errors are a status enum (expected failures) or C+ `try`/`catch`
     (checked runtime traps);
   - nothing in the signature owns memory unless it returns an owner class.

3. **Design ownership before code.**
   - Every resource (buffer, `FILE*`, socket, OS handle) lives in a C+ `class`
     with a `drop(void)` method. `drop()` runs deterministically when the value
     leaves scope — there is no GC and no manual `free()` on the happy path.
   - Request-scoped allocations come from an arena (`stdlib/arena.hp`) or
     caller-provided storage. Reach for `malloc_s`/`free_s` only when a
     lifetime truly outlives the scope.
   - Pass views (`slice<T>`) down the call tree; the owner stays at the top.

4. **Translate using the language recipe below**, checking the port back
   through the checker (`bin/cplus-anything scan path/port.cp`) until no `high`
   finding remains.

5. **Prove equivalence with a differential test.** Define cases in JSON (a
   list of argument lists), compile the port, and compare:

   ```sh
   python3 scripts/difftest.py \
     --python examples/slugify/slugify.py --function slugify \
     --cplus-src examples/slugify/slugify.cp \
     --cases examples/slugify/cases.json
   ```

   The C+ port reads one case per stdin line (arguments tab-separated) and
   prints one result line. The harness exits non-zero on any mismatch. Add
   edge cases: empty input, delimiters only, unicode, long input, numeric
   boundaries. For floats pass `--tol 1e-9`.

6. **Verify the build** with the C+ compiler (`c+ build file.cp --release -o bin/app`),
   run the tests on every target you claim, and keep the transposition honest:
   if a feature cannot be expressed safely, write plain C inside the `.cp`
   file and document why — do not weaken the rest of the port.

## Type and idiom map

| Source | C+ port | Notes |
| --- | --- | --- |
| Python `list` / JS `Array` / Ruby `Array` / Go slice | `slice<T>` view for input, arena-backed `vector<T>` for owned growth | indices are bounds-checked by C+; never `p + i` |
| `dict` / `Hash` / `Map` / object literal | `map<K, V, arena>` (stdlib/ctl/map.hp) or a struct for a fixed schema | sort keys when iteration order is observable |
| `str` / JS string | `(const char *, size_t)` or `slice<char>`; owner class with `drop()` for built strings | strings are bytes, not UTF-16; convert at the boundary |
| Python `int` / Ruby `Integer` | `int64_t` (or `int32_t` where the range is bounded) | arbitrary precision must be checked for overflow |
| JS `number` | `int64_t` for counts/ids, `double` for reals | validate on parse |
| `None` / `null` / `undefined` / `nil` / `Option` | `CPLUS_NULLABLE T *` or a `bool has_value` + value struct | C+ pointers are non-null by default; `nullptr` is the null literal |
| exceptions / `raise` | status enum, or `try { } catch (Exception e) { }` for checked runtime traps | one exception type in C+ |
| closures / blocks / callbacks | context `struct` + function pointer, or an unrolled loop | no hidden captures |
| Go `defer` | C+ `class` + `drop()` | runs at scope exit, deterministically |
| Go goroutine/channel | plain sequential code first; pthreads or a fixed worker pool only with measurements | |
| Rust `Result<T, E>` / `?` | `enum` status + out-parameter | |
| Rust `unsafe` | rewrite with slices/arena; never port `unsafe` | |
| traits / interfaces / prototype inheritance | tagged union (`enum Kind` + struct) or function-pointer table | C+ has no inheritance |
| typescript `any`/`unknown`, Python `Any` | concrete type or tagged union | layout must be known |

## Language recipes

### Python
- Slices `items[a:b]` become a `slice<T>` view (`{ ptr = base + a, len = b - a }`) — no copy, bounds still checked.
- List comprehensions become a loop writing into the caller's buffer or an arena vector.
- `dict.get(k, default)` becomes `map` lookup returning a status or a defaulted value struct.
- Never keep the mutable-default-argument bug: put defaults in the C+ constructor `T()`.
- File handles: `class File { FILE *f; ... void drop(void) { if (this->f) fclose(this->f); } }`.

### JavaScript / TypeScript
- Every `undefined` becomes an explicit check; mark nullable pointers with `CPLUS_NULLABLE` (include `cplus/cplus.h`).
- `async`/`Promise` chains become a blocking loop or a small state machine.
- Spread/rest become explicit `memcpy` into an arena or by passing views.
- String-keyed objects become structs (fixed schema) or `map<string, Value, arena>`.
- `this` binding: C+ methods lower to free functions over the struct pointer; call the method on the right object instead of rebinding `this`.

### Ruby
- Blocks (`do |x| ... end`, `.each`, `.map`) become for-loops over a slice or a callback + context struct.
- `send` / `method_missing` become a static switch over an enum or a function table.
- `nil` everywhere becomes `CPLUS_NULLABLE` + checks or a `has_value` tag.
- `Hash`/`Array` literals become arena containers or fixed structs.

### Go
- `defer` → owner `class` + `drop()`.
- Multiple `(value, err)` returns → `status_t fn(Out *out, slice<T> in)`.
- `append`/reslicing → `vector<T>` or a pre-sized buffer; pass `slice<T>` views instead of re-slicing headers.
- `interface{}`/`any` → tagged union; `sync`/`chan`/`go` → sequential first, threads only if measured.
- Range over a map is randomized — sort keys for deterministic output (C+ ports must be byte-deterministic).

### Rust
- Lifetimes disappear: owners live at the top, callees take `slice<T>` views, long-lived data lives in an arena.
- `Result`/`Option`/`?` → status enum + out-params + nullable pointers.
- Traits/`dyn` → function table or tagged union; macros → plain functions or C+ templates.
- `unsafe` is a stop sign: restate the invariant, then implement it with checked slices.

## C+ 0.3.3-alpha compiler notes (learned the hard way)

- **Warnings are errors by default** (`CPLUS-FFI` pointer-extent notes on
  indexing raw pointer parameters, `CPLUS-NONNULL` on `NULL`, `CPLUS-ARITH`
  remainder-by-zero heuristics). Prefer `slice<T>` parameters so the notes do
  not fire; when the code is genuinely plain C, pass `--no-werror` and say so.
- **`NULL` is rejected for pointers** in `.cp` files; use `nullptr` or mark the
  pointer `CPLUS_NULLABLE` (include `cplus/cplus.h`).
- **Destructors are spelled `drop(void)`**, not `~T()`. Constructors are
  `T(params) { ... }` and are called as `T x = T(args);`.
- **No inheritance, virtual, explicit specialization.** Use composition and
  tagged unions.
- **Global arrays of pointer-typedef types** (for example `regex_t table[N]`)
  can be rewritten incorrectly into `CPLUS_NONNULL(table)` by the safety pass.
  Keep them as a pointer allocated in `main`: `static regex_t *g = nullptr;`.
- **In `--legacy-c` mode** loop variables are hoisted to function scope, so two
  `for (int i = ...)` loops in one function collide. Use distinct names, or
  stay in safe mode with `--no-werror`.
- The raw-socket/`getline`/`ssize_t` parts of a port are POSIX; gate them and
  offer a portable fallback on Windows.

## Definition of done for a port

- [ ] `bin/cplus-anything scan --fail-on high port.cp` passes (no unhandled high findings)
- [ ] every owner has `drop()`; no `free()` on the happy path
- [ ] inputs are `const` / `slice<T>`; outputs via out-params or result structs
- [ ] differential test passes every case (`scripts/difftest.py`)
- [ ] no `NULL`, no raw pointer arithmetic, no unchecked casts
- [ ] builds with `c+ build port.cp --release -o bin/port` on macOS arm64 (and the documented flags for Linux/Windows)
