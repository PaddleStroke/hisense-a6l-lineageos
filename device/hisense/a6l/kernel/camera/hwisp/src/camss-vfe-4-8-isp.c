// SPDX-License-Identifier: GPL-2.0
/*
 * camss-vfe-4-8-isp.c
 *
 * A6L hardware ISP, milestone 1: Bayer RAW -> YCbCr on the VFE 4.8 (SDM660) PIX path.
 *
 * Pipeline programmed here (VFE order): DEMUX (Bayer pattern, unity gain) -> BLS (black level
 * subtract + rescale) -> DEMOSAIC (with white-balance gains) -> COLOR_CORRECT (3x3) ->
 * RGB LUT (gamma) -> CHROMA_ENHAN (RGB -> YCbCr, BT.601 full range). The existing camss code
 * then runs the encoder scaler (4:4:4 -> 4:2:0, optional downscale), crop and clamp, and the
 * NV12/NV21 write masters.
 *
 * Register offsets and field layouts come from Qualcomm's msm-4.4 camera_v2 driver
 * (msm_isp47.c/msm_isp48.c: CAMIF, DMI) and from the mm-camera isp2 hw modules selected for
 * sdm660 (demux48, black_level48, demosaic48, color_correct46/include47, gamma44/include47,
 * chroma_enhan40/include47). Default coefficients are the chromatix defaults documented in
 * Qualcomm's public reference chromatix headers; none of them is A6L tuning.
 */

#include <linux/bits.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/moduleparam.h>
#include <linux/workqueue.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-subdev.h>

#include "camss.h"
#include "camss-vfe.h"
#include "camss-vfe-4-8-isp.h"
#include "camss-vfe-4-8-isp-gamma.h"
#include "camss-vfe-4-8-isp-lsc.h"
#include "camss-vfe-4-8-isp-abf.h"

static int a6l_isp_dbg = 1;
module_param(a6l_isp_dbg, int, 0644);
MODULE_PARM_DESC(a6l_isp_dbg, "A6L ISP: 1 = log the Bayer pipeline registers at each PIX stream start, 2 = also trace power/stop/controls");

/*
 * M3 (after the 6 Oct Camera-app wedge): the RGB LUT is reprogrammed through DMI. While the PIX path streams this
 * was never tested on the phone (a6l_ispcap uploads the LUT before STREAMON); by default a LUT/gamma change made
 * while streaming is stored and applied at the next stream start.
 */
/*
 * Patch 0009 (11 Dec review, K3): a live reload goes into the bank the hardware does not read, in three short
 * sections of the output lock (one table channel each), and the bank select follows the same guard as the ABF and
 * mesh tables (200 ms and three completed frames since the last switch). It happens only when user space asks for
 * it with the ISP Live LUT control (2, the default), always (1), or never (0 = the behaviour up to m8).
 */
static int a6l_isp_live_lut = 2;
module_param(a6l_isp_live_lut, int, 0644);
MODULE_PARM_DESC(a6l_isp_live_lut, "A6L ISP: RGB LUT changes while streaming: 2 = load them (other bank, bank switch under the frame guard) when user space asks with the ISP Live LUT control (default), 1 = always, 0 = never (programmed at the next stream start)");

static uint a6l_isp_black = 1024;
module_param(a6l_isp_black, uint, 0644);
MODULE_PARM_DESC(a6l_isp_black, "A6L ISP: default BLS offset in 14-bit pipeline units (1024 = RAW10 64)");

/*
 * M2a: the stock pipeline always runs color_xform_encoder46 (identity 601->601 full range); M1 left it off
 * and the phone logged "VFE: violation = 0x0000000d" every frame. Index 13 is "color transform enc" in the
 * VFE 4.0/4.4 violation tables (msm_isp40.c/msm_isp44.c); 4.6+ only print the number, so this is a
 * hypothesis, testable with this switch.
 */
static int a6l_isp_xform = 1;
module_param(a6l_isp_xform, int, 0644);
MODULE_PARM_DESC(a6l_isp_xform, "A6L ISP: 1 = enable the encoder color transform with an identity matrix (stock), 0 = off (M1)");

/*
 * Round 6 (patch 0004): VFE noise filters. ABF (abf48, adaptive Bayer filter) and BPC (bpc48, bad pixel + bad
 * cluster correction) run on the Bayer data before BLS. Userspace (libcamera DebayerHwIsp) sets the strength
 * controls from the sensor gain. a6l_isp_nf is the kill switch.
 */
static int a6l_isp_nf = 3;
module_param(a6l_isp_nf, int, 0644);
MODULE_PARM_DESC(a6l_isp_nf, "A6L ISP: noise filters allowed at stream start: bit0 = ABF, bit1 = BPC (default 3; 0 = round-5 pipeline)");

static uint a6l_isp_nr_def = 96;
module_param(a6l_isp_nr_def, uint, 0444);
MODULE_PARM_DESC(a6l_isp_nr_def, "A6L ISP: initial ABF strength control (0..255, 96 ~ the noise profile of 2.8x gain) until userspace sets it");

/*
 * Patch 0005 (11 Dec review, K1): the ABF noise table used to be built once per stream from whatever strength the
 * previous camera session left in the control, and the blend register went the wrong way. Now the table follows the
 * control while streaming: it is loaded into the bank the hardware does not read and the bank bit is switched, as
 * abf48 does on stock. 0 keeps one table per stream, built for a6l_isp_nr_def (never for a value left behind).
 */
static int a6l_isp_abf_live = 1;
module_param(a6l_isp_abf_live, int, 0644);
MODULE_PARM_DESC(a6l_isp_abf_live, "A6L ISP: 1 = the ABF noise table follows the strength control while streaming (other bank, then bank switch; default), 0 = one table per stream built for a6l_isp_nr_def");

/*
 * Patch 0007: the ABF noise table and noise-preserve weights come from the ISP Noise Profile control (user space
 * sends the stock tuning's profile for the current gain) instead of the reference profile scaled by the strength.
 * 0 ignores the profile control (the behaviour of patch 0005). Takes effect at the next control write or stream.
 */
static int a6l_isp_np = 1;
module_param(a6l_isp_np, int, 0644);
MODULE_PARM_DESC(a6l_isp_np, "A6L ISP: 1 = the ABF uses the noise profile control when user space has set one (default), 0 = always the reference profile scaled by the strength");

static uint a6l_isp_bpc_def = 64;
module_param(a6l_isp_bpc_def, uint, 0444);
MODULE_PARM_DESC(a6l_isp_bpc_def, "A6L ISP: initial BPC strength control (0..255, 64 = the 1x reference thresholds) until userspace sets it");

/*
 * Patch 0006: lens shading correction in the mesh rolloff block (mesh_rolloff44, after BLS, before the demosaic).
 * Userspace sets the "ISP Lens Shading Mesh" control (the stock tuning's 17 x 13 mesh); with an all-1.0 mesh, or
 * with this switch at 0, the block stays off.
 */
static int a6l_isp_lsc = 2;
module_param(a6l_isp_lsc, int, 0644);
MODULE_PARM_DESC(a6l_isp_lsc, "A6L ISP: lens shading correction: 0 = off, 1 = the mesh set before the stream starts, 2 = also follow mesh changes while streaming (inactive table bank + bank bit)");

/* Module enable registers (bit layout repeated in the CGC override registers 0x2c/0x30/0x34/0x38) */
#define ISP48_MODULE_LENS_EN		0x040
#define ISP48_LENS_EN_DEMUX		BIT(2)
#define ISP48_LENS_EN_CHROMA_UPSAMPLE	BIT(3)
#define ISP48_LENS_EN_BPC		BIT(6)
#define ISP48_LENS_EN_ABF		BIT(7)
#define ISP48_LENS_EN_ROLLOFF		BIT(8)	/* isp_pipeline_reg.h ISP_ModuleEn: rolloff */
#define ISP48_LENS_CGC_OVERRIDE		0x02c
#define ISP48_LENS_EN_DEMOSAIC		BIT(10)
#define ISP48_LENS_EN_BLS		BIT(11)
#define ISP48_MODULE_COLOR_EN		0x048
#define ISP48_COLOR_EN_CC		BIT(1)
#define ISP48_COLOR_EN_GAMMA		BIT(3)
#define ISP48_COLOR_EN_CE		BIT(5)
#define ISP48_COLOR_CGC_OVERRIDE	0x034
#define ISP48_COLOR_CGC_GAMMA		BIT(3)
#define ISP48_MODULE_ZOOM_EN		0x04c
#define ISP48_ZOOM_EN_COLOR_XFORM_ENC	BIT(0)

/*
 * color_xform46 (include47) encoder path, 8 words: m00|m01<<16, m02|o0<<14|s0<<23, m10|m11<<16,
 * m12|o1<<14|s1<<23, m20|m21<<16, m22|o2<<14|s2<<23, clamp hi c01|c11<<8|c21<<16, clamp lo.
 * Q10 coefficients; color_xform_config_601_to_601() = identity, clamp 0..255.
 */
#define ISP48_XFORM_ENC(n)		(0x8fc + 4 * (n))

/* demux48: CFG = period[2:0] | blk_out[15:4] | blk_in[31:20]; gains Q10 15-bit */
#define ISP48_DEMUX_CFG			0x560
#define ISP48_DEMUX_GAIN_0		0x564	/* ch0 (G) even [14:0], ch0 odd [30:16] */
#define ISP48_DEMUX_GAIN_1		0x568	/* ch1 (B) [14:0], ch2 (R) [30:16] */
#define ISP48_DEMUX_R_GAIN_0		0x56c
#define ISP48_DEMUX_R_GAIN_1		0x570
#define ISP48_DEMUX_EVEN_CFG		0x574
#define ISP48_DEMUX_ODD_CFG		0x578
#define ISP48_DEMUX_GAIN_UNITY		0x400

