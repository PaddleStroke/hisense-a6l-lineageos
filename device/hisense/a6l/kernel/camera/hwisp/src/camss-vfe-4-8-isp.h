/* SPDX-License-Identifier: GPL-2.0 */
/*
 * camss-vfe-4-8-isp.h
 *
 * A6L hardware ISP: Bayer -> YCbCr processing on the VFE 4.8 PIX path (milestone 1 + 2a).
 */
#ifndef __CAMSS_VFE_4_8_ISP_H__
#define __CAMSS_VFE_4_8_ISP_H__

#include <linux/types.h>
#include <linux/workqueue.h>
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

/* Patch 0005: read-only bit mask of what the driver does (absent on older modules) */
#define A6L_CID_ISP_CAPS		(A6L_CID_ISP_BASE + 6)
#define A6L_ISP_CAP_ABF_STRENGTH	0x1	/* ISP Noise Filter = wanted strength, table and blend follow it live */
#define A6L_ISP_CAP_LSC			0x2	/* ISP Lens Shading Mesh is implemented */
#define A6L_ISP_CAP_NOISE_PROFILE	0x4	/* ISP Noise Profile is implemented */
#define A6L_ISP_CAP_STATE		0x8	/* patch 0008: ISP State is implemented */
#define A6L_ISP_CAP_LUT_LIVE		0x10	/* patch 0009: ISP Live LUT and ISP LUT State are implemented */
#define A6L_ISP_CAPS			(A6L_ISP_CAP_ABF_STRENGTH | A6L_ISP_CAP_LSC | A6L_ISP_CAP_NOISE_PROFILE | \
					 A6L_ISP_CAP_STATE | A6L_ISP_CAP_LUT_LIVE)
/* patch 0006: u16[4 x 221] = R, Gr, Gb, B meshes of 17 x 13 gains, Q12 (4096 = 1.0 .. 32767) */
#define A6L_CID_ISP_LSC_MESH		(A6L_CID_ISP_BASE + 7)
#define A6L_ISP_LSC_MESH_ENTRIES	884
/*
 * Patch 0007: ABF noise profile, u16[72]: what stock's abf48 holds after interpolating its tuning for the current
 * gain. [0..64] noise std x edge softness per intensity bin, Q5; then the noise-preserve weights (9uQ8, 256 = keep
 * all the noise) below (lo) and above (hi) the anchors, the two anchors, and a valid flag (0 = no profile: the
 * table is built from the ISP Noise Filter strength and the reference profile, as before).
 */
#define A6L_CID_ISP_NOISE_PROFILE	(A6L_CID_ISP_BASE + 8)
#define A6L_ISP_NP_STD			0
#define A6L_ISP_NP_STD_ENTRIES		65
#define A6L_ISP_NP_LO_GRGB		65
#define A6L_ISP_NP_LO_RB		66
#define A6L_ISP_NP_HI_GRGB		67
#define A6L_ISP_NP_HI_RB		68
#define A6L_ISP_NP_ANCHOR_LO		69
#define A6L_ISP_NP_ANCHOR_HI		70
#define A6L_ISP_NP_VALID		71
#define A6L_ISP_NP_ENTRIES		72
/*
 * Patch 0008: read-only bit mask of what the driver does right now, read from the hardware state at each call, so
 * that user space never has to guess from the module parameters (which it may not be allowed to read). The
 * stream bits are valid once the stream runs; without a stream only LSC_ALLOWED is set.
 */
#define A6L_CID_ISP_STATE		(A6L_CID_ISP_BASE + 9)
#define A6L_ISP_STATE_STREAMING		0x01	/* the Bayer pipeline is programmed and streaming */
#define A6L_ISP_STATE_LSC_ALLOWED	0x02	/* a6l_isp_lsc is not 0: a mesh other than all 1.0 will be applied */
#define A6L_ISP_STATE_LSC_ON		0x04	/* this stream runs with the lens shading block on */
#define A6L_ISP_STATE_LSC_LIVE		0x08	/* ... and a new mesh is applied while it streams */
#define A6L_ISP_STATE_ABF_ON		0x10	/* this stream runs with the ABF on */
#define A6L_ISP_STATE_ABF_PROFILE	0x20	/* ... and its table comes from the ISP Noise Profile control */
#define A6L_ISP_STATE_LUT_LIVE		0x40	/* patch 0009: a LUT written while this stream runs is loaded into it */
#define A6L_ISP_STATE_ALL		0x7f
/*
 * Patch 0009: the RGB LUT follows the ISP Gamma LUT control while streaming, when user space asks for it here (1)
 * and the module parameter a6l_isp_live_lut allows it (2 = when asked, the default; 1 = always; 0 = never). An older
 * libcamera never writes this control and keeps the behaviour it expects: a LUT written while streaming is
 * programmed at the next stream start.
 */
#define A6L_CID_ISP_LUT_LIVE		(A6L_CID_ISP_BASE + 10)
/*
 * Patch 0009: read-only u32[4], which LUT the hardware uses, so that user space can tell by the buffer sequence
 * number which frames were produced with which LUT:
 *   [0] generation of the stored LUT: one more at every write of ISP Gamma, and of ISP Gamma LUT in gamma mode 2
 *   [1] generation the hardware was last told to use (stream start, or the bank switch of a live load)
 *   [2] frames the pixel output had completed in this stream when that was written (0 at stream start)
 *   [3] frames completed now (0 without a stream)
 * A buffer's sequence number is the value that counter had before the frame's completion was counted. Frames up to
 * sequence [2] were produced with the previous LUT, frames from [2] + 3 on with generation [1]; [2] + 1 and
 * [2] + 2 may be either.
 */
