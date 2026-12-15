// SPDX-License-Identifier: LGPL-2.1-or-later
// A6L round 2: host simulation of continuous autofocus on the main camera, today (a focus sample on every 4th
// frame) against the "affast" switch (a sample on every frame, patches 0126 + 0127).
//
// Real code: the search (hwisp/src/af_search.h, the IPA module's file) with the main camera's tuning.
// Modelled, and only as good as the model:
//  - the glue of Af::process() and of the lens move emitted after the algorithms (as the October simulator
//    camera-iq-20261008/af-sim did for patch 0108, extended by the per-frame samples and frame counts of 0127);
//  - the scene: two focus curves measured on the phone on 9 Oct (a scene beyond 2 m, one at about 20 cm);
//  - the noise of the focus measure: at 7.5 samples a second the phone's logs show a spread of 8 to 28 % plus
//    single-sample dips to 0.4..0.8 on 7 to 37 % of the samples, uncorrelated from one sample to the next. What it
//    is at 30 samples a second is NOT measured. Two cases bound it: "independent" (every frame its own draw) and
//    "held" (one draw for four frames: the three extra samples carry no new information);
//  - the lens: at its new position two frames after the move was emitted (the October model), or "slow": half
//    way after two frames, there after four. The real motor's settling was never measured.
// Prints a table per case and checks that the switch shortens a refocus without costing accuracy or stability.
// Built with -DA6L_SIM_AF_NO_FRAMES the samples between two statistics frames are thrown away again: the speed
// checks must then fail (run-tests.sh requires it).
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "af_search.h"