/* black_level48: offset[11:0] (14-bit units), scale[27:16] Q11 = 16384 / (16384 - offset) */
#define ISP48_BLS_CFG			0x6b8

/* demosaic48 */
#define ISP48_DEMO_CFG			0x6f8
#define ISP48_DEMO_CFG_DYN_G_CLAMP	BIT(8)
#define ISP48_DEMO_WB_L_CFG0		0x6fc	/* g[11:0] b[27:16], Q7 */
#define ISP48_DEMO_WB_L_CFG1		0x700	/* r[11:0] */
#define ISP48_DEMO_WB_L_OFF0		0x704
#define ISP48_DEMO_WB_L_OFF1		0x708
#define ISP48_DEMO_WB_R_CFG0		0x70c
#define ISP48_DEMO_WB_R_CFG1		0x710
#define ISP48_DEMO_WB_R_OFF0		0x714
#define ISP48_DEMO_WB_R_OFF1		0x718
#define ISP48_DEMO_INTERP_COEFF		0x71c	/* lambda_g[15:8] lambda_rb[31:24] */
#define ISP48_DEMO_CLASSIFIER		0x720	/* w_n[9:0] Q10, a_n[31:20] */

/* color_correct46 (include47): 9 coefficients in G,B,R order, Q(7 + qfactor), signed 12-bit */
#define ISP48_CC_COEFF(n)		(0x760 + 4 * (n))
#define ISP48_CC_OFFSET(n)		(0x784 + 4 * (n))
#define ISP48_CC_QFACTOR		0x790

/* gamma44 (include47): bank select for the three RGB LUT channels (ch0 G, ch1 B, ch2 R) */
#define ISP48_RGB_LUT_CFG		0x798
#define ISP48_LUT_ENTRIES		512

/* chroma_enhan40 (include47) */
#define ISP48_CE_RGB2Y(n)		(0x7f4 + 4 * (n))	/* v0 (R), v1 (G), v2 (B), Q8 */
#define ISP48_CE_Y_OFFSET		0x800
#define ISP48_CE_A			0x804	/* ap[11:0] am[27:16], Q8 */
#define ISP48_CE_B			0x808
#define ISP48_CE_C			0x80c
#define ISP48_CE_D			0x810
#define ISP48_CE_K			0x814	/* kcb[10:0] kcr[26:16] */

/* DMI (msm_isp47/48 dmi_reg_offset 0xc2c; isp_pipeline_reg.h ISP_DMI_*) */
#define ISP48_DMI_CFG			0xc24
#define ISP48_DMI_CFG_AUTO_INC		0x100
#define ISP48_DMI_ADDR			0xc28
#define ISP48_DMI_DATA_LO		0xc30
#define ISP48_DMI_RGBLUT_CH0_BANK0	0x1a	/* G */
#define ISP48_DMI_RGBLUT_CH1_BANK0	0x1c	/* B */
#define ISP48_DMI_RGBLUT_CH2_BANK0	0x1e	/* R */

/*
 * abf48 (mm-camera isp2 hw/abf/abf48, abf48_reg.h): CFG 0x5e8 (b0 filter en, b1 LUT bank, b2 cross-plane, b3
 * single BPC, b6:4/b10:8 pixel match level, b14:12.. distance kernels), then 22 words 0x5f4..0x648; noise LUT
 * 64 x 32 bit through DMI channel 0x0c (bank 0) / 0x0d (bank 1), entry = x[8:0] | d[17:9] with
 * x = 8192 / (noise_std * edge_softness) (capped 511) and d = |x(next) - x|.
 */
#define ISP48_ABF_CFG			0x5e8
#define ISP48_ABF_CFG_BANK		BIT(1)
#define ISP48_ABF_CFG_REF		0x06363005	/* filter en, cross-plane, dist {3,2,1} G and R/B */
#define ISP48_ABF_CURVE_OFF(n)		(0x5f4 + 4 * (n))	/* Gr, Gb, R, B */
#define ISP48_ABF_RNR_BXY		0x604
#define ISP48_ABF_RNR_INIT		0x608
#define ISP48_ABF_RNR_ANCHOR(n)		(0x60c + 4 * (n))
#define ISP48_ABF_RNR_COEFF(n)		(0x614 + 4 * (n))
#define ISP48_ABF_RNR_THRESH(n)		(0x624 + 4 * (n))
#define ISP48_ABF_RNR_SHIFT		0x634
#define ISP48_ABF_BPC_CFG0		0x638
#define ISP48_ABF_BPC_CFG1		0x63c
#define ISP48_ABF_NOISE_PRSV_ANCHOR	0x640
#define ISP48_ABF_NOISE_PRSV_GRGB	0x644
#define ISP48_ABF_NOISE_PRSV_RB		0x648
#define ISP48_DMI_ABF_STD_BANK0		0x0c
#define ISP48_LENS_CGC_ABF		BIT(7)

/*
 * mesh_rolloff44 (include47/mesh_rolloff_reg.h: 0x6BC, 11 words; clock override 0x2C bit 8). Table banks:
 * isp_pipeline_reg.h (isp48) ROLLOFF_RAM_L_GR_R_BANK0 0xE, L_GB_B_BANK0 0xF, L_GR_R_BANK1 0x12, L_GB_B_BANK1 0x13.
 */
#define ISP48_ROLLOFF_CFG		0x6bc
#define ISP48_LENS_CGC_ROLLOFF		BIT(8)
#define ISP48_DMI_ROLLOFF_GR_R_BANK0	0x0e
#define ISP48_DMI_ROLLOFF_GB_B_BANK0	0x0f
#define ISP48_DMI_ROLLOFF_GR_R_BANK1	0x12
#define ISP48_DMI_ROLLOFF_GB_B_BANK1	0x13
#define ISP48_ABF_STRENGTH_REF		80	/* filter_strength 0.3125 (9uQ8) of the reference chromatix */
#define ISP48_ABF_PRESERVE_OFF		256	/* 9uQ8 1.0: all the noise is left in, i.e. nothing is filtered */
#define ISP48_ABF_PRSV_ANCHOR_REF	(160 | (64 << 16))	/* anchors 160 and 224 of the reference chromatix */
/*
 * A table bank may be rewritten only when the hardware no longer reads it. The bank bit takes effect at the frame
 * start after the REG_UPDATE, so a second switch inside the same frame would rewrite the bank still in use (review
 * K3).
 * Patch 0008: 200 ms alone are two frames only down to 10 fps, and user space may ask for 1 fps. The guard is now
 * 200 ms AND three completed frames of the PIX output since the bank was loaded. Three, not two: the first
 * completion counted may belong to the frame before the one that was running (its interrupt waited for the lock
 * the load held), the second to the running frame, which still used the old bank; the third is a frame that
 * started after the REG_UPDATE, also when the REG_UPDATE missed one frame start. While frames do not arrive the
 * change waits (the work looks again every 50 ms and stops with the stream).
 */
#define ISP48_BANK_GUARD_MS		200
#define ISP48_BANK_GUARD_FRAMES		3
#define ISP48_BANK_POLL_MS		50
#define ISP48_ABF_NR_REF		192	/* control value of the reference 8x-gain noise profile */

/*
 * Qualcomm reference chromatix (0310 imx362 preview, region 4 = analogue gain 8x) ABF noise std per intensity bin,
 * 65 entries (the last one only gives the last delta). Not A6L tuning: scaled by the strength control below.
 */
static const u8 isp48_abf_std_8x[65] = {
	0, 28, 40, 49, 57, 64, 70, 76, 81, 86, 90, 95, 99, 103, 107, 111, 115, 118, 122, 125, 128, 131, 134, 137,
	140, 143, 146, 149, 152, 154, 157, 160, 162, 165, 167, 170, 172, 175, 177, 179, 181, 184, 186, 188, 190,
	193, 195, 197, 199, 199, 199, 199, 199, 199, 199, 199, 199, 199, 199, 199, 199, 199, 199, 199, 199,
};

/*
 * bpc48 (hw/bpc/bpc48/include48/bpc_reg.h): CFG0 0x5c4 (b0 hot off, b1 cold off, b2 same-channel recovery,
 * b14:3 black level), AWB ratios 0x5c8 R/G, 0x5cc B/G, 0x5d0 G/R, 0x5d4 G/B (17uQ12), CFG5 0x5d8 BPC offset
 * [14:0] / BCC offset [30:16], CFG6 0x5dc Fmax [6:0] (Q6) / Fmin [14:8] / correction threshold [28:16]; offsets
 * in 14-bit units. 0x5e0 = hot/cold corrected-pixel counters (read only).
 */
#define ISP48_BPC_CFG0			0x5c4
#define ISP48_BPC_CFG0_HOT_OFF		BIT(0)
#define ISP48_BPC_CFG0_COLD_OFF		BIT(1)
#define ISP48_BPC_RG			0x5c8
#define ISP48_BPC_BG			0x5cc
#define ISP48_BPC_GR			0x5d0
#define ISP48_BPC_GB			0x5d4
#define ISP48_BPC_CFG5			0x5d8
#define ISP48_BPC_CFG6			0x5dc
#define ISP48_BPC_STATS			0x5e0

/* ISP_START_PIXEL_PATTERN (msmb_isp.h) */
enum { ISP48_BAYER_RGRGRG, ISP48_BAYER_GRGRGR, ISP48_BAYER_BGBGBG, ISP48_BAYER_GBGBGB };

#define ISP48_APPLY_BLS		BIT(0)
#define ISP48_APPLY_WB		BIT(1)
#define ISP48_APPLY_CCM		BIT(2)
#define ISP48_APPLY_GAMMA	BIT(3)
#define ISP48_APPLY_DGAIN	BIT(4)
#define ISP48_APPLY_NR		BIT(5)
#define ISP48_APPLY_BPC		BIT(6)
#define ISP48_APPLY_LSC		BIT(7)

