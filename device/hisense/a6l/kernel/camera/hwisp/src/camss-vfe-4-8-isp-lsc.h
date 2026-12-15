/* SPDX-License-Identifier: GPL-2.0 */
/*
 * A6L VFE 4.8 lens shading correction (mesh rolloff block, register 0x6BC): the arithmetic only. Integer, no
 * kernel services, so that tests/test_isp.c runs the same code on the build host.
 *
 * Checked against the Qualcomm camera stack for this VFE (mm-camera2 media-controller/modules/isp2):
 *   hw/rolloff/mesh_rolloff44/mesh_rolloff44.c
 *     809-861  mesh_rolloff44_calc_grid_config(): block / subgrid sizes for a CAMIF frame   -> isp48_lsc_grid()
 *     878-927  mesh_rolloff_calc_config(): the grid fields of the config words              -> isp48_lsc_cfg()
 *     48-97, 124-232  extend by one block, resample the tuning mesh onto the hardware grid
 *              (Catmull-Rom inside, bilinear on the border, clamp 1.0 .. 7.9)               -> isp48_lsc_resample()
 *     698-751  mesh_rolloff44_prepare_hw_table(): Q10, 13 bit, R | Gr << 13 and B | Gb << 13 -> isp48_lsc_pack()
 *   hw/rolloff/mesh_rolloff44/include47/mesh_rolloff_reg.h
 *     13-14    0x6BC, 11 words; 57-124 the bit fields (MESH_RollOff_v4_ConfigParams)
 *   hw/rolloff/mesh_rolloff44/mesh_rolloff44.h
 *     30-31    CLAMP_DATA 1024 .. 8191; 53-57 grid limits (16 x 12 blocks, at least 8 x 6)
 *
 * The tuning mesh is the stock one: 17 x 13 gains per colour channel over the full sensor area, row-major. Here it
 * is Q12 (4096 = 1.0). Assumption of this port: the CAMIF frame shows the full sensor area (all A6L sensor modes in
 * use are full-area, binned or not), so the mesh is mapped onto the frame with no crop offset (the stock code's
 * offset_x = offset_y = 0, full size = frame size x scale factor).
 */
#ifndef QC_MSM_CAMSS_VFE_4_8_ISP_LSC_H
#define QC_MSM_CAMSS_VFE_4_8_ISP_LSC_H

#include "camss-vfe-4-8-isp.h"		/* struct isp48_lsc_grid */

#define ISP48_LSC_MESH_W	17
#define ISP48_LSC_MESH_H	13
#define ISP48_LSC_POINTS	(ISP48_LSC_MESH_W * ISP48_LSC_MESH_H)	/* 221 */
#define ISP48_LSC_CHANNELS	4					/* R, Gr, Gb, B */
#define ISP48_LSC_UNITY		4096					/* Q12 */
#define ISP48_LSC_MAX		32767					/* 7.9998 */
#define ISP48_LSC_CFG_WORDS	11
#define ISP48_LSC_EXT_W		(ISP48_LSC_MESH_W + 2)
#define ISP48_LSC_EXT_H		(ISP48_LSC_MESH_H + 2)
#define ISP48_LSC_HW_MIN	1024					/* Q10 1.0 */
#define ISP48_LSC_HW_MAX	8090					/* Q10 7.9 */

/* Grid for a CAMIF frame of camif_w x camif_h Bayer pixels. False: frame too small for the block */
static inline bool isp48_lsc_grid(u32 camif_w, u32 camif_h, struct isp48_lsc_grid *g)
{
	int w = camif_w >> 1, h = camif_h >> 1;
	int level = 4, nx = 16, ny = 12;
	int sgh, sgv, gh, gv, dh, dv;

	if (w < 36 || h < 36 || w > 8192 || h > 8192)
		return false;
	do {
		if (level == 0 && nx <= 8 && ny <= 6)
			return false;
		if (level > 0) {
			level--;
		} else if (nx > 8 && ny > 6) {
			nx -= 4;
			ny -= 3;
			level = 3;
		}
		sgh = (w + nx - 1) / nx;
		sgh = (sgh + (1 << level) - 1) >> level;
		gh = sgh << level;
		dh = gh * nx - w;
		sgv = (h + ny - 1) / ny;
		sgv = (sgv + (1 << level) - 1) >> level;
		gv = sgv << level;
		dv = gv * ny - h;
	} while (sgh < 9 || sgv < 9 || dh >= gh || dv >= gv || gh - (dh + 1) / 2 < 18 || gv - (dv + 1) / 2 < 9 ||
		 sgh - (((dh + 1) / 2) % sgh) < 9);

	/* the register fields: block 11 / 10 bit, subgrid 11 / 10 bit */
	if (gh > 2048 || gv > 1024)
		return false;
	g->level = level;
	g->sgh = sgh;
	g->sgv = sgv;
	g->dh = (dh + 1) >> 1;
	g->dv = (dv + 1) >> 1;
	g->nx = nx;
	g->ny = ny;
	return true;
}

