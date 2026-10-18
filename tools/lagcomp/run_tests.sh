#!/bin/sh
# GCC/Clang standalone tests; all generated files stay under V_codex/build.
set -eu
cd "$(dirname "$0")"
mkdir -p build
compiler=${CC:-cc}
if [ "${1:-}" = "--sanitize" ]; then
    "$compiler" -std=c99 -g -O1 -Wall -Wextra -Wpedantic -ffp-contract=off -fno-fast-math \
        -fsanitize=address,undefined -fno-omit-frame-pointer \
        zero_lagcomp.c test_zero_lagcomp.c test_support/zero_pmove.c -lm -o build/test_zero_lagcomp
else
    "$compiler" -std=c99 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off -fno-fast-math \
        zero_lagcomp.c test_zero_lagcomp.c test_support/zero_pmove.c -lm -o build/test_zero_lagcomp
fi
./build/test_zero_lagcomp