bool vfe48_isp_bayer_pattern(u32 code, u8 *pattern)
{
	u8 p;

	switch (code) {
	case MEDIA_BUS_FMT_SRGGB10_1X10:
		p = ISP48_BAYER_RGRGRG;
		break;
	case MEDIA_BUS_FMT_SGRBG10_1X10:
		p = ISP48_BAYER_GRGRGR;
		break;
	case MEDIA_BUS_FMT_SBGGR10_1X10:
		p = ISP48_BAYER_BGBGBG;
		break;
	case MEDIA_BUS_FMT_SGBRG10_1X10:
		p = ISP48_BAYER_GBGBGB;
		break;
	default:
		return false;
	}
	if (pattern)
		*pattern = p;
	return true;
}

static inline void isp_w(struct vfe_device *vfe, u32 reg, u32 val)
{
	writel_relaxed(val, vfe->base + reg);
}

static inline void isp_set(struct vfe_device *vfe, u32 reg, u32 bits)
{
	writel_relaxed(readl_relaxed(vfe->base + reg) | bits, vfe->base + reg);
}

static inline void isp_clr(struct vfe_device *vfe, u32 reg, u32 bits)
{
	writel_relaxed(readl_relaxed(vfe->base + reg) & ~bits, vfe->base + reg);
}

/* Same value for the left and the right (dual-VFE) half: lo in [bits-1:0], hi at bit 16 */
static inline u32 isp_pair(s32 v, unsigned int bits)
{
	u32 m = GENMASK(bits - 1, 0);

	return ((u32)v & m) | (((u32)v & m) << 16);
}

/*
 * DEMUX gain = digital gain (all channels). demux48_trigger_update sets blk_in = blk_out = the black level so
 * the pedestal is not amplified: out = (in - blk_in) * gain + blk_out; BLS subtracts it afterwards.
 */
static void isp48_write_dgain(struct vfe_device *vfe, const struct vfe48_isp *isp)
{
	u32 gain = clamp_t(u32, isp->dgain, 1, 0x7fff);
	u32 g = gain | (gain << 16);
	u32 blk = min_t(u32, isp->black, 4095);

	isp_w(vfe, ISP48_DEMUX_CFG, 1 | (blk << 4) | (blk << 20));	/* period 1 */
	isp_w(vfe, ISP48_DEMUX_GAIN_0, g);
	isp_w(vfe, ISP48_DEMUX_GAIN_1, g);
	isp_w(vfe, ISP48_DEMUX_R_GAIN_0, g);
	isp_w(vfe, ISP48_DEMUX_R_GAIN_1, g);
}

static void isp48_write_demux(struct vfe_device *vfe, const struct vfe48_isp *isp, u8 pattern)
{
	/* demux48_set_cfg_params: Bayer period 1, channel select per start pattern */
	static const u16 even[] = { 0xc9, 0x9c, 0xca, 0xac };
	static const u16 odd[] = { 0xac, 0xca, 0x9c, 0xc9 };

	isp48_write_dgain(vfe, isp);
	isp_w(vfe, ISP48_DEMUX_EVEN_CFG, even[pattern & 3]);
	isp_w(vfe, ISP48_DEMUX_ODD_CFG, odd[pattern & 3]);
}

static void isp48_write_xform_enc(struct vfe_device *vfe)
{
	isp_w(vfe, ISP48_XFORM_ENC(0), 0x400);			/* m00 = 1.0, m01 = 0 */
	isp_w(vfe, ISP48_XFORM_ENC(1), 0);			/* m02, o0, s0 */
	isp_w(vfe, ISP48_XFORM_ENC(2), 0x400 << 16);		/* m10 = 0, m11 = 1.0 */
	isp_w(vfe, ISP48_XFORM_ENC(3), 0);			/* m12, o1, s1 */
	isp_w(vfe, ISP48_XFORM_ENC(4), 0);			/* m20, m21 */
	isp_w(vfe, ISP48_XFORM_ENC(5), 0x400);			/* m22 = 1.0, o2, s2 */
	isp_w(vfe, ISP48_XFORM_ENC(6), 0x00ffffff);		/* clamp hi 255 */
	isp_w(vfe, ISP48_XFORM_ENC(7), 0);			/* clamp lo 0 */
}

static void isp48_write_bls(struct vfe_device *vfe, const struct vfe48_isp *isp)
{
	u32 off = min_t(u32, isp->black, 4095);
	u32 scale = DIV_ROUND_CLOSEST(2048U * 16384U, 16384U - off);	/* Q11 */

	isp_w(vfe, ISP48_BLS_CFG, off | (min_t(u32, scale, 4095) << 16));
}

static void isp48_write_wb(struct vfe_device *vfe, const struct vfe48_isp *isp)
{
	u32 cfg0 = (isp->wb[1] & 0xfff) | ((isp->wb[2] & 0xfff) << 16);
	u32 cfg1 = isp->wb[0] & 0xfff;

	isp_w(vfe, ISP48_DEMO_WB_L_CFG0, cfg0);
	isp_w(vfe, ISP48_DEMO_WB_L_CFG1, cfg1);
	isp_w(vfe, ISP48_DEMO_WB_L_OFF0, 0);
	isp_w(vfe, ISP48_DEMO_WB_L_OFF1, 0);
	isp_w(vfe, ISP48_DEMO_WB_R_CFG0, cfg0);
	isp_w(vfe, ISP48_DEMO_WB_R_CFG1, cfg1);
	isp_w(vfe, ISP48_DEMO_WB_R_OFF0, 0);
	isp_w(vfe, ISP48_DEMO_WB_R_OFF1, 0);
}

static void isp48_write_demosaic(struct vfe_device *vfe, const struct vfe48_isp *isp)
{
	/*
	 * Reference chromatix demosaic4 defaults: dynamic G clamp on, RB off, directional
	 * interpolation on, low_freq_weight_G 128 / RB 0, wk 0.1 (Q10 = 102),
	 * ak 32 x 4 (12-bit chromatix -> 14-bit pipeline, demosaic48_trigger_update).
	 */
	isp_w(vfe, ISP48_DEMO_CFG, ISP48_DEMO_CFG_DYN_G_CLAMP);
	isp48_write_wb(vfe, isp);
	isp_w(vfe, ISP48_DEMO_INTERP_COEFF, 128 << 8);
	isp_w(vfe, ISP48_DEMO_CLASSIFIER, 102 | (128 << 20));
}

static void isp48_write_ccm(struct vfe_device *vfe, const struct vfe48_isp *isp)
{
	/* color_correct46.c SET_ISP_CC_MATRIX: C0..C8 = M[G][G], M[G][B], M[G][R], M[B][G], ... */
	static const u8 rgb_idx[9] = { 4, 5, 3, 7, 8, 6, 1, 2, 0 };
	unsigned int i;

	for (i = 0; i < 9; i++)
		isp_w(vfe, ISP48_CC_COEFF(i), isp_pair(isp->ccm[rgb_idx[i]], 12));
	for (i = 0; i < 3; i++)
		isp_w(vfe, ISP48_CC_OFFSET(i), 0);
	isp_w(vfe, ISP48_CC_QFACTOR, 0);	/* coefficients Q7 */
}

static void isp48_write_ce(struct vfe_device *vfe)
{
	/*
	 * Chromatix default colour conversion (BT.601, full range):
	 * Y = 0.299 R + 0.587 G + 0.114 B; Cb = a((B-G) + b(R-G)) + kcb; Cr = c((R-G) + d(B-G)) + kcr
	 * a = c = 0.5, b = -0.338, d = -0.162, kcb = kcr = 128 (chroma_enhan40.c FLOAT_TO_Q(8, x)).
	 */
	isp_w(vfe, ISP48_CE_RGB2Y(0), 77);
	isp_w(vfe, ISP48_CE_RGB2Y(1), 150);
	isp_w(vfe, ISP48_CE_RGB2Y(2), 29);
	isp_w(vfe, ISP48_CE_Y_OFFSET, 0);
	isp_w(vfe, ISP48_CE_A, isp_pair(128, 12));
	isp_w(vfe, ISP48_CE_B, isp_pair(-87, 12));
	isp_w(vfe, ISP48_CE_C, isp_pair(128, 12));
	isp_w(vfe, ISP48_CE_D, isp_pair(-41, 12));
	isp_w(vfe, ISP48_CE_K, isp_pair(128, 11));
}

static void isp48_dmi_write_lut(struct vfe_device *vfe, u32 channel, const u16 *t)
{
	unsigned int i;

	/* isp_sub_module_util_write_dmi: channel + auto increment, address 0, data, NO_MEM, address 0 */
	writel(ISP48_DMI_CFG_AUTO_INC | channel, vfe->base + ISP48_DMI_CFG);
	writel(0, vfe->base + ISP48_DMI_ADDR);
	for (i = 0; i < ISP48_LUT_ENTRIES; i++) {
		s32 cur = t[i];
		s32 next = (i == ISP48_LUT_ENTRIES - 1) ? 16384 : t[i + 1];
		s32 delta = clamp(next - cur, -8192, 8191);

		/* gamma44_get_hi_lo_gamma_bits: (delta << 14) + value */
		writel_relaxed((u32)((delta << 14) + cur), vfe->base + ISP48_DMI_DATA_LO);
	}
	writel(ISP48_DMI_CFG_AUTO_INC, vfe->base + ISP48_DMI_CFG);
	writel(0, vfe->base + ISP48_DMI_ADDR);
}

/* One channel (0 G, 1 B, 2 R) of the RGB LUT into "bank"; the clock override only for the duration of the load */
static void isp48_gamma_load_channel(struct vfe_device *vfe, u32 bank, unsigned int channel, const u16 *t)
{
	isp_set(vfe, ISP48_COLOR_CGC_OVERRIDE, ISP48_COLOR_CGC_GAMMA);
	wmb();
	isp48_dmi_write_lut(vfe, ISP48_DMI_RGBLUT_CH0_BANK0 + 2 * channel + bank, t);
	wmb();
	isp_clr(vfe, ISP48_COLOR_CGC_OVERRIDE, ISP48_COLOR_CGC_GAMMA);
}

