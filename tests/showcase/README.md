# Showcase gallery tests

Checks the click-to-play gallery under `web/showcase/`:

- `web/showcase/index.html` wires the gallery scripts and the canonical URL;
- the generated manifest (`web/showcase/demos.js`) keeps every showcase
  category, unique ids, a source URL for every entry, and a run command;
- every screenshot it references exists under `web/showcase/shots/` as a PNG;
- showcase apps marked **Runs in browser** have a real module at
  `web/wasm/<id>.wasm`, a matching entry in the WASM player catalog
  (`web/index.html`), and the player reads the `?app=<id>` deep link;
- native-only projects carry an honest reason and run command, and never a
  dead player link;
- browser C+ example demos map to the c-plus WASM playground
  (`https://haseeb-heaven.github.io/c-plus/playground/?example=<id>`);
- the click handler builds the right player or playground URL.

```sh
node tests/showcase/test_showcase.mjs
# and the Wasm modules themselves:
python3 -m unittest tests/wasm/test_wasm.py -v
```

Regenerate the manifest after changing `generate_showcase.py`:

```sh
python3 web/showcase/generate_showcase.py
```
