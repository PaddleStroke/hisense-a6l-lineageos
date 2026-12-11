/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Host test of the ABF noise profile arithmetic of DebayerHwIsp (patch 0123, a6l_abf.h). Expected values are worked
 * by hand in the comments. "test_abf control <gain> <scale>" is used by test_extract.py with the real tables:
 * six regions (gain start, gain end, edge softness, lo0, lo1, hi0, hi1, anchor lo, anchor hi), then 6 x 65 noise
 * values on stdin -> the 72 control values, then the region index and ratio.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a6l_abf.h"

using namespace a6l_abf;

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
	static Tables t;

	if (argc == 4 && !strcmp(argv[1], "control")) {
		for (unsigned int i = 0; i < kSets; i++) {
			Set &s = t.sets[i];
			if (scanf("%f %f %f %f %f %f %f %f %f", &s.gainStart, &s.gainEnd, &s.edgeSoftness, &s.strengthLo[0],
				  &s.strengthLo[1], &s.strengthHi[0], &s.strengthHi[1], &s.anchorLo, &s.anchorHi) != 9)
				return 2;
		}
		for (unsigned int i = 0; i < kSets; i++)
			for (unsigned int k = 0; k < kBins; k++)
				if (scanf("%f", &t.sets[i].noiseStd[k]) != 1)
					return 2;
		t.valid = plausible(t);
		const float gain = static_cast<float>(atof(argv[2]));
		const Control c = control(t, gain, atoi(argv[3]));
		for (unsigned int i = 0; i < kNpEntries; i++)
			printf("%u%c", c[i], i + 1 == kNpEntries ? '\n' : ' ');
		const Region r = region(t, gain);
		printf("%u %.6f\n", r.index, r.ratio);
		return 0;
	}

	/*
	 * Six regions with gain triggers 1.5-2, 3-4, 5-6, 8-10, 22-26, 36-44.
	 * Region 1: softness 1.5, lo {0.75, 0.5}, hi {0.9, 0.5}, anchors 160 / 226, noise std of bin k = k.
	 * Region 2: softness 2.5, lo {0.25, 0.5}, hi {0.5, 1.0}, anchors 160 / 224, noise std = 3 k.
	 * Regions 3-5: softness 3, lo = hi = 0.2, anchors 100 / 200, noise std = 10 k. Region 6: the same, std 100 k.
	 */
	static const float start[kSets] = { 1.5f, 3, 5, 8, 22, 36 }, end[kSets] = { 2, 4, 6, 10, 26, 44 };
	for (unsigned int i = 0; i < kSets; i++) {
		Set &s = t.sets[i];
		s.gainStart = start[i];
		s.gainEnd = end[i];
		s.edgeSoftness = i == 0 ? 1.5f : i == 1 ? 2.5f : 3.0f;
		s.strengthLo[0] = i == 0 ? 0.75f : i == 1 ? 0.25f : 0.2f;
		s.strengthLo[1] = i < 2 ? 0.5f : 0.2f;
		s.strengthHi[0] = i == 0 ? 0.9f : i == 1 ? 0.5f : 0.2f;
		s.strengthHi[1] = i == 0 ? 0.5f : i == 1 ? 1.0f : 0.2f;
		s.anchorLo = i < 2 ? 160 : 100;
		s.anchorHi = i == 0 ? 226 : i == 1 ? 224 : 200;
		for (unsigned int k = 0; k < kBins; k++)
			s.noiseStd[k] = k * (i == 0 ? 1.0f : i == 1 ? 3.0f : i == 5 ? 100.0f : 10.0f);
	}
	check("tables plausible", plausible(t), 1);
	t.valid = true;

	/* region choice (abf48.c:1524-1548) */
	struct { float gain; unsigned int index; float ratio; } rc[] = {
		{ 1.0f, 0, 0 }, { 1.5f, 0, 0 }, { 1.75f, 0, 0.5f }, { 2.0f, 1, 0 }, { 2.9f, 1, 0 }, { 3.5f, 1, 0.5f },
		{ 9.5f, 3, 0.75f }, { 24.0f, 4, 0.5f }, { 30.0f, 5, 0 }, { 40.0f, 5, 0 }, { 500.0f, 5, 0 },
	};
	for (const auto &c : rc) {
		const Region r = region(t, c.gain);
		check("region index", r.index, c.index);
		check("region ratio", r.ratio, c.ratio, 1e-6);
	}

	/* gain 1.0: region 1 as it is. Bin 8: 8 x 1.5 = 12 -> Q5 384. Weights 0.75 -> 192, 0.5 -> 128, 0.9 -> 230 */
	Control c = control(t, 1.0f, 100);
	check("g1 bin 0", c[0], 0);
	check("g1 bin 8", c[8], 384);
	check("g1 bin 64", c[64], 64 * 1.5 * 32);
	check("g1 lo GrGb", c[kNpLoGrGb], 192);
	check("g1 lo RB", c[kNpLoRb], 128);
	check("g1 hi GrGb", c[kNpHiGrGb], 230);
	check("g1 hi RB", c[kNpHiRb], 128);
	check("g1 anchor lo", c[kNpAnchorLo], 160);
	check("g1 anchor hi", c[kNpAnchorHi], 226);
	check("g1 valid", c[kNpValid], 1);

	/*
	 * gain 1.75: half of region 1, half of region 2. Softness 2.0; bin 8: (8 + 24) / 2 = 16, x 2 = 32 -> 1024.
	 * lo GrGb 0.5 -> 128; hi GrGb 0.7 -> 179.2 -> 179; hi RB 0.75 -> 192; anchor hi 225.
	 */
	c = control(t, 1.75f, 100);
	check("g1.75 bin 8", c[8], 1024);
	check("g1.75 lo GrGb", c[kNpLoGrGb], 128);
	check("g1.75 hi GrGb", c[kNpHiGrGb], 179);
	check("g1.75 hi RB", c[kNpHiRb], 192);
	check("g1.75 anchor hi", c[kNpAnchorHi], 225);
	/* the user scale multiplies the noise std: 50 % -> bin 8 = 512; weights unchanged */
	c = control(t, 1.75f, 50);
	check("g1.75 scale 50 bin 8", c[8], 512);
	check("g1.75 scale 50 lo GrGb", c[kNpLoGrGb], 128);

	/* gain 2.5: region 2. Bin 8: 24 x 2.5 = 60 -> 1920. hi RB 1.0 -> 256 */
	c = control(t, 2.5f, 100);
	check("g2.5 bin 8", c[8], 1920);
	check("g2.5 lo GrGb", c[kNpLoGrGb], 64);
	check("g2.5 hi RB", c[kNpHiRb], 256);

	/* gain 100: the last region. Bin 1: 100 x 3 = 300 -> 9600; bin 64: 6400 x 3 x 32 = 614400 -> limit 65535 */
	c = control(t, 100.0f, 100);
	check("g100 bin 1", c[1], 9600);
	check("g100 bin 64 limited", c[64], 65535);
	check("g100 anchor lo", c[kNpAnchorLo], 100);

	/* no tables: all 0 = "no profile" for the kernel */
	Tables none;
	c = control(none, 4.0f, 100);
	unsigned int sum = 0;
	for (uint16_t v : c)
		sum += v;
	check("no tables: empty control", sum, 0);

	/* gain steps of 1/8 stop: 2.0 -> 8; 2.8 -> 8 x 1.4854 = 11.9 -> 12, back to 2^1.5 = 2.828 */
	check("step 1.0", gainStep(1.0f), 0);
	check("step 0.5", gainStep(0.5f), 0);
	check("step NaN", gainStep(std::nanf("")), 0);
	check("step 2.0", gainStep(2.0f), 8);
	check("step 2.8", gainStep(2.8f), 12);
	check("step gain 12", stepGain(12), 2.828427, 1e-5);

	/* tables that cannot be right are refused */
	Tables bad = t;
	bad.sets[1].gainStart = 1.8f;	/* starts before region 1 ends */
	check("overlapping regions refused", plausible(bad), 0);
	bad = t;
	bad.sets[2].strengthLo[0] = 1.5f;
	check("weight above 1 refused", plausible(bad), 0);

	printf("%s: abf %d checks, %d failed\n", failures ? "FAILED" : "PASS", checks, failures);
	return failures ? 1 : 0;
}