/* Stream start: the stored LUT into bank 0, bank 0 selected (nothing reads the tables yet) */
static void isp48_write_gamma(struct vfe_device *vfe, struct vfe48_isp *isp)
{
	const u16 *t = isp->gamma == 2 ? isp->lut : vfe48_gamma_srgb;
	unsigned int c;

	for (c = 0; c < 3; c++)
		isp48_gamma_load_channel(vfe, 0, c, t);
	isp_w(vfe, ISP48_RGB_LUT_CFG, 0x0);
	isp->gamma_bank = 0;
}

static void isp48_dmi_write32(struct vfe_device *vfe, u32 channel, const u32 *w, unsigned int n)
{
	unsigned int i;

	writel(ISP48_DMI_CFG_AUTO_INC | channel, vfe->base + ISP48_DMI_CFG);
	writel(0, vfe->base + ISP48_DMI_ADDR);
	for (i = 0; i < n; i++)
		writel_relaxed(w[i], vfe->base + ISP48_DMI_DATA_LO);
	writel(ISP48_DMI_CFG_AUTO_INC, vfe->base + ISP48_DMI_CFG);
	writel(0, vfe->base + ISP48_DMI_ADDR);
}

/*
 * Patch 0008: frames the PIX output has completed in this stream. vfe_enable_output() sets the counter to 0 before
 * it programs the pipeline, the write-master interrupt adds one per frame (camss-vfe-gen1.c); both under
 * output_lock, which every caller here holds.
 */
static u32 isp48_frames(const struct vfe_device *vfe)
{
	return vfe->line[VFE_LINE_PIX].output.sequence;
}

/*
 * ABF noise LUT for strength nr: the reference 8x profile scaled by nr / 192 (abf48.c: v = 8192 / (std x
 * edge_softness 3.0), x = min(v, 511), d = |x(next) - x|).
 */
static void isp48_abf_lut(u32 *lut, unsigned int nr)
{
	u32 v[ARRAY_SIZE(isp48_abf_std_8x)];
	unsigned int i;

	nr = clamp(nr, 1U, 255U);
	for (i = 0; i < ARRAY_SIZE(v); i++) {
		u32 den = isp48_abf_std_8x[i] * nr * 3;

		v[i] = den ? min_t(u32, DIV_ROUND_CLOSEST(8192U * ISP48_ABF_NR_REF, den), 511) : 511;
	}
	for (i = 0; i < A6L_ISP_ABF_LUT_ENTRIES; i++) {
		u32 d = abs((int)v[i + 1] - (int)v[i]);

		lut[i] = v[i] | (min_t(u32, d, 511) << 9);
	}
}

/*
 * 0x644/0x648 [8:0] are abf48's noise-PRESERVE weights (ISP_ABF34_NoisePrsvCfg lo_grgb / lo_rb, 9uQ8 =
 * 256 x chromatix filter_strength_lo, "how much noise is left in the result"): a SMALLER value filters more.
 * Table built for the current strength: the reference 0.3125. Table built for another strength (a switch is pending,
 * or a6l_isp_abf_live=0): scaled so that a higher strength still filters more. Strength 0: nothing is filtered.
 */
static u32 isp48_abf_preserve(unsigned int nr, unsigned int nr_lut)
{
	if (!nr || !nr_lut)
		return ISP48_ABF_PRESERVE_OFF;
	return clamp_t(u32, DIV_ROUND_CLOSEST(ISP48_ABF_STRENGTH_REF * nr_lut, nr), 16, ISP48_ABF_PRESERVE_OFF);
}

static bool isp48_np_active(const struct vfe48_isp *isp)
{
	return a6l_isp_np && isp->np[A6L_ISP_NP_VALID];
}

/*
 * The noise-preserve words that belong to the loaded table. From a profile: the profile's own (patch 0007).
 * Otherwise slope 0, shift 10: the same weight below and above the reference anchors. Strength 0 switches the
 * filtering off in both cases.
 */
static void isp48_abf_strength(struct vfe_device *vfe, const struct vfe48_isp *isp)
{
	u32 s = isp48_abf_preserve(isp->nr, isp->nr_lut);

	if (isp->np_lut && isp->nr) {
		isp_w(vfe, ISP48_ABF_NOISE_PRSV_ANCHOR, isp->np_prsv[0]);
		isp_w(vfe, ISP48_ABF_NOISE_PRSV_GRGB, isp->np_prsv[1]);
		isp_w(vfe, ISP48_ABF_NOISE_PRSV_RB, isp->np_prsv[2]);
		return;
	}
	if (isp->np_lut)
		s = ISP48_ABF_PRESERVE_OFF;
	isp_w(vfe, ISP48_ABF_NOISE_PRSV_ANCHOR, ISP48_ABF_PRSV_ANCHOR_REF);
	isp_w(vfe, ISP48_ABF_NOISE_PRSV_GRGB, (10 << 24) | s);
	isp_w(vfe, ISP48_ABF_NOISE_PRSV_RB, (10 << 24) | s);
}

static void isp48_abf_load_lut(struct vfe_device *vfe, struct vfe48_isp *isp, unsigned int bank)
{
	u32 lut[A6L_ISP_ABF_LUT_ENTRIES];

	if (isp48_np_active(isp)) {
		isp48_np_lut(isp->np, lut);
		isp48_np_preserve(isp->np, isp->np_prsv);
		isp->np_lut = true;
	} else {
		isp48_abf_lut(lut, isp->nr_lut);
		isp->np_lut = false;
	}
	isp->np_dirty = false;
	isp_set(vfe, ISP48_LENS_CGC_OVERRIDE, ISP48_LENS_CGC_ABF);
	wmb();
	isp48_dmi_write32(vfe, ISP48_DMI_ABF_STD_BANK0 + bank, lut, ARRAY_SIZE(lut));
	wmb();
	isp_clr(vfe, ISP48_LENS_CGC_OVERRIDE, ISP48_LENS_CGC_ABF);
	isp->abf_bank = bank;
	isp->abf_bank_jiffies = jiffies;
	isp->abf_bank_seq = isp48_frames(vfe);
}

/* Bank loaded at "last" when the frame counter stood at "seq": may the other bank be rewritten now? */
static bool isp48_bank_guard_ok(const struct vfe_device *vfe, unsigned long last, u32 seq)
{
	return time_after_eq(jiffies, last + msecs_to_jiffies(ISP48_BANK_GUARD_MS)) &&
	       isp48_frames(vfe) - seq >= ISP48_BANK_GUARD_FRAMES;
}

/*
 * Runs isp48_bank_work() when the guard time of a bank loaded at "last" is over; when only the frames are missing,
 * a little later (the work looks again)
 */
static void isp48_bank_defer(struct vfe48_isp *isp, unsigned long last)
{
	unsigned long due = last + msecs_to_jiffies(ISP48_BANK_GUARD_MS) + 1;
	unsigned long poll = max(msecs_to_jiffies(ISP48_BANK_POLL_MS), 1UL);

	schedule_delayed_work(&isp->bank_work, time_after(due, jiffies) ? due - jiffies : poll);
}

/* Patch 0009: is a LUT written while streaming loaded into the running stream? */
static bool isp48_lut_live(const struct vfe48_isp *isp)
{
	return a6l_isp_live_lut == 1 || (a6l_isp_live_lut == 2 && isp->lut_live_req);
}

/*
 * Patch 0009 (review K3). A LUT or gamma mode change while streaming, called from isp48_bank_work() with the lock
 * held. Returns true when a load into the other bank may start: the guard of the last bank select is over (the
 * hardware no longer reads that bank) and a snapshot of the table is taken. The caller then loads the three
 * channels, one per section of the lock, and selects the bank (isp48_gamma_select()). Gamma off needs no table.
 */
static bool isp48_gamma_begin(struct vfe_device *vfe, struct vfe48_isp *isp)
{
	if (!isp->gamma_dirty || !isp48_lut_live(isp))
		return false;
	if (!isp->gamma) {
		isp_clr(vfe, ISP48_MODULE_COLOR_EN, ISP48_COLOR_EN_GAMMA);
		isp->gamma_dirty = false;
		isp->lut_gen_hw = isp->lut_gen;
		isp->lut_seq_hw = isp48_frames(vfe);
		vfe->res->hw_ops->reg_update(vfe, VFE_LINE_PIX);
		return false;
	}
	if (!isp48_bank_guard_ok(vfe, isp->gamma_bank_jiffies, isp->gamma_bank_seq)) {
		isp48_bank_defer(isp, isp->gamma_bank_jiffies);
		return false;
	}
	memcpy(isp->lut_load, isp->gamma == 2 ? isp->lut : vfe48_gamma_srgb, sizeof(isp->lut_load));
	isp->lut_load_gen = isp->lut_gen;
	isp->gamma_dirty = false;
	return true;
}

/* The three channels of "bank" hold the snapshot: tell the hardware to use it from the next frame start */
static void isp48_gamma_select(struct vfe_device *vfe, struct vfe48_isp *isp, u32 bank)
{
	isp_w(vfe, ISP48_RGB_LUT_CFG, bank ? 0x7 : 0x0);
	if (isp->gamma)
		isp_set(vfe, ISP48_MODULE_COLOR_EN, ISP48_COLOR_EN_GAMMA);
	isp->gamma_bank = bank;
	isp->gamma_bank_jiffies = jiffies;
	isp->gamma_bank_seq = isp48_frames(vfe);
	isp->lut_gen_hw = isp->lut_load_gen;
	isp->lut_seq_hw = isp->gamma_bank_seq;
	vfe->res->hw_ops->reg_update(vfe, VFE_LINE_PIX);
	if (a6l_isp_dbg >= 2)
		dev_info_ratelimited(vfe->camss->dev, "A6L_ISP vfe%u LUT generation %u in bank %u at frame %u\n", vfe->id,
				     isp->lut_gen_hw, bank, isp->lut_seq_hw);
	/* another change arrived while this one was loaded: after the guard */
	if (isp->gamma_dirty)
		isp48_bank_defer(isp, isp->gamma_bank_jiffies);
}

