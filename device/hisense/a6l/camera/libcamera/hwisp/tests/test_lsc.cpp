/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Host test of the lens shading arithmetic of DebayerHwIsp (patch 0122, a6l_lsc.h). Expected values are worked
 * by hand in the comments. "test_lsc mesh <level> <strength>" is used by test_extract.py with the real tables:
 * 884 normal + 884 low-light gains on stdin -> the control mesh (Q12) and the frame gain.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a6l_lsc.h"

using namespace a6l_lsc;

static int failures, checks;

static void check(const char *name, double got, double want, double tol = 0.0)
{
	checks++;
	if (std::fabs(got - want) > tol) {
		failures++;
		printf("FAIL %s: got %.6f, expected %.6f\n", name, got, want);
	}
}

int main(int argc, char **argv)
{
	static Tables t;
	static Control m;

	if (argc == 4 && !strcmp(argv[1], "mesh")) {
		for (unsigned int i = 0; i < 2 * kEntries; i++) {
			double v;
			if (scanf("%lf", &v) != 1)
				return 2;
			(i < kEntries ? t.normal[i] : t.lowLight[i - kEntries]) = static_cast<float>(v);
		}
		t.valid = t.hasLowLight = true;
		controlMesh(t, atoi(argv[2]), atoi(argv[3]), m);
		for (unsigned int i = 0; i < kEntries; i++)
			printf("%u%c", m[i], i + 1 == kEntries ? '\n' : ' ');
		printf("%.6f\n", frameGain(t, m));
		return 0;
	}

	/* weight of the normal mesh, low light from gain 8 to 12, 8 steps: 9 -> 1 - 1/4 = 0.75 -> 6; 10.3 -> 0.425 -> 3 */
	check("level below start", normalLevel(1.0f, 8.0f, 12.0f), 8);
	check("level at start", normalLevel(8.0f, 8.0f, 12.0f), 8);
	check("level gain 9", normalLevel(9.0f, 8.0f, 12.0f), 6);
	check("level gain 10.3", normalLevel(10.3f, 8.0f, 12.0f), 3);
	check("level at end", normalLevel(12.0f, 8.0f, 12.0f), 0);
	check("level above end", normalLevel(40.0f, 8.0f, 12.0f), 0);
	check("level without points", normalLevel(40.0f, 0.0f, 0.0f), 8);
	check("level with equal points", normalLevel(40.0f, 8.0f, 8.0f), 8);

	/* normal: R 3.0, Gr 2.0 on the first 110 points and 1.0 on the other 111, Gb 2.0, B 9.0; low light 1.5 everywhere */
	for (unsigned int i = 0; i < kPoints; i++) {
		t.normal[i] = 3.0f;
		t.normal[kPoints + i] = i < 110 ? 2.0f : 1.0f;
		t.normal[2 * kPoints + i] = 2.0f;
		t.normal[3 * kPoints + i] = 9.0f;
	}
	t.lowLight.fill(1.5f);
	t.valid = t.hasLowLight = true;

	controlMesh(t, kLevels, 100, m);
	check("normal R = 3.0 -> 12288", m[0], 12288);
	check("normal Gr first half 2.0 -> 8192", m[kPoints], 8192);
	check("normal Gr second half 1.0 -> 4096", m[kPoints + 220], 4096);
	check("normal B 9.0 clamps to 32767", m[3 * kPoints], 32767);
	/*
	 * frame gain, green channels: before = 110 / 2 + 111 + 221 / 2 = 276.5; after (applied = normal) = 442
	 * -> 442 / 276.5 = 1.598553
	 */
	check("frame gain full", frameGain(t, m), 1.598553, 2e-6);

	/* strength 50: gains 1 + (g - 1) / 2: R 2.0, Gr 1.5 / 1.0, Gb 1.5; after = 110 x 0.75 + 111 + 221 x 0.75 = 359.25 */
	controlMesh(t, kLevels, 50, m);
	check("half strength R -> 8192", m[0], 8192);
	check("half strength Gr -> 6144", m[kPoints], 6144);
	check("frame gain half", frameGain(t, m), 359.25 / 276.5, 2e-6);

	/* weight 2/8: R = 3 x 0.25 + 1.5 x 0.75 = 1.875 -> 7680; Gr = 2 x 0.25 + 1.125 = 1.625 -> 6656 */
	controlMesh(t, 2, 100, m);
	check("low-light blend R", m[0], 7680);
	check("low-light blend Gr", m[kPoints], 6656);
	controlMesh(t, 0, 100, m);
	check("full low light", m[100], 6144);

	/* no low-light mesh: the weight is ignored; strength 0 or no tables: all 1.0 */
	t.hasLowLight = false;
	controlMesh(t, 0, 100, m);
	check("no low-light mesh: normal", m[0], 12288);
	controlMesh(t, kLevels, 0, m);
	check("strength 0 is unity", isUnity(m), 1);
	check("frame gain of unity", frameGain(t, m), 1.0, 2e-6);
	controlMesh(Tables(), kLevels, 100, m);
	check("no tables is unity", isUnity(m), 1);
	check("frame gain without tables", frameGain(Tables(), m), 1.0);

	/* 0125: a gain that is not a number is normal light (lround of it is undefined); infinite is low light */
	check("level for NaN gain", normalLevel(std::nanf(""), 8.0f, 12.0f), kLevels);
	check("level for infinite gain", normalLevel(INFINITY, 8.0f, 12.0f), 0);
	check("level for -infinite gain", normalLevel(-INFINITY, 8.0f, 12.0f), kLevels);

	/*
	 * 0125: the mesh is sent only to a kernel that says its switch is on; the statistics are divided only when the
	 * kernel reports the block on in the running stream (state bits of camss 0008).
	 */
	const uint32_t allowed = kStateLscAllowed, run = kStateStreaming | kStateLscAllowed | kStateLscOn;
	check("send: all fine", sendMesh(true, 100, true, allowed), 1);
	check("send: no tables", sendMesh(false, 100, true, allowed), 0);
	check("send: switch 0", sendMesh(true, 0, true, allowed), 0);
	check("send: kernel without the state control", sendMesh(true, 100, false, allowed), 0);
	check("send: state read failed, value ignored", sendMesh(true, 100, false, 0xffffffff), 0);
	check("send: kernel switch 0", sendMesh(true, 100, true, kStateStreaming | kStateLscOn | kStateLscLive), 0);

	Applied a = applied(true, true, run, true, true, 1.6f);
	check("applied: on", a.on, 1);
	check("applied: not live without the kernel bit", a.live, 0);
	check("applied: statistics / mesh gain", a.statsGain, 1.6, 1e-6);
	a = applied(true, true, run | kStateLscLive, true, true, 1.6f);
	check("applied: live", a.on && a.live, 1);
	a = applied(true, true, run | kStateLscLive, true, false, 1.6f);
	check("applied: lsc.live 0 -> not live", a.on && !a.live, 1);
	check("applied: lsc.live 0 keeps the compensation", a.statsGain, 1.6, 1e-6);
	a = applied(true, true, run, false, true, 1.6f);
	check("applied: lsc.ae 0 -> on, no compensation", a.on && a.statsGain == 1.0f, 1);
	/* every way the correction can be absent: nothing is divided */
	a = applied(true, true, kStateStreaming | kStateLscAllowed, true, true, 1.6f);
	check("kernel did not turn the block on: off", a.on || a.live, 0);
	check("kernel did not turn the block on: no compensation", a.statsGain, 1.0);
	a = applied(true, true, kStateStreaming, true, true, 1.6f);
	check("kernel switch 0: no compensation", a.on || a.statsGain != 1.0f, 0);
	a = applied(true, false, run | kStateLscLive, true, true, 1.6f);
	check("state not readable: no compensation", a.on || a.statsGain != 1.0f, 0);
	a = applied(true, true, kStateLscAllowed | kStateLscOn | kStateLscLive, true, true, 1.6f);
	check("not streaming: no compensation", a.on || a.statsGain != 1.0f, 0);
	a = applied(false, true, run | kStateLscLive, true, true, 1.6f);
	check("all-1.0 mesh sent (another camera's stream state): no compensation", a.on || a.statsGain != 1.0f, 0);
	a = applied(true, true, run, true, true, std::nanf(""));
	check("mesh gain not a number: on, no compensation", a.on && a.statsGain == 1.0f, 1);
	a = applied(true, true, run, true, true, 0.8f);
	check("mesh gain below 1: no compensation", a.statsGain, 1.0);

	printf("%s: lsc %d checks, %d failed\n", failures ? "FAILED" : "PASS", checks, failures);
	return failures ? 1 : 0;
}
