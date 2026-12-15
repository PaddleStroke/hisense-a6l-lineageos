/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L camera-iq 0114: AWB damping and fast AE decision logic of the simple IPA. Header only: the host simulation
 * (camera-iq-20261008/ae-sim) compiles the same functions.
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <stdint.h>
#include <stdlib.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

namespace a6l_aeawb {

/* Integer knob: environment variable first, then the Android property, def if neither is set */
inline int knob(const char *env, [[maybe_unused]] const char *prop, int def)
{
	if (const char *e = getenv(env); e && e[0])
		return atoi(e);
#if defined(__ANDROID__)
	char v[PROP_VALUE_MAX] = {};
	if (__system_property_get(prop, v) > 0 && v[0])
		return atoi(v);
#endif
	return def;
}

struct AwbFilter {
	float speed = 0.5f;		/* fraction of the log error corrected per statistics update; >= 1: none */
	float deadband = 0.015f;	/* log error below which the gain is kept */
	float maxStep = 0.3f;		/* largest log change per update */
};

/* One update of a white-balance gain towards a grey-world estimate (log domain) */
inline float awbFilter(float gain, float estimate, const AwbFilter &p)
{
	if (!(estimate > 0.0f) || !std::isfinite(estimate))
		return gain;
	if (!(gain > 0.0f) || p.speed >= 1.0f)
		return estimate;
	const float d = std::log(estimate / gain);
	if (std::abs(d) <= p.deadband)
		return gain;
	return gain * std::exp(std::clamp(p.speed * d, -p.maxStep, p.maxStep));
}

struct AeFast {
	double jumpThreshold = 1.0;	/* EV: larger errors are corrected by one jump */
	double maxJump = 3.5;		/* EV; <= maxStep disables the jump */
	double jumpGain = 0.9;		/* fraction of a large error corrected by the jump (< 1: no overshoot) */
	double convergence = 0.7;	/* fraction of a small error corrected per decision */
	double maxStep = 1.0;		/* EV, small-error decisions */
	double tolerance = 0.111;	/* EV (8 %, the r9 kRelativeTolerance): no change */
	double settleMinRatio = 0.4;	/* a step >= 0.25 EV is visible once the mean moved this fraction of it */
	uint32_t settleMaxFrames = 12;	/* ... or after this many frames (the scene changed meanwhile) */
	uint32_t settleSmallFrames = 8;	/* steps < 0.25 EV: wait this many frames */
	double clipBoost = 3.0;		/* clipped samples count as this many times the white level */
};

/* Exposure change (EV) for an error of errorEv = log2(target / mean) */
inline double aeStep(double errorEv, const AeFast &p)
{
	if (!std::isfinite(errorEv) || std::abs(errorEv) <= p.tolerance)
		return 0.0;
	if (std::abs(errorEv) > p.jumpThreshold && p.maxJump > p.maxStep)
		return std::clamp(p.jumpGain * errorEv, -p.maxJump, p.maxJump);
	return std::clamp(p.convergence * errorEv, -p.maxStep, p.maxStep);
}

struct AeSettle {
	bool pending = false;
	double stepEv = 0.0;	/* applied change of exposure x gain, EV */
	double meanEv = 0.0;	/* log2 of the measured mean the step was decided on */
	uint32_t frame = 0;
};

/* True while the statistics do not show the last step yet */
inline bool aeSettling(const AeSettle &s, uint32_t frame, double meanEv, const AeFast &p)
{
	if (!s.pending)
		return false;
	const uint32_t age = frame - s.frame;
	if (age >= p.settleMaxFrames)
		return false;
	if (std::abs(s.stepEv) < 0.25)
		return age < p.settleSmallFrames;
	return (meanEv - s.meanEv) / s.stepEv < p.settleMinRatio;
}

/* Mean with the clipped share extrapolated (white = luminance of a clipped neutral, same units as mean) */
inline double aeBoostedMean(double mean, double clippedFraction, double white, const AeFast &p)
{
	return mean + clippedFraction * (p.clipBoost - 1.0) * white;
}

} /* namespace a6l_aeawb */
