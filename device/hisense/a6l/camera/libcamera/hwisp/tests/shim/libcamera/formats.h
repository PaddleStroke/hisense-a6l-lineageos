/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Host-test stand-in for libcamera's generated <libcamera/formats.h> (made by the meson build from formats.yaml):
 * tests/test_stats_lsc.cpp compiles the tree's real swstats_cpu.cpp without a build directory, and that file only
 * names formats::NV12.
 */
#pragma once

#include <libcamera/pixel_format.h>

namespace libcamera {
namespace formats {
constexpr PixelFormat NV12(0x3231564e /* 'N' 'V' '1' '2' */, 0);
} /* namespace formats */
} /* namespace libcamera */