/*
 * Patch 0006: resample the mesh onto the hardware grid of this frame size, load both tables into "bank", then
 * the 11 config words with the bank bit (mesh_rolloff44_store_hw_update: clock override, GR_R table, GB_B table,
 * config). Called with output_lock held; the scratch buffers live in the state structure.
 */
static void isp48_lsc_load(struct vfe_device *vfe, struct vfe48_isp *isp, unsigned int bank)
{
	const unsigned int points = (isp->lsc_grid.nx + 1) * (isp->lsc_grid.ny + 1);
	u32 cfg[ISP48_LSC_CFG_WORDS];
	unsigned int c, i;

	for (c = 0; c < ISP48_LSC_CHANNELS; c++)
		isp48_lsc_resample(&isp->lsc_mesh[c * ISP48_LSC_POINTS], isp->lsc_w, isp->lsc_h, &isp->lsc_grid,
				   isp->lsc_ext, isp->lsc_hw[c]);
	isp48_lsc_cfg(&isp->lsc_grid, bank, cfg);

	isp_set(vfe, ISP48_LENS_CGC_OVERRIDE, ISP48_LENS_CGC_ROLLOFF);
	wmb();
	isp48_lsc_pack(isp->lsc_hw[0], isp->lsc_hw[1], points, isp->lsc_tbl);	/* R | Gr << 13 */
	isp48_dmi_write32(vfe, bank ? ISP48_DMI_ROLLOFF_GR_R_BANK1 : ISP48_DMI_ROLLOFF_GR_R_BANK0, isp->lsc_tbl,
			  ISP48_LSC_POINTS);
	isp48_lsc_pack(isp->lsc_hw[3], isp->lsc_hw[2], points, isp->lsc_tbl);	/* B | Gb << 13 */
	isp48_dmi_write32(vfe, bank ? ISP48_DMI_ROLLOFF_GB_B_BANK1 : ISP48_DMI_ROLLOFF_GB_B_BANK0, isp->lsc_tbl,
			  ISP48_LSC_POINTS);
	wmb();
	isp_clr(vfe, ISP48_LENS_CGC_OVERRIDE, ISP48_LENS_CGC_ROLLOFF);
	for (i = 0; i < ISP48_LSC_CFG_WORDS; i++)
		isp_w(vfe, ISP48_ROLLOFF_CFG + 4 * i, cfg[i]);
	isp->lsc_bank = bank;
	isp->lsc_bank_jiffies = jiffies;
	isp->lsc_bank_seq = isp48_frames(vfe);
	isp->lsc_dirty = false;
}

/* A new mesh while streaming: the other bank, at most once per guard time (as isp48_abf_follow) */
static bool isp48_lsc_follow(struct vfe_device *vfe, struct vfe48_isp *isp)
{
	if (!isp->lsc_on || a6l_isp_lsc < 2 || !isp->lsc_dirty)
		return false;
	if (!isp48_bank_guard_ok(vfe, isp->lsc_bank_jiffies, isp->lsc_bank_seq)) {
		isp48_bank_defer(isp, isp->lsc_bank_jiffies);
		return false;
	}
	isp48_lsc_load(vfe, isp, !isp->lsc_bank);
	return true;
}

static void isp48_lsc_store(struct vfe48_isp *isp, const u16 *mesh)
{
	unsigned int i;

	memcpy(isp->lsc_mesh, mesh, sizeof(isp->lsc_mesh));
	isp->lsc_unity = true;
	for (i = 0; i < ARRAY_SIZE(isp->lsc_mesh); i++)
		if (isp->lsc_mesh[i] != ISP48_LSC_UNITY)
			isp->lsc_unity = false;
	isp->lsc_dirty = true;
}

/* Full ABF programming at stream start (bank 0), w x h = CAMIF frame (radial centre) */
static void isp48_write_abf(struct vfe_device *vfe, struct vfe48_isp *isp, u32 w, u32 h)
{
	/* abf48 RNR with a flat base table (all 255, reference chromatix): words of the 2880x2156 calculation */
	static const u32 coeff[4] = { 0x000fa5ff, 0x000fd5ff, 0x000fa5ff, 0x000f87ff };
	int bx = clamp(-(int)(w / 2), -3120, 3110);
	int by = clamp(-(int)(h / 2), -8192, -5);
	u32 init = clamp_t(u32, (u32)(bx * bx + by * by), 25, 76843264);
	unsigned int i, sh = 0;

	while (sh < 15 && init > (4096U << sh))
		sh++;

	isp48_abf_load_lut(vfe, isp, 0);
	for (i = 0; i < 4; i++)
		isp_w(vfe, ISP48_ABF_CURVE_OFF(i), 0);
	isp_w(vfe, ISP48_ABF_RNR_BXY, ((u32)bx & 0x3fff) | (((u32)by & 0x3fff) << 16));
	isp_w(vfe, ISP48_ABF_RNR_INIT, init);
	isp_w(vfe, ISP48_ABF_RNR_ANCHOR(0), 0x04000000);	/* anchors 0, 0.25 */
	isp_w(vfe, ISP48_ABF_RNR_ANCHOR(1), 0x0b1c071c);	/* 0.4444, 0.6944 */
	for (i = 0; i < 4; i++) {
		isp_w(vfe, ISP48_ABF_RNR_COEFF(i), coeff[i]);
		isp_w(vfe, ISP48_ABF_RNR_THRESH(i), coeff[i]);
	}
	isp_w(vfe, ISP48_ABF_RNR_SHIFT, sh);
	isp_w(vfe, ISP48_ABF_BPC_CFG0, 8 | (8 << 8) | (256 << 16));	/* fmax 8, fmin 8, bpc offset 64 x 4 */
	isp_w(vfe, ISP48_ABF_BPC_CFG1, 4 | (4 << 4) | (min_t(u32, isp->black, 4095) << 8));
	isp48_abf_strength(vfe, isp);		/* with the noise-preserve anchors */
	isp->abf_cfg = ISP48_ABF_CFG_REF;
	isp_w(vfe, ISP48_ABF_CFG, isp->abf_cfg);	/* bank 0 */
}

/* BPC/BCC offset (12-bit) for strength b: 256 (1x reference) up to b = 96, halved every 96, at least 64 */
static u32 isp48_bpc_offset12(unsigned int b)
{
	static const u16 tab[9] = { 256, 215, 181, 152, 128, 108, 91, 76, 64 };
	unsigned int k, rem;

	if (b <= 96)
		return 256;
	k = (b - 96) / 24;
	rem = (b - 96) % 24;
	if (k >= 8)
		return 64;
	return tab[k] - DIV_ROUND_CLOSEST((tab[k] - tab[k + 1]) * rem, 24);
}

static void isp48_write_bpc(struct vfe_device *vfe, const struct vfe48_isp *isp)
{
	u32 r = max_t(u32, isp->wb[0], 1), g = max_t(u32, isp->wb[1], 1), b = max_t(u32, isp->wb[2], 1);
	u32 off = isp48_bpc_offset12(isp->bpc) * 4;
	u32 cfg0 = min_t(u32, isp->black, 4095) << 3;

	if (!isp->bpc)
		cfg0 |= ISP48_BPC_CFG0_HOT_OFF | ISP48_BPC_CFG0_COLD_OFF;	/* switched off live */
	isp_w(vfe, ISP48_BPC_CFG0, cfg0);
	isp_w(vfe, ISP48_BPC_RG, min_t(u32, (r << 12) / g, 131071));
	isp_w(vfe, ISP48_BPC_BG, min_t(u32, (b << 12) / g, 131071));
	isp_w(vfe, ISP48_BPC_GR, min_t(u32, (g << 12) / r, 131071));
	isp_w(vfe, ISP48_BPC_GB, min_t(u32, (g << 12) / b, 131071));
	isp_w(vfe, ISP48_BPC_CFG5, off | (off << 16));
	isp_w(vfe, ISP48_BPC_CFG6, 64 | (32 << 8) | (off << 16));	/* Fmax 1.0 (Q6), Fmin 32 */
}

/*
 * Patch 0005: bring the ABF noise table to the current strength. Stream start: bank 0. Streaming: the other bank,
 * then the bank bit, at most once per guard time; a change that comes earlier is done by isp48_bank_work().
 * Returns true when registers were written.
 */
static bool isp48_abf_follow(struct vfe_device *vfe, struct vfe48_isp *isp)
{
	if (!isp->abf_on || !a6l_isp_abf_live)
		return false;
	if (isp48_np_active(isp)) {
		/* patch 0007: a new profile, or the loaded table is not from a profile */
		if (isp->np_lut && !isp->np_dirty)
			return false;
	} else if (!isp->nr || (isp->nr == isp->nr_lut && !isp->np_lut)) {
		return false;
	}
	if (!isp48_bank_guard_ok(vfe, isp->abf_bank_jiffies, isp->abf_bank_seq)) {
		isp48_bank_defer(isp, isp->abf_bank_jiffies);
		return false;
	}
	if (isp->nr)
		isp->nr_lut = isp->nr;
	isp48_abf_load_lut(vfe, isp, !isp->abf_bank);
	isp_w(vfe, ISP48_ABF_CFG, isp->abf_cfg | (isp->abf_bank ? ISP48_ABF_CFG_BANK : 0));
	isp48_abf_strength(vfe, isp);
	return true;
}

