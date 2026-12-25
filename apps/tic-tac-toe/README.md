# tic-tac-toe

Terminal tic-tac-toe in Modern C+ against a small deterministic opponent.
The board is a 3×3 grid numbered 1..9; you are X, the computer is O. Enter a
cell number, or `q` to quit. The opponent takes a winning move, blocks yours,
or falls back to the first free cell.

| Target | Build | Run |
| --- | --- | --- |
| Native CLI | `./build.sh` | `./bin/tic-tac-toe` |
| Browser (WebAssembly terminal) | `web/build-wasm.sh` | `web/index.html?app=tic-tac-toe` |

Set `CPLUS_PROOF=1` for the deterministic self-test
(`TIC_TAC_TOE moves=5 winner=1`). The same `src/main.cp` is compiled by the
WASM build (`c+ --emit-c` → `clang --target=wasm32`) and runs behind the
virtual terminal in `web/term.js`.
