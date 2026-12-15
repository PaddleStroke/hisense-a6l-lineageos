// SPDX-License-Identifier: LGPL-2.1-or-later
// A6L round 2: host test of the pieces of the tone curve that follows the scene, and of the per-frame focus
// sample. Pure headers of hwisp/src, no libcamera:
//   A  a6l_lut_session.h  toneLut(): gain 1 is the 0115 curve bit for bit; a gain lifts and keeps white
//   B  a6l_tone_follow.h  Follower: step size, dead band, turn-round threshold, distance, busy
//   C  a6l_tone_follow.h  LutTrack: which LUT made a frame
//   D  a6l_tone_ae.h      the exposure control's decision and its bounds; Held
//   E  a6l_af_fast.h      one focus sample per frame
// run-tests.sh also builds it against weakened copies of the headers; the letters named there must then fail.
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <random>

#include "a6l_af_fast.h"
#include "a6l_look.h"
#include "a6l_lut_session.h"
#include "a6l_tone_ae.h"
#include "a6l_tone_follow.h"

using namespace libcamera;

static int fails = 0, checks = 0;
static void check(bool ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(bool ok, const char *fmt, ...)
{
	checks++;
	if (ok)
		return;
	fails++;
	char buf[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	printf("FAIL %s\n", buf);
}

/* The tone LUT of patch 0115, copied from a6l_lut_session.h as it was before round 2 */
static void lut0115(double gammaExp, double contrastExp, double toe, bool softToeKnob, a6l_tone::ToneLutNorm &norm,
		    a6l_tone::ToneLut16 &lut)
{
	constexpr double kToeSlope = 4.0;
	const bool softToe = softToeKnob && toe > 0.0;
	for (unsigned int i = 0; i < a6l_tone::kToneLutSize; i++) {
		double x = i / 512.0;
		if (softToe)
			x = (x < 2.0 * toe ? x * x / (4.0 * toe) : x - toe) / (1.0 - toe);
		else
			x = toe > 0.0 ? std::max(0.0, (x - toe) / (1.0 - toe)) : x;
		const double u = x;
		const double e = contrastExp;
		x = x < 0.5 ? 0.5 * std::pow(x / 0.5, e) : 1.0 - 0.5 * std::pow((1.0 - x) / 0.5, e);
		double v = std::pow(x, gammaExp);
		if (softToe)
			v = u > 0.0 && v > 0.0 ? std::pow(std::pow(v, -4.0) + std::pow(kToeSlope * u, -4.0), -0.25) : 0.0;
		norm[i] = static_cast<float>(v);
		lut[i] = static_cast<uint16_t>(std::clamp<long>(std::lround(16383.0 * v), 0, 16383));
	}
}

static double at(const a6l_tone::ToneLutNorm &n, double x)
{
	x = std::clamp(x, 0.0, 511.0 / 512.0) * 512.0;
	const unsigned int i = std::min(510u, static_cast<unsigned int>(x));
	return n[i] + (n[i + 1] - n[i]) * (x - i);
}

static void testLut()
{
	struct Tone { const char *name; double gamma, contrast, toe; bool soft; };
	const Tone tones[] = {
		{ "main", 2.65, 1.125, 0.012, true }, { "front", 3.2, 1.3, 0.0, true }, { "hard toe", 2.2, 1.0, 0.02, false },
	};
	for (const Tone &t : tones) {
		const float g = static_cast<float>(1.0 / t.gamma);
		const float c = static_cast<float>(std::tan(t.contrast * 0.78539816339744830962));
		a6l_tone::ToneLutNorm n0, n1, n2;
		a6l_tone::ToneLut16 l0, l1, l2;
		lut0115(g, c, t.toe, t.soft, n0, l0);
		a6l_tone::toneLut(g, c, t.toe, t.soft, n1, l1);
		check(n0 == n1 && l0 == l1, "A %s: without a gain the LUT is the 0115 one", t.name);
		a6l_tone::toneLut(g, c, t.toe, t.soft, n1, l1, 1.0);
		check(n0 == n1 && l0 == l1, "A %s: gain 1 is the 0115 LUT bit for bit", t.name);
		a6l_tone::toneLut(g, c, t.toe, t.soft, n1, l1, 0.5);
		check(n0 == n1 && l0 == l1, "A %s: a gain below 1 changes nothing", t.name);
		for (double ev : { 0.25, 1.0, 1.8 }) {
			const double G = std::exp2(ev);
			a6l_tone::toneLut(g, c, t.toe, t.soft, n2, l2, G);
			bool monotonic = true, lifted = true;
			unsigned int above = 0;
			for (unsigned int i = 1; i < 512; i++) {
				monotonic = monotonic && l2[i] >= l2[i - 1];
				lifted = lifted && n2[i] >= n0[i] - 1e-6f;
				above += n2[i] > n0[i] + 1e-4f;
			}
			check(monotonic, "A %s gain %.2f EV: the LUT never falls", t.name, ev);
			check(lifted && above > 400, "A %s gain %.2f EV: nothing is darker and most of the range is brighter (%u of 511)",
			      t.name, ev, above);
			check(std::abs(n2[511] - n0[511]) < 0.01f && n2[511] > 0.98f, "A %s gain %.2f EV: white stays white (%.4f / %.4f)",
			      t.name, ev, n2[511], n0[511]);
			/* a mid-tone that lost `ev` of exposure comes back to within 0.2 EV of where it was (linear in) */
			const double x = 0.18, back = G * (x / G) / (1.0 + (G - 1.0) * (x / G));
			check(std::log2(x / back) < 0.2 + 1e-9 && back <= x, "A gain %.2f EV: 18 %% grey exposed that much lower comes back to %.3f",
			      ev, back);
			if (t.toe == 0.0) {
				/* without a toe: the lifted curve is the base curve read at G x / (1 + (G - 1) x) */
				double worst = 0.0;
				for (unsigned int i = 8; i < 500; i += 7) {
					const double xi = i / 512.0;
					worst = std::max(worst, std::abs(n2[i] - at(n0, G * xi / (1.0 + (G - 1.0) * xi))));
				}
				check(worst < 2e-3, "A %s gain %.2f EV: the base curve read at the lifted input (worst %.5f)", t.name, ev, worst);
			}
		}
	}
	a6l_tone::TuningTone tt{ true, 2.65f, 1.125f, 0.012f };
	a6l_tone::ToneLutNorm n0, n1;
	a6l_tone::ToneLut16 l0, l1;
	a6l_tone::tuningLut(tt, -1, true, n0, l0);
	a6l_tone::tuningLut(tt, -1, true, n1, l1, 1.0);
	check(l0 == l1, "A tuningLut: gain 1 is the default");
}

static void testFollower()
{
	const a6l_tone::FollowTuning t{};
	a6l_tone::Follower f;
	f.reset(0.0);
	/* a wish of 1.3 EV from nothing */
	double last = 0.0, largest = 0.0, smallest = 9.0;
	int writes = 0, lastFrame = -100, minGap = 1000;
	for (int frame = 0; frame < 400; frame++) {
		if (f.step(std::exp2(1.3), frame, false, t)) {
			const double d = f.appliedEv - last;
			largest = std::max(largest, d);
			if (std::abs(1.3 - f.appliedEv) > 1e-9)
				smallest = std::min(smallest, d);
			minGap = std::min(minGap, frame - lastFrame);
			lastFrame = frame;
			last = f.appliedEv;
			writes++;
			f.wrote(frame);
		}
	}
	check(std::abs(f.appliedEv - 1.3) < t.deadband, "B a wish of 1.3 EV is reached within the dead band (%.3f)", f.appliedEv);
	check(largest <= t.maxStep + t.quantum, "B no step larger than %.2f EV (largest %.3f)", t.maxStep, largest);
	check(largest <= 0.125, "B no step larger than an eighth of an EV (largest %.3f)", largest);
	check(smallest >= t.minStep - t.quantum, "B no step smaller than %.2f EV on the way (smallest %.3f)", t.minStep, smallest);
	check(minGap >= static_cast<int>(t.minInterval), "B at least %u frames between two LUTs (least %d)", t.minInterval, minGap);
	check(writes >= 11 && writes <= 30, "B in %d LUTs", writes);

	/* busy: nothing */
	f.reset(0.0);
	bool any = false;
	for (int frame = 0; frame < 100; frame++)
		any = any || f.step(4.0, frame, true, t);
	check(!any && f.appliedEv == 0.0, "B no step while the last LUT is not in use");

	/* no wish: nothing */
	f.reset(0.75);
	any = false;
	for (double w : { 0.0, 0.5, -1.0, std::nan("") })
		any = any || f.step(w, 50, false, t);
	check(!any && f.appliedEv == 0.75, "B no wish (0, below 1, not a number) keeps the curve");

	/* a wish that wobbles inside the dead band */
	f.reset(1.0);
	std::mt19937 rng(3);
	std::uniform_real_distribution<double> wob(-0.045, 0.045);
	writes = 0;
	for (int frame = 0; frame < 600; frame++)
		if (f.step(std::exp2(1.0 + wob(rng)), frame, false, t))
			writes++, f.wrote(frame);
	check(writes == 0, "B a wish that wobbles by less than the dead band makes no LUT (%d)", writes);

	/* turning round needs more than going on */
	f.reset(0.5);
	int frame = 0;
	while (frame < 200) {
		if (f.step(std::exp2(1.0), frame, false, t))
			f.wrote(frame);
		frame++;
	}
	const double top = f.appliedEv;
	any = false;
	for (int i = 0; i < 50; i++, frame++)
		any = any || f.step(std::exp2(top - 0.10), frame, false, t);
	check(!any, "B after rising, a wish 0.10 EV lower does not turn the curve round");
	any = false;
	for (int i = 0; i < 50; i++, frame++)
		any = any || f.step(std::exp2(top + 0.06), frame, false, t);
	check(any, "B ... while a wish 0.06 EV higher still moves it on");
	const double top2 = f.appliedEv;
	any = false;
	for (int i = 0; i < 50 && !any; i++, frame++)
		any = f.step(std::exp2(top2 - 0.2), frame, false, t);
	check(any && f.appliedEv < top2, "B a wish 0.2 EV lower does turn it round");

	/* the way back to no lift ends at exactly none, also for a wish that only fades out */
	f.reset(0.9);
	double wish = 0.9;
	for (frame = 0; frame < 600; frame++) {
		wish *= 0.8;
		if (f.step(std::exp2(wish), frame, false, t))
			f.wrote(frame);
	}
	check(f.appliedEv == 0.0, "B a wish that fades out ends with no lift at all (%.4f)", f.appliedEv);
}

static void testTrack()
{
	a6l_tone::LutTrack k;
	k.start(5, 0);
	using W = a6l_tone::LutTrack::Which;
	check(k.which(0) == W::Now && k.which(1000) == W::Now && k.settled(5, 0), "C from the stream start there is one LUT");
	check(!k.observe(5, 40, 0), "C the same generation is no switch");
	check(k.observe(6, 100, 1), "C a new generation is a switch");
	check(k.which(99) == W::Before && k.which(100) == W::Before, "C frames up to the counter at the switch: the LUT before");
	check(k.which(101) == W::Either && k.which(102) == W::Either, "C the two frames after: either");
	check(k.which(103) == W::Now && k.which(500) == W::Now, "C from the third frame after: the new LUT");
	check(!k.settled(6, 102) && k.settled(6, 103) && !k.settled(7, 400), "C in use for certain from the third frame, and only its own generation");
	check(k.before == 0 && k.now == 1, "C slots of the LUT before and the one in use");
	k.observe(7, 120, 2);
	check(k.before == 1 && k.now == 2 && k.which(120) == W::Before && k.which(123) == W::Now, "C a second switch");
}

static void testAe()
{
	const a6l_tone_ae::Tuning t{};
	using a6l_tone_ae::Input;
	const auto in0 = [] {
		Input in;
		in.meanRatio = 1.0;
		in.baseCut = 0.5;
		in.median = 0.16;
		in.mean = 0.2;
		return in;
	};
	/* the 0114 rule when nothing follows: switch 0, or the gain at the end of the fade */
	std::mt19937 rng(11);
	std::uniform_real_distribution<double> mr(0.3, 3.0), hr(0.05, 3.0);
	bool same = true, noWish = true;
	for (int i = 0; i < 2000; i++) {
		Input in = in0();
		in.meanRatio = mr(rng);
		in.highlightRatio = hr(rng);
		in.percent = i & 1 ? 0 : 100;
		in.again = i & 1 ? 1.0 : 12.0;
		a6l_tone_ae::State st;
		const a6l_tone_ae::Decision d = a6l_tone_ae::decide(t, in, st);
		const double old = in.highlightRatio < in.meanRatio ? std::max(in.highlightRatio, in.meanRatio * std::exp2(-0.5)) : in.meanRatio;
		same = same && std::abs(d.ratio / old - 1.0) < 1e-12;
		noWish = noWish && d.wishEv == 0.0 && d.boostEv == 0.0;
	}
	check(same, "D switch 0 or a high gain: the exposure rule is the one of 0114 (highlightMaxCut)");
	check(noWish, "D ... and nothing is asked of the curve");
	check(std::abs(a6l_tone_ae::strength(t, std::sqrt(4.0 * 12.0), 100) - 0.5) < 1e-9 && a6l_tone_ae::strength(t, 4.0, 100) == 1.0 &&
	      a6l_tone_ae::strength(t, 2.0, 50) == 0.5 && a6l_tone_ae::strength(t, 1.0, 400) == 1.5, "D strength: switch and fade over the gain");

	/* the cut may be highlightMaxCut ahead of the curve of the frame, no more */
	for (double applied : { 0.0, 0.3, 0.6, 1.0, 1.8 }) {
		Input in = in0();
		in.highlightRatio = 0.25;	/* the highlights ask for 2 EV */
		in.appliedEv = applied;
		a6l_tone_ae::State st;
		const a6l_tone_ae::Decision d = a6l_tone_ae::decide(t, in, st);
		const double want = std::min(1.3, 0.5 + applied);
		check(std::abs(d.cutEv - want) < 1e-9 && std::abs(std::log2(d.ratio) + want) < 1e-9,
		      "D D1 curve at %.1f EV: the exposure is cut by %.2f EV (expected %.2f)", applied, d.cutEv, want);
		check(std::abs(d.cutWishEv - 1.3) < 1e-9 && std::abs(d.wishEv - 1.3) < 1e-9, "D curve at %.1f EV: the wish is the whole cut, 1.3 EV (%.2f)",
		      applied, d.wishEv);
	}
	/* highlights gone, the curve still up: the exposure comes back only as far as the curve allows */
	for (double applied : { 0.1, 0.6, 1.3 }) {
		Input in = in0();
		in.highlightRatio = 4.0;
		in.appliedEv = applied;
		a6l_tone_ae::State st;
		const a6l_tone_ae::Decision d = a6l_tone_ae::decide(t, in, st);
		const double want = std::max(0.0, applied - t.slack);
		check(std::abs(d.cutEv - want) < 1e-9, "D D2 no highlights, curve still at %.1f EV: the exposure stays %.2f EV down (expected %.2f)",
		      applied, d.cutEv, want);
		check(d.wishEv == 0.0, "D ... and the wish is no lift");
	}
	/* backlit: median a quarter of the mean */
	{
		Input in = in0();
		in.median = 0.05;
		a6l_tone_ae::State st;
		const a6l_tone_ae::Decision d = a6l_tone_ae::decide(t, in, st);
		check(std::abs(d.boostEv - 1.0) < 1e-9 && std::abs(d.ratio - 2.0) < 1e-9, "D D3 median at a quarter of the mean: exposure +1 EV (%.2f)", d.boostEv);
		check(std::abs(d.backlightEv - 0.7) < 1e-9 && std::abs(d.wishEv - 0.7) < 1e-9, "D ... and 0.7 EV of lift (%.2f)", d.backlightEv);
		in.median = 0.004;
		a6l_tone_ae::State st2;
		const a6l_tone_ae::Decision d2 = a6l_tone_ae::decide(t, in, st2);
		check(std::abs(d2.boostEv - t.backlightExposure) < 1e-9, "D the exposure term is bounded (%.2f EV)", d2.boostEv);
		in.median = 0.11;
		a6l_tone_ae::State st3;
		const a6l_tone_ae::Decision d3 = a6l_tone_ae::decide(t, in, st3);
		check(d3.boostEv == 0.0 && d3.backlightEv == 0.0 && d3.ratio == 1.0, "D a median above half the mean changes nothing");
		/* the lift that is wanted is not taken back through the exposure */
		Input in4 = in0();
		in4.median = 0.05;
		in4.appliedEv = 0.7;
		a6l_tone_ae::State st4;
		a6l_tone_ae::decide(t, in4, st4);
		const a6l_tone_ae::Decision d4 = a6l_tone_ae::decide(t, in4, st4);
		check(d4.cutEv == 0.0, "D a backlight lift in the curve does not cost exposure (cut %.2f)", d4.cutEv);
	}
	/* the total is bounded */
	{
		Input in = in0();
		in.highlightRatio = 0.1;
		in.median = 0.01;
		a6l_tone_ae::State st;
		check(std::abs(a6l_tone_ae::decide(t, in, st).wishEv - t.maxGain) < 1e-9, "D the wish is bounded by toneMaxGain");
	}
	/* Held */
	{
		a6l_tone_ae::Held h;
		std::mt19937 r2(5);
		std::normal_distribution<double> n(0.0, 0.08);
		h.update(1.0, t);
		double lo = 9, hi = -9;
		for (int i = 0; i < 2000; i++) {
			const double v = h.update(1.0 + n(r2), t);
			lo = std::min(lo, v);
			hi = std::max(hi, v);
		}
		check(hi - lo < 0.03, "D D4 held: a measurement with 0.08 EV of noise moves the value by %.3f EV in 2000 frames", hi - lo);
		check(std::abs(h.update(2.0, t) - 2.0) < 1e-9, "D held: a change of 1 EV is taken at once");
		for (int i = 0; i < 40; i++)
			h.update(2.3, t);
		check(std::abs(h.value - (2.3 - t.hold)) < 0.01, "D held: a slow change is followed at the band's distance (%.3f)", h.value);
		for (int i = 0; i < 60; i++)
			h.update(0.0, t);
		check(h.value == 0.0, "D held: zero is reached");
		a6l_tone_ae::Held g;
		g.update(0.5, t);
		bool grows = true;
		for (int i = 1; i <= 8; i++)
			grows = grows && std::abs(g.update(0.5 + 0.05 * i, t, true) - (0.5 + 0.05 * i)) < 1e-9;
		check(grows, "D held: a lower bound that grows in small steps is followed step by step");
	}
	/* the median of a histogram */
	{
		std::array<double, 64> h{};
		h[10] = 50;
		h[40] = 50;
		check(std::abs(a6l_tone_ae::quantile(h, 0.25, 0.0, 4.0) - (10.5 * 4.0 / 255.0)) < 1e-9, "D quantile inside a bin");
		check(a6l_tone_ae::quantile(h, 0.75, 0.0, 4.0) > 40 * 4.0 / 255.0, "D quantile in the upper bin");
	}
}

static void testAfSample()
{
	using a6l_af_fast::sample;
	a6l_af_fast::Sample s = sample(true, 77, 77, 5000, 100, 20.0f);
	check(s.usable && !s.stale && std::abs(s.sharp - 50.0 / 400.0) < 1e-12 && s.luma == 20.0, "E a sample of the frame: mean square / mean^2");
	s = sample(true, 76, 77, 5000, 100, 20.0f);
	check(!s.usable && s.stale, "E a sample tagged with another frame is not used");
	s = sample(true, static_cast<uint16_t>(0x1234), 0x51234, 5000, 100, 20.0f);
	check(s.usable, "E the tag is the low 16 bits of the frame number");
	s = sample(false, 77, 77, 5000, 100, 20.0f);
	check(!s.usable && !s.stale, "E without the flag there is no sample");
	s = sample(true, 77, 77, 0, 0, 20.0f);
	check(!s.usable, "E no differences counted: no sample");
	s = sample(true, 77, 77, 5000, 100, 1.0f);
	check(s.usable && std::abs(s.sharp - 50.0 / 16.0) < 1e-12, "E a dark window is normalised by 4 at least, as the statistics frames are");
	/* the noise summary logged on the phone */
	std::mt19937 rng(9);
	std::normal_distribution<double> n(0.0, 0.1);
	a6l_af_fast::Noise ind, held;
	double h = 1.0;
	for (int i = 0; i < 4000; i++) {
		ind.add(0.03 * std::exp(n(rng)));
		if (i % 4 == 0)
			h = std::exp(n(rng));
		held.add(0.03 * h);
	}
	check(std::abs(ind.lag1()) < 0.06 && std::abs(ind.spread() - 0.1) < 0.02, "E noise: independent samples, correlation %.2f, spread %.2f",
	      ind.lag1(), ind.spread());
	check(std::abs(held.lag1() - 0.75) < 0.06, "E noise: one draw for four frames gives a correlation of 0.75 (%.2f)", held.lag1());
	held.reset();
	check(held.n == 0 && held.lag1() == 0.0 && held.spread() == 0.0, "E noise: reset");
}

static void testLook()
{
	const a6l_look::Tone main{ 1.125f, 0.012f, 1.15f }, front{ 1.3f, 0.0f, 1.0f };
	a6l_look::Tone t = a6l_look::apply(main, 0);
	check(t.contrast == main.contrast && t.blackPoint == main.blackPoint && t.saturation == main.saturation, "F look 0 changes nothing");
	t = a6l_look::apply(main, -3);
	check(t.contrast == main.contrast && t.saturation == main.saturation, "F a negative switch changes nothing");
	t = a6l_look::apply(main, 100);
	check(std::abs(t.contrast - 1.155f) < 1e-5f && std::abs(t.saturation - 1.2075f) < 1e-4f && t.blackPoint == 0.012f,
	      "F look 100 on main: contrast %.3f, saturation %.3f, black point kept %.3f", t.contrast, t.saturation, t.blackPoint);
	t = a6l_look::apply(front, 100);
	check(std::abs(t.contrast - 1.33f) < 1e-5f && std::abs(t.saturation - 1.05f) < 1e-5f && std::abs(t.blackPoint - 0.003f) < 1e-6f,
	      "F look 100 on front: contrast %.3f, saturation %.3f, black point %.3f", t.contrast, t.saturation, t.blackPoint);
	t = a6l_look::apply(front, 50);
	check(std::abs(t.contrast - 1.315f) < 1e-5f && std::abs(t.blackPoint - 0.0015f) < 1e-6f, "F look 50 is half of it");
	t = a6l_look::apply({ 1.99f, 0.0f, 1.95f }, 5000);
	check(t.contrast <= 2.0f && t.saturation <= 2.0f && t.blackPoint <= 0.1f, "F the result stays inside the tuning's limits");
	/* what it does to the picture: the session LUT of the front camera, mid-grey and a dark grey */
	a6l_tone::ToneLutNorm n0, n1;
	a6l_tone::ToneLut16 l0, l1;
	a6l_tone::tuningLut({ true, 3.2f, 1.3f, 0.0f }, -1, true, n0, l0);
	t = a6l_look::apply(front, 100);
	a6l_tone::tuningLut({ true, 3.2f, t.contrast, t.blackPoint }, -1, true, n1, l1);
	check(n1[10] < n0[10] && n1[450] >= n0[450] && n1[92] < n0[92] && n0[92] - n1[92] < 0.04f,
	      "F front LUT with look 100: darker in the shadows (%.3f -> %.3f at 2 %%), mid-grey a little lower (%.3f -> %.3f), not darker at the top (%.3f -> %.3f)",
	      n0[10], n1[10], n0[92], n1[92], n0[450], n1[450]);
}

int main()
{
	testLook();
	testLut();
	testFollower();
	testTrack();
	testAe();
	testAfSample();
	printf("%s: tone %d checks, %d failed\n", fails ? "FAILED" : "PASS", checks, fails);
	return fails ? 1 : 0;
}