static void isp48_apply_nf(struct vfe_device *vfe, struct vfe48_isp *isp, u32 what, bool live)
{
	if (isp->abf_on && (what & ISP48_APPLY_NR)) {
		if (live)
			isp48_abf_follow(vfe, isp);
		isp48_abf_strength(vfe, isp);
	}
	if (isp->abf_on && (what & ISP48_APPLY_BLS))
		isp_w(vfe, ISP48_ABF_BPC_CFG1, 4 | (4 << 4) | (min_t(u32, isp->black, 4095) << 8));
	if (isp->bpc_session && (what & (ISP48_APPLY_BPC | ISP48_APPLY_WB | ISP48_APPLY_BLS)))
		isp48_write_bpc(vfe, isp);
}

/*
 * A table change that had to wait for the guard time, and every RGB LUT change made while streaming (process
 * context). Patch 0009: the LUT is 3 x 512 table words. Loading them in one section of the lock kept interrupts off
 * for about 1,550 register writes; now each channel is its own section. Between the sections the stream may stop or
 * restart (the load is given up: a stream start loads the stored LUT itself) and the control may be written again
 * (the snapshot is loaded as it was taken, the new value follows after the guard). Only this work loads the LUT
 * while streaming, so two loads never overlap.
 */
static void isp48_bank_work(struct work_struct *work)
{
	struct vfe48_isp *isp = container_of(to_delayed_work(work), struct vfe48_isp, bank_work);
	struct vfe_device *vfe = container_of(isp, struct vfe_device, a6l_isp);
	unsigned long flags;
	bool gamma = false;
	u32 stream = 0, bank = 0;
	unsigned int c;

	spin_lock_irqsave(&vfe->output_lock, flags);
	if (isp->live && vfe->power_count > 0) {
		bool abf = isp48_abf_follow(vfe, isp);
		bool lsc = isp48_lsc_follow(vfe, isp);

		if (abf || lsc)
			vfe->res->hw_ops->reg_update(vfe, VFE_LINE_PIX);
		gamma = isp48_gamma_begin(vfe, isp);
		stream = isp->stream_gen;
		bank = !isp->gamma_bank;
	}
	spin_unlock_irqrestore(&vfe->output_lock, flags);

	for (c = 0; gamma && c < 3; c++) {
		spin_lock_irqsave(&vfe->output_lock, flags);
		gamma = isp->live && vfe->power_count > 0 && isp->stream_gen == stream;
		if (gamma) {
			isp48_gamma_load_channel(vfe, bank, c, isp->lut_load);
			if (c == 2)
				isp48_gamma_select(vfe, isp, bank);
		}
		spin_unlock_irqrestore(&vfe->output_lock, flags);
	}
}

static void isp48_apply(struct vfe_device *vfe, struct vfe48_isp *isp, u32 what, bool live)
{
	isp48_apply_nf(vfe, isp, what, live);
	if (live && (what & ISP48_APPLY_LSC))
		isp48_lsc_follow(vfe, isp);
	if (what & ISP48_APPLY_BLS)
		isp48_write_bls(vfe, isp);
	if (what & (ISP48_APPLY_DGAIN | ISP48_APPLY_BLS))
		isp48_write_dgain(vfe, isp);	/* demux black follows the BLS offset */
	if (what & ISP48_APPLY_WB)
		isp48_write_wb(vfe, isp);
	if (what & ISP48_APPLY_CCM)
		isp48_write_ccm(vfe, isp);
	/* patch 0009: stream start only; while streaming the LUT goes through isp48_bank_work() */
	if ((what & ISP48_APPLY_GAMMA) && !live) {
		if (isp->gamma) {
			isp48_write_gamma(vfe, isp);
			isp_set(vfe, ISP48_MODULE_COLOR_EN, ISP48_COLOR_EN_GAMMA);
		} else {
			isp_clr(vfe, ISP48_MODULE_COLOR_EN, ISP48_COLOR_EN_GAMMA);
		}
	}
}

/*
 * Called from vfe_set_demux_cfg() (vfe_enable_output, output_lock held, before the PIX
 * REG_UPDATE) when the PIX sink format is Bayer.
 */
void vfe48_isp_configure(struct vfe_device *vfe, struct vfe_line *line)
{
	struct vfe48_isp *isp = &vfe->a6l_isp;
	u32 lens;
	u8 pattern;

	if (!vfe48_isp_bayer_pattern(line->fmt[MSM_VFE_PAD_SINK].code, &pattern))
		return;

	isp->pattern = pattern;
	isp->abf_on = false;
	isp->nr_lut = 0;
	isp->bpc_session = false;
	isp->lsc_on = false;
	/* patch 0009: a new stream: the stored LUT goes into bank 0 below; a load of the last stream is given up */
	isp->stream_gen++;
	isp->gamma_dirty = false;
	isp->gamma_bank_jiffies = jiffies;
	isp->gamma_bank_seq = 0;
	isp->lut_gen_hw = isp->lut_gen;
	isp->lut_seq_hw = 0;
	isp48_write_demux(vfe, isp, pattern);
	isp48_write_demosaic(vfe, isp);
	isp48_write_ce(vfe);
	isp48_apply(vfe, isp, ISP48_APPLY_BLS | ISP48_APPLY_CCM | ISP48_APPLY_GAMMA, false);

	lens = readl_relaxed(vfe->base + ISP48_MODULE_LENS_EN);
	lens &= ~(ISP48_LENS_EN_CHROMA_UPSAMPLE | ISP48_LENS_EN_ABF | ISP48_LENS_EN_BPC | ISP48_LENS_EN_ROLLOFF);
	lens |= ISP48_LENS_EN_DEMUX | ISP48_LENS_EN_BLS | ISP48_LENS_EN_DEMOSAIC;

	/*
	 * Round 6: noise filters. Patch 0005: the ABF is on in every stream (a strength of 0 at stream start no longer
	 * leaves the whole session without it); with strength 0 its preserve weight is 1.0, and the table is built for
	 * the default strength until the control says otherwise.
	 */
	if (a6l_isp_nf & 1) {
		isp->abf_on = true;
		isp->nr_lut = a6l_isp_abf_live && isp->nr ? isp->nr : clamp_t(uint, a6l_isp_nr_def, 1, 255);
		isp48_write_abf(vfe, isp, line->fmt[MSM_VFE_PAD_SINK].width, line->fmt[MSM_VFE_PAD_SINK].height);
		lens |= ISP48_LENS_EN_ABF;
	}
	if ((a6l_isp_nf & 2) && isp->bpc) {
		isp->bpc_session = true;
		isp48_write_bpc(vfe, isp);
		lens |= ISP48_LENS_EN_BPC;
	}
	/* Patch 0006: lens shading, tables in bank 0 */
	if (a6l_isp_lsc > 0 && !isp->lsc_unity &&
	    isp48_lsc_grid(line->fmt[MSM_VFE_PAD_SINK].width, line->fmt[MSM_VFE_PAD_SINK].height, &isp->lsc_grid)) {
		isp->lsc_w = line->fmt[MSM_VFE_PAD_SINK].width;
		isp->lsc_h = line->fmt[MSM_VFE_PAD_SINK].height;
		isp48_lsc_load(vfe, isp, 0);
		isp->lsc_on = true;
		lens |= ISP48_LENS_EN_ROLLOFF;
	}
	isp_w(vfe, ISP48_MODULE_LENS_EN, lens);
	isp_w(vfe, ISP48_MODULE_COLOR_EN, ISP48_COLOR_EN_CC | ISP48_COLOR_EN_CE |
	      (isp->gamma ? ISP48_COLOR_EN_GAMMA : 0));
	if (a6l_isp_xform) {
		isp48_write_xform_enc(vfe);
		isp_set(vfe, ISP48_MODULE_ZOOM_EN, ISP48_ZOOM_EN_COLOR_XFORM_ENC);
	} else {
		isp_clr(vfe, ISP48_MODULE_ZOOM_EN, ISP48_ZOOM_EN_COLOR_XFORM_ENC);
	}
	isp->live = true;

	if (a6l_isp_dbg)
		dev_info(vfe->camss->dev,
			 "A6L_ISP vfe%u bayer %ux%u pattern %u lens %08x color %08x zoom %08x core %08x bls %08x wb %08x/%08x lut %08x nr %u bpc %u abf table %u%s preserve %u lsc %s %ux%u blocks, subgrid %ux%u x %u, cfg %08x\n",
			 vfe->id, line->fmt[MSM_VFE_PAD_SINK].width, line->fmt[MSM_VFE_PAD_SINK].height,
			 pattern, readl_relaxed(vfe->base + ISP48_MODULE_LENS_EN),
			 readl_relaxed(vfe->base + ISP48_MODULE_COLOR_EN), readl_relaxed(vfe->base + 0x04c),
			 readl_relaxed(vfe->base + 0x050), readl_relaxed(vfe->base + ISP48_BLS_CFG),
			 readl_relaxed(vfe->base + ISP48_DEMO_WB_L_CFG0),
			 readl_relaxed(vfe->base + ISP48_DEMO_WB_L_CFG1),
			 readl_relaxed(vfe->base + ISP48_RGB_LUT_CFG), isp->abf_on ? isp->nr : 0,
			 isp->bpc_session ? isp->bpc : 0, isp->nr_lut, isp->np_lut ? " (profile)" : "",
			 readl_relaxed(vfe->base + ISP48_ABF_NOISE_PRSV_GRGB) & 0x1ff,
			 isp->lsc_on ? "on" : isp->lsc_unity ? "off (no mesh)" : "off",
			 isp->lsc_on ? isp->lsc_grid.nx : 0, isp->lsc_on ? isp->lsc_grid.ny : 0,
			 isp->lsc_on ? isp->lsc_grid.sgh : 0, isp->lsc_on ? isp->lsc_grid.sgv : 0,
			 isp->lsc_on ? 1U << isp->lsc_grid.level : 0,
			 isp->lsc_on ? readl_relaxed(vfe->base + ISP48_ROLLOFF_CFG) : 0);
}

