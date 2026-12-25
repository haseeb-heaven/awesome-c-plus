# C+ port checklist — examples/sample_original.py

Detected language: **python** · 20 lines · 5 findings (3 high, 2 medium, 0 low)

## Findings

- [ ] **PY-MUTABLE-DEFAULT** (high) line 8 — `def top_words(lines, cache={}):`
  - C+: Pass buffers/arenas explicitly from the caller; put defaults in a C+ constructor `T()` instead of argument defaults.
- [ ] **PY-EXCEPT** (medium) line 10 — `    try:`
  - C+: Return a status enum for expected failures; use C+ `try { ... } catch (Exception e) { ... }` only for checked runtime traps.
- [ ] **PY-SLICE** (high) line 11 — `        for line in lines[1:]:`
  - C+: Take a bounds-checked `slice<T>` view (base pointer + length) and index it; never do raw `p + i` arithmetic. C+ inserts bounds checks on dynamic indexing.
- [ ] **PY-CLOSURE** (medium) line 19 — `    items = sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))`
  - C+: Port as an explicit context struct plus a function pointer, or unroll into a loop over a slice. No hidden heap closures.
- [ ] **PY-SLICE** (high) line 20 — `    return [w for w, _ in items[:5]]`
  - C+: Take a bounds-checked `slice<T>` view (base pointer + length) and index it; never do raw `p + i` arithmetic. C+ inserts bounds checks on dynamic indexing.

## C+ port checklist

- [ ] **PY-SLICE** (high) — Sequence slice copies data and hides bounds logic.
  - C+: Take a bounds-checked `slice<T>` view (base pointer + length) and index it; never do raw `p + i` arithmetic. C+ inserts bounds checks on dynamic indexing.
- [ ] **PY-EXCEPT** (medium) — Exception-based control flow.
  - C+: Return a status enum for expected failures; use C+ `try { ... } catch (Exception e) { ... }` only for checked runtime traps.
- [ ] **PY-CLOSURE** (medium) — Lambda/generator captures state implicitly.
  - C+: Port as an explicit context struct plus a function pointer, or unroll into a loop over a slice. No hidden heap closures.
- [ ] **PY-MUTABLE-DEFAULT** (high) — Mutable default argument is shared across calls.
  - C+: Pass buffers/arenas explicitly from the caller; put defaults in a C+ constructor `T()` instead of argument defaults.
- [ ] Signatures: `const` inputs, `slice<T>` (pointer + length) instead of raw pointer pairs, outputs via out-params or a struct.
- [ ] Ownership: every owner is a C+ `class` with `drop()` (memory, FILE*, sockets, handles).
- [ ] Allocation: request-scoped data from an `arena` (stdlib/arena.hp); no raw `malloc`/`free` in the port.
- [ ] Indexing: bounds-checked `slice<T>` / dynamic arrays; no pointer arithmetic.
- [ ] Errors: status enum or C+ try/catch; no abort/panic on user input.
- [ ] Differential test: run the original and the port on the same inputs (`scripts/difftest.py`).

---

Summary: 1 file(s) scanned · 5 findings (3 high, 2 medium, 0 low)