/* The 11 words at 0x6BC. bank = the table bank the block reads. The right-half (dual VFE) words stay 0 */
static inline void isp48_lsc_cfg(const struct isp48_lsc_grid *g, u32 bank, u32 *w)
{
	u32 scale = 1U << g->level;
	u32 xdelta = (1U << 20) / g->sgh;		/* X_DELTA_Q_LEN 20 */
	u32 ydelta = (1U << 20) / g->sgv;
	u32 px = g->dh % g->sgh, py = g->dv % g->sgv;

	/* pixelOffset [11:0] = 0, pcaLutBankSel [16], num_meshgain_h [23:18], num_meshgain_v [29:24] */
	w[0] = (bank ? 1U << 16 : 0) | ((g->nx - 1) & 0x3f) << 18 | ((g->ny - 1) & 0x3f) << 24;
	/* blockWidth [10:0], blockHeight [25:16] */
	w[1] = ((g->sgh * scale - 1) & 0x7ff) | ((g->sgv * scale - 1) & 0x3ff) << 16;
	/* subGridHeight [9:0], subGridYDelta [28:12], interpFactor [31:30] */
	w[2] = ((g->sgv - 1) & 0x3ff) | (ydelta & 0x1ffff) << 12 | (g->level & 3) << 30;
	/* subGridWidth [10:0], subGridXDelta [28:12] */
	w[3] = ((g->sgh - 1) & 0x7ff) | (xdelta & 0x1ffff) << 12;
	w[4] = 0;
	w[5] = 0;
	w[6] = 0;
	/* blockXIndex [5:0], blockYIndex [11:6], yDeltaAccum [31:12] */
	w[7] = ((g->dh / (g->sgh * scale)) & 0x3f) | ((g->dv / (g->sgv * scale)) & 0x3f) << 6 |
	       ((ydelta * py) & 0xfffff) << 12;
	/* PixelXIndex [10:0], PixelYIndex [21:12], subGridXIndex [26:24], subGridYIndex [30:28] */
	w[8] = (px & 0x7ff) | (py & 0x3ff) << 12 | ((g->dh / g->sgh) & 7) << 24 | ((g->dv / g->sgv) & 7) << 28;
	w[9] = 0;
	w[10] = 0;
}

/* Twice the Catmull-Rom weights for the fraction s (Q12), Q12: the four always add up to 8192 */
static inline void isp48_lsc_cubic(s32 s, s32 *c)
{
	s32 s2 = (s * s + 2048) >> 12;
	s32 s3 = (s2 * s + 2048) >> 12;

	c[0] = -s3 + 2 * s2 - s;
	c[1] = 3 * s3 - 5 * s2 + 2 * 4096;
	c[2] = -3 * s3 + 4 * s2 + s;
	c[3] = s3 - s2;
}

/* Position of grid line i on the extended mesh: integer part and Q12 fraction, kept inside lo .. hi */
static inline void isp48_lsc_pos(int i, u32 pitch, u32 delta, u32 size, int cells, int lo, int hi, int *ip, s32 *frac)
{
	/* (i x pitch - delta) / ((size - 1) / cells) + 1 */
	s64 num = ((s64)i * pitch - delta) * cells + (size - 1);
	s32 den = size - 1;
	s64 q;

	if (num < 0)
		num = 0;
	q = num / den;
	*frac = (s32)(((num - q * den) << 12) / den);
	*ip = (int)q;
	if (*ip < lo) {
		*ip = lo;
		*frac = 0;
	} else if (*ip > hi) {
		*ip = hi;
		*frac = 4096;
	}
}

/*
 * One colour channel: mesh (17 x 13, Q12) -> out ((nx + 1) x (ny + 1) points, row-major, Q10, 1024 .. 8090).
 * ext: scratch of ISP48_LSC_EXT_W x ISP48_LSC_EXT_H words.
 */
