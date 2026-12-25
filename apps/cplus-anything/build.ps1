# Build cplus-anything on Windows.
#
# UNSUPPORTED on Windows: the checker is POSIX C inside a .cp file — it uses
# <regex.h> (POSIX regcomp/regexec, absent from MSVC) and getline/ssize_t.
# The C+ SDK does not ship a POSIX regex compatibility layer on Windows.
#
# Workarounds:
#   * build and run it under WSL (Ubuntu) or in a Linux container with the
#     C+ Linux SDK:  sh build.sh
#   * difftest.py (pure Python 3, stdlib only) and SKILL.md work on Windows
#     as-is; only the checker binary needs POSIX.
Write-Error "cplus-anything checker is POSIX-only (POSIX <regex.h> + getline). Use WSL/Linux or run difftest.py directly; see build.ps1 comments."
exit 1
