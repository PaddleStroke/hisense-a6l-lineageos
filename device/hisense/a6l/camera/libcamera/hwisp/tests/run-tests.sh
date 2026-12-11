#!/bin/bash
# Host tests of the A6L libcamera hardware-ISP additions. Run in WSL or any Linux with g++, gcc and python3:
#   bash device/hisense/a6l/camera/libcamera/hwisp/tests/run-tests.sh <libcamera source tree with the patches applied>
# The parts that need the stock tuning (not in the repository) run when it is found under firmware/extracted/ of
# this checkout; A6L_IMX362_HEADER may name Qualcomm's reference parameter header chromatix_imx362_common.h and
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
g++ -std=c++17 -O1 -Wall -Wextra -I"$H/../src" -o "$B/test_abf" "$H/test_abf.cpp"
"$B/test_abf"
g++ -std=c++17 -O1 -Wall -Wextra -I"$H/../src" -o "$B/test_awb_locus" "$H/test_awb_locus.cpp"
"$B/test_awb_locus"
cmp "$H/../src/a6l_abf.h" "$T/src/libcamera/software_isp/a6l_abf.h" || { echo "a6l_abf.h of the tree differs from hwisp/src"; exit 1; }
gcc -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
    -I"$K/tests/shim" -I"$K/src" -o "$B/test_isp" "$K/tests/test_isp.c" -lm
X=$A6L/firmware/extracted
python3 -I -B "$H/test_extract.py" --tmp "$B" --vendor-lib "$X/vendor/lib" \
    --hand-read "$X/camera-iq-20261211/hand-read.txt" --tables "$X/camera-iq-20261211/tables" \
    --imx362-header "${A6L_IMX362_HEADER:-/nonexistent}" --imx362-isp-header "${A6L_IMX362_ISP_HEADER:-/nonexistent}" \
    --kernel-test "$B/test_isp" --lsc-test "$B/test_lsc" --abf-test "$B/test_abf" --awb-test "$B/test_awb_locus"
