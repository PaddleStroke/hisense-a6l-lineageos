/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Hisense A6L: contrast-detect autofocus search for the GT9769 VCM (pure logic, no libcamera dependency,
 * host-testable: device/hisense/a6l/camera/af/tests/test_af_search.cpp).
 *
 * The lens is driven in VCM DAC codes (V4L2_CID_FOCUS_ABSOLUTE, 0..1023). The search range comes from the stock
 * calibration: infinity/macro DAC (per-unit OTP in the imx576 module EEPROM, 0x708 flag / 0x709 macro BE16 /
 * 0x70b infinity BE16 / 0x720 checksum) widened by the stock margins (libmmcamera_imx576_hmct_eeprom.so:
 * infinity -0.25, macro +0.05 of the infinity..macro span). Without OTP data the stock actuator tuning
 * (libactuator_gt9769.so: initial_code 227, 400 steps x 1 code) gives 227..627.
 *
 * Search = coarse sweep from infinity to macro (early stop once the curve has clearly passed its peak), then a
 * fine sweep of +-1 coarse step around the best coarse position, then a parabolic fit on the best fine sample and
 * its neighbours. One measurement per call to measure(); the caller moves the lens to target() after each call and
 * must only feed measurements taken after the lens settled at the previous target.
 *
 * A6L round 3 (optional, tuning keys localStep / stableRatio): continuous-AF rescans from a focused position
 * use a local bidirectional hill climb from the current lens position instead of the full sweep, and a
 * triggered rescan first waits until the scene is stable. Every new key defaults to the round-2 behaviour.
 *
 * A6L camera-iq 0108 (optional, every key defaults to the round-3 behaviour): several measurements per position
 * (upper median), parabolic peak fit over coarse + fine samples, one rescan when the fine pass contradicts the coarse
 * peak, AE-step sample rejection, and a smoothed, hysteretic continuous-AF monitor with a measured reference and an
 * optional scene-brightness trigger.
 *
 * A6L camera-iq 0110 (tap to focus): Window / windowMoved() for the AF window logic of af.cpp, resetReference() to
 * re-learn the monitoring reference after the statistics window changed.
 *
 * A6L round 2 (0127, focus measure on every frame): stableSpan (the stability gate compares measurements that many
 * calls apart; 1 = consecutive, as before) and retune() (sample counts changed without touching the search state).
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <stdint.h>
#include <vector>

