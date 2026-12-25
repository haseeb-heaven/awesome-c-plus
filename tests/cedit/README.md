# cedit tests

End-to-end suite moved from the c-plus repository: core unit tests
(`test_core.cp`), the headless SDL proof run, HTML export assertions and
screenshot checks. It builds `bin/cedit` through `apps-desktop/cedit/build.sh`
when needed.

```sh
python3 -m unittest tests/cedit/test_cedit.py -v
```

SDL3 is required; without it the suite reports a SKIP for the GUI part.