/* Called from vfe_set_module_cfg(vfe, 0) (output_lock held) */
void vfe48_isp_disable(struct vfe_device *vfe)
{
	vfe->a6l_isp.live = false;
	if (a6l_isp_dbg >= 2 && vfe->a6l_isp.bpc_session)
		dev_info(vfe->camss->dev, "A6L_ISP vfe%u BPC corrected (last frame): hot %u cold %u\n", vfe->id,
			 readl_relaxed(vfe->base + ISP48_BPC_STATS) & 0xffff, readl_relaxed(vfe->base + ISP48_BPC_STATS) >> 16);
	vfe->a6l_isp.abf_on = false;
	vfe->a6l_isp.nr_lut = 0;
	vfe->a6l_isp.bpc_session = false;
	vfe->a6l_isp.lsc_on = false;
	isp_clr(vfe, ISP48_MODULE_LENS_EN, ISP48_LENS_EN_BLS | ISP48_LENS_EN_DEMOSAIC | ISP48_LENS_EN_ABF |
		ISP48_LENS_EN_BPC | ISP48_LENS_EN_ROLLOFF);
	isp_clr(vfe, ISP48_MODULE_COLOR_EN, ISP48_COLOR_EN_CC | ISP48_COLOR_EN_GAMMA | ISP48_COLOR_EN_CE);
	isp_clr(vfe, ISP48_MODULE_ZOOM_EN, ISP48_ZOOM_EN_COLOR_XFORM_ENC);
	if (a6l_isp_dbg >= 2)
		dev_info(vfe->camss->dev, "A6L_ISP vfe%u stop (controls now stored only)\n", vfe->id);
}

/*
 * M3: called by vfe_get() after a power-up/reset and by vfe_put() before the clocks/power domain go off. A stale
 * "live" (e.g. a failed STREAMON that never ran the PIX disable path) must never let a control write reach an
 * unclocked VFE.
 */
void vfe48_isp_power(struct vfe_device *vfe, bool on)
{
	unsigned long flags;
	bool was;

	/* 0005: no table change may run after the clocks are off (the work itself checks "live" under the lock) */
	if (!on && vfe->a6l_isp.hdl_ready)
		cancel_delayed_work_sync(&vfe->a6l_isp.bank_work);

	spin_lock_irqsave(&vfe->output_lock, flags);
	was = vfe->a6l_isp.live;
	vfe->a6l_isp.live = false;
	spin_unlock_irqrestore(&vfe->output_lock, flags);
	if (was)
		dev_warn(vfe->camss->dev, "A6L_ISP vfe%u power %s with the Bayer pipeline still marked live: cleared\n",
			 vfe->id, on ? "up" : "down");
	else if (a6l_isp_dbg >= 2)
		dev_info(vfe->camss->dev, "A6L_ISP vfe%u power %s\n", vfe->id, on ? "up" : "down");
}

static int vfe48_isp_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct vfe_device *vfe = container_of(ctrl->handler, struct vfe_device, a6l_isp.hdl);
	struct vfe48_isp *isp = &vfe->a6l_isp;
	unsigned long flags;
	bool live, deferred = false;
	u32 what;

	/*
	 * Patch 0009 (review K2): the values are stored under the lock. The bank work and a stream start read them
	 * under it, and neither may see half of a new table or a table of one write with the mode of another.
	 */
	spin_lock_irqsave(&vfe->output_lock, flags);
	switch (ctrl->id) {
	case A6L_CID_ISP_BLACK_LEVEL:
		isp->black = ctrl->val;
		what = ISP48_APPLY_BLS;
		break;
	case V4L2_CID_RED_BALANCE:
		isp->wb[0] = ctrl->val;
		what = ISP48_APPLY_WB;
		break;
	case A6L_CID_ISP_GREEN_BALANCE:
		isp->wb[1] = ctrl->val;
		what = ISP48_APPLY_WB;
		break;
	case V4L2_CID_BLUE_BALANCE:
		isp->wb[2] = ctrl->val;
		what = ISP48_APPLY_WB;
		break;
	case A6L_CID_ISP_CCM(0) ... A6L_CID_ISP_CCM(8):
		isp->ccm[ctrl->id - A6L_CID_ISP_CCM(0)] = ctrl->val;
		what = ISP48_APPLY_CCM;
		break;
	case A6L_CID_ISP_GAMMA:
		isp->gamma = ctrl->val;
		isp->lut_gen++;
		what = ISP48_APPLY_GAMMA;
		break;
	case A6L_CID_ISP_GAMMA_LUT:
		memcpy(isp->lut, ctrl->p_new.p_u16, sizeof(isp->lut));
		what = 0;
		if (isp->gamma == 2) {		/* else the hardware does not use this table */
			isp->lut_gen++;
			what = ISP48_APPLY_GAMMA;
		}
		break;
	case A6L_CID_ISP_LUT_LIVE:
		isp->lut_live_req = ctrl->val;
		/* a LUT stored while this was off is loaded now */
		what = isp->lut_gen != isp->lut_gen_hw ? ISP48_APPLY_GAMMA : 0;
		break;
	case V4L2_CID_DIGITAL_GAIN:
		isp->dgain = ctrl->val;
		what = ISP48_APPLY_DGAIN;
		break;
	case A6L_CID_ISP_NOISE:
		isp->nr = ctrl->val;
		what = ISP48_APPLY_NR;
		break;
	case A6L_CID_ISP_BPC:
		isp->bpc = ctrl->val;
		what = ISP48_APPLY_BPC;
		break;
	case A6L_CID_ISP_LSC_MESH:
		isp48_lsc_store(isp, ctrl->p_new.p_u16);	/* the bank work reads it */
		what = ISP48_APPLY_LSC;
		break;
	case A6L_CID_ISP_NOISE_PROFILE:
		memcpy(isp->np, ctrl->p_new.p_u16, sizeof(isp->np));
		isp->np_dirty = true;
		what = ISP48_APPLY_NR;
		break;
	default:
		spin_unlock_irqrestore(&vfe->output_lock, flags);
		return -EINVAL;
	}

	/* Not streaming: the value is used at the next stream start */
	live = isp->live && vfe->power_count > 0;
	if (live && (what & ISP48_APPLY_GAMMA)) {
		what &= ~ISP48_APPLY_GAMMA;
		if (isp48_lut_live(isp)) {
			/* patch 0009: loaded by the work, at once when the bank guard allows it */
			isp->gamma_dirty = true;
			mod_delayed_work(system_wq, &isp->bank_work, 0);
		} else {
			deferred = true;	/* stored; programmed at the next stream start */
		}
	}
	if (live && what) {
		isp48_apply(vfe, isp, what, true);
		vfe->res->hw_ops->reg_update(vfe, VFE_LINE_PIX);
	}
	spin_unlock_irqrestore(&vfe->output_lock, flags);

	if (a6l_isp_dbg >= 2)
		dev_info_ratelimited(vfe->camss->dev, "A6L_ISP vfe%u ctrl 0x%x = %d %s\n", vfe->id, ctrl->id,
				     ctrl->is_array ? -1 : ctrl->val,
				     deferred ? "deferred to next stream" : live ? "applied" : "stored");

	return 0;
}

/*
 * Patch 0008: "ISP State". What is on in the running stream is decided in vfe48_isp_configure() from the module
 * parameters, the controls and the frame size; user space reads the outcome here instead of guessing it.
 */
static int vfe48_isp_g_ctrl(struct v4l2_ctrl *ctrl)
{
	struct vfe_device *vfe = container_of(ctrl->handler, struct vfe_device, a6l_isp.hdl);
	struct vfe48_isp *isp = &vfe->a6l_isp;
	unsigned long flags;
	u32 state = 0;

	/* patch 0009: which LUT the hardware uses (layout: the header) */
	if (ctrl->id == A6L_CID_ISP_LUT_STATE) {
		u32 *p = ctrl->p_new.p_u32;

		spin_lock_irqsave(&vfe->output_lock, flags);
		p[0] = isp->lut_gen;
		p[1] = isp->lut_gen_hw;
		p[2] = isp->lut_seq_hw;
		p[3] = isp->live && vfe->power_count > 0 ? isp48_frames(vfe) : 0;
		spin_unlock_irqrestore(&vfe->output_lock, flags);
		return 0;
	}
	if (ctrl->id != A6L_CID_ISP_STATE)
		return -EINVAL;

	spin_lock_irqsave(&vfe->output_lock, flags);
	if (a6l_isp_lsc > 0)
		state |= A6L_ISP_STATE_LSC_ALLOWED;
	if (isp->live && vfe->power_count > 0) {
		state |= A6L_ISP_STATE_STREAMING;
		if (isp->lsc_on)
			state |= A6L_ISP_STATE_LSC_ON | (a6l_isp_lsc >= 2 ? A6L_ISP_STATE_LSC_LIVE : 0);
		if (isp->abf_on)
			state |= A6L_ISP_STATE_ABF_ON | (isp->np_lut ? A6L_ISP_STATE_ABF_PROFILE : 0);
		if (isp48_lut_live(isp))
			state |= A6L_ISP_STATE_LUT_LIVE;
	}
	spin_unlock_irqrestore(&vfe->output_lock, flags);
	ctrl->val = state;
	return 0;
}

static const struct v4l2_ctrl_ops vfe48_isp_ctrl_ops = {
	.s_ctrl = vfe48_isp_s_ctrl,
	.g_volatile_ctrl = vfe48_isp_g_ctrl,
};

static const char * const vfe48_isp_gamma_menu[] = {
	"Bypass",
	"sRGB",
	"Custom LUT",
};

static const char * const vfe48_isp_ccm_names[9] = {
	"ISP CCM R from R", "ISP CCM R from G", "ISP CCM R from B",
	"ISP CCM G from R", "ISP CCM G from G", "ISP CCM G from B",
	"ISP CCM B from R", "ISP CCM B from G", "ISP CCM B from B",
};