namespace a6l_af {

struct Tuning {
	int32_t dacMin = 0;
	int32_t dacMax = 1023;
	int32_t infinityDac = 227;
	int32_t macroDac = 627;
	double infinityMargin = -0.25;
	double macroMargin = 0.05;
	unsigned int coarseSteps = 12;	/* coarse intervals over the widened range */
	unsigned int fineSteps = 4;	/* fine samples per coarse step, each side */
	double minContrast = 1e-4;	/* normalised sharpness below this = no texture */
	double minPeakRatio = 1.10;	/* peak / worst coarse sample */
	double stopRatio = 0.70;	/* coarse early stop: 2 samples below stopRatio * peak */
	double rescanDrop = 0.65;	/* continuous: rescan below rescanDrop * focused sharpness */
	double rescanRise = 1.60;	/* ... or above rescanRise * focused sharpness (scene change) */
	unsigned int rescanCount = 3;	/* consecutive measurements before a rescan */
	double macroDioptres = 10.0;	/* dioptres at macroDac (stock OTP macro is measured at 10 cm) */
	double defaultDioptres = 0.2;	/* hyperfocal-ish rest position (f 3.95 mm, f/1.8) */
	/*
	 * A6L round 3 (all defaults = round-2 behaviour):
	 * localStep > 0: a continuous-AF rescan from a focused position climbs locally (bidirectional hill climb
	 * from the current lens position, step localStep DAC, doubled after 2 consecutive gains up to the coarse
	 * step) instead of a full infinity->macro sweep; it falls back to the full sweep after localMaxSteps
	 * measurements or on a flat curve.
	 * stableRatio > 0: a triggered rescan waits until two consecutive measurements differ by less than
	 * stableRatio (the camera stopped moving), at most stableWait measurements.
	 */
	int32_t localStep = 0;
	unsigned int localMaxSteps = 10;
	double localDrop = 0.90;	/* local climb: peak passed once a sample is below localDrop * best */
	double localMinRatio = 1.25;	/* local climb: accepted peak / its lower neighbour, else full sweep */
	double stableRatio = 0.0;
	unsigned int stableWait = 4;
	/*
	 * A6L camera-iq 0108 (all defaults = round-3 behaviour):
	 * samplesCoarse/Fine/Local: measurements per lens position, combined by their upper median (2: max, 3: median).
	 * peakFit: fine pass centred on the parabola through the coarse peak and its neighbours; final position =
	 * least-squares parabola through every coarse + fine sample within one coarse step of the best fine sample.
	 * fineMinRatio > 0: best fine sample < fineMinRatio x coarse peak = outlier coarse peak: one full rescan.
	 * lumaSkipRatio > 0: drop a scan sample whose mean raw green differs from the previous one by more than this
	 * ratio (AE step in progress), at most 2 in a row.
	 * monitorWindow: continuous AF compares the median of the last monitorWindow measurements.
	 * refSamples > 0: monitoring reference = median of the first refSamples measurements at the final position.
	 * rescanHysteresis h: the deviation count only resets inside [drop + h(1 - drop), rise - h(rise - 1)] x ref.
	 * sceneChange > 0: scene brightness (raw green / (exposure x gain)) off its value at the reference by more
	 * than this ratio counts as a deviation.
	 */
	unsigned int samplesCoarse = 1;
	unsigned int samplesFine = 1;
	unsigned int samplesLocal = 1;
	bool peakFit = false;
	double fineMinRatio = 0.0;
	double lumaSkipRatio = 0.0;
	unsigned int monitorWindow = 1;
	unsigned int refSamples = 0;
	double rescanHysteresis = 0.0;
	double sceneChange = 0.0;
	/*
	 * A6L round 2 (0127): the stability gate compares the monitor value with the one stableSpan calls earlier
	 * (1 = the previous call, the behaviour so far). With a measurement on every frame and a median over several
	 * frames, consecutive values are nearly the same number and would always look stable.
	 */
	unsigned int stableSpan = 1;
};

enum class State { Idle, Coarse, Fine, Focused, Failed, Local };

inline const char *stateName(State s)
{
	switch (s) {
	case State::Idle: return "idle";
	case State::Coarse: return "coarse";
	case State::Fine: return "fine";
	case State::Focused: return "focused";
	case State::Failed: return "failed";
	case State::Local: return "local";
	}
	return "?";
}

/* A6L camera-iq 0110: AF window in sensor active-array pixels; w or h == 0 = the default (centre) window */
struct Window {
	int32_t x = 0;
	int32_t y = 0;
	uint32_t w = 0;
	uint32_t h = 0;
	bool valid() const { return w > 0 && h > 0; }
	bool operator==(const Window &o) const
	{
		return valid() == o.valid() && (!valid() || (x == o.x && y == o.y && w == o.w && h == o.h));
	}
	bool operator!=(const Window &o) const { return !(*this == o); }
};

/*
 * A6L camera-iq 0110: a significant window change: set or removed, centre moved by more than half the larger window
 * size in x or y, or area changed by more than 2.25x (1.5x per side). Small jitter (e.g. a tracked face) is not one.
 */
inline bool windowMoved(const Window &from, const Window &to)
{
	if (from.valid() != to.valid())
		return true;
	if (!to.valid())
		return false;
	const double dx = std::fabs((from.x + from.w / 2.0) - (to.x + to.w / 2.0));
	const double dy = std::fabs((from.y + from.h / 2.0) - (to.y + to.h / 2.0));
	const double area = (static_cast<double>(to.w) * to.h) / (static_cast<double>(from.w) * from.h);
	return dx > 0.5 * std::max(from.w, to.w) || dy > 0.5 * std::max(from.h, to.h) || area > 2.25 ||
	       area < 1.0 / 2.25;
}

class Search
{
public:
	Search() { configure(Tuning()); }

