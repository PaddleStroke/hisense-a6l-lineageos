/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L round 2 (0127): one focus sample per frame.
 *
 * Core 0126 can run the focus measure of the NV12 statistics on every frame (SwIspStats::kA6lAfEveryFrame) and
 * reports the mean of the linearised luminance of the focus window with it, in the units of the measure. The
 * sample is the mean squared difference divided by the square of that mean, as the measure of the statistics frames
 * is divided by the square of the frame's mean green: the same quantity up to the constant (window mean / frame
 * mean) squared of a scene, so the thresholds of the search, which are ratios, keep their meaning.
 * The statistics buffer is shared with the core, which may already have written the next frame's sample when the
 * IPA reads it: a sample is used only when its frame tag is the frame being processed.
 * Header only, no libcamera type: the host test and the simulation compile it.
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <stdint.h>

namespace a6l_af_fast {

struct Sample {
	bool usable = false;
	bool stale = false;	/* a focus sample, but of another frame */
	double sharp = -1.0;
	double luma = -1.0;
};

inline Sample sample(bool everyFrame, uint16_t tag, uint32_t frame, uint64_t sharpness, uint32_t count, float luma)
{
	Sample s;
	if (!everyFrame || !count)
		return s;
	if (tag != static_cast<uint16_t>(frame)) {
		s.stale = true;
		return s;
	}
	const double mean = std::max(static_cast<double>(luma), 4.0);	/* as normalisedSharpness() */
	s.usable = true;
	s.luma = std::max(0.0, static_cast<double>(luma));
	s.sharp = static_cast<double>(sharpness) / count / (mean * mean);
	return s;
}

/* Frame-to-frame behaviour of the measure at a still lens: relative spread and lag-1 correlation */
struct Noise {
	unsigned int n = 0;
	double prev = 0.0, first = 0.0, sx = 0.0, sxx = 0.0, sxy = 0.0;

	void reset() { *this = Noise(); }
	void add(double v)
	{
		if (n)
			sxy += prev * v;
		else
			first = v;
		sx += v;
		sxx += v * v;
		prev = v;
		n++;
	}
	double mean() const { return n ? sx / n : 0.0; }
	double variance() const { return n ? std::max(0.0, sxx / n - mean() * mean()) : 0.0; }
	double spread() const { return mean() > 0.0 ? std::sqrt(variance()) / mean() : 0.0; }
	double lag1() const
	{
		if (n < 3 || !(variance() > 0.0))
			return 0.0;
		const double m = mean();
		const double cov = (sxy - m * (sx - prev) - m * (sx - first) + (n - 1) * m * m) / (n - 1);
		return cov / variance();
	}
};

} /* namespace a6l_af_fast */
