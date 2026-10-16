#!/usr/bin/env bash
# Extract the real driver's A6L block and test it under ASan/UBSan on Linux.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
SOURCE=${1:?usage: run-tests.sh /path/to/patched/edt-ft5x06.c}
WORK=$(mktemp -d -t a6l-touch-test-XXXXXXXX)
trap 'rm -rf -- "$WORK"' EXIT
mkdir "$WORK/gen"
cp "$HERE/a6l_logic_test.c" "$HERE/mock_kernel.h" "$WORK/"
sed -n '/^#define WORK_REGISTER_THRESHOLD/,/^struct edt_i2c_chip_data {/p' "$SOURCE" | sed '$d' > "$WORK/gen/edt_types.h"
sed -n '/^static void edt_ft5x06_report_points/,/^struct edt_ft5x06_attribute {/p' "$SOURCE" | sed '$d' > "$WORK/gen/edt_a6l.c"
gcc -std=gnu11 -O1 -g -Wall -Wno-format -Wno-unused-function -Wno-unused-variable \
    -fsanitize=address,undefined -I"$WORK" -o "$WORK/test" "$WORK/a6l_logic_test.c"
# A runtime OF property intentionally belongs to the live device tree.
ASAN_OPTIONS=detect_leaks=0 "$WORK/test"
