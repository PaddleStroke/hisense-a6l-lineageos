/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L camera-iq 0115: every camera session programs its OWN VFE tone state before its stream starts.
 *
 * The msm_vfe0_pix controls (black, WB, CCM, gamma mode, RGB LUT) are shared by the three cameras. The kernel
 * (camss-vfe-4-8-isp.c) programs black/WB/CCM at once while streaming, but the RGB LUT only at STREAMON
 * (vfe48_isp_configure; a6l_isp_live_lut=0): a LUT written while streaming is stored for the NEXT stream start. Up to
 * r12 nothing wrote the LUT before STREAMON, so every session rendered with the LUT written last during the previous
 * session, whichever camera that was (main -> wide: the wide kept main's toe and gamma for its whole session). 0105
 * only made the statistics invert that foreign LUT, and adopted it as the camera's own "session LUT".
 * Now configure() (called before STREAMON) writes this camera's own last state, or, before the camera has streamed in
 * this process, the LUT its tuning file gives; the read-back only checks that write and is never taken as the
 * camera's own. Header only: the host test (camera-iq-20261008/lut-session) compiles it against a fake kernel.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <stdint.h>

namespace libcamera {

namespace a6l_tone {

constexpr unsigned int kToneLutSize = 512;
using ToneLut16 = std::array<uint16_t, kToneLutSize>;
using ToneLutNorm = std::array<float, kToneLutSize>;

/*
 * The 0105 + 0112 tone LUT, moved unchanged from DebayerHwIsp::applyParams(): debayer_cpu.cpp updateGammaTable()
 * (S-curve with exponent contrastExp, then ^gammaExp) after the post-WB toe: 0112 soft toe (x^2 / 4t below 2t, x - t
 * above, and the slope limit near black v = (C^-4 + (4 u)^-4)^(-1/4)) or 0105's hard max(0, x - t).
 * norm = output 0..1 for linear input i/512, lut = the 14-bit control values.
 *
 * Round 2 (0126): toneGain G >= 1 lifts shadows and mid-tones and compresses highlights before the S-curve:
 * u' = G u / (1 + (G - 1) u), slope G at black, 1 / G at white, white stays white. It gives back to the mid-tones
 * what the exposure control took from the exposure to keep highlights. The slope limit near black then allows G
 * times the slope it allowed before (the lift is the wanted one). G = 1 (the default) changes nothing: the code
 * path of 0115 is taken unchanged.
 */
inline void toneLut(double gammaExp, double contrastExp, double toe, bool softToeKnob, ToneLutNorm &norm,
		    ToneLut16 &lut, double toneGain = 1.0)
{
	const bool lift = toneGain > 1.0;
	constexpr double kToeSlope = 4.0;
	const bool softToe = softToeKnob && toe > 0.0;
	for (unsigned int i = 0; i < kToneLutSize; i++) {
		double x = i / 512.0;
		if (softToe)
			x = (x < 2.0 * toe ? x * x / (4.0 * toe) : x - toe) / (1.0 - toe);
		else
			x = toe > 0.0 ? std::max(0.0, (x - toe) / (1.0 - toe)) : x;	/* A6L 0105 post-WB black point */
		double u = x;
		if (lift) {
			x = toneGain * x / (1.0 + (toneGain - 1.0) * x);
			u *= toneGain;
		}
		const double e = contrastExp;
		x = x < 0.5 ? 0.5 * std::pow(x / 0.5, e) : 1.0 - 0.5 * std::pow((1.0 - x) / 0.5, e);
		double v = std::pow(x, gammaExp);
		if (softToe)
			v = u > 0.0 && v > 0.0 ? std::pow(std::pow(v, -4.0) + std::pow(kToeSlope * u, -4.0), -0.25) : 0.0;
		norm[i] = static_cast<float>(v);
		lut[i] = static_cast<uint16_t>(std::clamp<long>(std::lround(16383.0 * v), 0, 16383));
	}
}

/* The Adjust tone of a tuning file, with the IPA's defaults and clamps (ipa/simple/algorithms/adjust.cpp) */
struct TuningTone {
	bool valid = false;
	float gamma = 2.2f;
	float contrast = 1.0f;
	float blackPoint = 0.0f;
};

/*
 * The LUT applyParams() builds from the IPA parameters of this tuning (DRC off): params.gamma = 1 / gamma,
 * contrastExp = tan(contrast pi/4) (both stored as float, as in DebayerParams), and the 0105 toe k / (1 - b) with
 * k = blackPoint (1 - b), i.e. blackPoint (clamped as in applyParams), or the toe override (1/10000).
 */
inline void tuningLut(const TuningTone &t, int toeOverride, bool softToe, ToneLutNorm &norm, ToneLut16 &lut,
		      double toneGain = 1.0)
{
	constexpr double kPi4 = 0.78539816339744830962;
	constexpr double kPi2 = 1.57079632679489661923;
	const float gammaExp = static_cast<float>(1.0 / t.gamma);
	const float contrastExp = static_cast<float>(std::tan(std::clamp(t.contrast * kPi4, 0.0, kPi2 - 0.00001)));
	float toe = std::clamp(t.blackPoint, 0.0f, 0.2f);
	if (toeOverride >= 0)
		toe = toeOverride / 10000.0f;
	toneLut(gammaExp, contrastExp, toe, softToe, norm, lut, toneGain);
}

/*
 * This camera's own VFE state. Filled only from this camera's own parameters (applyParams) or its tuning file
 * (bootstrap), never from a kernel read-back: after another camera streamed, the kernel holds THAT camera's values.
 */
struct OwnState {
	bool lut = false;	/* lut16 / norm are valid */
	bool boot = false;	/* lut16 / norm come from the tuning file (no parameters from this camera yet) */
	bool hw = false;	/* black14 / wb / ccm hold this camera's last written values */
	int black14 = 0;
	std::array<int, 3> wb{};
	std::array<int, 9> ccm{};
	ToneLut16 lut16{};
	ToneLutNorm norm{};
};

enum class StartWrite {
	NotWritten,	/* no own LUT, no LUT control, or no way to keep black/WB/CCM: the r12 behaviour */
	Written,	/* the kernel now stores this camera's LUT (gamma mode custom): STREAMON programs it */
	WriteFailed,	/* S_EXT_CTRLS failed */
	Mismatch,	/* written, but the read-back differs (another writer?): the caller models the read-back */
};

inline const char *startWriteName(StartWrite w)
{
	switch (w) {
	case StartWrite::Written:
		return "written";
	case StartWrite::WriteFailed:
		return "write FAILED";
	case StartWrite::Mismatch:
		return "read-back MISMATCH";
	default:
		return "not written";
	}
}

/*
 * Call before STREAMON with the write cache invalidated (Controls::apply() then writes every control): program this
 * camera's own LUT and gamma mode, with its own last black/WB/CCM (before its first parameters, the values the kernel
 * already holds are written back unchanged, so only the LUT and gamma mode change). Controls = A6lVfeIspControls
 * (valid, hasLut, apply, readLut, readState).
 */
template<typename Controls>
StartWrite programOwnState(Controls &c, const OwnState &own)
{
	if (!c.valid() || !c.hasLut() || !own.lut)
		return StartWrite::NotWritten;
	int black14 = own.black14;
	std::array<int, 3> wb = own.wb;
	std::array<int, 9> ccm = own.ccm;
	if (!own.hw && !c.readState(black14, wb, ccm))
		return StartWrite::NotWritten;
	if (!c.apply(black14, wb, ccm, &own.lut16))
		return StartWrite::WriteFailed;
	ToneLut16 k;
	int mode = -1;
	if (!c.readLut(k, mode) || mode != 2 || k != own.lut16)
		return StartWrite::Mismatch;
	return StartWrite::Written;
}

} /* namespace a6l_tone */

} /* namespace libcamera */
