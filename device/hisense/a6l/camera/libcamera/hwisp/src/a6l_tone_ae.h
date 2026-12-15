/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L round 2 (0127): what the exposure control asks of the tone curve, and what it may do in return.
 *
 * Until now one tone curve served a whole camera session, so the exposure control could protect highlights only by
 * making the whole picture darker (highlightMaxCut, 0.5 EV in the tuning files after 1.25 EV "blacked out the room").
 * With a core that follows DebayerParams::a6lToneGain while streaming (0126, flag kA6lToneLive in the statistics):
 *  - the exposure cut for highlights may grow to toneMaxCut, but never more than highlightMaxCut ahead of the tone
 *    gain of the frame the decision is made on (the statistics carry it), so the mid-tones dip by no more than
 *    today while the curve catches up;
 *  - it may not fall more than toneSlack behind that gain either (less the part of the gain that is a wanted
 *    lift), so when the highlights leave the picture the exposure comes back as the curve comes down and the
 *    mid-tones do not flash bright;
 *  - a backlit scene (the median of the luminance far below its mean: a window or lamp holds the mean up, the
 *    room and the face are the median) is exposed higher than the mean alone asks, by what the median is short,
 *    up to toneBacklightExposure EV: mean metering alone puts a room in front of a window 3 EV and more under;
 *  - the wish is the whole cut (given back to shadows and mid-tones) plus a lift for such scenes, up to
 *    toneBacklightMax EV;
 *  - all of it fades out between two analogue gains: lifting shadows in the dark only shows noise;
 *  - what the highlights ask for and how far the median is short are measured on the top half percent and on the
 *    middle of a histogram and move from one statistics frame to the next. Both are smoothed and then held inside
 *    a band (Held), so that a scene that stands still gives an exposure and a curve that stand still; a change
 *    larger than toneJump goes through at once.
 * The statistics are linearised with the curve each frame went through, so the curve does not change what the
 * exposure control measures. Header only, no libcamera type: the host test and the simulation compile it.
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <stddef.h>

namespace a6l_tone_ae {

struct Tuning {
	double maxCut = 1.3;		/* EV below the mean target the highlights may cost (toneMaxCut) */
	double slack = 0.2;		/* EV the exposure may be above what the curve of the frame compensates (toneSlack) */
	double backlightRatio = 0.5;	/* median / mean below which shadows are lifted (toneBacklightRatio) */
	double backlightMax = 0.7;	/* EV of lift by the curve (toneBacklightMax) */
	double backlightExposure = 2.0;	/* EV of exposure above the mean target (toneBacklightExposure) */
	double maxGain = 1.8;		/* EV, cut given back + backlight lift (toneMaxGain) */
	double gainStart = 4.0;		/* analogue gain from which all of it fades (toneGainStart) */
	double gainEnd = 12.0;		/* ... to nothing (toneGainEnd) */
	double smoothing = 0.35;	/* share of a new wish or measurement taken per statistics frame */
	double hold = 0.12;		/* EV: measured cut and backlight move the decision only beyond this (toneHold) */
	double jump = 0.5;		/* EV: a change of this size is taken at once (toneJump) */
};

/*
 * A measurement in EV, smoothed (a change of at least `jump` at once), then held: the value follows only when the
 * smoothed measurement is more than `band` away, and then keeps that distance. A measurement of zero (nothing to
 * cut, not backlit) takes the value down with the smoothed one, to zero.
 * atLeast: x is a lower bound and not a measurement (a clipped highlight quantile: the real value is unknown, the
 * exposure control finds it by going down step by step): a larger one is taken as it is, or the steps would stop
 * inside the band.
 */
struct Held {
	bool valid = false;
	double smooth = 0.0;
	double value = 0.0;

