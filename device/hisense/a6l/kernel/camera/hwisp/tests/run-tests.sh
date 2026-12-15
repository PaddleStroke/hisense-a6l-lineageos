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

# Patch 0009, the same proof for the live LUT reload (section G of the test).
variant() {	# name, sed expression, pattern of the checks that must fail
    mkdir "$B/$1"
    cp "$H"/../src/*.h "$B/$1/"
    sed "$2" "$H/../src/camss-vfe-4-8-isp.c" > "$B/$1/camss-vfe-4-8-isp.c"
    if cmp -s "$H/../src/camss-vfe-4-8-isp.c" "$B/$1/camss-vfe-4-8-isp.c"; then
        echo "FAILED: variant $1: the line to change was not found"; exit 1
    fi
    gcc -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
        -Wno-type-limits -Wno-unused-but-set-variable -I"$H/shim" -I"$B/$1" -o "$B/test_isp_$1" "$H/test_isp.c" -lm
    if "$B/test_isp_$1" > "$B/$1.log"; then
        echo "FAILED: the test passes with variant $1, so it does not test it"; exit 1
    fi
    n=$(grep -c "^FAIL $3" "$B/$1.log" || true)
    [ "$n" -gt 0 ] && [ "$n" = "$(grep -c '^FAIL ' "$B/$1.log")" ] ||
        { echo "FAILED: variant $1 fails other checks than expected"; cat "$B/$1.log"; exit 1; }
    echo "PASS: $4: $n checks fail ($(grep '^FAIL ' "$B/$1.log" | sed 's/^FAIL \(G[0-9]*\).*/\1/' | sort -u | tr '\n' ' '))"
}
# K3: without the bank guard a LUT written right after a bank switch is loaded into the bank the hardware reads
variant noguard 's/^\tif (!isp48_bank_guard_ok(vfe, isp->gamma_bank_jiffies, isp->gamma_bank_seq)) {$/\tif (0) {/' 'G[2349] ' \
    "without the bank guard for the LUT"
# a load that does not look at the stream between its sections writes into a stopped or restarted stream
variant nostream 's/^\t\tgamma = isp->live \&\& vfe->power_count > 0 \&\& isp->stream_gen == stream;$/\t\tgamma = true;/' 'G[567] ' \
    "without the stream check between the sections of a load"
# the snapshot: loading from the control's table lets a write between two channels mix two tables
variant nosnap 's/isp48_gamma_load_channel(vfe, bank, c, isp->lut_load);/isp48_gamma_load_channel(vfe, bank, c, isp->lut);/' 'G7 ' \
    "without the snapshot of the table"