int vfe48_isp_init_ctrls(struct vfe_device *vfe, struct v4l2_subdev *sd)
{
	struct vfe48_isp *isp = &vfe->a6l_isp;
	struct v4l2_ctrl_handler *hdl = &isp->hdl;
	struct v4l2_ctrl_config cfg = {
		.ops = &vfe48_isp_ctrl_ops,
		.type = V4L2_CTRL_TYPE_INTEGER,
		.step = 1,
	};
	unsigned int i;
	int ret;

	isp->black = min_t(uint, a6l_isp_black, 4095);
	isp->wb[0] = isp->wb[1] = isp->wb[2] = 128;
	for (i = 0; i < 9; i++)
		isp->ccm[i] = (i % 4) ? 0 : 128;
	isp->gamma = 1;
	isp->gamma_bank = 0;
	isp->lut_live_req = 0;
	isp->gamma_dirty = false;
	isp->gamma_bank_jiffies = jiffies;
	isp->gamma_bank_seq = 0;
	isp->lut_gen = 0;
	isp->lut_gen_hw = 0;
	isp->lut_seq_hw = 0;
	isp->lut_load_gen = 0;
	isp->stream_gen = 0;
	isp->dgain = 1024;
	memcpy(isp->lut, vfe48_gamma_srgb, sizeof(isp->lut));
	isp->live = false;
	isp->nr = min_t(uint, a6l_isp_nr_def, 255);
	isp->bpc = min_t(uint, a6l_isp_bpc_def, 255);
	isp->abf_on = false;
	isp->nr_lut = 0;
	isp->bpc_session = false;
	isp->abf_bank = 0;
	isp->abf_bank_jiffies = jiffies;
	isp->abf_bank_seq = 0;
	memset(isp->np, 0, sizeof(isp->np));
	isp->np_dirty = false;
	isp->np_lut = false;
	for (i = 0; i < ARRAY_SIZE(isp->lsc_mesh); i++)
		isp->lsc_mesh[i] = ISP48_LSC_UNITY;
	isp->lsc_unity = true;
	isp->lsc_on = false;
	isp->lsc_dirty = false;
	isp->lsc_bank = 0;
	isp->lsc_bank_jiffies = jiffies;
	isp->lsc_bank_seq = 0;
	INIT_DELAYED_WORK(&isp->bank_work, isp48_bank_work);

	v4l2_ctrl_handler_init(hdl, 29);

	cfg.id = A6L_CID_ISP_BLACK_LEVEL;
	cfg.name = "ISP Black Level";
	cfg.min = 0;
	cfg.max = 4095;
	cfg.def = isp->black;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	v4l2_ctrl_new_std(hdl, &vfe48_isp_ctrl_ops, V4L2_CID_RED_BALANCE, 0, 4095, 1, 128);
	v4l2_ctrl_new_std(hdl, &vfe48_isp_ctrl_ops, V4L2_CID_BLUE_BALANCE, 0, 4095, 1, 128);

	cfg.id = A6L_CID_ISP_GREEN_BALANCE;
	cfg.name = "ISP Green Balance";
	cfg.def = 128;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	cfg.min = -2048;
	cfg.max = 2047;
	for (i = 0; i < 9; i++) {
		cfg.id = A6L_CID_ISP_CCM(i);
		cfg.name = vfe48_isp_ccm_names[i];
		cfg.def = isp->ccm[i];
		v4l2_ctrl_new_custom(hdl, &cfg, NULL);
	}

	cfg.id = A6L_CID_ISP_GAMMA;
	cfg.name = "ISP Gamma";
	cfg.type = V4L2_CTRL_TYPE_MENU;
	cfg.min = 0;
	cfg.max = ARRAY_SIZE(vfe48_isp_gamma_menu) - 1;
	cfg.step = 0;
	cfg.def = 1;
	cfg.qmenu = vfe48_isp_gamma_menu;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	/* 512 x 14-bit LUT (input = 14-bit linear / 32), same table on R, G, B; used with ISP Gamma = Custom LUT */
	memset(&cfg, 0, sizeof(cfg));
	cfg.ops = &vfe48_isp_ctrl_ops;
	cfg.id = A6L_CID_ISP_GAMMA_LUT;
	cfg.name = "ISP Gamma LUT";
	cfg.type = V4L2_CTRL_TYPE_U16;
	cfg.min = 0;
	cfg.max = 16383;
	cfg.step = 1;
	cfg.def = 0;
	cfg.dims[0] = A6L_ISP_LUT_ENTRIES;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	/* DEMUX digital gain, Q10 (1024 = 1.0, max 31.99) */
	v4l2_ctrl_new_std(hdl, &vfe48_isp_ctrl_ops, V4L2_CID_DIGITAL_GAIN, 1024, 32767, 1, 1024);

	/* Round 6: noise filter strengths (0 = off). Patch 0005: the ABF table and blend follow the control live */
	memset(&cfg, 0, sizeof(cfg));
	cfg.ops = &vfe48_isp_ctrl_ops;
	cfg.type = V4L2_CTRL_TYPE_INTEGER;
	cfg.min = 0;
	cfg.max = 255;
	cfg.step = 1;
	cfg.id = A6L_CID_ISP_NOISE;
	cfg.name = "ISP Noise Filter";
	cfg.def = isp->nr;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);
	cfg.id = A6L_CID_ISP_BPC;
	cfg.name = "ISP Bad Pixel Correction";
	cfg.def = isp->bpc;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	/*
	 * Patch 0006: lens shading mesh, the stock tuning's layout: R, Gr, Gb, B, each 17 x 13 gains row-major over
	 * the full sensor area, Q12 (4096 = 1.0, the default: block off).
	 */
	memset(&cfg, 0, sizeof(cfg));
	cfg.ops = &vfe48_isp_ctrl_ops;
	cfg.id = A6L_CID_ISP_LSC_MESH;
	cfg.name = "ISP Lens Shading Mesh";
	cfg.type = V4L2_CTRL_TYPE_U16;
	cfg.min = ISP48_LSC_UNITY;
	cfg.max = ISP48_LSC_MAX;
	cfg.step = 1;
	cfg.def = ISP48_LSC_UNITY;
	cfg.dims[0] = A6L_ISP_LSC_MESH_ENTRIES;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	/* Patch 0007: ABF noise profile (layout: A6L_ISP_NP_* in the header); all 0 = none */
	memset(&cfg, 0, sizeof(cfg));
	cfg.ops = &vfe48_isp_ctrl_ops;
	cfg.id = A6L_CID_ISP_NOISE_PROFILE;
	cfg.name = "ISP Noise Profile";
	cfg.type = V4L2_CTRL_TYPE_U16;
	cfg.min = 0;
	cfg.max = 65535;
	cfg.step = 1;
	cfg.def = 0;
	cfg.dims[0] = A6L_ISP_NP_ENTRIES;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	/*
	 * Patch 0005: what this driver version does, for userspace (libcamera DebayerHwIsp) to adapt: with
	 * A6L_ISP_CAP_ABF_STRENGTH the noise control is the wanted strength at any time (no carry-over, no inverted
	 * blend), so the 0112 workaround must not be applied.
	 */
	memset(&cfg, 0, sizeof(cfg));
	cfg.ops = &vfe48_isp_ctrl_ops;
	cfg.type = V4L2_CTRL_TYPE_BITMASK;
	cfg.flags = V4L2_CTRL_FLAG_READ_ONLY;
	cfg.id = A6L_CID_ISP_CAPS;
	cfg.name = "ISP Capabilities";
	cfg.max = A6L_ISP_CAPS;
	cfg.def = A6L_ISP_CAPS;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	/* Patch 0008: what the driver does right now (vfe48_isp_g_ctrl) */
	memset(&cfg, 0, sizeof(cfg));
	cfg.ops = &vfe48_isp_ctrl_ops;
	cfg.type = V4L2_CTRL_TYPE_BITMASK;
	cfg.flags = V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_VOLATILE;
	cfg.id = A6L_CID_ISP_STATE;
	cfg.name = "ISP State";
	cfg.max = A6L_ISP_STATE_ALL;
	cfg.def = 0;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	/* Patch 0009: user space asks for LUT changes while streaming; and reads which LUT the hardware uses */
	memset(&cfg, 0, sizeof(cfg));
	cfg.ops = &vfe48_isp_ctrl_ops;
	cfg.type = V4L2_CTRL_TYPE_INTEGER;
	cfg.id = A6L_CID_ISP_LUT_LIVE;
	cfg.name = "ISP Live LUT";
	cfg.min = 0;
	cfg.max = 1;
	cfg.step = 1;
	cfg.def = 0;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	memset(&cfg, 0, sizeof(cfg));
	cfg.ops = &vfe48_isp_ctrl_ops;
	cfg.type = V4L2_CTRL_TYPE_U32;
	cfg.flags = V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_VOLATILE;
	cfg.id = A6L_CID_ISP_LUT_STATE;
	cfg.name = "ISP LUT State";
	cfg.min = 0;
	cfg.max = 0xffffffff;
	cfg.step = 1;
	cfg.def = 0;
	cfg.dims[0] = A6L_ISP_LUT_STATE_ENTRIES;
	v4l2_ctrl_new_custom(hdl, &cfg, NULL);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}

	sd->ctrl_handler = hdl;
	isp->hdl_ready = true;
	return 0;
}

void vfe48_isp_free_ctrls(struct vfe_device *vfe)
{
	if (!vfe->a6l_isp.hdl_ready)
		return;
	cancel_delayed_work_sync(&vfe->a6l_isp.bank_work);
	v4l2_ctrl_handler_free(&vfe->a6l_isp.hdl);
	vfe->a6l_isp.hdl_ready = false;
}
