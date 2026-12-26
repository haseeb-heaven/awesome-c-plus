# cwriter tests

End-to-end Python tests for the `cwriter` document editor (CLI + SDL3 GUI).

```bash
# from the repository root
python3 -m pytest tests/cwriter -q
# or
bash scripts/test-all.sh cwriter
```

The suite builds `apps/cwriter` through its `build.sh` once per run (set
`CW_SKIP_BUILD=1` to reuse an existing binary) and needs no network access.

What is covered:

- **Unit / self-test** — `cwriter --selftest` runs 70 built-in checks over the text
  buffer, block model, undo/redo, tables, images, search/replace, the `.cwd`
  parser (including malformed-JSON rejection), importers, exporters, pagination
  and caret/hit-test round trips.
- **Integration** — Markdown/HTML import, Markdown/HTML/RTF/plain-text export,
  golden files in `golden/` (`welcome.md`, `welcome.html`), lossless
  `.cwd` round-trips, find and replace, statistics and laid-out line geometry.
- **End-to-end rendering** — headless page renders through the SDL3 software
  renderer are decoded with a small pure-Python PNG reader and checked for ink,
  colour, page geometry, zoom scaling and page-to-page differences.
- **GUI end-to-end** — on macOS the real editor window is opened on
  `samples/welcome.md`, rendered and captured with `--gui-shot`, then verified
  (1340x880 PNG with rendered content).
- **Negative tests** — unknown options, missing files, unsupported input
  extensions, out-of-range pages, unknown output formats and a set of malformed
  `.cwd` documents must all fail with clear errors.

Regenerate golden files after an intentional export change:

```bash
CW_UPDATE_GOLDEN=1 python3 -m pytest tests/cwriter -q
```