	void configure(const Tuning &t)
	{
		t_ = t;
		if (t_.dacMax < t_.dacMin)
			std::swap(t_.dacMin, t_.dacMax);
		if (t_.macroDac <= t_.infinityDac)
			t_.macroDac = t_.infinityDac + 1;
		if (t_.coarseSteps < 2)
			t_.coarseSteps = 2;
		if (t_.fineSteps < 1)
			t_.fineSteps = 1;
		/* A6L camera-iq 0108 */
		t_.samplesCoarse = std::max(1u, t_.samplesCoarse);
		t_.samplesFine = std::max(1u, t_.samplesFine);
		t_.samplesLocal = std::max(1u, t_.samplesLocal);
		t_.monitorWindow = std::max(1u, t_.monitorWindow);
		t_.stableSpan = std::max(1u, t_.stableSpan);	/* A6L round 2 */
		const double span = t_.macroDac - t_.infinityDac;
		lo_ = clamp(static_cast<int32_t>(std::lround(t_.infinityDac + t_.infinityMargin * span)));
		hi_ = clamp(static_cast<int32_t>(std::lround(t_.macroDac + t_.macroMargin * span)));
		if (hi_ <= lo_)
			hi_ = std::min(t_.dacMax, lo_ + 1);
		state_ = State::Idle;
		target_ = defaultDac();
		focusedSharpness_ = 0.0;
		deviations_ = 0;
		waiting_ = 0;
		clearMonitorHistory();
		/* A6L camera-iq 0108 */
		pend_.clear();
		retries_ = 0;
		lastScanLuma_ = -1.0;
		lumaSkips_ = 0;
		resetMonitor();
	}

	/*
	 * A6L round 2 (0127): take the measurement counts of another tuning (how many measurements per position, the
	 * monitoring window, reference, rescan count, stability wait and span) and nothing else. The state of a
	 * running search, the range and the lens position are kept; measurements already collected for the current
	 * position stay.
	 */
	void retune(const Tuning &t)
	{
		t_.samplesCoarse = std::max(1u, t.samplesCoarse);
		t_.samplesFine = std::max(1u, t.samplesFine);
		t_.samplesLocal = std::max(1u, t.samplesLocal);
		t_.monitorWindow = std::max(1u, t.monitorWindow);
		t_.refSamples = t.refSamples;
		t_.rescanCount = t.rescanCount;
		t_.stableWait = t.stableWait;
		t_.stableSpan = std::max(1u, t.stableSpan);
		while (monHist_.size() > t_.stableSpan)
			monHist_.erase(monHist_.begin());
	}

	const Tuning &tuning() const { return t_; }
	unsigned int retries() const { return retries_; }	/* A6L camera-iq 0108 */
	int32_t rangeLow() const { return lo_; }
	int32_t rangeHigh() const { return hi_; }
	State state() const { return state_; }
	int32_t target() const { return target_; }
	bool scanning() const { return state_ == State::Coarse || state_ == State::Fine || state_ == State::Local; }
	double focusedSharpness() const { return focusedSharpness_; }

	int32_t clamp(int32_t dac) const { return std::clamp(dac, t_.dacMin, t_.dacMax); }

	double dacToDioptres(int32_t dac) const
	{
		double d = (dac - t_.infinityDac) * t_.macroDioptres / (t_.macroDac - t_.infinityDac);
		return std::max(0.0, d);
	}

	int32_t dioptresToDac(double dioptres) const
	{
		double dac = t_.infinityDac + std::max(0.0, dioptres) * (t_.macroDac - t_.infinityDac) / t_.macroDioptres;
		return clamp(static_cast<int32_t>(std::lround(dac)));
	}

	double maxDioptres() const { return dacToDioptres(t_.dacMax); }
	int32_t defaultDac() const { return dioptresToDac(t_.defaultDioptres); }

	/* Start a scan; the lens must be moved to target() before the first measurement. */
	void start()
	{
		coarse_.clear();
		fine_.clear();
		coarseStep_ = std::max<int32_t>(1, (hi_ - lo_ + static_cast<int32_t>(t_.coarseSteps) - 1) /
						       static_cast<int32_t>(t_.coarseSteps));
		state_ = State::Coarse;
		target_ = lo_;
		deviations_ = 0;
		waiting_ = 0;
		clearMonitorHistory();
		/* A6L camera-iq 0108 */
		retries_ = 0;
		lastScanLuma_ = -1.0;
		lumaSkips_ = 0;
	}

	/*
	 * A6L round 3: start a local climb around the current lens position, whose sharpness `current` was just
	 * measured (the lens has not moved since). Returns true (target() changed).
	 */
	bool startLocal(double current)
	{
		local_.clear();
		local_.push_back({ target_, std::max(0.0, current) });
		localDir_ = +1;
		localReversed_ = false;
		localGains_ = 0;
		localMisses_ = 0;
		localStepNow_ = std::max<int32_t>(1, t_.localStep);
		deviations_ = 0;
		waiting_ = 0;
		clearMonitorHistory();
		lastScanLuma_ = -1.0;	/* A6L camera-iq 0108 */
		lumaSkips_ = 0;
		state_ = State::Local;
		const int32_t next = std::clamp(target_ + localStepNow_, lo_, hi_);
		if (next == target_) {
			/* at the macro end: climb towards infinity */
			localDir_ = -1;
			localReversed_ = true;
			target_ = std::clamp(target_ - localStepNow_, lo_, hi_);
		} else {
			target_ = next;
		}
		return true;
	}

