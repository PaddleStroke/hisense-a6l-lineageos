/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Host test of the HAL dataspace rule (patch 0121, src/android/a6l_dataspace.h).
 * Build: tests/run-tests.sh <libcamera source tree with the patches applied>
 */
#include <stdio.h>

#include "a6l_dataspace.h"

using namespace a6l_dataspace;

static int failures, checks;

static void check(const char *name, int32_t got, int32_t want)
{
	checks++;
	if (got != want) {
		failures++;
		printf("FAIL %s: got 0x%x, expected 0x%x\n", name, got, want);
	}
}

int main()
{
	/* Android values, written out again here on purpose (system/graphics-base-v1.0.h, v1.1.h) */
	const int32_t jfif = 0x8c20000;			/* BT601_625 (2 << 16) | SMPTE_170M (3 << 22) | FULL (1 << 27) */
	const int32_t bt709 = 0x10c10000;		/* V0_BT709: BT709 (1 << 16) | SMPTE_170M | LIMITED (2 << 27) */
	const int32_t bt601 = 0x10c20000;		/* V0_BT601_625, limited */
	const uint32_t enc = 0x00010000, tex = 0x00000100, composer = 0x00000800;
	const int out = 0, in = 1, impl = 0x22, ycbcr = 0x23, blob = 0x21;

	check("constant", kJfif, jfif);
	check("encoder stream, BT.709 limited asked", streamDataspace(1, true, out, impl, true, enc, bt709), jfif);
	check("encoder stream, BT.601 limited asked", streamDataspace(1, true, out, impl, true, enc | tex, bt601), jfif);
	check("encoder stream, unknown asked", streamDataspace(1, true, out, impl, true, enc, 0), jfif);
	check("preview stream untouched in mode 1", streamDataspace(1, true, out, impl, true, tex | composer, 0), 0);
	check("preview stream in mode 2", streamDataspace(2, true, out, impl, true, tex | composer, 0), jfif);
	check("switch off", streamDataspace(0, true, out, impl, true, enc, bt709), bt709);
	check("software ISP untouched", streamDataspace(1, false, out, impl, true, enc, bt709), bt709);
	check("YCbCr_420_888 untouched (the application chose its dataspace)", streamDataspace(2, true, out, ycbcr, true, enc, bt709), bt709);
	check("BLOB untouched", streamDataspace(2, true, out, blob, false, 0, jfif), jfif);
	check("input stream untouched", streamDataspace(2, true, in, impl, true, enc, bt709), bt709);
	check("non-NV12 untouched", streamDataspace(2, true, out, impl, false, enc, bt709), bt709);
	printf("%s: dataspace %d checks, %d failed\n", failures ? "FAILED" : "PASS", checks, failures);
	return failures ? 1 : 0;
}
