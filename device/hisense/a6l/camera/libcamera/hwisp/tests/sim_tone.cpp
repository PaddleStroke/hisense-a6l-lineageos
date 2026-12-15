// SPDX-License-Identifier: LGPL-2.1-or-later
// A6L round 2: host simulation of the tone curve that follows the scene (core 0126 + IPA 0127 + camss 0009).
//
// What is real code here: the LUT builder (a6l_lut_session.h), the follower and the frame-to-LUT track
// (a6l_tone_follow.h), the exposure control's tone decision (a6l_tone_ae.h) and the fast-AE step and settle rules
// (a6l_aeawb.h). What is a model written for this file: the scene (patches of relative radiance with texture), the
// sensor (linear, clips at 1, a new exposure shows 4 frames after the statistics frame it was decided on), the
// kernel (a LUT written while streaming is loaded when 200 ms and 3 frames have passed since the last bank switch,
// checked every other frame; the new LUT makes the frames from 1 to 3 frames after the switch, drawn at random),
// the glue of DebayerHwIsp::process()/applyParams() and of Agc::process() (copied by hand, named below), and the
// 8-bit output the statistics are read from.
//
// The statistics of a frame are taken from its 8-bit output and linearised with the LUT the core BELIEVES made the
// frame; the output is made with the LUT the kernel model REALLY used. A wrong belief shows as a wrong exposure.
//
// Build variants (run-tests.sh): -DSIM_HEADERS_VARIANT only changes which copies of the headers are on the include
// path; the criteria must fail with each weakened copy.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "a6l_aeawb.h"
#include "a6l_lut_session.h"
#include "a6l_tone_ae.h"
#include "a6l_tone_follow.h"

using namespace libcamera;

