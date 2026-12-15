/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L round 2 (0126): the tone curve follows the scene while streaming.
 *
 * The exposure control (IPA, a6l_tone_ae.h) asks for a tone gain: what it took from the exposure to keep highlights,
 * plus a lift for backlit scenes. The kernel (camss patch 0009) loads a new RGB LUT into the bank the hardware does
 * not read and switches banks, at most once per 200 ms and three frames, and reports which LUT generation the
 * hardware uses since which frame. Two pieces of logic live here, without any libcamera type, so that the host test
 * and the simulation compile them as they are:
 *
 *  - Follower: from the wanted gain to the gain of the next LUT. Small steps (so one step is not seen as a jump), a
 *    dead band and a larger threshold for a change of direction (so a wish that wobbles does not make the picture
 *    pump), a minimum distance between two LUTs, and never a new LUT while the last one is not in use yet.
 *  - LutTrack: which LUT made a given frame, from the kernel's "ISP LUT State" control and the frame's sequence
 *    number, so that the statistics of every frame are linearised with the curve the frame really went through.
 *    The exposure control therefore never sees the tone curve: curve and exposure do not form a loop.
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <stdint.h>

namespace libcamera {

namespace a6l_tone {

struct FollowTuning {
	double maxEv = 2.0;		/* largest tone gain, EV */
	double deadband = 0.05;		/* EV: smaller differences are left alone */
	double reverse = 0.12;		/* EV: difference needed to turn round */
	double minStep = 0.04;		/* EV per LUT */
	double maxStep = 0.12;
	double stepShare = 1.0 / 3.0;	/* of the remaining difference per LUT */
	unsigned int minInterval = 6;	/* frames between two LUTs (the kernel's guard adds its own wait) */
	double quantum = 1.0 / 64.0;	/* EV grid of the applied gain */
};

struct Follower {
	double appliedEv = 0.0;		/* gain of the last LUT written, EV */
	int lastDir = 0;
	bool written = false;
	uint32_t lastWrite = 0;

	void reset(double ev)
	{
		appliedEv = ev;
		lastDir = 0;
		written = false;
		lastWrite = 0;
	}

	/* A LUT was written for another reason (the base curve changed): the distance rule counts from here */
	void wrote(uint32_t frame)
	{
		written = true;
		lastWrite = frame;
	}

	bool mayWrite(uint32_t frame, bool busy, const FollowTuning &t) const
	{
		return !busy && (!written || frame - lastWrite >= t.minInterval);
	}

	/*
	 * wanted: the gain the exposure control asks for; 0 (or anything that is not a number >= 1) = no wish, keep
	 * the curve. busy: the last LUT written is not certainly in use yet. Returns true when a LUT with the new
	 * appliedEv is to be written now (the caller calls wrote() when that worked, or restores appliedEv).
	 */
	bool step(double wanted, uint32_t frame, bool busy, const FollowTuning &t)
	{
		if (!std::isfinite(wanted) || wanted < 1.0)
			return false;
		double target = std::clamp(std::log2(wanted), 0.0, t.maxEv);
		if (target < t.quantum / 2.0)
			target = 0.0;	/* a wish that fades out (smoothed) means no lift */
		const double err = target - appliedEv;
		const int dir = err > 0.0 ? 1 : -1;
		double need = lastDir != 0 && dir != lastDir ? t.reverse : t.deadband;
		if (target == 0.0 && appliedEv > 0.0 && appliedEv <= t.reverse)
			need = 0.0;	/* the way back to no lift is always finished */
		if (std::abs(err) < need || err == 0.0)
			return false;
		if (!mayWrite(frame, busy, t))
			return false;
		double s = std::clamp(std::abs(err) * t.stepShare, t.minStep, t.maxStep);
		double next = std::abs(err) <= s ? target : appliedEv + dir * s;
		if (t.quantum > 0.0 && next != target)
			next = std::round(next / t.quantum) * t.quantum;
		next = std::clamp(next, 0.0, t.maxEv);
		if (next == appliedEv)
			return false;
		appliedEv = next;
		lastDir = dir;
		return true;
	}
};

/*
 * Which LUT made a frame. The kernel reports {generation stored, generation the hardware was told to use, frame
 * counter at that moment}. A frame's sequence number is the value the counter had before the frame was counted, so
 * (camss-vfe-4-8-isp.h): frames up to that counter were made with the LUT before, frames from counter + 3 on with
 * the new one, the two between with either.
 */
struct LutTrack {
	enum class Which { Before, Now, Either };

	uint32_t hwGen = 0;	/* generation in the hardware as last seen */
	uint32_t switchSeq = 0;	/* frame counter at its bank switch */
	bool switched = false;	/* false: in use since the stream start, there is no "before" */
	int now = 0;		/* the caller's slot of the LUT in use, and of the one before it */
	int before = 0;

	void start(uint32_t gen, int slot)
	{
		hwGen = gen;
		switchSeq = 0;
		switched = false;
		now = before = slot;
	}

	/* A new reading of the kernel state; slot = the caller's slot of generation gen. True when it is a switch. */
	bool observe(uint32_t gen, uint32_t seq, int slot)
	{
		if (gen == hwGen)
			return false;
		before = now;
		now = slot;
		hwGen = gen;
		switchSeq = seq;
		switched = true;
		return true;
	}

	Which which(uint32_t frameSeq) const
	{
		if (!switched || now == before)
			return Which::Now;
		if (frameSeq <= switchSeq)
			return Which::Before;
		if (frameSeq >= switchSeq + 3)
			return Which::Now;
		return Which::Either;
	}

	/* The last LUT written with generation gen is certainly in use for a frame with this sequence number */
	bool settled(uint32_t gen, uint32_t frameSeq) const
	{
		return gen == hwGen && (!switched || frameSeq >= switchSeq + 3);
	}
};

} /* namespace a6l_tone */

} /* namespace libcamera */
