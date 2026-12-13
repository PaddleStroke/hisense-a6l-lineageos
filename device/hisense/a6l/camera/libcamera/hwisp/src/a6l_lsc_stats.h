/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L 0125: the luminance histogram of the hw-ISP statistics while lens shading correction is on. Arithmetic only
 * (no libcamera types): SwStatsCpu::processNv12Frame() calls it, tests/test_stats_lsc.cpp checks it through that
 * function.
 *
 * Why. The correction brightens an evenly lit frame by its frame-mean gain G (a6l_lsc.h frameGain(): about 1.6 on
 * the main and front cameras, 1.9 on the wide one). The exposure targets of the tuning files were set without the
 * correction, so the mean the exposure control sees has to be divided by G to keep exposing the centre as before.
 * Patch 0122 did that by dividing every sample, and so also moved the top of the histogram: a clipped pixel then read
 * 1 / G of white, and the two things the exposure control does with the top of the histogram could never happen
 * (IPA src/ipa/simple/algorithms/agc.cpp: the highlight limit, quantile highlightQuantile against highlightTarget x
 * white, patch 0031; the clip detection, bins at or above 0.92 x white, patch 0114).
 *
 * What the exposure control reads from the 64 bins, and what it gets here:
 *  - the mean, sum(count x bin centre above black) / samples: the mean of the real luminances divided by G, as with
 *    0122. A linear function of the exposure, so the control loop behaves as before.
 *  - the quantile and the clipped share, from the top of the histogram: those samples stay where they really are.
 *    Kept are the bins from 0.88 x white up (below both limits, 0.9 and 0.92, with room for one bin and for white
 *    balance gains that moved since the frame) and the brightest 2 x (1 - highlightQuantile) of the samples, so
 *    the quantile is the real one (to a bin) at any brightness, not only near white.
 *  - all other samples are moved towards black by one common factor, chosen so that the mean comes out as above.
 *    Their order is kept; samples at or below black stay (the black level estimate reads the bins below black).
 *  - the number of samples is unchanged (white balance and focus divide by it).
 * A frame whose bright part alone holds more than 1 / G of all the light (a large clipped sky) cannot have both: then
 * as many of the brightest samples stay as the mean allows, never fewer than the quantile needs, and the rest go to
 * black. The limit and the clip detection still trigger; the clipped share reads lower than it is.
 * A sample above black is never moved below the bin that holds black, where it still reads half a bin above black;
 * the factor and the number of samples kept allow for that, so the mean is met and not exceeded.
 *
 * Units: luminance as SwStatsCpu computes it, 77 R + 150 G + 29 B of 8-bit RAW codes, so 256 per code and 1024 per
 * histogram bin; the fine histogram has 64 slots per bin.
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <stdint.h>

