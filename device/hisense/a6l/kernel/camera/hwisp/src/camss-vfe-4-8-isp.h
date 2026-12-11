/* SPDX-License-Identifier: GPL-2.0 */
/*
 * camss-vfe-4-8-isp.h
 *
 * A6L hardware ISP: Bayer -> YCbCr processing on the VFE 4.8 PIX path (milestone 1 + 2a).
 */
#ifndef __CAMSS_VFE_4_8_ISP_H__
#define __CAMSS_VFE_4_8_ISP_H__

#include <linux/types.h>
#include <media/v4l2-ctrls.h>

struct vfe_device;
struct vfe_line;
struct v4l2_subdev;

/* Private V4L2 controls on the msm_vfeN_pix subdev */
#define A6L_CID_ISP_BASE		(V4L2_CID_USER_BASE + 0x1f80)
#define A6L_CID_ISP_BLACK_LEVEL		(A6L_CID_ISP_BASE + 0)
#define A6L_CID_ISP_GREEN_BALANCE	(A6L_CID_ISP_BASE + 1)
#define A6L_CID_ISP_GAMMA		(A6L_CID_ISP_BASE + 2)
#define A6L_CID_ISP_GAMMA_LUT		(A6L_CID_ISP_BASE + 3)	/* u16[512], 0..16383, used when gamma = 2 */
#define A6L_CID_ISP_CCM(n)		(A6L_CID_ISP_BASE + 0x10 + (n))	/* n = 0..8, RGB row-major */
/* Round 6 (patch 0004): VFE noise filters, 0 = off, 1..255 strength (userspace maps it from the sensor gain) */
#define A6L_CID_ISP_NOISE		(A6L_CID_ISP_BASE + 4)	/* ABF (adaptive Bayer filter, abf48) */
#define A6L_CID_ISP_BPC			(A6L_CID_ISP_BASE + 5)	/* BPC/BCC (bad pixel / cluster correction, bpc48) */

#define A6L_ISP_LUT_ENTRIES		512
#define A6L_ISP_ABF_LUT_ENTRIES		64

struct vfe48_isp {
	struct v4l2_ctrl_handler hdl;
	bool hdl_ready;
	bool live;		/* Bayer pipeline programmed and streaming (output_lock) */
	u8 pattern;		/* ISP_BAYER_* start pixel pattern of the sink format */
	u8 gamma;		/* 0 = RGB LUT module off, 1 = sRGB LUT, 2 = custom LUT control */
	u8 gamma_bank;		/* RGB LUT bank currently selected */
	u16 black;		/* BLS offset, 14-bit pipeline units (RAW10 code x 16) */
	u16 wb[3];		/* R, G, B white balance gains, Q7 */
	u16 dgain;		/* digital gain in DEMUX, Q10 (1024 = 1.0) */
	s16 ccm[9];		/* colour correction, RGB row-major (rows = outputs), Q7 */
	u16 lut[A6L_ISP_LUT_ENTRIES];	/* custom RGB LUT (gamma = 2) */
	/* Round 6 */
	u8 nr;			/* ABF strength control (0 = off) */
	u8 bpc;			/* BPC strength control (0 = off) */
	u8 nr_session;		/* ABF strength the noise LUT of this stream was built for (0 = ABF off) */
	bool bpc_session;	/* BPC enabled for this stream */
	u8 abf_bank;		/* ABF noise LUT bank currently selected */
	u32 abf_cfg;		/* ABF_CFG (0x5E8) as programmed, without the bank bit */
};

bool vfe48_isp_bayer_pattern(u32 code, u8 *pattern);
void vfe48_isp_configure(struct vfe_device *vfe, struct vfe_line *line);
void vfe48_isp_disable(struct vfe_device *vfe);
void vfe48_isp_power(struct vfe_device *vfe, bool on);
int vfe48_isp_init_ctrls(struct vfe_device *vfe, struct v4l2_subdev *sd);
void vfe48_isp_free_ctrls(struct vfe_device *vfe);

#endif /* __CAMSS_VFE_4_8_ISP_H__ */
