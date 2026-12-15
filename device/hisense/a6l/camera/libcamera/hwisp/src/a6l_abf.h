/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L 0123: the stock tuning's noise profiles for the VFE adaptive Bayer filter (abf48), brought to the current
 * sensor gain the way the stock camera stack does it, and packed for the kernel's "ISP Noise Profile" control
 * (camss-vfe-4-8-isp.h, A6L_ISP_NP_*). Arithmetic only (no libcamera types): tests/test_abf.cpp runs it on the
 * build host.
 *
 * Checked against the Qualcomm camera stack (mm-camera2 media-controller/modules/isp2):
 *   hw/abf/abf48/abf48.c
 *     1524-1548  region choice: the first region i whose trigger end is above the reference; inside
 *                [start, end) the ratio (ref - start) / (end - start), below start 0; the last region always 0.
 *                The reference is the sensor gain when the tuning's control method is 1, else the lux index.
 *     291-310, 406, 485  values = region i x (1 - ratio) + region i + 1 x ratio (LINEAR_INTERPOLATION with
 *                1 - ratio, common/isp_defs.h:123), for the noise table, edge softness, filter strengths, anchors
 *     691-697    table value = 2^13 / (noise std x edge softness)  (the kernel does the division)
 *     700-719    anchors rounded, weights Round(256 x strength), at most 256; index 0 goes to the Gr/Gb register
 *                field and index 1 to the R/B field
 *
 * The tuning's six regions are kept as stock has them. Stock's lux index is not available in this port: tunings
 * whose control method is the lux index are not used (Tables::valid stays false; none of the A6L cameras).
 */

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <stdint.h>

namespace a6l_abf {

constexpr unsigned int kSets = 6;	/* MAX_LIGHT_TYPES_FOR_SPATIAL_ABF */
constexpr unsigned int kBins = 65;	/* ABFV34_NOISE_STD_LENGTH */

/* kernel control layout */
constexpr unsigned int kNpLoGrGb = 65;
constexpr unsigned int kNpLoRb = 66;
constexpr unsigned int kNpHiGrGb = 67;
constexpr unsigned int kNpHiRb = 68;
constexpr unsigned int kNpAnchorLo = 69;
constexpr unsigned int kNpAnchorHi = 70;
constexpr unsigned int kNpValid = 71;
constexpr unsigned int kNpEntries = 72;
using Control = std::array<uint16_t, kNpEntries>;

struct Set {
	float gainStart = 0.0f;
	float gainEnd = 0.0f;
	float edgeSoftness = 0.0f;
	float strengthLo[2] = { 0.0f, 0.0f };
	float strengthHi[2] = { 0.0f, 0.0f };
	float anchorLo = 0.0f;
	float anchorHi = 0.0f;
	std::array<float, kBins> noiseStd{};
};

struct Tables {
	bool valid = false;
	std::array<Set, kSets> sets;
};

struct Region {
	unsigned int index = 0;
	float ratio = 0.0f;	/* weight of set index + 1 */
};

inline Region region(const Tables &t, float gain)
{
	Region r;

	for (unsigned int i = 0; i < kSets; i++) {
		r.index = i;
		r.ratio = 0.0f;
		if (i == kSets - 1)
			break;
		const float start = t.sets[i].gainStart;
		const float end = t.sets[i].gainEnd;
		if (gain >= start && gain < end && end > start)
			r.ratio = (gain - start) / (end - start);
		if (gain < end)
			break;
	}
	return r;
}

inline uint16_t q(float v, float scale, float max)
{
	if (!(v > 0.0f))
		return 0;
	return static_cast<uint16_t>(std::lround(std::min(v * scale, max)));
}

/*
 * The control for a sensor gain. scalePercent multiplies the noise std (100 = the stock tuning; more filters more),
 * the same meaning as the strength scale of the reference profile.
 */
inline Control control(const Tables &t, float gain, int scalePercent)
{
	Control c{};

	if (!t.valid)
		return c;	/* all 0: no profile */

	const Region r = region(t, gain);
	const Set &a = t.sets[r.index];
	const Set &b = t.sets[std::min(r.index + 1, kSets - 1)];
	const float w = r.ratio;
	auto mix = [w](float x, float y) { return x + w * (y - x); };

	const float softness = mix(a.edgeSoftness, b.edgeSoftness);
	const float scale = std::max(scalePercent, 0) / 100.0f;
	for (unsigned int i = 0; i < kBins; i++) {
		const float std = std::min(mix(a.noiseStd[i], b.noiseStd[i]), 65535.0f);
		c[i] = q(std * scale * softness, 32.0f, 65535.0f);
	}
	c[kNpLoGrGb] = q(mix(a.strengthLo[0], b.strengthLo[0]), 256.0f, 256.0f);
	c[kNpLoRb] = q(mix(a.strengthLo[1], b.strengthLo[1]), 256.0f, 256.0f);
	c[kNpHiGrGb] = q(mix(a.strengthHi[0], b.strengthHi[0]), 256.0f, 256.0f);
	c[kNpHiRb] = q(mix(a.strengthHi[1], b.strengthHi[1]), 256.0f, 256.0f);
	c[kNpAnchorLo] = q(mix(a.anchorLo, b.anchorLo), 1.0f, 1023.0f);
	c[kNpAnchorHi] = q(mix(a.anchorHi, b.anchorHi), 1.0f, 65535.0f);
	c[kNpValid] = 1;
	return c;
}

/*
 * Gain steps for the control: 1/8 stop. The kernel reloads the table bank for every new profile, so the profile
 * is recomputed only when the gain has moved to another step.
 */
inline int gainStep(float gain)
{
	if (!(gain > 1.0f))
		return 0;
	return static_cast<int>(std::lround(8.0f * std::log2(std::min(gain, 4096.0f))));
}

inline float stepGain(int step)
{
	return std::pow(2.0f, step / 8.0f);
}

/* Plausibility of tables read from a file */
inline bool plausible(const Tables &t)
{
	for (unsigned int i = 0; i < kSets; i++) {
		const Set &s = t.sets[i];
		if (!(s.gainStart >= 0.5f && s.gainEnd >= s.gainStart && s.gainEnd <= 4096.0f))
			return false;
		if (i > 0 && !(s.gainStart >= t.sets[i - 1].gainEnd))
			return false;
		if (!(s.edgeSoftness >= 0.0f && s.edgeSoftness <= 16.0f))
			return false;
		for (unsigned int k = 0; k < 2; k++)
			if (!(s.strengthLo[k] >= 0.0f && s.strengthLo[k] <= 1.0f && s.strengthHi[k] >= 0.0f &&
			      s.strengthHi[k] <= 1.0f))
				return false;
		if (!(s.anchorLo >= 0.0f && s.anchorHi >= s.anchorLo && s.anchorHi <= 1023.0f))
			return false;
		for (unsigned int k = 0; k < kBins; k++)
			if (!(s.noiseStd[k] >= 0.0f && s.noiseStd[k] <= 65535.0f))
				return false;
	}
	return true;
}

} /* namespace a6l_abf */