namespace a6l_lsc_stats {

constexpr unsigned int kBins = 64;		/* SwIspStats::kYHistogramSize */
constexpr unsigned int kFinePerBin = 64;
constexpr unsigned int kFineBins = kBins * kFinePerBin;
constexpr unsigned int kFineShift = 4;		/* fine slot = luminance >> 4 */
constexpr double kFineWidth = 16.0;
constexpr double kBinWidth = 1024.0;
constexpr double kKeepFrom = 0.88;		/* of white, above black */
constexpr double kQuantileDefault = 0.995;	/* the tuning files' highlightQuantile */
constexpr float kGainMax = 8.0f;

struct Result {
	uint64_t samples = 0;
	uint64_t kept = 0;	/* samples left at their real luminance */
	uint64_t bright = 0;	/* samples in the bins from 0.88 x white up */
	double scale = 1.0;	/* factor on the luminance above black of the other samples */
};

/* What the exposure control reads for a sample in histogram bin i (agc.cpp: max(0, (i + 0.5) x width - black)) */
inline double binValue(unsigned int bin, double blackY)
{
	return std::max(0.0, (bin + 0.5) * kBinWidth - blackY);
}

/*
 * fine: sample counts per fine luminance slot, real (not divided) luminances. blackY: luminance of black. whiteY:
 * luminance above black of a clipped neutral pixel (0 = unknown: only the quantile part is kept). gain: G > 1.
 * quantile: the tuning's highlightQuantile (outside 0..1: the default). out: the 64 bins, added to.
 */
inline Result remap(const uint32_t *fine, double blackY, double whiteY, double gain, double quantile, uint32_t *out)
{
	Result res;
	double all = 0.0;
	uint64_t aboveBlack = 0;

	for (unsigned int f = 0; f < kFineBins; f++) {
		if (!fine[f])
			continue;
		res.samples += fine[f];
		if ((f + 0.5) * kFineWidth > blackY) {
			all += fine[f] * ((f + 0.5) * kFineWidth - blackY);
			aboveBlack += fine[f];
		}
	}
	if (!res.samples)
		return res;
	if (!(quantile > 0.0 && quantile < 1.0))
		quantile = kQuantileDefault;
	gain = std::max(gain, 1.0);

	const uint64_t n = res.samples;
	const unsigned int blackBin = static_cast<unsigned int>(std::clamp(blackY / kBinWidth, 0.0, kBins - 1.0));
	/* the quantile's own samples: kept whatever the mean says */
	const uint64_t must = std::min<uint64_t>(n, static_cast<uint64_t>(std::ceil((1.0 - quantile) * n)) + 1);
	/* wanted: twice that share, and all of the histogram bins from 0.88 x white up */
	const uint64_t tail = std::min<uint64_t>(n, static_cast<uint64_t>(std::ceil(2.0 * (1.0 - quantile) * n)) + 1);
	int keepSlot = kFineBins;
	if (whiteY > 0.0) {
		const double keepY = blackY + kKeepFrom * whiteY;
		keepSlot = static_cast<int>(std::clamp(keepY / kBinWidth, 0.0, kBins - 1.0)) * kFinePerBin;
		for (unsigned int f = keepSlot; f < kFineBins; f++)
			res.bright += fine[f];
	}
	const int floorSlot = std::min(blackBin + 1, kBins - 1) * kFinePerBin;	/* never the bins at or below black */

	/*
	 * From the top down: "must" samples always, further wanted ones while what the exposure control will read for
	 * the whole frame stays within the mean wanted: a kept sample reads its bin, any other sample above black at
	 * least "low" (the bin of black). Slots above cutSlot are kept whole, cutSlot keeps "part" samples, slots below
	 * none.
	 */
	const double budget = all / gain;
	const double low = binValue(blackBin, blackY);
	const double spare = budget - aboveBlack * low;
	double keptSum = 0.0, keptOver = 0.0;
	int cutSlot = kFineBins;
	uint64_t part = 0;
	for (int f = kFineBins - 1; f >= floorSlot; f--) {
		if (f < keepSlot && res.kept >= tail)
			break;
		const uint64_t c = fine[f];
		if (!c)
			continue;
		const double v = binValue(f / kFinePerBin, blackY);
		const uint64_t wanted = f >= keepSlot ? c : std::min<uint64_t>(c, tail - res.kept);
		const uint64_t forced = res.kept < must ? std::min<uint64_t>(wanted, must - res.kept) : 0;
		uint64_t more = wanted - forced;
		keptOver += forced * (v - low);
		if (more && v > low) {
			const double room = (spare - keptOver) / (v - low);
			more = room >= static_cast<double>(more) ? more : room > 0.0 ? static_cast<uint64_t>(room) : 0;
		}
		keptOver += more * (v - low);
		keptSum += (forced + more) * v;
		res.kept += forced + more;
		cutSlot = f;
		part = forced + more;
		if (part < c)
			break;
	}

	/*
	 * The factor for the others: what the exposure control reads for them, sum(max(factor x luminance above
	 * black, low)), is to be the rest of the mean. It grows with the factor: halving steps.
	 */
	const auto restRead = [&](double scale) {
		double sum = 0.0;
		for (int f = 0; f <= cutSlot && f < static_cast<int>(kFineBins); f++) {
			const uint64_t rest = fine[f] - (f == cutSlot ? part : 0);
			const double d = (f + 0.5) * kFineWidth - blackY;
			if (rest && d > 0.0)
				sum += rest * std::max(d * scale, low);
		}
		return sum;
	};
	const double want = budget - keptSum;
	double lo = 0.0, hi = 1.0 / gain;
	if (restRead(hi) <= want) {
		lo = hi;	/* nothing kept, or a gain next to 1: the plain division, never brighter */
	} else if (restRead(0.0) < want) {
		for (int it = 0; it < 24; it++) {
			const double mid = (lo + hi) / 2;
			(restRead(mid) < want ? lo : hi) = mid;
		}
	}
	res.scale = lo;

	/*
	 * The moved samples are shared between the two bins around their new luminance, so that the mean the exposure
	 * control computes from bin centres is the wanted one and not a rounded one; never below the bin of black.
	 */
	double moved[kBins] = {};
	for (unsigned int f = 0; f < kFineBins; f++) {
		const uint64_t c = fine[f];
		if (!c)
			continue;
		const uint64_t kept = static_cast<int>(f) > cutSlot ? c : static_cast<int>(f) == cutSlot ? part : 0;
		const uint64_t rest = c - kept;
		const double y = (f + 0.5) * kFineWidth;

		out[f / kFinePerBin] += static_cast<uint32_t>(kept);
		if (!rest)
			continue;
		if (y <= blackY) {
			out[f / kFinePerBin] += static_cast<uint32_t>(rest);
			continue;
		}
		const double pos = (blackY + (y - blackY) * res.scale) / kBinWidth - 0.5;
		const int i = static_cast<int>(std::floor(pos));
		if (i < static_cast<int>(blackBin)) {
			moved[blackBin] += rest;
		} else if (i >= static_cast<int>(kBins) - 1) {
			moved[kBins - 1] += rest;
		} else {
			const double frac = pos - i;
			moved[i] += rest * (1.0 - frac);
			moved[i + 1] += rest * frac;
		}
	}
	double cum = 0.0;
	uint64_t prev = 0;
	for (unsigned int i = 0; i < kBins; i++) {
		cum += moved[i];
		const uint64_t r = static_cast<uint64_t>(std::llround(cum));
		out[i] += static_cast<uint32_t>(r - prev);
		prev = r;
	}
	return res;
}

} /* namespace a6l_lsc_stats */
