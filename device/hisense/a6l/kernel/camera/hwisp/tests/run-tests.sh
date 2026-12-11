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
