/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L 0122: lens shading correction through the VFE mesh rolloff block (kernel camss 0006, control
 * "ISP Lens Shading Mesh"). The arithmetic only, without libcamera types, so that hwisp/tests can run it on the host.
 *
 * The meshes are the stock tuning's (17 x 13 gains per colour channel over the full sensor area, channel order R,
 * Gr, Gb, B), read at run time from <tuning>_stock.yaml, which tools/extract_stock_tuning.py generates from the
 * stock libraries. They are not part of the libcamera build or of the repository.
 *
 * What the stock camera does with them (Qualcomm mm-camera2, isp2/hw/rolloff/mesh_rolloff44/mesh_rolloff44.c):
 *  - Its per-frame colour-shading adapter ("tintless") starts from the TL84 mesh alone (3186-3200); the A, D65 and
 *    Horizon meshes of these three cameras are all 1.0 and unused. So there is one mesh per light level here and
 *    nothing to interpolate by illuminant. The adapter itself is not reproduced.
 *  - Low light: weight of the normal mesh from isp_sub_module_util_get_aec_ratio_lowlight()
 *    (isp_sub_module_util.c:975-1013): 1 below the start point, 0 above the end point, linear in between; the
 *    result is normal x weight + low-light x (1 - weight) (mesh_rolloff44.c:1875-1913, 3664-3680).
 *    Stock measures that on its lux index; this port has none and uses the sensor gain instead.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <stdint.h>

namespace a6l_lsc {

constexpr unsigned int kWidth = 17;
constexpr unsigned int kHeight = 13;
constexpr unsigned int kPoints = kWidth * kHeight;	/* 221 */
constexpr unsigned int kEntries = 4 * kPoints;		/* R, Gr, Gb, B */
constexpr uint16_t kUnity = 4096;			/* the kernel control is Q12 */
constexpr uint16_t kMax = 32767;
constexpr int kLevels = 8;				/* steps of the normal / low-light weight */

using Mesh = std::array<float, kEntries>;
using Control = std::array<uint16_t, kEntries>;

struct Tables {
	bool valid = false;		/* normal mesh present */
	bool hasLowLight = false;
	Mesh normal{};
	Mesh lowLight{};
};

/* Weight of the normal-light mesh for a sensor gain, in steps of 1 / kLevels (kLevels = normal light) */
inline int normalLevel(float gain, float start, float end)
{
	if (!(start > 0.0f) || !(end > start) || gain <= start)
		return kLevels;
	if (gain >= end)
		return 0;
	return std::clamp(static_cast<int>(std::lround((1.0f - (gain - start) / (end - start)) * kLevels)), 0, kLevels);
}

/*
 * The mesh for the kernel control. level: weight of the normal mesh (0 .. kLevels); strength: 0 .. 100 percent of
 * the correction (the gain above 1.0 is scaled, 0 gives all 1.0 = block off at the next stream start).
 */
inline void controlMesh(const Tables &t, int level, int strength, Control &out)
{
	const float wn = t.hasLowLight ? std::clamp(level, 0, kLevels) / static_cast<float>(kLevels) : 1.0f;
	const float s = std::clamp(strength, 0, 100) / 100.0f;

	for (unsigned int i = 0; i < kEntries; i++) {
		float g = 1.0f;
		if (t.valid) {
			g = t.normal[i] * wn + (t.hasLowLight ? t.lowLight[i] * (1.0f - wn) : 0.0f);
			g = 1.0f + (std::max(g, 1.0f) - 1.0f) * s;
		}
		out[i] = static_cast<uint16_t>(std::clamp<long>(std::lround(g * kUnity), kUnity, kMax));
	}
}

/*
 * How much brighter the correction makes the mean of an evenly lit frame: before, a point of the frame has the
 * brightness 1 / n (n = the full correction gain there, the normal mesh); after, a / n (a = the applied gain).
 * Green channels. The exposure control divides its statistics by this to keep exposing the centre as before.
 */
inline float frameGain(const Tables &t, const Control &applied)
{
	if (!t.valid)
		return 1.0f;
	double before = 0.0, after = 0.0;
	for (unsigned int c = 1; c <= 2; c++) {
		for (unsigned int i = 0; i < kPoints; i++) {
			const double n = std::max(t.normal[c * kPoints + i], 1.0f);
			before += 1.0 / n;
			after += (applied[c * kPoints + i] / static_cast<double>(kUnity)) / n;
		}
	}
	return before > 0.0 ? static_cast<float>(after / before) : 1.0f;
}

inline bool isUnity(const Control &m)
{
	return std::all_of(m.begin(), m.end(), [](uint16_t v) { return v == kUnity; });
}

} /* namespace a6l_lsc */