	/* A6L round 3: keep a focused result (e.g. Auto -> Continuous after a trigger lock): just monitor. */
	void resumeMonitoring()
	{
		deviations_ = 0;
		waiting_ = 0;
		clearMonitorHistory();
		resetMonitor();	/* A6L camera-iq 0108: measure a fresh reference */
	}

	/*
	 * A6L camera-iq 0110: the statistics window changed while monitoring: forget the reference and the pending
	 * deviations, learn a new reference at the current lens position (max(refSamples, 1) measurements, also in
	 * the failed state). The lens does not move.
	 */
	void resetReference()
	{
		deviations_ = 0;
		waiting_ = 0;
		clearMonitorHistory();
		resetMonitor();
		relearn_ = true;
	}

	/* Cancel a scan: keep the lens where it is, back to idle. */
	void cancel()
	{
		if (scanning())
			state_ = State::Idle;
	}

	/* Force idle at a given position (manual mode). */
	void hold(int32_t dac)
	{
		state_ = State::Idle;
		target_ = clamp(dac);
	}

	/*
	 * Feed the sharpness measured at target(). Returns true when target() changed (the caller moves the lens).
	 * Ignored outside a scan. A6L camera-iq 0108: luma = mean raw green above black of the same stats (<= 0:
	 * unknown); a position is only evaluated after samples{Coarse,Fine,Local} accepted measurements.
	 */
	bool measure(double sharpness, double luma = -1.0)
	{
		if (!std::isfinite(sharpness) || sharpness < 0)
			sharpness = 0;
		if (!scanning())
			return false;

		/* A6L camera-iq 0108: drop a sample taken while AE steps (mean raw green jumped), at most 2 in a row */
		if (t_.lumaSkipRatio > 0 && luma > 0) {
			if (lastScanLuma_ > 0 && lumaSkips_ < 2 &&
			    std::fabs(luma / lastScanLuma_ - 1.0) > t_.lumaSkipRatio) {
				lumaSkips_++;
				return false;
			}
			lumaSkips_ = 0;
			lastScanLuma_ = luma;
		}

		/* A6L camera-iq 0108: several measurements per position, combined by their upper median */
		if (pend_.empty() || pendDac_ != target_ || pendState_ != state_) {
			pend_.clear();
			pendDac_ = target_;
			pendState_ = state_;
		}
		pend_.push_back(sharpness);
		if (pend_.size() < samplesNeeded())
			return false;
		sharpness = upperMedian(pend_);
		pend_.clear();

		if (state_ == State::Coarse) {
			coarse_.push_back({ target_, sharpness });
			if (target_ < hi_ && !coarsePassedPeak()) {
				target_ = std::min(hi_, target_ + coarseStep_);
				return true;
			}
			return startFine();
		}

		if (state_ == State::Fine) {
			fine_.push_back({ target_, sharpness });
			if (fineIndex_ + 1 < finePositions_.size()) {
				target_ = finePositions_[++fineIndex_];
				return true;
			}
			return finish();
		}

		if (state_ == State::Local)
			return measureLocal(sharpness);

		return false;
	}

