# celf tests

End-to-end tests for `celf`, the ELF64 reader / writer / inspection tool in Modern C+.

```sh
python3 -m pytest tests/celf -q
# or without pytest:
python3 -m unittest discover -s tests/celf -t tests/celf -p 'test_*.py' -v
```

The suite builds `apps/celf/bin/celf` through `apps/celf/build.sh` when the binary is
missing, then drives the real binary. It covers:

- **CLI surface** — `--help`, `--version`, `--selftest`, usage errors (exit 2).
- **Writer → reader round-trips** — generated x86-64 and AArch64 executables and
  relocatable objects are decoded both by `celf` and by an independent Python ELF
  parser; the machine code is decoded to prove the RIP-relative / ADR displacement
  points at the message and the syscall sequence is intact.
- **Symbols, relocations, dynamic info, notes, strings, dumps, lookup** — on generated
  files and on the real Linux CI build in `fixtures/uq-linux-x86_64` (an official
  `uq` Linux release binary from this repository, 796 KB, dynamically linked PIE with
  `.symtab`, `.dynsym`, `.rela.dyn`, `.rela.plt`, `.dynamic` and GNU notes).
- **Patching** — byte patches, in-place patches and `e_entry` patches, verified by
  re-reading the written files.
- **Negative tests** — missing files, non-ELF input, truncated headers, ELF32,
  corrupted magic, section offsets past EOF, bad `e_shstrndx`, bad section links,
  bad symbol-table entry sizes, out-of-range dump/patch requests and malformed flags.
- **Cross-checks with system tools** — `file(1)` and Apple LLVM `objdump` where
  available (the test is skipped when the tool is absent or declines ELF input).

No network access is used. All temporary files live under `tempfile.mkdtemp()`.
