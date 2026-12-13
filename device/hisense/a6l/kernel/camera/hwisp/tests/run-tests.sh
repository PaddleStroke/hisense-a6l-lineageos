#!/bin/bash
# Host tests of the hardware-ISP kernel side (no kernel tree needed). Run in WSL or any Linux with gcc:
#   bash device/hisense/a6l/kernel/camera/hwisp/tests/run-tests.sh
# Builds test_isp.c (which includes ../src/camss-vfe-4-8-isp.c unchanged) against tests/shim in a temporary folder.
set -eu
H=$(cd "$(dirname "$0")" && pwd)
B=$(mktemp -d)
trap 'rm -rf "$B"' EXIT
gcc -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
    -I"$H/shim" -I"$H/../src" -o "$B/test_isp" "$H/test_isp.c" -lm
"$B/test_isp" "$B/regs.log"

# The frame-count test must be able to fail: with the frame condition of patch 0008 taken out of a copy of the
# driver (guard = 200 ms alone, as before), the same test has to report failures.
mkdir "$B/old"
cp "$H"/../src/*.h "$B/old/"
sed 's/^#define ISP48_BANK_GUARD_FRAMES\t\t3$/#define ISP48_BANK_GUARD_FRAMES\t\t0/' "$H/../src/camss-vfe-4-8-isp.c" > "$B/old/camss-vfe-4-8-isp.c"
if cmp -s "$H/../src/camss-vfe-4-8-isp.c" "$B/old/camss-vfe-4-8-isp.c"; then
    echo "FAILED: could not take the frame condition out of the copy"; exit 1
fi
gcc -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
    -Wno-type-limits -I"$H/shim" -I"$B/old" -o "$B/test_isp_old" "$H/test_isp.c" -lm
if "$B/test_isp_old" > "$B/old.log"; then
    echo "FAILED: the test passes without the frame condition, so it does not test it"; exit 1
fi
echo "PASS: without the frame condition the same test fails: $(grep -c '^FAIL E' "$B/old.log") E checks ($(tail -1 "$B/old.log"))"