	/*
	 * Continuous AF: feed sharpness while focused. Returns true when a rescan was started (target() = scan start).
	 */
	bool monitor(double sharpness, double scene = -1.0)
	{
		if (state_ != State::Focused && state_ != State::Failed)
			return false;
		if (!std::isfinite(sharpness) || sharpness < 0)
			sharpness = 0;

		/*
		 * A6L camera-iq 0108: reference = median of the first refSamples measurements at the final position.
		 * A6L camera-iq 0110: after resetReference() also in the failed state, and at least one measurement.
		 */
		const size_t refNeeded = relearn_ ? std::max<size_t>(t_.refSamples, 1) : t_.refSamples;
		if ((state_ == State::Focused || relearn_) && refPend_.size() < refNeeded) {
			refPend_.push_back(sharpness);
			if (scene > 0)
				scenePend_.push_back(scene);
			if (refPend_.size() == refNeeded) {
				(state_ == State::Focused ? focusedSharpness_ : failedSharpness_) = upperMedian(refPend_);
				relearn_ = false;
				if (!scenePend_.empty())
					refScene_ = upperMedian(scenePend_);
				const size_t n = std::min<size_t>(refPend_.size(), t_.monitorWindow);
				win_.assign(refPend_.end() - static_cast<std::ptrdiff_t>(n), refPend_.end());
			}
			return false;
		}
		if (refScene_ <= 0 && scene > 0)
			refScene_ = scene;

		/* A6L camera-iq 0108: compare the median of the last monitorWindow measurements */
		win_.push_back(sharpness);
		while (win_.size() > t_.monitorWindow)
			win_.erase(win_.begin());
		const double s = win_.size() > 1 ? upperMedian(win_) : sharpness;

		const double ref = state_ == State::Focused ? focusedSharpness_ : failedSharpness_;
		bool deviates = ref <= 0 ? s > t_.minContrast
					 : (s < ref * t_.rescanDrop || s > ref * t_.rescanRise);
		bool recovered = !deviates;
		if (!deviates && ref > 0 && t_.rescanHysteresis > 0) {
			/* A6L camera-iq 0108: between the trigger and the recovery thresholds the count holds */
			const double h = std::min(t_.rescanHysteresis, 1.0);
			recovered = s >= ref * (t_.rescanDrop + h * (1.0 - t_.rescanDrop)) &&
				    s <= ref * (t_.rescanRise - h * (t_.rescanRise - 1.0));
		}
		if (t_.sceneChange > 0 && scene > 0 && refScene_ > 0 &&
		    std::fabs(std::log(scene / refScene_)) > std::log1p(t_.sceneChange)) {
			/* A6L camera-iq 0108: lasting scene brightness change (pan, light switched) */
			deviates = true;
			recovered = false;
		}
		if (deviations_ >= t_.rescanCount && t_.stableRatio > 0) {
			/* A6L round 3: rescan pending, wait for the scene to settle (camera stopped moving) */
			if (recovered) {
				/* back to the focused value (shake / brief occlusion): no rescan */
				deviations_ = 0;
				waiting_ = 0;
				noteMonitor(s);
				return false;
			}
			if (!deviates) {
				noteMonitor(s);	/* A6L camera-iq 0108: hysteresis band, keep pending */
				return false;
			}
			const bool stable = lastMonitor_ >= 0 &&
					    std::fabs(s - lastMonitor_) <
						    t_.stableRatio * std::max({ s, lastMonitor_, 1e-12 });
			noteMonitor(s);
			if (!stable && ++waiting_ <= t_.stableWait)
				return false;
		} else {
			const double prev = lastMonitor_;
			deviations_ = deviates ? deviations_ + 1 : (recovered ? 0 : deviations_);
			noteMonitor(s);
			if (deviations_ < t_.rescanCount)
				return false;
			if (t_.stableRatio > 0) {
				/* the deviating measurements already agree: the scene is settled, scan now */
				const bool stable = prev >= 0 &&
						    std::fabs(s - prev) <
							    t_.stableRatio * std::max({ s, prev, 1e-12 });
				if (!stable) {
					waiting_ = 0;
					return false;
				}
			}
		}
		if (t_.localStep > 0 && state_ == State::Focused)
			return startLocal(s);
		start();
		return true;
	}

	struct Sample {
		int32_t dac;
		double sharpness;
	};
	const std::vector<Sample> &coarseSamples() const { return coarse_; }
	const std::vector<Sample> &fineSamples() const { return fine_; }
	const std::vector<Sample> &localSamples() const { return local_; }

private:
	/* A6L camera-iq 0108: upper median (n = 1: the value, 2: the larger, 3: the median) */
	static double upperMedian(std::vector<double> v)
	{
		std::sort(v.begin(), v.end());
		return v.empty() ? 0.0 : v[v.size() / 2];
	}

	unsigned int samplesNeeded() const
	{
		switch (state_) {
		case State::Coarse: return t_.samplesCoarse;
		case State::Fine: return t_.samplesFine;
		case State::Local: return t_.samplesLocal;
		default: return 1;
		}
	}

	/* A6L round 2 (0127): lastMonitor_ = the monitor value stableSpan - 1 calls before the latest, -1 if none */
	void noteMonitor(double s)
	{
		monHist_.push_back(s);
		while (monHist_.size() > t_.stableSpan)
			monHist_.erase(monHist_.begin());
		lastMonitor_ = monHist_.size() == t_.stableSpan ? monHist_.front() : -1.0;
	}