static int fails = 0, checks = 0;
static void check(bool ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(bool ok, const char *fmt, ...)
{
	char buf[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	checks++;
	if (!ok)
		fails++;
	printf("%s %s\n", ok ? "ok  " : "FAIL", buf);
}

/* The tuning of a camera as far as this simulation needs it (values of the *_hwisp.yaml files, not stock data) */
struct Cam {
	const char *name;
	float gamma, contrast, blackPoint;
	double target, quantile, highlightTarget, maxCut, clipBoost;
};
static const Cam kMain{ "main", 2.65f, 1.125f, 0.012f, 0.20, 0.995, 0.9, 0.5, 1.0 };
static const Cam kFront{ "front", 3.2f, 1.3f, 0.0f, 0.22, 0.995, 0.9, 0.5, 3.0 };

struct Patch {
	double share;		/* of the frame */
	double radiance;	/* relative */
	double sigma;		/* texture, log-normal */
};
using Scene = std::vector<Patch>;

struct Lut {
	a6l_tone::ToneLutNorm norm;
	double gainEv = 0.0;
};

static double render(const a6l_tone::ToneLutNorm &norm, double v)
{
	const double x = std::clamp(v, 0.0, 1.0) * 512.0;
	const unsigned int i = std::min(511u, static_cast<unsigned int>(x));
	const double a = norm[i], b = i < 511 ? norm[i + 1] : 1.0;
	return a + (b - a) * (x - i);
}

/* DebayerHwIsp::process(): the 256-entry inverse of a LUT */
static std::array<float, 256> inverse(const a6l_tone::ToneLutNorm &lutNorm)
{
	constexpr unsigned int kLutEntries = 512;
	std::array<float, 256> lin;
	unsigned int j = 0;
	for (unsigned int v = 0; v < 256; v++) {
		const float t = v / 255.0f;
		while (j < kLutEntries - 1 && lutNorm[j + 1] < t)
			j++;
		const float a = lutNorm[j];
		const float b = j < kLutEntries - 1 ? lutNorm[j + 1] : 1.0f;
		const float f = b > a ? std::clamp((t - a) / (b - a), 0.0f, 1.0f) : 0.0f;
		lin[v] = (j + f) / 512.0f;
	}
	return lin;
}

/* The kernel side of camss 0009 as far as timing goes */
struct Kernel {
	bool live = true;
	uint32_t genStored = 1, genHw = 1, switchSeq = 0;
	bool dirty = false;
	int lastSwitch = 0;	/* frame counter at the last bank switch (stream start = 0) */
	int effectiveFrom = 0;
	uint32_t prevGen = 1;
	std::map<uint32_t, Lut> luts;
	std::vector<uint32_t> genOfFrame;
	std::mt19937 rng{ 7 };
	unsigned int loads = 0;

	void write(const Lut &l)
	{
		luts[++genStored] = l;
		dirty = true;
	}
	void tick(int counter)
	{
		if (live && dirty && counter - lastSwitch >= 6 && counter % 2 == 0) {
			prevGen = genHw;
			genHw = genStored;
			switchSeq = counter;
			lastSwitch = counter;
			effectiveFrom = counter + 1 + static_cast<int>(rng() % 3);
			dirty = false;
			loads++;
		}
		genOfFrame.push_back(counter >= effectiveFrom ? genHw : prevGen);
	}
};

struct Result {
	std::vector<double> face8;	/* output code of the reference surface, per frame */
	std::vector<double> clipShare;	/* share of the frame at the sensor's white level */
	std::vector<double> appliedEv;	/* tone gain of the LUT that really made the frame */
	std::vector<double> exposureEv;
	std::vector<int> lutFrame;	/* frames at which a LUT was written */
	double maxLutStep8 = 0.0;	/* largest change of the reference surface by one LUT switch alone, codes */
	unsigned int uncertain = 0, statsFrames = 0, beliefWrong = 0;
};

struct Run {
	const Cam *cam;
	int tonePercent;	/* 0 = today: one curve per session, the 0114 exposure rule */
	std::function<Scene(int, std::mt19937 &)> scene;
	double faceRadiance;
	int frames;
	unsigned int seed = 1;
};

static Result simulate(const Run &run)
{
	const Cam &cam = *run.cam;
	const bool tone = run.tonePercent > 0;
	std::mt19937 rng(run.seed);
	Result res;

	/* the session LUT (a6l_tone::tuningLut, as configure() writes it) */
	const a6l_tone::TuningTone tt{ true, cam.gamma, cam.contrast, cam.blackPoint };
	constexpr double kPi4 = 0.78539816339744830962, kPi2 = 1.57079632679489661923;
	const float gammaExp = static_cast<float>(1.0 / tt.gamma);
	const float contrastExp = static_cast<float>(std::tan(std::clamp(tt.contrast * kPi4, 0.0, kPi2 - 0.00001)));
	const float toe = std::clamp(tt.blackPoint, 0.0f, 0.2f);
	Kernel k;
	k.live = tone;
	{
		Lut l;
		a6l_tone::ToneLut16 l16;
		a6l_tone::tuningLut(tt, -1, true, l.norm, l16);
		k.luts[1] = l;
	}

	/* core state (DebayerHwIsp, round 2 members) */
	const a6l_tone::FollowTuning ft{};
	a6l_tone::Follower follower;
	a6l_tone::LutTrack track;
	struct Slot { uint32_t gen = 0; double gainEv = 0.0; };
	Slot slots[3];
	slots[0].gen = 1;
	track.start(1, 0);
	int pending = -1;
	bool busy = false;
	a6l_tone::ToneLut16 own16;
	a6l_tone::ToneLutNorm ownNorm;
	a6l_tone::tuningLut(tt, -1, true, ownNorm, own16);
	double ownGainEv = 0.0;

	/* IPA state (Agc) */
	a6l_aeawb::AeFast fast;
	fast.clipBoost = cam.clipBoost;
	a6l_aeawb::AeSettle settle;
	const a6l_tone_ae::Tuning tuning{};
	a6l_tone_ae::State toneState;
	double active = 0.05;		/* exposure x gain decided last, relative */
	std::vector<double> exposure(run.frames + 16, active);
	std::vector<double> wishAt(run.frames + 16, 0.0);	/* DebayerParams::a6lToneGain seen by frame f */

	/* fixed texture quantiles of a normal distribution (Acklam's approximation), enough of them for a smooth histogram */
	constexpr int kSub = 256;
	std::array<double, kSub> z;
	for (int i = 0; i < kSub; i++) {
		const double p = (i + 0.5) / kSub;
		const auto tail = [](double pt) {
			const double q = std::sqrt(-2.0 * std::log(pt));
			return (((((-7.784894002430293e-03 * q - 3.223964580411365e-01) * q - 2.400758277161838) * q - 2.549732539343734) * q +
				 4.374664141464968) * q + 2.938163982698783) /
			       ((((7.784695709041462e-03 * q + 3.224671290700398e-01) * q + 2.445134137142996) * q + 3.754408661907416) * q + 1.0);
		};
		const double q = p - 0.5, r = q * q;
		z[i] = p < 0.02425 ? tail(p) : p > 0.97575 ? -tail(1.0 - p)
			     : (((((-39.6968302866538 * r + 220.946098424521) * r - 275.928510446969) * r + 138.357751867269) * r -
				 30.6647980661472) * r + 2.50662827745924) * q /
				       (((((-54.4760987982241 * r + 161.585836858041) * r - 155.698979859887) * r + 66.8013118877197) * r -
					 13.2806815528857) * r + 1.0);
	}

	std::vector<Scene> scenes(run.frames + 4);
	for (int n = 0; n < run.frames + 2; n++) {
		k.tick(n);
		scenes[n] = run.scene(n, rng);
		const int f = n - 2;	/* user space is two frames behind the kernel's counter */
		if (f < 0)
			continue;

		const Scene &sc = scenes[f];
		const double E = exposure[f];
		const Lut &actual = k.luts[k.genOfFrame[f]];

		/* --- DebayerHwIsp::process(): which LUT made this frame */
		const Lut *believed = &k.luts[1];
		bool either = false;
		if (tone) {
			if (k.genHw != track.hwGen) {
				int slot = pending >= 0 ? pending : track.now;
				for (int i = 0; i < 3; i++)
					if (slots[i].gen == k.genHw && (i == pending || i == track.now))
						slot = i;
				track.observe(k.genHw, k.switchSeq, slot);
				if (pending >= 0 && slots[pending].gen == k.genHw)
					pending = -1;
			}
			const auto which = track.which(f);
			const Slot &slot = slots[which == a6l_tone::LutTrack::Which::Before ? track.before : track.now];
			either = which == a6l_tone::LutTrack::Which::Either;
			believed = &k.luts[slot.gen];
			busy = pending >= 0 || !track.settled(track.hwGen, f);
			if (!either && slot.gen != k.genOfFrame[f])
				res.beliefWrong++;
		}

		/* --- the frame: output codes, statistics */
		const bool statsFrame = f % 4 == 0;
		std::array<double, 64> hist{};
		double clip = 0.0;
		const std::array<float, 256> lin = inverse(believed->norm);
		for (const Patch &p : sc) {
			for (int i = 0; i < kSub; i++) {
				const double v = std::min(1.0, p.radiance * std::exp(p.sigma * z[i]) * E);
				if (v >= 0.999)
					clip += p.share / kSub;
				if (!statsFrame)
					continue;
				const int out8 = static_cast<int>(std::lround(255.0 * render(actual.norm, v)));
				const double l = lin[std::clamp(out8, 0, 255)];
				hist[std::min(63, static_cast<int>(l * 255.0 / 4.0))] += p.share / kSub;
			}
		}
		res.face8.push_back(255.0 * render(actual.norm, std::min(1.0, run.faceRadiance * E)));
		res.clipShare.push_back(clip);
		res.appliedEv.push_back(actual.gainEv);
		res.exposureEv.push_back(std::log2(E));
		if (f > 0 && k.genOfFrame[f] != k.genOfFrame[f - 1]) {
			const double v = std::min(1.0, run.faceRadiance * E);
			res.maxLutStep8 = std::max(res.maxLutStep8, 255.0 * std::abs(render(actual.norm, v) -
										     render(k.luts[k.genOfFrame[f - 1]].norm, v)));
		}

		/* --- DebayerHwIsp::applyParams(): one step of the follower, a LUT when allowed */
		if (tone) {
			const a6l_tone::Follower before = follower;
			follower.step(wishAt[f], f, busy, ft);
			const double gainEv = follower.appliedEv;
			Lut l;
			a6l_tone::ToneLut16 l16;
			a6l_tone::toneLut(gammaExp, contrastExp, toe, true, l.norm, l16, std::exp2(gainEv));
			l.gainEv = gainEv;
			if (l16 != own16) {
				if (follower.mayWrite(f, busy, ft)) {
					k.write(l);
					own16 = l16;
					ownNorm = l.norm;
					ownGainEv = gainEv;
					int slot = 0;
					while (slot < 2 && (slot == track.now || slot == track.before))
						slot++;
					slots[slot].gen = k.genStored;
					slots[slot].gainEv = gainEv;
					pending = slot;
					busy = true;
					follower.wrote(f);
					res.lutFrame.push_back(f);
				} else {
					follower = before;
				}
			}
		}

		/* --- Agc::process() on the statistics of this frame */
		if (!statsFrame)
			continue;
		res.statsFrames++;
		if (either) {
			res.uncertain++;
			continue;
		}
		double samples = 0.0, sum = 0.0;
		constexpr double binWidth = 4.0, black = 0.0;
		for (int i = 0; i < 64; i++) {
			samples += hist[i];
			sum += hist[i] * (i + 0.5) * binWidth;
		}
		const double mean = sum / samples / 255.0;
		const double target = cam.target;
		const double floor = 1.0 / 255.0;
		const double white0 = 1.0;
		double nClip = 0.0;
		for (int i = 0; i < 64; i++)
			if ((i + 0.5) * binWidth / 255.0 >= 0.92 * white0)
				nClip += hist[i];
		const double clipped = nClip / samples;
		const double meanForRatio = a6l_aeawb::aeBoostedMean(mean, clipped, white0, fast);
		const double meanRatio = target / std::max(meanForRatio, floor);
		double ratio = meanRatio;
		double quantile = a6l_tone_ae::quantile(hist, cam.quantile, black, binWidth);
		if (clipped >= 1.0 - cam.quantile)
			quantile = std::max(quantile, white0 * fast.clipBoost);
		const double highlightRatio = cam.highlightTarget * white0 / std::max(quantile, floor);
		if (highlightRatio < ratio)
			ratio = std::max(highlightRatio, meanRatio * std::exp2(-cam.maxCut));
		if (tone) {
			const double plainRatio = target / std::max(mean, floor);
			double limit = highlightRatio;
			if (meanForRatio > mean)
				limit = std::min(limit, meanRatio);
			a6l_tone_ae::Input in;
			in.meanRatio = plainRatio;
			in.highlightRatio = limit;
			in.highlightClipped = quantile >= white0;
			in.baseCut = cam.maxCut;
			in.appliedEv = believed->gainEv;	/* SwIspStats::a6lToneGain */
			in.median = a6l_tone_ae::quantile(hist, 0.5, black, binWidth);
			in.mean = mean;
			in.again = 1.0;
			in.percent = run.tonePercent;
			const a6l_tone_ae::Decision d = a6l_tone_ae::decide(tuning, in, toneState);
			ratio = d.ratio;
			const double ev = d.smoothedEv;
			for (size_t i = f + 2; i < wishAt.size(); i++)
				wishAt[i] = std::exp2(ev);
		}
		/* Agc::updateFast() */
		const double effective = target / ratio;
		const double meanEv = std::log2(std::max(mean, 1e-6));
		if (a6l_aeawb::aeSettling(settle, f, meanEv, fast))
			continue;
		settle.pending = false;
		const double errorEv = std::log2(target / std::max(effective, 1e-6));
		const double step = a6l_aeawb::aeStep(errorEv, fast);
		if (step == 0.0)
			continue;
		const double next = std::clamp(active * std::exp2(step), 1e-5, 64.0);
		const double applied = std::log2(next / active);
		active = next;
		if (std::abs(applied) >= 0.02)
			settle = { true, applied, meanEv, static_cast<uint32_t>(f) };
		for (size_t i = f + 4; i < exposure.size(); i++)
			exposure[i] = active;
	}
	(void)ownNorm;
	(void)ownGainEv;
	return res;
}

static double avg(const std::vector<double> &v, int a, int b)
{
	double s = 0;
	for (int i = a; i < b; i++)
		s += v[i];
	return s / std::max(1, b - a);
}

static double lo(const std::vector<double> &v, int a, int b)
{
	return *std::min_element(v.begin() + a, v.begin() + b);
}

static double hi(const std::vector<double> &v, int a, int b)
{
	return *std::max_element(v.begin() + a, v.begin() + b);
}

/* direction changes of a series, counting only swings of at least `min` */
static int reversals(const std::vector<double> &v, int a, int b, double min)
{
	int n = 0, dir = 0;
	double ext = v[a];
	for (int i = a + 1; i < b; i++) {
		if (dir >= 0 && v[i] > ext)
			ext = v[i], dir = dir == 0 && v[i] - v[a] >= min ? 1 : dir;
		else if (dir <= 0 && v[i] < ext)
			ext = v[i], dir = dir == 0 && v[a] - v[i] >= min ? -1 : dir;
		else if (dir > 0 && ext - v[i] >= min)
			dir = -1, ext = v[i], n++;
		else if (dir < 0 && v[i] - ext >= min)
			dir = 1, ext = v[i], n++;
	}
	return n;
}

static int lutsIn(const Result &r, int a, int b)
{
	int n = 0;
	for (int f : r.lutFrame)
		n += f >= a && f < b;
	return n;
}

/* ---------------------------------------------------------------- scenes */
static double jitter(std::mt19937 &rng, double sigma)
{
	std::normal_distribution<double> n(0.0, sigma);
	return std::exp(n(rng));
}

/* a room lit from inside: reference surface (a face) 1.0, darker and lighter things around it */
static Scene room(double roomShare, std::mt19937 &rng, double noise)
{
	return {
		{ roomShare * 0.30, 1.0 * jitter(rng, noise), 0.25 },
		{ roomShare * 0.40, 0.6 * jitter(rng, noise), 0.45 },
		{ roomShare * 0.20, 1.8 * jitter(rng, noise), 0.35 },
		{ roomShare * 0.10, 0.2 * jitter(rng, noise), 0.40 },
	};
}

/* window share: 0 until t0, grows to `share` by t1, stays until t2, gone by t3 (frames) */
static double ramp(int f, int t0, int t1, int t2, int t3, double share)
{
	if (f <= t0 || f >= t3)
		return 0.0;
	if (f < t1)
		return share * (f - t0) / double(t1 - t0);
	if (f <= t2)
		return share;
	return share * (t3 - f) / double(t3 - t2);
}

int main()
{
	constexpr int fps = 30;
	printf("A6L round 2 tone simulation: frames at %d fps, statistics every 4th frame\n", fps);

	/*
	 * S1 main camera, desk -> window -> desk. From 3 s to 5 s a window (40x the room, as a day-lit window against
	 * a lamp-lit room) comes to cover 35 %% of the frame, stays until 15 s, is gone by 17 s.
	 */
	const auto s1 = [](double noise) {
		return [noise](int f, std::mt19937 &rng) {
			const double w = ramp(f, 90, 150, 450, 510, 0.35);
			Scene s = room(1.0 - w, rng, noise);
			if (w > 0.0) {
				s.push_back({ w * 0.7, 40.0 * jitter(rng, noise), 0.5 });
				s.push_back({ w * 0.3, 12.0 * jitter(rng, noise), 0.5 });
			}
			return s;
		};
	};
	Run r1{ &kMain, 100, s1(0.01), 1.0, 780 };
	const Result on1 = simulate(r1);
	r1.tonePercent = 0;
	const Result off1 = simulate(r1);
	printf("\nS1 main, desk -> window (3..5 s) -> desk (15..17 s). Reference surface output code / share of the frame\n"
	       "at the sensor's white level / exposure EV / tone gain EV:\n   t     today              tone\n");
	for (int t = 2; t <= 25; t++) {
		const int f = std::min(t * fps, 779);
		printf("  %2d s  %5.1f %4.1f%% %+5.2f     %5.1f %4.1f%% %+5.2f %4.2f\n", t, off1.face8[f], 100 * off1.clipShare[f],
		       off1.exposureEv[f] - off1.exposureEv[80], on1.face8[f], 100 * on1.clipShare[f],
		       on1.exposureEv[f] - on1.exposureEv[80], on1.appliedEv[f]);
	}
	const double deskOn = avg(on1.face8, 60, 88), deskOff = avg(off1.face8, 60, 88);
	const double holdOn = avg(on1.face8, 360, 450), holdOff = avg(off1.face8, 360, 450);
	const double clipOn = avg(on1.clipShare, 360, 450), clipOff = avg(off1.clipShare, 360, 450);
	printf("  desk %.1f / %.1f; in front of the window (35 %% of the frame) the room is at %.1f (today) -> %.1f (tone);\n"
	       "  share of the frame at the white level %.1f%% -> %.1f%%\n", deskOff, deskOn, holdOff, holdOn, 100 * clipOff, 100 * clipOn);
	printf("  LUTs loaded: %zu; statistics frames left out around a switch: %u of %u; frames with a wrong belief: %u\n",
	       on1.lutFrame.size(), on1.uncertain, on1.statsFrames, on1.beliefWrong);
	check(std::abs(deskOn - deskOff) < 1.0, "S1 the desk alone looks the same with the switch on (%.1f / %.1f)", deskOn, deskOff);
	check(holdOn >= holdOff + 30.0, "S1 in front of the window the room is brighter than today (%.1f -> %.1f codes)", holdOff, holdOn);
	check(on1.beliefWrong == 0, "S1 no statistics frame was linearised with another LUT than the one that made it");
	const double dipOn = lo(on1.face8, 90, 450), dipOff = lo(off1.face8, 90, 450);
	check(dipOn >= dipOff - 3.0, "S1 while the window comes in the room never gets darker than today (lowest %.1f, today %.1f)", dipOn, dipOff);
	check(dipOn >= holdOn - 6.0, "S1 and never more than 6 codes under where it ends up (lowest %.1f, ends at %.1f)", dipOn, holdOn);
	const double flashOn = hi(on1.face8, 450, 780), flashOff = hi(off1.face8, 450, 780);
	check(flashOn <= std::max(flashOff, deskOn) + 12.0, "S1 when the window leaves the room does not flash bright (highest %.1f, today %.1f, desk %.1f)",
	      flashOn, flashOff, deskOn);
	check(on1.maxLutStep8 <= 5.0, "S1 one LUT switch moves the reference surface by at most %.1f codes (limit 5)", on1.maxLutStep8);
	check(std::abs(avg(on1.face8, 720, 780) - deskOn) < 3.0 && avg(on1.appliedEv, 720, 780) < 0.05,
	      "S1 back at the desk the curve is back (tone gain %.2f EV, %.1f codes)", avg(on1.appliedEv, 720, 780), avg(on1.face8, 720, 780));

	/* S2 front camera: a face in front of a lamp, held for 20 s with hand movement */
	const auto s2 = [](int f, std::mt19937 &rng) {
		static double drift = 0.0;
		if (f == 0)
			drift = 0.0;
		std::normal_distribution<double> n(0.0, 0.004);
		drift = std::clamp(drift * 0.98 + n(rng), -0.08, 0.08);
		const double lamp = 0.05 * (1.0 + drift * 4.0);
		Scene s = {
			{ 0.25, 1.0 * jitter(rng, 0.015), 0.25 },	/* the face */
			{ 0.63 - lamp, 0.7 * jitter(rng, 0.015), 0.5 },
			{ 0.12, 4.0 * jitter(rng, 0.015), 0.5 },	/* wall lit by the lamp */
			{ lamp, 80.0, 0.3 },
		};
		return s;
	};
	Run r2{ &kFront, 100, s2, 1.0, 720 };
	const Result on2 = simulate(r2);
	r2.tonePercent = 0;
	const Result off2 = simulate(r2);
	Run r2n{ &kFront, 0, [](int, std::mt19937 &rng) { return room(1.0, rng, 0.015); }, 1.0, 300 };
	const Result ref2 = simulate(r2n);
	const double faceRef = avg(ref2.face8, 200, 300);
	const double faceOn = avg(on2.face8, 420, 720), faceOff = avg(off2.face8, 420, 720);
	printf("\nS2 front, face in front of a lamp (5 %% of the frame, wall around it), 24 s. The same face without the lamp: %.1f.\n"
	       "  today %.1f codes, tone %.1f codes; tone gain %.2f EV, exposure %+.2f EV against today\n",
	       faceRef, faceOff, faceOn, avg(on2.appliedEv, 420, 720), avg(on2.exposureEv, 420, 720) - avg(off2.exposureEv, 420, 720));
	check(faceOn >= faceOff + 15.0, "S2 the face is clearly brighter than today (%.1f -> %.1f codes, %.1f without the lamp)", faceOff, faceOn, faceRef);
	check(faceOn <= faceRef + 12.0, "S2 and not brighter than without the lamp by more than 12 codes (%.1f / %.1f)", faceOn, faceRef);
	const int luts2 = lutsIn(on2, 420, 720);
	const double pp2 = hi(on2.face8, 420, 720) - lo(on2.face8, 420, 720), pp2off = hi(off2.face8, 420, 720) - lo(off2.face8, 420, 720);
	const int rev2 = reversals(on2.appliedEv, 420, 720, 0.02);
	printf("  steady 14..24 s: LUTs %d, tone gain turns %d, face peak to peak %.1f codes (today %.1f)\n", luts2, rev2, pp2, pp2off);
	check(luts2 <= 6, "S2 steady with hand movement: %d LUTs in 10 s (limit 6)", luts2);
	check(rev2 <= 2, "S2 the tone gain changes direction %d times in 10 s (limit 2)", rev2);
	check(pp2 <= pp2off + 6.0, "S2 the face moves %.1f codes peak to peak, today %.1f (limit today + 6)", pp2, pp2off);
	check(on2.maxLutStep8 <= 5.0, "S2 one LUT switch moves the face by at most %.1f codes (limit 5)", on2.maxLutStep8);
	check(on2.beliefWrong == 0, "S2 no statistics frame was linearised with another LUT than the one that made it");

	/*
	 * S3 main: steady in front of a moderately bright window (8x the room, 20 %% of the frame) for 30 s, with
	 * 3 %% noise on every surface and on the window's size: cut, lift and exposure term in their working range.
	 */
	const auto s3 = [](int, std::mt19937 &rng) {
		const double w = 0.20 * jitter(rng, 0.03);
		Scene s = room(1.0 - w, rng, 0.03);
		s.push_back({ w * 0.6, 8.0 * jitter(rng, 0.03), 0.5 });
		s.push_back({ w * 0.4, 3.0 * jitter(rng, 0.03), 0.5 });
		return s;
	};
	Run r3{ &kMain, 100, s3, 1.0, 900 };
	const Result on3 = simulate(r3);
	r3.tonePercent = 0;
	const Result off3 = simulate(r3);
	const int luts3 = lutsIn(on3, 300, 900), rev3 = reversals(on3.appliedEv, 300, 900, 0.02);
	const double pp3 = hi(on3.face8, 300, 900) - lo(on3.face8, 300, 900), pp3off = hi(off3.face8, 300, 900) - lo(off3.face8, 300, 900);
	printf("\nS3 main, steady in front of a window 8x the room over 20 %% of the frame, 3 %% noise on every surface and on\n"
	       "the window's size, 10..30 s: room %.1f codes (today %.1f), tone gain %.2f EV, LUTs %d, tone gain turns %d,\n"
	       "  room peak to peak %.1f codes (today %.1f)\n", avg(on3.face8, 300, 900), avg(off3.face8, 300, 900),
	       avg(on3.appliedEv, 300, 900), luts3, rev3, pp3, pp3off);
	check(avg(on3.appliedEv, 300, 900) > 0.3 && avg(on3.appliedEv, 300, 900) < 1.7, "S3 the tone gain is in its working range (%.2f EV)",
	      avg(on3.appliedEv, 300, 900));
	check(luts3 <= 4, "S3 %d LUTs in 20 s (limit 4)", luts3);
	check(rev3 <= 1, "S3 the tone gain changes direction %d times in 20 s (limit 1)", rev3);
	check(pp3 <= pp3off + 6.0, "S3 the room moves %.1f codes peak to peak, today %.1f (limit today + 6)", pp3, pp3off);

	/* S4 main: a bright area whose size swings round the highlight quantile (0.2 .. 0.9 %% of the frame), 2 s period */
	const auto s4 = [](int f, std::mt19937 &rng) {
		const double w = 0.0055 + 0.0035 * std::sin(f * 2.0 * M_PI / 60.0);
		Scene s = room(1.0 - w, rng, 0.01);
		s.push_back({ w, 60.0, 0.2 });
		return s;
	};
	Run r4{ &kMain, 100, s4, 1.0, 900 };
	const Result on4 = simulate(r4);
	r4.tonePercent = 0;
	const Result off4 = simulate(r4);
	const double pp4 = hi(on4.face8, 300, 900) - lo(on4.face8, 300, 900), pp4off = hi(off4.face8, 300, 900) - lo(off4.face8, 300, 900);
	const int rev4 = reversals(on4.face8, 300, 900, 8.0), rev4off = reversals(off4.face8, 300, 900, 8.0);
	printf("\nS4 main, a light whose size swings round the highlight quantile every 2 s, 10..30 s:\n"
	       "  room peak to peak %.1f codes (today %.1f); swings of 8 codes or more: %d (today %d), of 4 codes or more: %d\n"
	       "  (today %d); LUTs %d, largest step of the room by one LUT switch %.1f codes\n", pp4, pp4off, rev4, rev4off,
	       reversals(on4.face8, 300, 900, 4.0), reversals(off4.face8, 300, 900, 4.0), lutsIn(on4, 300, 900), on4.maxLutStep8);
	check(pp4 <= pp4off + 4.0, "S4 the room moves %.1f codes peak to peak, today %.1f (limit today + 4)", pp4, pp4off);
	check(rev4 <= rev4off + 2, "S4 swings of the room of 8 codes or more: %d, today %d (limit today + 2)", rev4, rev4off);
	check(on4.maxLutStep8 <= 5.0, "S4 one LUT switch moves the room by at most %.1f codes (limit 5)", on4.maxLutStep8);

	/*
	 * S5 main: a moderately bright window (8x the room) whose share of the frame wanders between 8 and 32 %% for
	 * 40 s (somebody moving the phone about): cut, lift and exposure term are all in their working range.
	 */
	const auto s5 = [](int f, std::mt19937 &rng) {
		static double w = 0.2, v = 0.0;
		if (f == 0)
			w = 0.2, v = 0.0;
		std::normal_distribution<double> n(0.0, 0.0012);
		v = 0.97 * v + n(rng);
		w = std::clamp(w + v, 0.08, 0.32);
		if (w <= 0.08 || w >= 0.32)
			v = 0.0;
		Scene s = room(1.0 - w, rng, 0.02);
		s.push_back({ w * 0.6, 8.0 * jitter(rng, 0.02), 0.5 });
		s.push_back({ w * 0.4, 3.0 * jitter(rng, 0.02), 0.5 });
		return s;
	};
	Run r5{ &kMain, 100, s5, 1.0, 1200 };
	const Result on5 = simulate(r5);
	r5.tonePercent = 0;
	const Result off5 = simulate(r5);
	const int luts5 = lutsIn(on5, 150, 1200), rev5 = reversals(on5.appliedEv, 150, 1200, 0.02);
	const double pp5 = hi(on5.face8, 150, 1200) - lo(on5.face8, 150, 1200), pp5off = hi(off5.face8, 150, 1200) - lo(off5.face8, 150, 1200);
	const int sw5 = reversals(on5.face8, 150, 1200, 8.0), sw5off = reversals(off5.face8, 150, 1200, 8.0);
	const int sw5s = reversals(on5.face8, 150, 1200, 4.0), sw5soff = reversals(off5.face8, 150, 1200, 4.0);
	printf("\nS5 main, a window 8x the room whose share wanders between 8 and 32 %% of the frame, 5..40 s:\n"
	       "  room %.1f codes on average (today %.1f), peak to peak %.1f (today %.1f); swings of 8 codes or more: %d (today %d),\n"
	       "  of 4 codes or more: %d (today %d); LUTs %d (%.1f a second), tone gain %.2f..%.2f EV, turns of the tone gain %d\n",
	       avg(on5.face8, 150, 1200), avg(off5.face8, 150, 1200), pp5, pp5off, sw5, sw5off, sw5s, sw5soff, luts5, luts5 / 35.0,
	       lo(on5.appliedEv, 150, 1200), hi(on5.appliedEv, 150, 1200), rev5);
	check(avg(on5.face8, 150, 1200) >= avg(off5.face8, 150, 1200) + 8.0, "S5 the room is brighter than today (%.1f -> %.1f codes)",
	      avg(off5.face8, 150, 1200), avg(on5.face8, 150, 1200));
	check(pp5 <= pp5off + 4.0, "S5 the room moves %.1f codes peak to peak, today %.1f (limit today + 4)", pp5, pp5off);
	check(sw5 <= sw5off + 5, "S5 swings of the room of 8 codes or more: %d, today %d (limit today + 5)", sw5, sw5off);
	check(luts5 <= 105, "S5 %d LUTs in 35 s (limit three a second on average)", luts5);
	check(on5.maxLutStep8 <= 5.0, "S5 one LUT switch moves the room by at most %.1f codes (limit 5)", on5.maxLutStep8);
	check(on5.beliefWrong == 0, "S5 no statistics frame was linearised with another LUT than the one that made it");

	/*
	 * S6 main: at 3 s a bright window (20x the room, 15 %% of the frame) is in the picture at once (a turn of the
	 * phone, a curtain, a lamp switched on) and stays. The exposure may only go down as far as the curve of the
	 * frames compensates plus highlightMaxCut, so the room goes down to its new level and not below it.
	 */
	const auto s6 = [](int f, std::mt19937 &rng) {
		const double w = f >= 90 ? 0.15 : 0.0;
		Scene s = room(1.0 - w, rng, 0.01);
		if (w > 0.0)
			s.push_back({ w, 20.0 * jitter(rng, 0.01), 0.5 });
		return s;
	};
	Run r6{ &kMain, 100, s6, 1.0, 540 };
	const Result on6 = simulate(r6);
	r6.tonePercent = 0;
	const Result off6 = simulate(r6);
	const double end6 = avg(on6.face8, 480, 540), end6off = avg(off6.face8, 480, 540);
	const double dip6 = lo(on6.face8, 90, 540), dip6off = lo(off6.face8, 90, 540);
	printf("\nS6 main, a window 20x the room over 15 %% of the frame appears at once at 3 s:\n"
	       "  room ends at %.1f codes (today %.1f); lowest on the way %.1f (today %.1f); tone gain %.2f EV, %d LUTs\n",
	       end6, end6off, dip6, dip6off, avg(on6.appliedEv, 480, 540), lutsIn(on6, 90, 540));
	check(end6 >= end6off + 10.0, "S6 the room ends brighter than today (%.1f -> %.1f codes)", end6off, end6);
	check(dip6 >= end6 - 12.0 && dip6 >= end6off, "S6 on the way the room is never more than 12 codes under where it ends, nor under today (lowest %.1f, ends at %.1f, today %.1f)", dip6, end6, end6off);
	check(on6.maxLutStep8 <= 5.0, "S6 one LUT switch moves the room by at most %.1f codes (limit 5)", on6.maxLutStep8);
	check(on6.beliefWrong == 0, "S6 no statistics frame was linearised with another LUT than the one that made it");

	printf("\n%s: %d checks, %d failed\n", fails ? "FAILED" : "PASS", checks, fails);
	return fails ? 1 : 0;
}
