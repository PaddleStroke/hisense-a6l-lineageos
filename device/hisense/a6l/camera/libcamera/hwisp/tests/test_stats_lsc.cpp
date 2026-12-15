/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Host test of the exposure statistics with lens shading correction on (patch 0125).
 *
 * It drives the tree's real statistics code: run-tests.sh compiles this file together with the tree's
 * src/libcamera/software_isp/swstats_cpu.cpp against the tree's headers, and the NV12 frames below go through
 * SwStatsCpu::processFrame(). Only what that file needs from the rest of libcamera is stubbed at the end (logging,
 * shared memory, the buffer mapping), and tests/shim/ supplies the one generated header.
 *
 * The exposure control is not linked: it lives in the IPA module, which is signed and is not changed by 0125. Its
 * arithmetic on the histogram is copied in agc() below from src/ipa/simple/algorithms/agc.cpp of the signed module's
 * source (A6L patches 0031 and 0114) and a6l_aeawb.h; each block names the code it mirrors. The tuning values are
 * those of the three hw-ISP tuning files.
 *
 * Checked for the three cameras' frame-mean gains (1.59 main, 1.65 front, 1.94 wide, from the review of 0122; the
 * real meshes give these to two decimals):
 *  - the mean the exposure control computes is the real mean divided by the gain (0122's purpose, kept);
 *  - with clipped or nearly clipped areas, at the exposure where that mean is on target, the control's clip
 *    detection (share of samples at or above 0.92 x white >= 1 - highlightQuantile) and its highlight limit
 *    (quantile above highlightTarget x white) are true and the exposure is cut;
 *  - without such areas nothing is cut; the totals the other algorithms use are right.
 *
 * Built with -DA6L_TEST_0122 the gain is handed over the way patch 0122 did (folded into the inverse white balance
 * gains, as debayer_hwisp.cpp of 0122 did before calling setYuvInverse()): the mean checks still pass and the
 * highlight checks fail. run-tests.sh requires that failure, so the test is shown to detect the defect.
 *
 * Round 2 (patch 0126), at the end of main(): the layout of the two structures shared with the IPA module, the
 * tone flag and gain in the statistics, and the focus measure on the frames between two statistics frames (same
 * value as on a statistics frame for the same picture, lower for a blurred one, tagged with its frame number).
 * run-tests.sh also builds this file against a copy of swstats_cpu.cpp without the call that measures those
 * frames: the checks named "focus on frame" must then fail.
 */
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include <libcamera/formats.h>
#include <libcamera/geometry.h>
#include <libcamera/stream.h>

#include "libcamera/internal/mapped_framebuffer.h"
#include "libcamera/internal/software_isp/debayer_params.h"
#include "libcamera/internal/software_isp/swstats_cpu.h"

using namespace libcamera;

static int failures, checks;
static bool verbose;

static void check(const std::string &name, bool ok, double got = 0.0, double want = 0.0)
{
	checks++;
	if (!ok) {
		failures++;
		printf("FAIL %s: got %.5f, limit or expected %.5f\n", name.c_str(), got, want);
	} else if (verbose) {
		printf("ok   %s: %.5f (%.5f)\n", name.c_str(), got, want);
	}
}

/* ---- the frame and the statistics object ---- */

static constexpr unsigned int kW = 640, kH = 480;
static std::vector<uint8_t> frameY(kW * kH), frameUV(kW * kH / 2, 128);
static void *sharedMem;	/* the statistics the IPA would read (set by the SharedMem stub) */

static constexpr float kBlack = 16.0f;		/* sensor black level, 8-bit */
static constexpr float kGainR = 1.9f, kGainB = 1.6f;	/* white balance gains (green 1): daylight-like */

struct Cam {
	const char *name;
	float lscGain;		/* frame-mean gain of the stock mesh */
	double target;		/* Agc target */
	double clipBoost;	/* Agc clipBoost */
};
static const Cam cameras[] = {
	{ "main", 1.59f, 0.20, 1.0 },
	{ "front", 1.65f, 0.22, 3.0 },
	{ "wide", 1.94f, 0.235, 3.0 },
};
/* the same in the three tuning files */
static constexpr double kHighlightQuantile = 0.995, kHighlightTarget = 0.9, kHighlightMaxCut = 0.5;

/* Run the real statistics on the frame. gain 1 = no lens shading correction. */
static SwIspStats runStats(SwStatsCpu &stats, float gain, int meter = 0)
{
	std::array<float, 256> lin;
	for (unsigned int i = 0; i < 256; i++)
		lin[i] = i / 255.0f;	/* linear output: the test is about what follows the inverse */
	RGB<float> invGains({ 1.0f / kGainR, 1.0f, 1.0f / kGainB });
#ifdef A6L_TEST_0122
	/* patch 0122, debayer_hwisp.cpp: "const float lscInv = 1.0f / std::max(lscStatsGain_, 1.0f);" on each gain */
	const float lscInv = 1.0f / std::max(gain, 1.0f);
	invGains = RGB<float>({ lscInv / kGainR, lscInv, lscInv / kGainB });
#endif
	stats.setYuvInverse(lin, Matrix<float, 3, 3>::identity(), invGains, kBlack);
#ifndef A6L_TEST_0122
	stats.setA6lLscGain(gain, static_cast<float>(kHighlightQuantile));
#endif
	stats.setA6lAeMeter(meter);
	MappedFrameBuffer in(nullptr, MappedFrameBuffer::MapFlag::Read);
	stats.processFrame(0, 0, in);
	return *static_cast<const SwIspStats *>(sharedMem);
}

/* ---- the exposure control's reading of the histogram ---- */

struct Ae {
	uint64_t samples = 0;
	double mean = 0, clipped = 0, meanRatio = 0, quantile = 0, white = 0, highlightRatio = 0, ratio = 0;
	bool clipCondition = false;	/* agc.cpp: clipped >= 1.0 - highlightQuantile_ */
	bool limitCondition = false;	/* agc.cpp: highlightRatio < ratio */
};

static Ae agc(const SwIspStats &stats, const Cam &cam)
{
	Ae ae;
	static constexpr double kLumaR = 77.0 / 256.0, kLumaG = 150.0 / 256.0, kLumaB = 29.0 / 256.0;	/* agc.cpp 39-41 */
	const double black = kBlack;	/* context.activeState.blc.level */
	const double gr = kGainR, gb = kGainB;	/* context.activeState.awb.gains */

	/* agc.cpp, Agc::process(): "Use the actual linear histogram" */
	double sum = 0;
	constexpr double binWidth = 256.0 / SwIspStats::kYHistogramSize;
	for (unsigned int i = 0; i < stats.yHistogram.size(); ++i) {
		double value = std::max(0.0, (i + 0.5) * binWidth - black);
		ae.samples += stats.yHistogram[i];
		sum += stats.yHistogram[i] * value;
	}
	if (!ae.samples)
		return ae;
	ae.mean = sum / ae.samples / (255.0 - black);
	const double target = cam.target;	/* normal light, no exposure compensation */
	const double floor = 1.0 / (255.0 - black);

	/* agc.cpp, 0114 "clipped highlights hide how bright the scene is" (fastAe: true in the three files) */
	const double white0 = std::min({ 1.0, gr, gb }) * (kLumaR / gr + kLumaG + kLumaB / gb);
	uint64_t nClip = 0;
	for (unsigned int i = 0; i < stats.yHistogram.size(); ++i)
		if (std::max(0.0, (i + 0.5) * binWidth - black) / (255.0 - black) >= 0.92 * white0)
			nClip += stats.yHistogram[i];
	ae.clipped = static_cast<double>(nClip) / ae.samples;
	/* a6l_aeawb.h aeBoostedMean() */
	const double meanForRatio = ae.mean + ae.clipped * (cam.clipBoost - 1.0) * white0;
	ae.meanRatio = target / std::max(meanForRatio, floor);
	ae.ratio = ae.meanRatio;

	/* agc.cpp, 0031 highlight constraint */
	const double rank = kHighlightQuantile * ae.samples;
	double cumulative = 0.0;
	unsigned int i = 0;
	for (; i < stats.yHistogram.size(); ++i) {
		const double count = stats.yHistogram[i];
		if (count > 0 && cumulative + count >= rank) {
			const double frac = (rank - cumulative) / count;
			ae.quantile = std::max(0.0, (i + frac) * binWidth - black) / (255.0 - black);
			break;
		}
		cumulative += count;
	}
	if (i == stats.yHistogram.size())
		ae.quantile = 1.0;
	ae.white = white0;
	double quantile = ae.quantile;
	ae.clipCondition = ae.clipped >= 1.0 - kHighlightQuantile;
	if (ae.clipCondition)
		quantile = std::max(quantile, ae.white * cam.clipBoost);
	ae.highlightRatio = kHighlightTarget * ae.white / std::max(quantile, floor);
	ae.limitCondition = ae.highlightRatio < ae.ratio;
	if (ae.limitCondition)
		ae.ratio = std::max(ae.highlightRatio, ae.meanRatio * std::exp2(-kHighlightMaxCut));
	return ae;
}

/* ---- scenes ---- */

enum Scene { Even, Sky, Lamps, NearWhite, Tiny, SceneCount };
static const char *sceneNames[] = { "even", "sky", "lamps", "near-white", "tiny" };

/*
 * level: brightness of the ordinary part of the scene (1 = Y 255 at its brightest point). The ordinary part is a
 * left-to-right ramp from 0.6 to 1.0 of level. Sky: the top 30 % of the frame clipped. Lamps: a clipped block of
 * 2 % of the frame. NearWhite: 10 % of the frame at Y 240, not clipped but above 0.9 x white. Tiny: a clipped
 * block of 0.2 %, less than the 0.5 % the highlight quantile ignores.
 */
static void drawScene(Scene scene, double level)
{
	for (unsigned int y = 0; y < kH; y++) {
		for (unsigned int x = 0; x < kW; x++) {
			double v = level * (0.6 + 0.4 * x / (kW - 1)) * 255.0;
			switch (scene) {
			case Sky:
				if (y < kH * 3 / 10)
					v = 255;
				break;
			case Lamps:	/* 128 x 48 = 2 % */
				if (x >= 256 && x < 384 && y >= 100 && y < 148)
					v = 255;
				break;
			case NearWhite:	/* 320 x 96 = 10 % */
				if (x >= 160 && x < 480 && y >= 300 && y < 396)
					v = 240;
				break;
			case Tiny:	/* 32 x 20 = 0.21 % */
				if (x >= 304 && x < 336 && y >= 230 && y < 250)
					v = 255;
				break;
			default:
				break;
			}
			frameY[y * kW + x] = static_cast<uint8_t>(std::clamp(v + 0.5, 0.0, 255.0));
		}
	}
}

int main(int argc, char **argv)
{
	verbose = argc > 1 && !strcmp(argv[1], "-v");

	alignas(16) static char noManager[64];	/* only handed on to the (stubbed) benchmark */
	SwStatsCpu stats(*reinterpret_cast<const CameraManager *>(noManager));
	StreamConfiguration cfg;
	cfg.pixelFormat = formats::NV12;
	cfg.size = Size(kW, kH);
	cfg.stride = kW;
	if (stats.configure(cfg) || !sharedMem) {
		printf("FAILED: the statistics object did not configure\n");
		return 1;
	}
	stats.setWindow(Rectangle(0, 0, kW, kH));
	const double binStep = 4.0 / (255.0 - kBlack);	/* one histogram bin, as the exposure control scales it */

	for (const Cam &cam : cameras) {
		for (int s = 0; s < SceneCount; s++) {
			const Scene scene = static_cast<Scene>(s);
			const std::string tag = std::string(cam.name) + " " + sceneNames[s] + ": ";

			/* the exposure at which the mean is on target: where the control has settled without a cut */
			double lo = 0.0, hi = 1.0;
			for (int it = 0; it < 14; it++) {
				const double mid = (lo + hi) / 2;
				drawScene(scene, mid);
				(agc(runStats(stats, cam.lscGain), cam).mean < cam.target ? lo : hi) = mid;
			}
			drawScene(scene, (lo + hi) / 2);
			const SwIspStats real = runStats(stats, 1.0f);
			const SwIspStats comp = runStats(stats, cam.lscGain);
			const Ae u = agc(real, cam), c = agc(comp, cam);
			if (verbose)
				printf("%slevel %.3f mean %.4f (real %.4f) clipped %.4f (real %.4f) quantile %.4f (real %.4f) "
				       "white %.4f meanRatio %.4f highlightRatio %.4f ratio %.4f\n", tag.c_str(), (lo + hi) / 2,
				       c.mean, u.mean, c.clipped, u.clipped, c.quantile, u.quantile, c.white, c.meanRatio,
				       c.highlightRatio, c.ratio);

			/* 1. the brightness target keeps its compensation */
			check(tag + "the scene can be put on target", std::fabs(c.mean / cam.target - 1.0) < 0.03, c.mean,
			      cam.target);
			check(tag + "mean = real mean / gain (1 %)", std::fabs(c.mean * cam.lscGain / u.mean - 1.0) < 0.01,
			      c.mean * cam.lscGain / u.mean, 1.0);
			/* 2. what the other algorithms use: sample count, green sum above black / gain, nothing below black */
			check(tag + "sample count unchanged", c.samples == u.samples, c.samples, u.samples);
			const double gU = static_cast<double>(real.sum_.g()) - kBlack * u.samples;
			const double gC = static_cast<double>(comp.sum_.g()) - kBlack * c.samples;
			check(tag + "green sum above black / gain", std::fabs(gC * cam.lscGain / gU - 1.0) < 0.02,
			      gC * cam.lscGain / gU, 1.0);
			uint64_t below = 0;
			for (unsigned int i = 0; i < 4; i++)
				below += comp.yHistogram[i];
			check(tag + "no sample moved below black", below == 0, below, 0);

			/* 3. the top of the histogram is the real one */
			check(tag + "highlight quantile is the real one (1 bin)", std::fabs(c.quantile - u.quantile) <= binStep,
			      c.quantile, u.quantile);
			check(tag + "clipped share not above the real one", c.clipped <= u.clipped + 1e-9, c.clipped, u.clipped);

			/* 4. the exposure control's conditions */
			const bool bright = scene == Sky || scene == Lamps || scene == NearWhite;
			if (bright) {
				check(tag + "clip detection: clipped share >= 1 - highlightQuantile", c.clipCondition, c.clipped,
				      1.0 - kHighlightQuantile);
				check(tag + "highlight limit: quantile >= highlightTarget x white",
				      c.quantile >= kHighlightTarget * c.white, c.quantile, kHighlightTarget * c.white);
				check(tag + "highlight limit taken (highlightRatio < meanRatio)", c.limitCondition, c.highlightRatio,
				      c.meanRatio);
				check(tag + "exposure is cut", c.ratio < c.meanRatio * 0.95, c.ratio, c.meanRatio * 0.95);
				if (cam.clipBoost > 1.0)
					check(tag + "clipped highlights are extrapolated (clipBoost lowers meanRatio)", c.meanRatio < 0.95,
					      c.meanRatio, 0.95);
				if (scene != Sky)
					check(tag + "clipped share is the real one", std::fabs(c.clipped - u.clipped) < 1e-9, c.clipped,
					      u.clipped);
				else
					check(tag + "sky: at least half the clipped share is reported", c.clipped >= 0.5 * u.clipped,
					      c.clipped, 0.5 * u.clipped);
			} else {
				check(tag + "no clip detection", !c.clipCondition, c.clipped, 1.0 - kHighlightQuantile);
				check(tag + "no highlight cut", !c.limitCondition && c.ratio == c.meanRatio, c.ratio, c.meanRatio);
			}
		}

		const std::string tag = std::string(cam.name) + ": ";

		/* the mean follows the exposure in proportion over a sweep (the control loop relies on it) */
		double prev = 0.0;
		bool monotonic = true, proportional = true;
		for (int k = 1; k <= 16; k++) {
			drawScene(Sky, k / 16.0);
			const Ae u = agc(runStats(stats, 1.0f), cam), c = agc(runStats(stats, cam.lscGain), cam);
			monotonic = monotonic && c.mean >= prev;
			proportional = proportional && std::fabs(c.mean * cam.lscGain / u.mean - 1.0) < 0.01;
			if (verbose)
				printf("%ssky sweep %d/16: mean %.4f, x gain / real %.4f, clipped %.4f (real %.4f)\n", tag.c_str(), k,
				       c.mean, c.mean * cam.lscGain / u.mean, c.clipped, u.clipped);
			prev = c.mean;
		}
		check(tag + "sky sweep: mean never falls as exposure rises", monotonic);
		check(tag + "sky sweep: mean = real mean / gain at every exposure", proportional);
		prev = 0.0;
		monotonic = proportional = true;
		for (int k = 1; k <= 16; k++) {
			drawScene(Even, k / 16.0);
			const Ae u = agc(runStats(stats, 1.0f), cam), c = agc(runStats(stats, cam.lscGain), cam);
			monotonic = monotonic && c.mean >= prev;
			proportional = proportional && std::fabs(c.mean * cam.lscGain / u.mean - 1.0) < 0.01;
			prev = c.mean;
		}
		check(tag + "even sweep: mean never falls as exposure rises", monotonic);
		check(tag + "even sweep: mean = real mean / gain at every exposure", proportional);

		/* a fully clipped frame: seen as clipped, mean still real / gain */
		std::fill(frameY.begin(), frameY.end(), 255);
		{
			const Ae u = agc(runStats(stats, 1.0f), cam), c = agc(runStats(stats, cam.lscGain), cam);
			check(tag + "white frame: clip detection", c.clipCondition, c.clipped, 1.0 - kHighlightQuantile);
			check(tag + "white frame: quantile at white", c.quantile >= kHighlightTarget * c.white, c.quantile,
			      kHighlightTarget * c.white);
			check(tag + "white frame: mean = real mean / gain", std::fabs(c.mean * cam.lscGain / u.mean - 1.0) < 0.01,
			      c.mean * cam.lscGain / u.mean, 1.0);
			check(tag + "white frame: exposure is cut", c.ratio < 1.0, c.ratio, 1.0);
		}
		/* a black frame: the histogram is the one without correction */
		std::fill(frameY.begin(), frameY.end(), 0);
		{
			const SwIspStats real = runStats(stats, 1.0f), comp = runStats(stats, cam.lscGain);
			check(tag + "black frame: histogram unchanged", real.yHistogram == comp.yHistogram);
		}
		/* centre-weighted metering (aemeter 1: sample weights 0, 1 and 2) */
		drawScene(Lamps, 0.5);
		{
			const Ae u = agc(runStats(stats, 1.0f, 1), cam), c = agc(runStats(stats, cam.lscGain, 1), cam);
			check(tag + "centre-weighted: sample count unchanged", c.samples == u.samples, c.samples, u.samples);
			check(tag + "centre-weighted: mean = real mean / gain", std::fabs(c.mean * cam.lscGain / u.mean - 1.0) < 0.01,
			      c.mean * cam.lscGain / u.mean, 1.0);
			check(tag + "centre-weighted: clip detection", c.clipCondition, c.clipped, 1.0 - kHighlightQuantile);
			check(tag + "centre-weighted: clipped share is the real one", std::fabs(c.clipped - u.clipped) < 1e-9,
			      c.clipped, u.clipped);
		}
	}

#ifndef A6L_TEST_0122
	/* gain 1 or less, or not a number: exactly the statistics without correction */
	drawScene(Sky, 0.4);
	{
		const SwIspStats real = runStats(stats, 1.0f);
		for (float g : { 0.0f, 0.5f, std::nanf("") }) {
			const SwIspStats other = runStats(stats, g);
			check("gain " + std::to_string(g) + ": statistics as without correction",
			      real.yHistogram == other.yHistogram && real.sum_.g() == other.sum_.g() &&
			      real.sharpness == other.sharpness);
		}
	}
#endif

#ifndef A6L_TEST_0122
	/* ---- round 2 (0126) ---- */
	check("layout: SwIspStats is 304 bytes", sizeof(SwIspStats) == 304, sizeof(SwIspStats), 304);
	check("layout: a6lFlags at 1", offsetof(SwIspStats, a6lFlags) == 1, offsetof(SwIspStats, a6lFlags), 1);
	check("layout: a6lAfFrame at 2", offsetof(SwIspStats, a6lAfFrame) == 2, offsetof(SwIspStats, a6lAfFrame), 2);
	check("layout: a6lToneGain at 4", offsetof(SwIspStats, a6lToneGain) == 4, offsetof(SwIspStats, a6lToneGain), 4);
	check("layout: sum_ still at 8", offsetof(SwIspStats, sum_) == 8, offsetof(SwIspStats, sum_), 8);
	check("layout: sharpness still at 288", offsetof(SwIspStats, sharpness) == 288, offsetof(SwIspStats, sharpness), 288);
	check("layout: a6lAfLuma at 300", offsetof(SwIspStats, a6lAfLuma) == 300, offsetof(SwIspStats, a6lAfLuma), 300);
	check("layout: DebayerParams::a6lToneGain is the last member",
	      offsetof(DebayerParams, a6lToneGain) + sizeof(float) + alignof(DebayerParams) > sizeof(DebayerParams) &&
	      offsetof(DebayerParams, a6lToneGain) > offsetof(DebayerParams, analogueGain),
	      offsetof(DebayerParams, a6lToneGain), sizeof(DebayerParams));
	{
		const auto run = [&](uint32_t frame) {
			std::array<float, 256> lin;
			for (unsigned int i = 0; i < 256; i++)
				lin[i] = i / 255.0f;
			stats.setYuvInverse(lin, Matrix<float, 3, 3>::identity(), RGB<float>({ 1.0f / kGainR, 1.0f, 1.0f / kGainB }), kBlack);
			stats.setA6lLscGain(1.0f, static_cast<float>(kHighlightQuantile));
			stats.setA6lAeMeter(0);
			MappedFrameBuffer in(nullptr, MappedFrameBuffer::MapFlag::Read);
			stats.processFrame(frame, 0, in);
			return *static_cast<const SwIspStats *>(sharedMem);
		};
		/* a textured picture: the ramp of the even scene with a 4-pixel pattern on it */
		const auto texture = [&](bool blurred) {
			drawScene(Even, 0.5);
			for (unsigned int y = 0; y < kH; y++)
				for (unsigned int x = 0; x < kW; x++) {
					const int d = blurred ? 0 : (((x / 4) + (y / 4)) & 1 ? 20 : -20);
					frameY[y * kW + x] = static_cast<uint8_t>(std::clamp(frameY[y * kW + x] + d, 0, 255));
				}
		};
		texture(false);
		/* the tone curve's flag and gain */
		stats.setA6lTone(true, 1.75f);
		SwIspStats st = run(0);
		check("tone: flag set on a statistics frame", st.valid && (st.a6lFlags & SwIspStats::kA6lToneLive), st.a6lFlags, 4);
		check("tone: the gain of the frame's curve is reported", st.a6lToneGain == 1.75f, st.a6lToneGain, 1.75);
		stats.setA6lTone(false, 1.0f);
		st = run(4);
		check("tone: no flag without a live curve", st.valid && !(st.a6lFlags & SwIspStats::kA6lToneLive), st.a6lFlags, 0);
		check("focus: no flag while the switch is off", !(st.a6lFlags & SwIspStats::kA6lAfEveryFrame), st.a6lFlags, 0);
		const SwIspStats off = st;
		st = run(5);
		check("focus: frames between statistics frames carry nothing while the switch is off", !st.valid && st.a6lFlags == 0,
		      st.a6lFlags, 0);
		/* the focus measure on every frame */
		stats.setA6lAfEveryFrame(true);
		const SwIspStats s8 = run(8);
		check("focus: a statistics frame has the flag and its number", s8.valid && (s8.a6lFlags & SwIspStats::kA6lAfEveryFrame) &&
		      s8.a6lAfFrame == 8, s8.a6lAfFrame, 8);
		check("focus: the measure of a statistics frame is the one without the switch",
		      s8.sharpness == off.sharpness && s8.sharpnessCount == off.sharpnessCount && s8.sharpness > 0, s8.sharpness, off.sharpness);
		check("focus: the window's mean is reported", s8.a6lAfLuma > 10.0f && s8.a6lAfLuma < 240.0f, s8.a6lAfLuma, 0);
		const SwIspStats s9 = run(9);
		check("focus on frame 9: not a statistics frame, flag and number", !s9.valid && s9.a6lFlags == SwIspStats::kA6lAfEveryFrame &&
		      s9.a6lAfFrame == 9, s9.a6lAfFrame, 9);
		check("focus on frame 9: same picture, same measure", s9.sharpness == s8.sharpness && s9.sharpnessCount == s8.sharpnessCount &&
		      s9.a6lAfLuma == s8.a6lAfLuma, s9.sharpness, s8.sharpness);
		texture(true);
		const SwIspStats s10 = run(10);
		check("focus on frame 10: a blurred picture measures less than a tenth", !s10.valid && s10.a6lAfFrame == 10 &&
		      s10.sharpnessCount == s8.sharpnessCount && s10.sharpness * 10 < s8.sharpness, s10.sharpness, s8.sharpness / 10.0);
		check("focus on frame 10: same brightness", std::fabs(s10.a6lAfLuma / s8.a6lAfLuma - 1.0f) < 0.02f, s10.a6lAfLuma, s8.a6lAfLuma);
		const std::array<uint32_t, SwIspStats::kYHistogramSize> h8 = s8.yHistogram;
		check("focus on frame 10: the histogram and sums of the last statistics frame are untouched",
		      s10.yHistogram == h8 && s10.sum_.g() == s8.sum_.g(), 0, 0);
		stats.setA6lAfEveryFrame(false);
		st = run(13);
		check("focus: off again, nothing on frame 13", !st.valid && st.a6lFlags == 0, st.a6lFlags, 0);
	}
#endif

	printf("%s: stats-lsc %d checks, %d failed\n", failures ? "FAILED" : "PASS", checks, failures);
	return failures ? 1 : 0;
}

/* ---- what swstats_cpu.cpp needs from the rest of libcamera ---- */

namespace libcamera {

LogCategory::LogCategory(std::string_view name)
	: name_(name), severity_(LogDebug)
{
}

LogCategory *LogCategory::create(std::string_view name)
{
	return new LogCategory(name);
}

const LogCategory &LogCategory::defaultCategory()
{
	static LogCategory *category = LogCategory::create("default");
	return *category;
}

LogMessage::LogMessage([[maybe_unused]] const char *fileName, [[maybe_unused]] unsigned int line,
		       const LogCategory &category, LogSeverity severity, std::string prefix)
	: category_(category), severity_(severity), prefix_(prefix)
{
}

LogMessage::~LogMessage()
{
	if (severity_ >= LogError || getenv("A6L_TEST_LOG"))
		fprintf(stderr, "[%s] %s\n", category_.name().c_str(), msgStream_.str().c_str());
}

LogMessage _log(const LogCategory &category, LogSeverity severity, const char *fileName, unsigned int line)
{
	return LogMessage(fileName, line, category, severity);
}

LogMessageAbortGuard<LogFatal>::~LogMessageAbortGuard()
{
	abort();
}

SharedFD::SharedFD(const int &)
{
}

SharedFD::~SharedFD()
{
}

SharedMem::SharedMem(const std::string &, std::size_t size)
{
	sharedMem = calloc(1, size);
	mem_ = Span<uint8_t>(static_cast<uint8_t *>(sharedMem), size);
}

SharedMem::~SharedMem()
{
	free(mem_.data());
}

Benchmark::Benchmark(const CameraManager &, const std::string &name)
	: name_(name), frameStartTime_(), measure_(false)
{
}

Benchmark::~Benchmark()
{
}

void Benchmark::startFrame()
{
}

void Benchmark::finishFrame()
{
}

SignalBase::SlotList SignalBase::slots()
{
	return slots_;
}

void SignalBase::disconnect(std::function<bool(SlotList::iterator &)>)
{
}

BayerFormat BayerFormat::fromPixelFormat(PixelFormat)
{
	return BayerFormat();
}

bool PixelFormat::operator==(const PixelFormat &other) const
{
	return fourcc_ == other.fourcc_ && modifier_ == other.modifier_;
}

std::string PixelFormat::toString() const
{
	return "format";
}

std::ostream &operator<<(std::ostream &out, const Rectangle &r)
{
	return out << "(" << r.x << "," << r.y << ")/" << r.width << "x" << r.height;
}

StreamFormats::StreamFormats()
{
}

StreamConfiguration::StreamConfiguration()
	: pixelFormat(0), stride(0), frameSize(0), bufferCount(0), stream_(nullptr)
{
}

MappedBuffer::MappedBuffer()
	: error_(0)
{
}

MappedBuffer::~MappedBuffer()
{
}

/* the test frame: two planes, Y and interleaved chroma */
MappedFrameBuffer::MappedFrameBuffer(const FrameBuffer *, MapFlags)
{
	planes_.emplace_back(frameY.data(), frameY.size());
	planes_.emplace_back(frameUV.data(), frameUV.size());
}

} /* namespace libcamera */