	void clearMonitorHistory()
	{
		monHist_.clear();
		lastMonitor_ = -1.0;
	}

	void resetMonitor()
	{
		relearn_ = false;	/* A6L camera-iq 0110 */
		win_.clear();
		refPend_.clear();
		scenePend_.clear();
		refScene_ = -1.0;
	}

	/*
	 * A6L camera-iq 0108: vertex of the least-squares parabola through every coarse and fine sample within one
	 * coarse step of `centre` (samples at the same position averaged), limited to the sampled interval. False
	 * without 3 distinct positions or without a maximum.
	 */
	bool fitPeak(int32_t centre, double &pos) const
	{
		std::vector<int32_t> xs;
		std::vector<double> ys;
		std::vector<int> ns;
		const auto add = [&](const Sample &s) {
			if (std::abs(s.dac - centre) > coarseStep_)
				return;
			for (size_t i = 0; i < xs.size(); i++) {
				if (xs[i] == s.dac) {
					ys[i] += s.sharpness;
					ns[i]++;
					return;
				}
			}
			xs.push_back(s.dac);
			ys.push_back(s.sharpness);
			ns.push_back(1);
		};
		for (const auto &s : coarse_)
			add(s);
		for (const auto &s : fine_)
			add(s);
		if (xs.size() < 3)
			return false;

		const double scale = std::max<int32_t>(1, coarseStep_);
		double m[5] = {}, r[3] = {};
		double umin = 1e9, umax = -1e9;
		for (size_t i = 0; i < xs.size(); i++) {
			const double u = (xs[i] - centre) / scale, y = ys[i] / ns[i];
			umin = std::min(umin, u);
			umax = std::max(umax, u);
			double p = 1.0;
			for (int k = 0; k < 5; k++) {
				m[k] += p;
				if (k < 3)
					r[k] += p * y;
				p *= u;
			}
		}
		/* normal equations of y = c0 + c1 u + c2 u^2, Cramer's rule */
		const auto det3 = [](double a, double b, double c, double d, double e, double f, double g, double h,
				     double i) { return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g); };
		const double det = det3(m[0], m[1], m[2], m[1], m[2], m[3], m[2], m[3], m[4]);
		if (std::fabs(det) < 1e-12)
			return false;
		const double c1 = det3(m[0], r[0], m[2], m[1], r[1], m[3], m[2], r[2], m[4]) / det;
		const double c2 = det3(m[0], m[1], r[0], m[1], m[2], r[1], m[2], m[3], r[2]) / det;
		if (!(c2 < 0))
			return false;
		pos = centre + std::clamp(-c1 / (2 * c2), umin, umax) * scale;
		return true;
	}

	size_t localBest() const
	{
		size_t best = 0;
		for (size_t i = 1; i < local_.size(); i++)
			if (local_[i].sharpness > local_[best].sharpness)
				best = i;
		return best;
	}

	/* nearest measured neighbours of the best local sample, -1 if none on that side */
	void localNeighbours(size_t best, int &left, int &right) const
	{
		left = right = -1;
		const int32_t x = local_[best].dac;
		for (size_t i = 0; i < local_.size(); i++) {
			const int32_t d = local_[i].dac;
			if (d < x && (left < 0 || d > local_[left].dac))
				left = static_cast<int>(i);
			if (d > x && (right < 0 || d < local_[right].dac))
				right = static_cast<int>(i);
		}
	}

	bool measureLocal(double sharpness)
	{
		local_.push_back({ target_, sharpness });
		const size_t best = localBest();
		const bool improved = best == local_.size() - 1;
		const double peak = local_[best].sharpness;

		if (local_.size() > t_.localMaxSteps + 1) {
			/* no peak within the local budget: full sweep */
			start();
			return true;
		}

		int left, right;
		localNeighbours(best, left, right);
		if (left >= 0 && right >= 0 && !improved)
			return finishLocal();	/* best position bracketed on both sides */

		if (improved) {
			localGains_++;
			localMisses_ = 0;
			const int32_t coarse = std::max<int32_t>(1, (hi_ - lo_ + static_cast<int32_t>(t_.coarseSteps) - 1) /
								     static_cast<int32_t>(t_.coarseSteps));
			if (localGains_ >= 2)
				localStepNow_ = std::min(coarse, localStepNow_ * 2);
		} else {
			localMisses_++;
			localGains_ = 0;
			if (local_.size() == 2 && !localReversed_) {
				/* the first probe got worse: try the other side of the start position */
				localReversed_ = true;
				localDir_ = -localDir_;
				const int32_t next = std::clamp(local_[0].dac + localDir_ * localStepNow_, lo_, hi_);
				if (next == local_[0].dac)
					return finishLocal();
				target_ = next;
				return true;
			}
			if (sharpness < t_.localDrop * peak || localMisses_ >= 2)
				return finishLocal();
		}

		const int32_t next = std::clamp(target_ + localDir_ * localStepNow_, lo_, hi_);
		if (next == target_)
			return finishLocal();	/* range end */
		target_ = next;
		return true;
	}

