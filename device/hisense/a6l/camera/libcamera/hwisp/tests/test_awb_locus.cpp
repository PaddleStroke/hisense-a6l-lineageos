/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Host test of the white balance hold of the simple IPA (patch 0124, a6l_awb_locus.h). Expected values are worked by
 * hand in the comments. "test_awb_locus hold <tolerance>" is used by test_extract.py with the real reference
 * points: 12 R/G, 12 B/G, then pairs of red and blue gains on stdin -> per pair: red gain, blue gain, distance, held.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a6l_awb_locus.h"

using namespace a6l_awb;

static int failures, checks;

static void check(const char *name, double got, double want, double tol = 0.0)
{
	checks++;
	if (!(std::fabs(got - want) <= tol)) {
		failures++;
		printf("FAIL %s: got %.6f, expected %.6f\n", name, got, want);
	}
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "hold")) {
		std::vector<double> rg(kStockPoints), bg(kStockPoints);
		for (double &v : rg)
			if (scanf("%lf", &v) != 1)
				return 2;
		for (double &v : bg)
			if (scanf("%lf", &v) != 1)
				return 2;
		const Locus l = makeLocus(rg, bg);
		printf("%d\n", l.valid ? 1 : 0);
		float r, b;
		while (scanf("%f %f", &r, &b) == 2) {
			const Hold h = hold(l, r, b, static_cast<float>(atof(argv[2])));
			printf("%.6f %.6f %.6f %d\n", h.r, h.b, h.distance, h.held ? 1 : 0);
		}
		return 0;
	}

	/*
	 * A line in the (ln R/G, ln B/G) plane: D75 (-1.2, 0), D65 (-1, -0.2), D50 (-0.8, -0.4), CW (-0.6, -0.8),
	 * TL84 (-0.5, -0.7), A (-0.3, -1), Horizon (0, -1.4); given in the stock order D65, D75, A, TL84, CW, H, D50
	 * and five more entries that are not part of the line.
	 */
	const double px[kStockPoints] = { -1.0, -1.2, -0.3, -0.5, -0.6, 0.0, -0.8, -0.5, -0.9, -0.7, -0.3, -0.3 };
	const double py[kStockPoints] = { -0.2, 0.0, -1.0, -0.7, -0.8, -1.4, -0.4, -0.7, -0.3, -0.5, -1.0, -1.0 };
	std::vector<double> rg, bg;
	for (unsigned int i = 0; i < kStockPoints; i++) {
		rg.push_back(std::exp(px[i]));
		bg.push_back(std::exp(py[i]));
	}
	const Locus l = makeLocus(rg, bg);
	check("line valid", l.valid, 1);
	check("coldest point first (D75)", l.x[0], -1.2, 1e-6);
	check("its B/G", l.y[0], 0.0, 1e-6);
	check("fourth point is cool white", l.x[3], -0.6, 1e-6);
	check("warmest point last (Horizon)", l.y[6], -1.4, 1e-6);

	/* 1. grey under D65: gains e^1.0 and e^0.2, exactly on the line */
	Hold h = hold(l, std::exp(1.0f), std::exp(0.2f), 0.1f);
	check("on the line: distance", h.distance, 0.0, 1e-5);
	check("on the line: not held", h.held, 0);
	check("on the line: red gain kept", h.r, std::exp(1.0), 1e-5);

	/*
	 * 2. 0.3 off the middle of D75-D65. The segment runs along (1, -1) / sqrt 2, its normal is (1, 1) / sqrt 2;
	 * middle (-1.1, -0.1); estimate = middle + 0.3 x normal = (-0.88787, 0.11213). Tolerance 0.1: pulled to
	 * middle + 0.1 x normal = (-1.02929, -0.02929) -> red gain e^1.02929 = 2.79907, blue gain e^0.02929 = 1.02972.
	 */
	h = hold(l, std::exp(0.88787f), std::exp(-0.11213f), 0.1f);
	check("off the line: distance", h.distance, 0.3, 1e-4);
	check("off the line: held", h.held, 1);
	check("off the line: red gain", h.r, 2.79907, 2e-4);
	check("off the line: blue gain", h.b, 1.02972, 1e-4);
	/* the result is at the tolerance: with a slightly larger one it is left alone */
	Hold again = hold(l, h.r, h.b, 0.1001f);
	check("result sits at the tolerance", again.distance, 0.1, 1e-4);
	check("result not held again", again.held, 0);

	/* 3. inside the tolerance: untouched */
	h = hold(l, std::exp(1.1f - 0.035355f), std::exp(0.1f - 0.035355f), 0.1f);
	check("inside: distance 0.05", h.distance, 0.05, 1e-4);
	check("inside: not held", h.held, 0);

	/*
	 * 4. warmer than Horizon by 0.3 in R/G: estimate (0.3, -1.4). The foot on A-Horizon lies beyond the end
	 * (t = 0.34 / 0.25), so the nearest point is Horizon itself; pulled to (0.1, -1.4): red gain e^-0.1 = 0.904837,
	 * blue gain e^1.4 = 4.0552.
	 */
	h = hold(l, std::exp(-0.3f), std::exp(1.4f), 0.1f);
	check("beyond the warm end: distance", h.distance, 0.3, 1e-4);
	check("beyond the warm end: red gain", h.r, 0.904837, 1e-4);
	check("beyond the warm end: blue gain", h.b, 4.0552, 5e-4);

	/* 5. switched off, or no reference points: the estimate passes */
	h = hold(l, 3.0f, 3.0f, 0.0f);
	check("tolerance 0: red gain kept", h.r, 3.0);
	check("tolerance 0: not held", h.held, 0);
	h = hold(Locus(), 3.0f, 3.0f, 0.1f);
	check("no line: blue gain kept", h.b, 3.0);

	/* 6. reference points that cannot be right are refused */
	check("11 points refused", makeLocus(std::vector<double>(11, 0.5), std::vector<double>(11, 0.5)).valid, 0);
	std::vector<double> swapped = bg;
	std::swap(swapped[1], swapped[5]);	/* B/G of D75 and Horizon exchanged: the line would rise */
	check("B/G rising with R/G refused", makeLocus(rg, swapped).valid, 0);
	std::vector<double> zero = rg;
	zero[0] = 0.0;
	check("ratio 0 refused", makeLocus(zero, bg).valid, 0);

	/* 7. name of the stock table file */
	check("name from _hwisp.yaml", stockFile("/v/ipa/imx576_a6l_hwisp.yaml") == "/v/ipa/imx576_a6l_stock.yaml", 1);
	check("name from .yaml", stockFile("/v/ipa/hi846.yaml") == "/v/ipa/hi846_stock.yaml", 1);
	check("no name from another file", stockFile("tuning.txt").empty(), 1);

	printf("%s: awb locus %d checks, %d failed\n", failures ? "FAILED" : "PASS", checks, failures);
	return failures ? 1 : 0;
}