	double update(double x, const Tuning &t, bool atLeast = false)
	{
		if (atLeast && valid && x > value) {
			value = x;
			smooth = std::max(smooth, x);
			return value;
		}
		if (!valid || std::abs(x - smooth) >= t.jump) {
			const bool first = !valid;
			valid = true;
			smooth = x;
			if (first || std::abs(x - value) > t.hold)
				value = x;
		} else {
			smooth += t.smoothing * (x - smooth);
		}
		if (smooth > value + t.hold)
			value = smooth - t.hold;
		else if (smooth < value - t.hold)
			value = smooth + t.hold;
		if (x <= 0.0) {
			/* what was measured is gone: no band on the way out, and zero is reached */
			value = std::min(value, smooth);
			if (smooth < 0.02)
				value = smooth = 0.0;
		}
		return value;
	}
};

/* The switch (percent, 100 = as tuned, at most 150) times the fade over the analogue gain */
inline double strength(const Tuning &t, double again, int percent)
{
	if (percent <= 0)
		return 0.0;
	double s = std::min(percent, 150) / 100.0;
	if (std::isfinite(again) && again > t.gainStart && t.gainEnd > t.gainStart)
		s *= std::clamp(std::log(t.gainEnd / again) / std::log(t.gainEnd / t.gainStart), 0.0, 1.0);
	return s;
}

/*
 * Quantile q of a luminance histogram with equal bins of binWidth codes, black subtracted, as a share of the
 * range (the arithmetic of the highlight quantile in agc.cpp).
 */
template<typename Hist>
double quantile(const Hist &hist, double q, double black, double binWidth)
{
	double samples = 0.0;
	for (size_t i = 0; i < hist.size(); i++)
		samples += hist[i];
	if (samples <= 0.0 || black >= 255.0)
		return 0.0;
	const double rank = q * samples;
	double cumulative = 0.0;
	for (size_t i = 0; i < hist.size(); i++) {
		const double count = hist[i];
		if (count > 0 && cumulative + count >= rank) {
			const double frac = (rank - cumulative) / count;
			return std::max(0.0, (i + frac) * binWidth - black) / (255.0 - black);
		}
		cumulative += count;
	}
	return 1.0;
}

struct Input {
	double meanRatio = 1.0;		/* mean target / plain mean: the exposure change the mean alone asks for */
	double highlightRatio = 0.0;	/* the change clipped highlights allow (quantile, clip boost); 0 = no limit */
	bool highlightClipped = false;	/* the quantile is at the white level: the ratio is an upper bound */
	double baseCut = 0.5;		/* highlightMaxCut of the tuning, EV */
	double appliedEv = 0.0;		/* tone gain of the curve the frame was made with, EV */
	double median = 0.0;		/* of the luminance, and its mean (same units) */
	double mean = 0.0;
	double again = 1.0;
	int percent = 100;
};

struct Smooth {
	bool valid = false;
	double ev = 0.0;	/* the wish */
	double back = 0.0;	/* its backlight part */

	double update(double wishEv, double backlightEv, const Tuning &t)
	{
		if (!valid) {
			valid = true;
			ev = wishEv;
			back = backlightEv;
		} else {
			ev += t.smoothing * (wishEv - ev);
			back += t.smoothing * (backlightEv - back);
		}
		if (wishEv <= 0.0 && ev < 0.005)
			ev = 0.0;
		return ev;
	}
};

/* What the exposure control keeps from one statistics frame to the next */
struct State {
	Held cut;	/* the cut the highlights ask for */
	Held shortEv;	/* how far the median is under backlightRatio x mean */
	Smooth wish;
};

struct Decision {
	double ratio = 1.0;		/* exposure change to aim for (replaces the highlightMaxCut rule) */
	double cutEv = 0.0;		/* exposure cut below the mean target in that ratio */
	double cutWishEv = 0.0;		/* the cut the highlights ask for in the end */
	double backlightEv = 0.0;	/* lift by the curve for a backlit scene */
	double boostEv = 0.0;		/* exposure above the mean target for a backlit scene (in ratio) */
	double wishEv = 0.0;		/* tone gain to ask for */
	double smoothedEv = 0.0;	/* ... smoothed: this one goes to the core */
};

inline Decision decide(const Tuning &t, const Input &in, State &st)
{
	Decision d;
	const double s = strength(t, in.again, in.percent);
	const double applied = std::max(0.0, in.appliedEv);
	const double cutEnd = in.baseCut + std::min(s, 1.0) * std::max(0.0, t.maxCut - in.baseCut);
	const double cutMax = std::min(cutEnd, in.baseCut + applied);
	if (in.mean > 0.0 && t.backlightRatio > 0.0) {
		/* a median in the lowest bins is not known better than that */
		const double r = std::max(in.median, in.mean / 16.0) / in.mean;
		const double shortEv = st.shortEv.update(std::max(0.0, std::log2(t.backlightRatio / r)), t);
		d.backlightEv = s * std::min(shortEv, t.backlightMax);
		d.boostEv = std::min(s, 1.0) * std::min(shortEv, t.backlightExposure);
	}
	/* the part of the curve's gain that is wanted lift: what was asked so far, but no more than is asked now */
	const double lift = std::min(std::max(0.0, st.wish.back), d.backlightEv);
	const double cutMin = std::min(cutMax, std::max(0.0, applied - lift - t.slack));
	const double meanRatio = d.boostEv > 0.0 ? in.meanRatio * std::exp2(d.boostEv) : in.meanRatio;
	const double natural = st.cut.update(in.highlightRatio > 0.0 && in.highlightRatio < meanRatio
						     ? std::log2(meanRatio / in.highlightRatio) : 0.0, t, in.highlightClipped);
	d.cutEv = std::clamp(natural, cutMin, cutMax);
	d.ratio = d.cutEv > 0.0 ? meanRatio * std::exp2(-d.cutEv) : meanRatio;
	d.cutWishEv = std::min(natural, cutEnd);
	d.wishEv = s > 0.0 ? std::min(std::min(s, 1.0) * d.cutWishEv + d.backlightEv, t.maxGain) : 0.0;
	d.smoothedEv = st.wish.update(d.wishEv, d.backlightEv, t);
	return d;
}

} /* namespace a6l_tone_ae */