	bool finishLocal()
	{
		const size_t best = localBest();
		const double peak = local_[best].sharpness;
		if (peak < t_.minContrast) {
			/* flat: let the full sweep decide (it fails properly on a textureless scene) */
			start();
			return true;
		}

		double pos = local_[best].dac;
		int left, right;
		localNeighbours(best, left, right);
		/*
		 * Accept only a real peak: measured on both sides (or at a range end) and clearly above its lower
		 * neighbour (minPeakRatio). A climb that stalled on the flat tail of a far-away peak falls back to
		 * the full sweep.
		 */
		const int32_t bdac = local_[best].dac;
		const bool atEnd = bdac == lo_ || bdac == hi_;
		double lowSide = peak, highSide = 0.0;
		for (int i : { left, right }) {
			if (i < 0)
				continue;
			lowSide = std::min(lowSide, local_[i].sharpness);
			highSide = std::max(highSide, local_[i].sharpness);
		}
		if ((!atEnd && (left < 0 || right < 0)) || peak < lowSide * t_.localMinRatio ||
		    peak < highSide * 1.02) {
			start();
			return true;
		}
		if (left >= 0 && right >= 0) {
			/* vertex of the parabola through three (possibly non-uniform) samples */
			const double x1 = local_[left].dac, y1 = local_[left].sharpness;
			const double x2 = local_[best].dac, y2 = peak;
			const double x3 = local_[right].dac, y3 = local_[right].sharpness;
			const double den = (x1 - x2) * (x1 - x3) * (x2 - x3);
			const double a = (x3 * (y2 - y1) + x2 * (y1 - y3) + x1 * (y3 - y2)) / den;
			const double b = (x3 * x3 * (y1 - y2) + x2 * x2 * (y3 - y1) + x1 * x1 * (y2 - y3)) / den;
			if (a < 0)
				pos = std::clamp(-b / (2 * a), x1, x3);
		}
		const int32_t old = target_;
		target_ = clamp(static_cast<int32_t>(std::lround(pos)));
		state_ = State::Focused;
		focusedSharpness_ = peak;
		deviations_ = 0;
		resetMonitor();	/* A6L camera-iq 0108 */
		return target_ != old;
	}

	bool coarsePassedPeak() const
	{
		if (coarse_.size() < 4)
			return false;
		double peak = 0;
		size_t peakIdx = 0;
		for (size_t i = 0; i < coarse_.size(); i++)
			if (coarse_[i].sharpness > peak) {
				peak = coarse_[i].sharpness;
				peakIdx = i;
			}
		if (peak < t_.minContrast || peakIdx + 2 >= coarse_.size())
			return false;
		const size_t n = coarse_.size();
		return coarse_[n - 1].sharpness < t_.stopRatio * peak &&
		       coarse_[n - 2].sharpness < t_.stopRatio * peak;
	}

