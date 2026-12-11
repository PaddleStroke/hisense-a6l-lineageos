/* SPDX-License-Identifier: GPL-2.0 */
/*
 * A6L VFE 4.8 adaptive Bayer filter (abf48): the arithmetic of the noise profile control (patch 0007). Integer, no
 * kernel services, so that tests/test_isp.c runs the same code on the build host.
 *
 * Checked against the Qualcomm camera stack for this VFE (mm-camera2 media-controller/modules/isp2):
 *   hw/abf/abf48/abf48.c
 *     564-565  bb = 13: the table holds 2^13 / (noise std x edge softness)
 *     691-697  per intensity bin: clamp, x edge softness, Round(2^13 / product), a product of 0 gives 2^13
 *     512-540  noise_std_lut_gen(): 64 entries, base = min(value, 511) in [8:0], |next - this| (at most 511) in
 *              [17:9]                                                                      -> isp48_np_lut()
 *     700-711  noise-preserve anchors: anchor_lo at most 1023, anchor_hi = anchor_lo + 1 when equal, gap at most 1023
 *     712-719  lo_grgb = Round(256 x filter_strength_lo[0]), lo_rb = ... lo[1], the same for hi, at most 256
 *     720-760  slope and shift: the largest shift i = 10..0 for which ((hi - lo) << i) / gap is at most 256 (at
 *              least -256 when hi < lo), slope = Round(((hi - lo) << i) / gap)                -> isp48_np_preserve()
 *   hw/abf/abf48/abf48_reg.h
 *     143-163  ISP_ABF34_NoisePrsvCfg: word 0 anchor_lo [9:0], anchor_gap [25:16]; words 1 (GrGb) and 2 (RB):
 *              lo [8:0], slope [21:12], shift [27:24]
 *     65-68    table base and delta limits 511
 *
 * The control carries what stock's abf48 has after it interpolated two tuning regions for the current gain (user
 * space does that part): 65 products "noise std x edge softness" in Q5 and the noise-preserve numbers.
 */
#ifndef QC_MSM_CAMSS_VFE_4_8_ISP_ABF_H
#define QC_MSM_CAMSS_VFE_4_8_ISP_ABF_H

#include "camss-vfe-4-8-isp.h"		/* A6L_ISP_NP_* */

#define ISP48_NP_Q		32	/* the products are Q5 */
#define ISP48_NP_ONE		8192	/* abf48.c:565 */
#define ISP48_NP_BASE_MAX	511	/* abf48.h:66 */
#define ISP48_NP_PRSV_MAX	256	/* abf48.h:40 */

static inline u32 isp48_np_div_round(u32 a, u32 b)
{
	return (a + b / 2) / b;
}

/* The 64 table words of a profile */
static inline void isp48_np_lut(const u16 *np, u32 *lut)
{
	u32 v[A6L_ISP_NP_STD_ENTRIES];
	unsigned int i;

	for (i = 0; i < A6L_ISP_NP_STD_ENTRIES; i++) {
		u32 p = np[A6L_ISP_NP_STD + i];
		u32 x = p ? isp48_np_div_round(ISP48_NP_ONE * ISP48_NP_Q, p) : ISP48_NP_ONE;

		v[i] = x > ISP48_NP_BASE_MAX ? ISP48_NP_BASE_MAX : x;
	}
	for (i = 0; i < A6L_ISP_NP_STD_ENTRIES - 1; i++) {
		u32 d = v[i + 1] > v[i] ? v[i + 1] - v[i] : v[i] - v[i + 1];

		lut[i] = v[i] | (d << 9);	/* d is at most 511 because both values are */
	}
}

/* One noise-preserve word (GrGb or RB) from the weights below (lo) and above (hi) the anchors, 9uQ8 */
static inline u32 isp48_np_preserve_word(u32 lo, u32 hi, u32 gap)
{
	u32 diff, slope = 0;
	int i;

	if (lo > ISP48_NP_PRSV_MAX)
		lo = ISP48_NP_PRSV_MAX;
	if (hi > ISP48_NP_PRSV_MAX)
		hi = ISP48_NP_PRSV_MAX;
	diff = hi >= lo ? hi - lo : lo - hi;
	for (i = 10; i >= 0; i--) {
		if ((diff << i) / gap <= 256) {
			slope = isp48_np_div_round(diff << i, gap);
			break;
		}
	}
	if (i < 0)
		i = 0;
	if (hi < lo)
		slope = (0U - slope) & 0x3ff;	/* the 10-bit field holds the negative slope */
	return lo | (slope << 12) | ((u32)i << 24);
}

/* The three noise-preserve words (0x640, 0x644, 0x648) of a profile */
static inline void isp48_np_preserve(const u16 *np, u32 *words)
{
	u32 lo = np[A6L_ISP_NP_ANCHOR_LO], hi = np[A6L_ISP_NP_ANCHOR_HI], gap;

	if (lo > 1023)
		lo = 1023;
	if (hi <= lo)
		hi = lo + 1;
	gap = hi - lo;
	if (gap > 1023)
		gap = 1023;
	words[0] = lo | (gap << 16);
	words[1] = isp48_np_preserve_word(np[A6L_ISP_NP_LO_GRGB], np[A6L_ISP_NP_HI_GRGB], gap);
	words[2] = isp48_np_preserve_word(np[A6L_ISP_NP_LO_RB], np[A6L_ISP_NP_HI_RB], gap);
}

#endif /* QC_MSM_CAMSS_VFE_4_8_ISP_ABF_H */
