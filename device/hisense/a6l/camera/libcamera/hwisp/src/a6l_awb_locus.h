/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L 0124: white balance held to the stock tuning's reference points (simple IPA, Awb).
 *
 * The stock tuning lists, per camera, the sensor's R/G and B/G for a grey surface under twelve illuminants
 * (<tuning>_stock.yaml, section "awb", written by hwisp/tools/extract_stock_tuning.py). Seven of them make the
 * line of real light sources from cold to warm: D75, D65, D50, cool white, TL84, A, Horizon. The grey-world
 * estimate of the IPA is a point in the same plane (R/G = 1 / red gain, B/G = 1 / blue gain). A scene that is not
 * grey on average (grass, wood, a wall, skin) pushes that point away from the line; real light does not. So the
 * estimate may be at most "tolerance" away from the line (natural-log units, about a relative gain error): a
 * point farther out is pulled back to that distance, towards its nearest point of the line. Points inside are
 * untouched, so ordinary scenes keep the grey-world result exactly.
 *
 * Arithmetic only (no libcamera types): hwisp/tests/test_awb_locus.cpp runs it on the build host.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace a6l_awb {

constexpr unsigned int kStockPoints = 12;
constexpr unsigned int kLocusPoints = 7;
/* places of D75, D65, D50, cool white, TL84, A, Horizon in the stock order (D65, D75, A, TL84, CW, H, D50, ...) */
constexpr std::array<unsigned int, kLocusPoints> kLocusOrder = { 1, 0, 6, 4, 3, 2, 5 };

struct Locus {
	bool valid = false;
	std::array<float, kLocusPoints> x{};	/* ln(R/G), rising */
	std::array<float, kLocusPoints> y{};	/* ln(B/G) */
};

inline Locus makeLocus(const std::vector<double> &rg, const std::vector<double> &bg)
{
	Locus l;

	if (rg.size() != kStockPoints || bg.size() != kStockPoints)
		return l;
	std::array<std::pair<float, float>, kLocusPoints> p;
	for (unsigned int i = 0; i < kLocusPoints; i++) {
		const double r = rg[kLocusOrder[i]], b = bg[kLocusOrder[i]];
		if (!(r > 0.05 && r < 4.0 && b > 0.05 && b < 4.0))
			return l;
		p[i] = { static_cast<float>(std::log(r)), static_cast<float>(std::log(b)) };
	}
	std::sort(p.begin(), p.end());
	for (unsigned int i = 0; i < kLocusPoints; i++) {
		l.x[i] = p[i].first;
		l.y[i] = p[i].second;
	}
	/* cold to warm: R/G must rise from end to end and B/G must fall */
	l.valid = l.x[kLocusPoints - 1] > l.x[0] + 0.1f && l.y[kLocusPoints - 1] < l.y[0] - 0.1f;
	return l;
}

struct Hold {
	float r = 1.0f;		/* red gain */
	float b = 1.0f;		/* blue gain */
	float distance = 0.0f;	/* of the estimate from the line, ln units */
	bool held = false;
};

inline Hold hold(const Locus &l, float gainR, float gainB, float tolerance)
{
	Hold h;

	h.r = gainR;
	h.b = gainB;
	if (!l.valid || !(gainR > 0.0f) || !(gainB > 0.0f) || !(tolerance > 0.0f))
		return h;

	const float ex = -std::log(gainR), ey = -std::log(gainB);
	float best = -1.0f, qx = 0.0f, qy = 0.0f;
	for (unsigned int i = 0; i + 1 < kLocusPoints; i++) {
		const float dx = l.x[i + 1] - l.x[i], dy = l.y[i + 1] - l.y[i];
		const float len2 = dx * dx + dy * dy;
		float t = len2 > 0.0f ? ((ex - l.x[i]) * dx + (ey - l.y[i]) * dy) / len2 : 0.0f;
		t = std::clamp(t, 0.0f, 1.0f);
		const float px = l.x[i] + t * dx, py = l.y[i] + t * dy;
		const float d = std::hypot(ex - px, ey - py);
		if (best < 0.0f || d < best) {
			best = d;
			qx = px;
			qy = py;
		}
	}
	h.distance = best;
	if (best <= tolerance)
		return h;
	const float k = tolerance / best;
	h.r = std::exp(-(qx + (ex - qx) * k));
	h.b = std::exp(-(qy + (ey - qy) * k));
	h.held = true;
	return h;
}

/* <tuning>_hwisp.yaml or <tuning>.yaml -> <tuning>_stock.yaml (the name DebayerHwIsp uses) */
inline std::string stockFile(const std::string &tuningFile)
{
	for (const char *suffix : { "_hwisp.yaml", ".yaml" }) {
		const std::string s = suffix;
		if (tuningFile.size() > s.size() && tuningFile.compare(tuningFile.size() - s.size(), s.size(), s) == 0)
			return tuningFile.substr(0, tuningFile.size() - s.size()) + "_stock.yaml";
	}
	return std::string();
}

/* The IPA module's tuning file, noted by soft_simple.cpp before the algorithms are created */
inline std::string &tuningFile()
{
	static std::string path;
	return path;
}

} /* namespace a6l_awb */