	bool startFine()
	{
		size_t best = 0;
		for (size_t i = 1; i < coarse_.size(); i++)
			if (coarse_[i].sharpness > coarse_[best].sharpness)
				best = i;

		double worst = coarse_[0].sharpness;
		for (const auto &s : coarse_)
			worst = std::min(worst, s.sharpness);

		const double peak = coarse_[best].sharpness;
		if (peak < t_.minContrast || peak < worst * t_.minPeakRatio)
			return fail(peak);

		int32_t centre = coarse_[best].dac;
		coarsePeak_ = peak;	/* A6L camera-iq 0108 */
		if (t_.peakFit && best > 0 && best + 1 < coarse_.size()) {
			/* A6L camera-iq 0108: centre the fine pass on the parabola through the coarse peak */
			const double a = coarse_[best - 1].sharpness, c = coarse_[best + 1].sharpness;
			const double den = a - 2 * peak + c;
			if (den < 0) {
				const double off = std::clamp(0.5 * (a - c) / den, -0.5, 0.5);
				centre = std::clamp(static_cast<int32_t>(std::lround(centre + off * coarseStep_)),
						    lo_, hi_);
			}
		}
		const int32_t fstep = std::max<int32_t>(1, coarseStep_ / static_cast<int32_t>(t_.fineSteps));
		finePositions_.clear();
		for (int32_t p = centre - coarseStep_ + fstep; p < centre + coarseStep_; p += fstep) {
			int32_t c = std::clamp(p, lo_, hi_);
			if (finePositions_.empty() || finePositions_.back() != c)
				finePositions_.push_back(c);
		}
		fine_.clear();
		/* the coarse peak itself is re-measured in the fine pass (same direction of approach) */
		fineIndex_ = 0;
		state_ = State::Fine;
		target_ = finePositions_[0];
		return true;
	}

	bool finish()
	{
		size_t best = 0;
		for (size_t i = 1; i < fine_.size(); i++)
			if (fine_[i].sharpness > fine_[best].sharpness)
				best = i;
		const double peak = fine_[best].sharpness;
		if (peak < t_.minContrast)
			return fail(peak);

		/* A6L camera-iq 0108: the fine pass contradicts the coarse peak (outlier): one full rescan */
		if (t_.fineMinRatio > 0 && retries_ == 0 && peak < t_.fineMinRatio * coarsePeak_) {
			start();
			retries_ = 1;
			return true;
		}

		double pos = fine_[best].dac;
		double fitted;
		if (t_.peakFit && fitPeak(fine_[best].dac, fitted)) {
			pos = fitted;	/* A6L camera-iq 0108 */
		} else if (best > 0 && best + 1 < fine_.size()) {
			/* parabola through (x-1, a) (x, b) (x+1, c) on a uniform grid */
			const double a = fine_[best - 1].sharpness, b = peak, c = fine_[best + 1].sharpness;
			const double h = (fine_[best + 1].dac - fine_[best - 1].dac) / 2.0;
			const double den = a - 2 * b + c;
			if (den < 0) {
				double off = 0.5 * (a - c) / den * h;
				pos += std::clamp(off, -h, h);
			}
		}
		const int32_t old = target_;
		target_ = clamp(static_cast<int32_t>(std::lround(pos)));
		state_ = State::Focused;
		focusedSharpness_ = peak;
		deviations_ = 0;
		resetMonitor();	/* A6L camera-iq 0108 */
		return target_ != old;
	}

	bool fail(double peak)
	{
		const int32_t old = target_;
		target_ = defaultDac();
		state_ = State::Failed;
		failedSharpness_ = peak;
		focusedSharpness_ = 0;
		deviations_ = 0;
		resetMonitor();	/* A6L camera-iq 0108 */
		return target_ != old;
	}

	Tuning t_;
	int32_t lo_ = 0, hi_ = 0;
	int32_t coarseStep_ = 1;
	State state_ = State::Idle;
	int32_t target_ = 0;
	double focusedSharpness_ = 0;
	double failedSharpness_ = 0;
	unsigned int deviations_ = 0;
	std::vector<Sample> coarse_, fine_;
	std::vector<int32_t> finePositions_;
	size_t fineIndex_ = 0;
	/* A6L round 3 */
	std::vector<Sample> local_;
	int32_t localDir_ = 1;
	int32_t localStepNow_ = 1;
	bool localReversed_ = false;
	unsigned int localGains_ = 0;
	unsigned int localMisses_ = 0;
	unsigned int waiting_ = 0;
	double lastMonitor_ = -1.0;
	std::vector<double> monHist_;	/* A6L round 2: the last stableSpan monitor values */
	/* A6L camera-iq 0108 */
	std::vector<double> pend_;
	int32_t pendDac_ = -1;
	State pendState_ = State::Idle;
	unsigned int retries_ = 0;
	double coarsePeak_ = 0.0;
	double lastScanLuma_ = -1.0;
	unsigned int lumaSkips_ = 0;
	std::vector<double> win_, refPend_, scenePend_;
	double refScene_ = -1.0;
	bool relearn_ = false;	/* A6L camera-iq 0110: resetReference() pending */
};

} /* namespace a6l_af */
