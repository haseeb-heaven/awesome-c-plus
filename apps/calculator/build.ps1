# build.ps1 — Windows build for calculator (Modern C+ + SDL3).
# The app itself is portable C+/SDL3, but the shared toolkit links the vendored
# stb_truetype/stb_image_write object, which the current C+ Windows toolchain
# cannot compile with its built-in driver. Build under WSL2 for now:
#   wsl bash apps/calculator/build.sh
$ErrorActionPreference = "Stop"
throw "Windows native build is not supported yet: build apps/calculator under WSL2 with 'bash apps/calculator/build.sh' (needs the C+ SDK, SDL3 and clang)."