static inline void isp48_lsc_resample(const u16 *mesh, u32 camif_w, u32 camif_h, const struct isp48_lsc_grid *g,
				      s32 *ext, u16 *out)
{
	const int W = ISP48_LSC_MESH_W, H = ISP48_LSC_MESH_H, EW = ISP48_LSC_EXT_W;
	u32 w = camif_w >> 1, h = camif_h >> 1;
	u32 gh = g->sgh << g->level, gv = g->sgv << g->level;
	int i, j, k;

	/* the mesh with a border of one cell, extrapolated linearly */
	for (i = 1; i <= H; i++)
		for (j = 1; j <= W; j++)
			ext[i * EW + j] = mesh[(i - 1) * W + (j - 1)];
	for (i = 1; i <= H; i++) {
		ext[i * EW] = 2 * ext[i * EW + 1] - ext[i * EW + 2];
		ext[i * EW + W + 1] = 2 * ext[i * EW + W] - ext[i * EW + W - 1];
	}
	for (j = 1; j <= W; j++) {
		ext[j] = 2 * ext[EW + j] - ext[2 * EW + j];
		ext[(H + 1) * EW + j] = 2 * ext[H * EW + j] - ext[(H - 1) * EW + j];
	}
	ext[0] = 2 * ext[EW + 1] - ext[2 * EW + 2];
	ext[W + 1] = 2 * ext[EW + W] - ext[2 * EW + W - 1];
	ext[(H + 1) * EW] = 2 * ext[H * EW + 1] - ext[(H - 1) * EW + 2];
	ext[(H + 1) * EW + W + 1] = 2 * ext[H * EW + W] - ext[(H - 1) * EW + W - 1];

	for (i = 0; i <= (int)g->ny; i++) {
		for (j = 0; j <= (int)g->nx; j++) {
			bool border = i == 0 || j == 0 || i == (int)g->ny || j == (int)g->nx;
			int ix, iy;
			s32 fx, fy;
			s64 v;

			isp48_lsc_pos(j, gh, g->dh, w, W - 1, border ? 0 : 1, border ? W : W - 1, &ix, &fx);
			isp48_lsc_pos(i, gv, g->dv, h, H - 1, border ? 0 : 1, border ? H : H - 1, &iy, &fy);
			if (border) {
				const s32 *r0 = &ext[iy * EW + ix], *r1 = r0 + EW;
				s64 b0 = (s64)(4096 - fx) * r0[0] + (s64)fx * r0[1];
				s64 b1 = (s64)(4096 - fx) * r1[0] + (s64)fx * r1[1];

				/* Q12 x Q12 x Q12 -> Q10 */
				v = ((4096 - fy) * b0 + fy * b1 + (1LL << 25)) >> 26;
			} else {
				s32 cx[4], cy[4];

				isp48_lsc_cubic(fx, cx);
				isp48_lsc_cubic(fy, cy);
				v = 0;
				for (k = 0; k < 4; k++) {
					const s32 *r = &ext[(iy - 1 + k) * EW + ix - 1];

					v += cy[k] * ((s64)cx[0] * r[0] + (s64)cx[1] * r[1] + (s64)cx[2] * r[2] +
						      (s64)cx[3] * r[3]);
				}
				/* Q12 x Q13 x Q13 -> Q10 */
				v = (v + (1LL << 27)) >> 28;
			}
			if (v < ISP48_LSC_HW_MIN)
				v = ISP48_LSC_HW_MIN;
			else if (v > ISP48_LSC_HW_MAX)
				v = ISP48_LSC_HW_MAX;
			out[i * (g->nx + 1) + j] = (u16)v;
		}
	}
}

/* DMI words: low 13 bits R (or B), next 13 bits Gr (or Gb). Always 221 words, unused points 1.0 */
static inline void isp48_lsc_pack(const u16 *lo, const u16 *hi, unsigned int points, u32 *tbl)
{
	unsigned int i;

	for (i = 0; i < ISP48_LSC_POINTS; i++) {
		u32 a = i < points ? lo[i] : ISP48_LSC_HW_MIN;
		u32 b = i < points ? hi[i] : ISP48_LSC_HW_MIN;

		tbl[i] = (a & 0x1fff) | (b & 0x1fff) << 13;
	}
}

#endif /* QC_MSM_CAMSS_VFE_4_8_ISP_LSC_H */
