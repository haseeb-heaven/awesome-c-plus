# build.ps1 — Windows build for e-journal (Modern C+ + SDL3).
# The app is portable C+/SDL3, but the shared toolkit links the vendored
# stb_truetype/stb_image_write object, which the current C+ Windows toolchain
# cannot compile with its built-in driver. Build under WSL2 for now:
#   wsl bash apps/e-journal/build.sh
$ErrorActionPreference = "Stop"
throw "Windows native build is not supported yet: build apps/e-journal under WSL2 with 'bash apps/e-journal/build.sh' (needs the C+ SDK, SDL3 and clang)."
