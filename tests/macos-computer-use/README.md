# macos-computer-use tests

End-to-end tests for `apps/macos-computer-use` (macOS only).

```sh
sh apps/macos-computer-use/build.sh
python3 tests/macos-computer-use/test_macos_computer_use.py -v
```

- Requires Accessibility and Screen Recording permission for the app running
  the tests (Terminal / your IDE). Check with
  `apps/macos-computer-use/bin/macos-computer-use permissions`.
- The non-destructive target is a scratch TextEdit document opened from a
  temporary file. The test types markers into it, saves with `cmd+s` and reads
  the file back to confirm the text landed; it closes that window afterwards.
- The permission error paths are tested with `MCU_FORCE_NO_PERMISSIONS=1`, so
  they run even when permissions are granted.
- 14 tests, standard library `unittest` only.