#define A6L_CID_ISP_LUT_STATE		(A6L_CID_ISP_BASE + 11)
#define A6L_ISP_LUT_STATE_ENTRIES	4

#define A6L_ISP_LUT_ENTRIES		512
#define A6L_ISP_ABF_LUT_ENTRIES		64

/* patch 0006: the mesh rolloff grid of one frame size (camss-vfe-4-8-isp-lsc.h) */
struct isp48_lsc_grid {
	u32 level;	/* log2 of the subgrids per block (interpolation factor) */
	u32 sgh, sgv;	/* subgrid width and height in pixels of one colour channel */
	u32 dh, dv;	/* the grid starts dh, dv channel pixels left of / above the frame */
	u32 nx, ny;	/* blocks; the table has (nx + 1) x (ny + 1) points */
};

struct vfe48_isp {
	struct v4l2_ctrl_handler hdl;
	bool hdl_ready;
	bool live;		/* Bayer pipeline programmed and streaming (output_lock) */
	u8 pattern;		/* ISP_BAYER_* start pixel pattern of the sink format */
	u8 gamma;		/* 0 = RGB LUT module off, 1 = sRGB LUT, 2 = custom LUT control */
	u8 gamma_bank;		/* RGB LUT bank currently selected */
	/* Patch 0009: RGB LUT reload while streaming (the other bank, then the bank select, under the bank guard) */
	u8 lut_live_req;		/* ISP Live LUT control */
	bool gamma_dirty;		/* LUT or gamma mode changed since the selected bank was loaded */
	unsigned long gamma_bank_jiffies;	/* when the LUT bank was last selected */
	u32 gamma_bank_seq;		/* frame counter of the PIX output at that moment */
	u32 lut_gen;			/* generation of the stored LUT / gamma mode */
	u32 lut_gen_hw;			/* generation the hardware was last told to use */
	u32 lut_seq_hw;			/* frame counter when it was told */
	u32 lut_load_gen;		/* generation of the snapshot below */
	u32 stream_gen;			/* one more at every stream start: a load never continues into another stream */
	u16 lut_load[A6L_ISP_LUT_ENTRIES];	/* snapshot being loaded (the control may change between the chunks) */
	u16 black;		/* BLS offset, 14-bit pipeline units (RAW10 code x 16) */
	u16 wb[3];		/* R, G, B white balance gains, Q7 */
	u16 dgain;		/* digital gain in DEMUX, Q10 (1024 = 1.0) */
	s16 ccm[9];		/* colour correction, RGB row-major (rows = outputs), Q7 */
	u16 lut[A6L_ISP_LUT_ENTRIES];	/* custom RGB LUT (gamma = 2) */
	/* Round 6 */
	u8 nr;			/* ABF strength control (0 = off) */
	u8 bpc;			/* BPC strength control (0 = off) */
	bool abf_on;		/* ABF enabled for this stream */
	u8 nr_lut;		/* ABF strength the loaded noise LUT was built for */
	bool bpc_session;	/* BPC enabled for this stream */
	u8 abf_bank;		/* ABF noise LUT bank currently selected */
	u32 abf_cfg;		/* ABF_CFG (0x5E8) as programmed, without the bank bit */
	/* Patch 0005 */
	unsigned long abf_bank_jiffies;	/* when the ABF bank was last loaded (guard time before the next switch) */
	u32 abf_bank_seq;		/* patch 0008: frame counter of the PIX output at that moment */
	/* Patch 0007 */
	u16 np[A6L_ISP_NP_ENTRIES];	/* noise profile control */
	bool np_dirty;			/* profile changed since the table was loaded */
	bool np_lut;			/* the loaded table was built from a profile */
	u32 np_prsv[3];			/* noise-preserve words of the profile the loaded table was built from */
	struct delayed_work bank_work;

	/* patch 0006: lens shading (mesh rolloff) */
	bool lsc_on;			/* rolloff block enabled for this stream */
	bool lsc_unity;			/* the mesh control is all 1.0: nothing to correct */
	bool lsc_dirty;			/* mesh changed since the tables were loaded */
	u8 lsc_bank;			/* table bank currently selected */
	unsigned long lsc_bank_jiffies;
	u32 lsc_bank_seq;		/* patch 0008 */
	u32 lsc_w, lsc_h;		/* CAMIF frame of this stream */
	struct isp48_lsc_grid lsc_grid;	/* hardware grid of this stream */
	u16 lsc_mesh[A6L_ISP_LSC_MESH_ENTRIES];
	u16 lsc_hw[4][221];		/* scratch: resampled channels, Q10 */
	u32 lsc_tbl[221];		/* scratch: one packed table */
	s32 lsc_ext[19 * 15];		/* scratch: mesh with border */	/* a table change that had to wait for the guard time */
};

bool vfe48_isp_bayer_pattern(u32 code, u8 *pattern);
void vfe48_isp_configure(struct vfe_device *vfe, struct vfe_line *line);
void vfe48_isp_disable(struct vfe_device *vfe);
void vfe48_isp_power(struct vfe_device *vfe, bool on);
int vfe48_isp_init_ctrls(struct vfe_device *vfe, struct v4l2_subdev *sd);
void vfe48_isp_free_ctrls(struct vfe_device *vfe);

#endif /* __CAMSS_VFE_4_8_ISP_H__ */