static int fails = 0, checks = 0;
static void check(bool ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(bool ok, const char *fmt, ...)
{
	char buf[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	checks++;
	fails += !ok;
	printf("%s %s\n", ok ? "ok  " : "FAIL", buf);
}

/* ---- the main camera's tuning (imx576_a6l_hwisp.yaml) and the fast counts (af.cpp defaults) ---- */
struct Mode {
	const char *name;
	int level;		/* the switch: 0 = today */
	unsigned settleFrames;
};
static const Mode kToday{ "today, every 4th frame", 0, 3 };
static const Mode kFast1{ "affast 1 (watching)", 1, 4 };
static const Mode kFast2{ "affast 2 (+ search)", 2, 4 };
static const Mode kFast3{ "affast 3 (+ settle 3)", 3, 3 };

static a6l_af::Tuning tuning()
{
	a6l_af::Tuning t;
	t.infinityDac = 227;
	t.macroDac = 627;
	t.infinityMargin = 0.0;
	t.macroMargin = 0.05;
	t.macroDioptres = 10.0;
	t.defaultDioptres = 1.4;
	t.coarseSteps = 10;
	t.fineSteps = 2;
	t.minContrast = 1e-4;
	t.minPeakRatio = 1.10;
	t.stopRatio = 0.70;
	t.rescanDrop = 0.6;
	t.rescanRise = 2.0;
	t.rescanCount = 6;
	t.localStep = 40;
	t.localMaxSteps = 8;
	t.localDrop = 0.90;
	t.localMinRatio = 1.4;
	t.stableRatio = 0.25;
	t.stableWait = 4;
	t.samplesCoarse = 1;
	t.samplesFine = 2;
	t.samplesLocal = 2;
	t.peakFit = true;
	t.fineMinRatio = 0.5;
	t.lumaSkipRatio = 0.25;
	t.monitorWindow = 5;
	t.refSamples = 4;
	t.rescanHysteresis = 0.5;
	t.sceneChange = 0.3;
	return t;
}

static unsigned kWin = 7, kCnt = 9, kRef = 8;	/* af.cpp: fast monitorWindow, rescanCount, refSamples */
static a6l_af::Tuning fastTuning(int level)
{
	a6l_af::Tuning t = tuning();
	if (level >= 2) {
		t.samplesCoarse = 1;
		t.samplesFine = 3;
		t.samplesLocal = 3;
	}
	t.monitorWindow = kWin;
	t.refSamples = kRef;
	t.rescanCount = kCnt;
	t.stableWait = 12;
	t.stableSpan = 4;
	return t;
}
static constexpr int kLargeMoveDac = 150;
static constexpr unsigned kStartupSkipStats = 1, kFastStartupSkip = 4, kFastLargeMoveFrames = 4;

/* ---- scene ---- */
struct Curve {
	std::vector<std::pair<int, double>> pts;	/* dac, focus measure (log-linear between) */
	int peak;
	double at(double dac) const
	{
		if (dac <= pts.front().first)
			return pts.front().second;
		for (size_t i = 1; i < pts.size(); i++)
			if (dac <= pts[i].first) {
				const double f = (dac - pts[i - 1].first) / (pts[i].first - pts[i - 1].first);
				return std::exp(std::log(pts[i - 1].second) * (1 - f) + std::log(pts[i].second) * f);
			}
		return pts.back().second;
	}
};
/* the phone's own scans of 9 Oct (camera-iq-20261008/r8/af-far.txt, af-near.txt) */
static const Curve kFar{ { { 0, 0.0030 }, { 171, 0.0030 }, { 215, 0.0120 }, { 259, 0.0295 }, { 281, 0.0315 },
			   { 292, 0.0325 }, { 303, 0.0320 }, { 325, 0.0234 }, { 347, 0.0146 }, { 391, 0.0068 },
			   { 435, 0.0045 }, { 647, 0.0030 }, { 1023, 0.0030 } }, 292 };
static const Curve kNear{ { { 0, 0.0014 }, { 171, 0.0014 }, { 215, 0.0060 }, { 259, 0.0095 }, { 303, 0.0240 },
			    { 325, 0.0400 }, { 340, 0.0410 }, { 355, 0.0370 }, { 369, 0.0320 }, { 391, 0.0144 },
			    { 435, 0.0068 }, { 479, 0.0045 }, { 647, 0.0030 }, { 1023, 0.0030 } }, 340 };

struct NoiseModel {
	const char *name;
	double sigma;	/* spread of the ordinary samples (log) */
	double dipShare;	/* share of samples that are a dip to 0.4..0.8 */
};
static const NoiseModel kQuiet{ "quiet (far, 1x gain)", 0.08, 0.06 };
static const NoiseModel kMid{ "mid (near, 4.5x gain)", 0.13, 0.18 };

struct Scene {
	const Curve *c0, *c1;
	uint32_t changeFrame;
	double bright1;		/* scene brightness after the change, relative */
	NoiseModel noise;
	bool held;		/* one noise draw per four frames */
	bool slowLens;
	std::mt19937 *rng;
	double heldDraw = 1.0;

	const Curve &curve(uint32_t f) const { return f >= changeFrame ? *c1 : *c0; }
	double draw()
	{
		std::uniform_real_distribution<double> u(0.0, 1.0);
		if (u(*rng) < noise.dipShare)
			return 0.4 + 0.4 * u(*rng);
		std::normal_distribution<double> n(0.0, noise.sigma);
		return std::exp(n(*rng));
	}
	double sharp(double dac, uint32_t f)
	{
		if (!held || f % 4 == 0)
			heldDraw = draw();
		return curve(f).at(dac) * heldDraw;
	}
	/* raw mean of the window: the exposure brings it back within about 16 frames after a brightness step */
	double luma(uint32_t f)
	{
		std::normal_distribution<double> n(0.0, 0.01);
		double l = 40.0;
		if (f >= changeFrame && bright1 != 1.0)
			l *= std::exp(std::log(bright1) * (1.0 - std::min(1.0, (f - changeFrame) / 16.0)));
		return l * (1.0 + n(*rng));
	}
	double brightness(uint32_t f) const { return f >= changeFrame ? bright1 : 1.0; }
};

/* ---- the glue: Af::process() and the move emitted by processStats() after the algorithms ---- */
struct Glue {
	Mode mode;
	a6l_af::Search s;
	int32_t dac = 0;
	bool moveRequested = false, moveEmitted = false, valid = false;
	uint32_t moveFrame = 0;
	uint32_t discard = 0;
	bool moveSeen = false;
	uint32_t seenMoveFrame = 0;
	int32_t emittedDac = -1;
	bool fast = false, fastDecided = false;
	/* the lens */
	double phys = 0, physPrev = 0;
	uint32_t physFrame = 0;
	bool slowLens = false;
	/* results */
	struct Res { uint32_t frame; int32_t dac; bool focused; };
	std::vector<Res> results;
	unsigned scans = 0;

	void moveTo(int32_t d)
	{
		d = s.clamp(d);
		if (dac != d || !valid) {
			dac = d;
			moveRequested = true;
			valid = true;
		}
	}

	void configure(int32_t stale)
	{
		s.configure(tuning());
		discard = kStartupSkipStats;
		phys = physPrev = stale;
		moveTo(s.defaultDac());
		s.start();
		scans++;
		moveTo(s.target());
	}

	double lensAt(uint32_t f) const
	{
		const uint32_t d = f - physFrame;
		if (!slowLens)
			return d >= 2 ? phys : physPrev;
		const double k = d >= 4 ? 1.0 : d == 3 ? 0.85 : d == 2 ? 0.5 : 0.0;
		return physPrev + (phys - physPrev) * k;
	}

	void frame(uint32_t f, Scene &sc)
	{
		const bool statsFrame = f % 4 == 0;
		if (!fastDecided && statsFrame) {
			fastDecided = true;
			fast = mode.level > 0;
			if (fast) {
				s.retune(fastTuning(mode.level));
				if (discard && mode.level >= 2)
					discard = kFastStartupSkip;
			}
		}
#ifdef A6L_SIM_AF_NO_FRAMES
		const bool usable = statsFrame;
#else
		/* level 1: every frame while watching, the statistics frames while searching */
		const bool usable = fast ? (mode.level >= 2 || !s.scanning() || statsFrame) : statsFrame;
#endif
		if (moveEmitted && !moveRequested && (!moveSeen || moveFrame != seenMoveFrame)) {
			const bool large = emittedDac < 0 || std::abs(dac - emittedDac) >= kLargeMoveDac;
			moveSeen = true;
			seenMoveFrame = moveFrame;
			emittedDac = dac;
			discard = std::max(discard, fast && mode.level >= 2 ? (large ? kFastLargeMoveFrames : 0u) : (large ? 1u : 0u));
		}
		const bool settling = moveEmitted && f < moveFrame + mode.settleFrames;
		if (usable) {
			if (moveRequested) {
			} else if (settling) {
			} else if (discard > 0) {
				discard--;
			} else {
				const double sharp = sc.sharp(lensAt(f), f);
				const double luma = sc.luma(f);
				const bool was = s.scanning();
				const bool moved = was ? s.measure(sharp, luma) : s.monitor(sharp, sc.brightness(f) * 1000.0);
				if (!was && s.scanning())
					scans++;
				if (was && !s.scanning())
					results.push_back({ f, s.target(), s.state() == a6l_af::State::Focused });
				if (moved)
					moveTo(s.target());
			}
		}
		if (moveRequested) {
			physPrev = lensAt(f);
			phys = dac;
			physFrame = f;
			moveRequested = false;
			moveEmitted = true;
			moveFrame = f;
		}
	}
};

/* ---- one row of sessions ---- */
struct Stats {
	std::vector<double> firstErr, firstTime, finalErr, inFocus, rescans, refocus;
	unsigned sessions = 0, noResult = 0, notRefocused = 0;
};

static double pct(std::vector<double> v, double q)
{
	if (v.empty())
		return NAN;
	std::sort(v.begin(), v.end());
	return v[std::min(v.size() - 1, static_cast<size_t>(q * (v.size() - 1) + 0.5))];
}

static double mean(const std::vector<double> &v)
{
	double s = 0;
	for (double x : v)
		s += x;
	return v.empty() ? NAN : s / v.size();
}

struct Case {
	const Curve *c0, *c1;
	uint32_t changeFrame;
	double bright1;
	int startMode;	/* 0: lens at the first curve's focus (+-8), 1: anywhere in 200..450 */
};

static Stats run(const Mode &mode, const Case &c, const NoiseModel &nz, bool held, bool slowLens, int sessions, unsigned seed)
{
	Stats st;
	std::mt19937 rng(seed);
	constexpr uint32_t frames = 600;
	for (int i = 0; i < sessions; i++) {
		Scene sc{ c.c0, c.c1, c.changeFrame, c.bright1, nz, held, slowLens, &rng };
		std::uniform_int_distribution<int> u(200, 450), j(-8, 8);
		Glue g;
		g.mode = mode;
		g.slowLens = slowLens;
		g.configure(c.startMode ? u(rng) : c.c0->peak + j(rng));
		unsigned inFocus = 0, counted = 0;
		uint32_t lastOut = 0;
		bool everOut = false;
		for (uint32_t f = 0; f < frames; f++) {
			g.frame(f, sc);
			if (f >= 60) {
				const bool ok = std::abs(g.lensAt(f) - sc.curve(f).peak) <= 20;
				counted++;
				inFocus += ok;
				if (f >= sc.changeFrame && !ok) {
					lastOut = f;
					everOut = true;
				}
			}
		}
		st.sessions++;
		if (g.results.empty()) {
			st.noResult++;
			continue;
		}
		const auto &r0 = g.results.front();
		st.firstErr.push_back(std::abs(r0.dac - sc.curve(r0.frame).peak));
		st.firstTime.push_back(r0.frame / 30.0);
		st.finalErr.push_back(std::abs(g.lensAt(frames - 1) - sc.curve(frames - 1).peak));
		st.inFocus.push_back(counted ? double(inFocus) / counted : 0);
		st.rescans.push_back((g.scans - 1) / ((frames - r0.frame) / 30.0 / 60.0));
		if (sc.changeFrame < frames) {
			if (lastOut + 1 >= frames)
				st.notRefocused++;
			else
				st.refocus.push_back(everOut ? (lastOut + 1 - sc.changeFrame) / 30.0 : 0.0);
		}
	}
	return st;
}

static void print(const char *name, const Stats &s, bool change)
{
	printf("  %-28s first lock %.2f s (p90 %.2f), |err| med %2.0f p90 %2.0f | in focus %3.0f%% | rescans/min %4.1f | final |err| p90 %2.0f",
	       name, pct(s.firstTime, 0.5), pct(s.firstTime, 0.9), pct(s.firstErr, 0.5), pct(s.firstErr, 0.9),
	       100 * mean(s.inFocus), mean(s.rescans), pct(s.finalErr, 0.9));
	if (change)
		printf(" | refocus med %.2f s p90 %.2f s, never %u/%u", pct(s.refocus, 0.5), pct(s.refocus, 0.9), s.notRefocused, s.sessions);
	printf("\n");
}

int main(int argc, char **argv)
{
	const int n = argc > 1 ? atoi(argv[1]) : 400;
	if (argc > 4) {
		kWin = atoi(argv[2]);
		kCnt = atoi(argv[3]);
		kRef = atoi(argv[4]);
	}
	const Case steadyFar{ &kFar, &kFar, 1u << 30, 1.0, 0 }, steadyNear{ &kNear, &kNear, 1u << 30, 1.0, 0 };
	const Case randomFar{ &kFar, &kFar, 1u << 30, 1.0, 1 }, randomNear{ &kNear, &kNear, 1u << 30, 1.0, 1 };
	const Case panNear{ &kFar, &kNear, 300, 0.7, 0 };	/* to a near object, 0.7x as bright */
	const Case panFar{ &kNear, &kFar, 300, 1.0, 0 };	/* back to the far scene, same brightness */
	struct Named { const char *name; const Case *c; bool change; };
	const Named cases[] = {
		{ "steady far scene, lens starts at its focus (camera reopened)", &steadyFar, false },
		{ "steady near scene, lens starts at its focus", &steadyNear, false },
		{ "far scene, lens starts anywhere in 200..450", &randomFar, false },
		{ "near scene, lens starts anywhere in 200..450", &randomNear, false },
		{ "pan far -> near at 10 s, 0.7x as bright", &panNear, true },
		{ "pan near -> far at 10 s, same brightness", &panFar, true },
	};
	printf("A6L round 2 focus simulation: %d sessions of 20 s per row, 30 frames a second. in focus = share of the\n"
	       "frames from 2 s on with the lens within 20 DAC of the peak; refocus = from the change of scene to the\n"
	       "last frame with the lens further than that from the new peak.\n", n);
	const Mode modes[] = { kToday, kFast1, kFast2, kFast3 };
	/* [lens][held][noise][case][mode] */
	static Stats all[2][2][2][6][4];
	for (int lens = 0; lens < 2; lens++)
		for (int held = 0; held < 2; held++)
			for (int nzi = 0; nzi < 2; nzi++) {
				const NoiseModel &nz = nzi ? kMid : kQuiet;
				printf("\n[lens %s; noise %s, %s]\n", lens ? "slow (half way after 2 frames, there after 4)" : "there after 2 frames",
				       nz.name, held ? "held for 4 frames" : "independent on every frame");
				for (int ci = 0; ci < 6; ci++) {
					printf(" %s\n", cases[ci].name);
					for (int mi = 0; mi < 4; mi++) {
						all[lens][held][nzi][ci][mi] = run(modes[mi], *cases[ci].c, nz, held, lens, n, 1000 + ci * 7 + nzi * 3);
						print(modes[mi].name, all[lens][held][nzi][ci][mi], cases[ci].change);
					}
				}
			}

	printf("\nChecks: lens there after 2 frames, noise independent from frame to frame, both noise levels. The cases\n"
	       "with the noise held for 4 frames (above) are the other bound and are NOT checked: there the switch costs\n"
	       "accuracy and stability, see the README.\n");
	for (int nzi = 0; nzi < 2; nzi++) {
		const char *tag = nzi ? "mid" : "quiet";
		const auto &a = all[0][0][nzi];
		for (int mi = 1; mi <= 2; mi++) {
			const char *mn = mi == 1 ? "switch 1" : "switch 2";
			const double share = mi == 1 ? 0.85 : 0.70;
			for (int ci = 4; ci < 6; ci++) {
				const Stats &t = a[ci][0], &f = a[ci][mi];
				const char *cn = ci == 4 ? "far -> near" : "near -> far";
				check(pct(f.refocus, 0.5) <= share * pct(t.refocus, 0.5), "%s, %s, %s: median refocus %.2f s, today %.2f s (limit %.2f x)",
				      tag, mn, cn, pct(f.refocus, 0.5), pct(t.refocus, 0.5), share);
				check(pct(f.refocus, 0.9) <= pct(t.refocus, 0.9), "%s, %s, %s: 90th percentile %.2f s, today %.2f s (not longer)", tag, mn,
				      cn, pct(f.refocus, 0.9), pct(t.refocus, 0.9));
				check(f.notRefocused <= t.notRefocused + f.sessions / 25, "%s, %s, %s: not within 20 DAC at the end %u, today %u of %u (limit + 4 %%)",
				      tag, mn, cn, f.notRefocused, t.notRefocused, f.sessions);
				check(pct(f.finalErr, 0.9) <= pct(t.finalErr, 0.9) + 6.0, "%s, %s, %s: final error p90 %.0f DAC, today %.0f (limit today + 6)",
				      tag, mn, cn, pct(f.finalErr, 0.9), pct(t.finalErr, 0.9));
			}
			for (int ci = 0; ci < 4; ci++) {
				const Stats &t = a[ci][0], &f = a[ci][mi];
				check(mean(f.rescans) <= mean(t.rescans) + 0.5 && mean(f.inFocus) >= mean(t.inFocus) - 0.03,
				      "%s, %s, case %d: rescans a minute %.1f (today %.1f, limit + 0.5), in focus %.0f%% (today %.0f%%, limit - 3)", tag, mn,
				      ci + 1, mean(f.rescans), mean(t.rescans), 100 * mean(f.inFocus), 100 * mean(t.inFocus));
				check(pct(f.firstErr, 0.9) <= pct(t.firstErr, 0.9) + 6.0 && f.noResult <= t.noResult,
				      "%s, %s, case %d: first lock error p90 %.0f DAC (today %.0f, limit + 6)", tag, mn, ci + 1, pct(f.firstErr, 0.9),
				      pct(t.firstErr, 0.9));
			}
		}
	}
	printf("\n%s: %d checks, %d failed\n", fails ? "FAILED" : "PASS", checks, fails);
	return fails ? 1 : 0;
}
