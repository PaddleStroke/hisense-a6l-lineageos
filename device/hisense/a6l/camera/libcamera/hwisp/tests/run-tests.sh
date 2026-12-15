#!/bin/bash
# Host tests of the A6L libcamera hardware-ISP additions. Run in WSL or any Linux with g++, gcc and python3:
#   bash device/hisense/a6l/camera/libcamera/hwisp/tests/run-tests.sh <libcamera source tree with the patches applied>
# The parts that need the stock tuning (not in the repository) run when it is found under firmware/extracted/ of
# this checkout, or under the folder A6L_EXTRACTED names (a git worktree has no firmware/extracted of its own);
# A6L_IMX362_HEADER may name Qualcomm's reference parameter header chromatix_imx362_common.h and
# A6L_IMX362_ISP_HEADER its chromatix_imx362_preview.h (labelled fields, compared with that sensor's stock library).
set -eu
H=$(cd "$(dirname "$0")" && pwd)
T=${1:?libcamera source tree}
A6L=$(cd "$H/../../../../../../.." && pwd)
K=$H/../../../../kernel/camera/hwisp
B=$(mktemp -d)
trap 'rm -rf "$B"' EXIT
g++ -std=c++17 -O1 -Wall -Wextra -I"$T/src/android" -o "$B/test_dataspace" "$H/test_dataspace.cpp"
"$B/test_dataspace"
g++ -std=c++17 -O1 -Wall -Wextra -I"$T/src/libcamera/software_isp" -o "$B/test_lsc" "$H/test_lsc.cpp"
"$B/test_lsc"
# 0125: the constants user space uses for the kernel's state control are the kernel's
kdef() { sed -n "s/^#define $1[[:space:]]\+\(0x[0-9a-f]\+\).*/\1/p" "$K/src/camss-vfe-4-8-isp.h"; }
udef() { sed -n "s/^constexpr uint32_t $1 = \(0x[0-9a-f]\+\);.*/\1/p" "$2"; }
for pair in A6L_ISP_STATE_STREAMING:kStateStreaming A6L_ISP_STATE_LSC_ALLOWED:kStateLscAllowed \
            A6L_ISP_STATE_LSC_ON:kStateLscOn A6L_ISP_STATE_LSC_LIVE:kStateLscLive; do
    k=$(kdef "${pair%%:*}"); u=$(udef "${pair##*:}" "$T/src/libcamera/software_isp/a6l_lsc.h")
    [ -n "$k" ] && [ $((k)) = $((u)) ] || { echo "FAILED: ${pair%%:*} ($k) and ${pair##*:} ($u) differ"; exit 1; }
done
k=$(kdef A6L_ISP_CAP_STATE); u=$(udef kCapState "$T/src/libcamera/software_isp/debayer_hwisp.cpp")
[ -n "$k" ] && [ $((k)) = $((u)) ] || { echo "FAILED: A6L_ISP_CAP_STATE ($k) and kCapState ($u) differ"; exit 1; }
grep -q '^#define A6L_CID_ISP_STATE[[:space:]]\+(A6L_CID_ISP_BASE + 9)' "$K/src/camss-vfe-4-8-isp.h" &&
    grep -q '^constexpr uint32_t kCidIspState = kCidIspBase + 9;' "$T/src/libcamera/software_isp/debayer_hwisp.cpp" ||
    { echo "FAILED: the ISP State control id differs between kernel and libcamera"; exit 1; }
echo "PASS: state control constants equal in kernel and libcamera"
# 0125: the exposure statistics with lens shading on, through the tree's real swstats_cpu.cpp (see the test's header)
stats_build() {
    out=$1; shift
    g++ -std=c++20 -O2 -Wall -Wextra "$@" -DLIBCAMERA_BASE_PRIVATE -I"$H/shim" -I"$T/include" \
        -I"$T/src/libcamera/software_isp" -o "$out" "$H/test_stats_lsc.cpp" "$T/src/libcamera/software_isp/swstats_cpu.cpp"
}
stats_build "$B/test_stats_lsc"
"$B/test_stats_lsc"
# ... and the same test must fail when the gain is handed over as patch 0122 did (every sample divided)
stats_build "$B/test_stats_lsc_0122" -DA6L_TEST_0122
if "$B/test_stats_lsc_0122" > "$B/stats_0122.txt"; then
    echo "FAILED: the statistics test passes with the 0122 way of compensating"; exit 1
fi
grep -q 'FAIL main sky: clip detection' "$B/stats_0122.txt" && grep -q 'FAIL wide lamps: highlight limit taken' "$B/stats_0122.txt" ||
    { echo "FAILED: the 0122 way fails for another reason than expected"; cat "$B/stats_0122.txt"; exit 1; }
echo "PASS: the 0122 way of compensating fails the same test ($(tail -1 "$B/stats_0122.txt"))"
for f in a6l_lsc.h a6l_lsc_stats.h debayer_hwisp.cpp debayer_hwisp.h swstats_cpu.cpp; do
    cmp "$H/../src/$f" "$T/src/libcamera/software_isp/$f" || { echo "$f of the tree differs from hwisp/src"; exit 1; }
done
cmp "$H/../src/swstats_cpu.h" "$T/include/libcamera/internal/software_isp/swstats_cpu.h" ||
    { echo "swstats_cpu.h of the tree differs from hwisp/src"; exit 1; }
g++ -std=c++17 -O1 -Wall -Wextra -I"$H/../src" -o "$B/test_abf" "$H/test_abf.cpp"
"$B/test_abf"
g++ -std=c++17 -O1 -Wall -Wextra -I"$H/../src" -o "$B/test_awb_locus" "$H/test_awb_locus.cpp"
"$B/test_awb_locus"
cmp "$H/../src/a6l_abf.h" "$T/src/libcamera/software_isp/a6l_abf.h" || { echo "a6l_abf.h of the tree differs from hwisp/src"; exit 1; }
# round 2 (kernel 0009, libcamera 0126 and 0127): tone curve that follows the scene, focus sample on every frame,
# preview sharpening, look switch; each new test also against weakened code
bash "$H/run-round2.sh" "$T" "$B"
gcc -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
    -I"$K/tests/shim" -I"$K/src" -o "$B/test_isp" "$K/tests/test_isp.c" -lm
X=${A6L_EXTRACTED:-$A6L/firmware/extracted}
python3 -I -B "$H/test_extract.py" --tmp "$B" --vendor-lib "$X/vendor/lib" \
    --hand-read "$X/camera-iq-20261211/hand-read.txt" --tables "$X/camera-iq-20261211/tables" \
    --imx362-header "${A6L_IMX362_HEADER:-/nonexistent}" --imx362-isp-header "${A6L_IMX362_ISP_HEADER:-/nonexistent}" \
    --kernel-test "$B/test_isp" --lsc-test "$B/test_lsc" --abf-test "$B/test_abf" --awb-test "$B/test_awb_locus"
