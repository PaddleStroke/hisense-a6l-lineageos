// SPDX-License-Identifier: GPL-2.0
/*
 * Host test for camss-vfe-4-8-isp.c: the driver file is compiled unchanged against shim/ (a recording register
 * space, a settable jiffies, a frame counter, a delayed work that the test runs by hand) and driven through its real
 * entry points: vfe48_isp_init_ctrls(), the s_ctrl and g_volatile_ctrl callbacks, vfe48_isp_configure(),
 * vfe48_isp_disable().
 *
 * Expected values in this file were worked out by hand from the formulas in the Qualcomm sources the driver cites
 * (abf48.c noise_std_lut_gen, abf48_reg.h, mesh_rolloff44.c, include47/mesh_rolloff_reg.h), not by running the driver.
 *
 * Build and run: tests/run-tests.sh
 */
#include <math.h>

#include "camss-vfe-4-8-isp.c"

u32 kshim_regs[0x1000 / 4];
FILE *kshim_log;
unsigned long jiffies = 100000;

static u32 dmi_mem[0x40][1024];
static unsigned int dmi_count[0x40];
static unsigned int dmi_pos, dmi_chan;
static unsigned int reg_updates, failures, checks;

/* patch 0009: the lock of the shim; table words written inside one locked section; what a test does between two */
int kshim_lock_depth;
static unsigned int hold_dmi, hold_dmi_max;
static void (*between_sections)(void);
static void unlock_hook(void)
{
	void (*f)(void) = between_sections;

	hold_dmi = 0;
	if (f) {
		between_sections = NULL;	/* once; the hook may take the lock itself */
		f();
	}
}
void (*kshim_unlock_hook)(void) = unlock_hook;

void kshim_write(u32 val, void *addr)
{
	u32 reg = (u32)((char *)addr - (char *)kshim_regs);

	if (reg == 0xc30) {
		if (dmi_chan < 0x40 && dmi_pos < 1024) {
			dmi_mem[dmi_chan][dmi_pos++] = val;
			dmi_count[dmi_chan] = dmi_pos;
		}
		if (kshim_lock_depth > 0 && ++hold_dmi > hold_dmi_max)
			hold_dmi_max = hold_dmi;
		return;
	}
	if (reg == 0xc24) {
		dmi_chan = val & 0xff;
		dmi_pos = 0;
	}
	kshim_regs[reg / 4] = val;
	if (kshim_log)
		fprintf(kshim_log, "W %03x %08x\n", reg, val);
}

u32 kshim_read(void *addr)
{
	return kshim_regs[((char *)addr - (char *)kshim_regs) / 4];
}

static struct v4l2_ctrl ctrl_pool[64];
static unsigned int ctrl_used;
static u16 ctrl_payload[64][1024];

int v4l2_ctrl_handler_init(struct v4l2_ctrl_handler *hdl, unsigned int n)
{
	(void)n;
	memset(hdl, 0, sizeof(*hdl));
	return 0;
}

static struct v4l2_ctrl *new_ctrl(struct v4l2_ctrl_handler *hdl, u32 id, const char *name, int type, s64 min, s64 max,
				  s64 def, u32 elems, u32 flags)
{
	struct v4l2_ctrl *c = &ctrl_pool[ctrl_used];

	if (min > max || (!elems && (def < min || def > max))) {
		hdl->error = -ERANGE;
		return NULL;
	}
	memset(c, 0, sizeof(*c));
	c->handler = hdl;
	c->id = id;
	c->name = name;
	c->type = type;
	c->minimum = min;
	c->maximum = max;
	c->val = (s32)def;
	c->flags = flags;
	c->is_array = elems > 0;
	c->elems = elems;
	c->p_new.p_u16 = ctrl_payload[ctrl_used];
	ctrl_used++;
	hdl->ctrls[hdl->n++] = c;
	return c;
}

struct v4l2_ctrl *v4l2_ctrl_new_custom(struct v4l2_ctrl_handler *hdl, const struct v4l2_ctrl_config *cfg, void *priv)
{
	(void)priv;
	return new_ctrl(hdl, cfg->id, cfg->name, cfg->type, cfg->min, cfg->max, cfg->def, cfg->dims[0], cfg->flags);
}

struct v4l2_ctrl *v4l2_ctrl_new_std(struct v4l2_ctrl_handler *hdl, const struct v4l2_ctrl_ops *ops, u32 id, s64 min,
				    s64 max, u64 step, s64 def)
{
	(void)ops;
	(void)step;
	return new_ctrl(hdl, id, "std", V4L2_CTRL_TYPE_INTEGER, min, max, def, 0, 0);
}

void v4l2_ctrl_handler_free(struct v4l2_ctrl_handler *hdl)
{
	hdl->n = 0;
}

/* ---- test harness ---- */

static void fake_reg_update(struct vfe_device *vfe, enum vfe_line_id line)
{
	(void)vfe;
	(void)line;
	reg_updates++;
}

static const struct vfe_hw_ops fake_ops = { .reg_update = fake_reg_update };
static const struct vfe_subdev_resources fake_res = { .hw_ops = &fake_ops };
static struct device fake_dev;
static struct camss fake_camss = { .dev = &fake_dev };
static struct vfe_device vfe;
static struct v4l2_subdev sd;
static struct vfe_line line;

static struct v4l2_ctrl *find_ctrl(u32 id)
{
	unsigned int i;

	for (i = 0; i < vfe.a6l_isp.hdl.n; i++)
		if (vfe.a6l_isp.hdl.ctrls[i]->id == id)
			return vfe.a6l_isp.hdl.ctrls[i];
	return NULL;
}

static int set_ctrl(u32 id, s32 val)
{
	struct v4l2_ctrl *c = find_ctrl(id);

	if (!c || (c->flags & V4L2_CTRL_FLAG_READ_ONLY) || val < c->minimum || val > c->maximum)
		return -EINVAL;
	c->val = val;
	return vfe48_isp_s_ctrl(c);
}

static void run_due_work(void)
{
	struct delayed_work *d = &vfe.a6l_isp.bank_work;

	if (d->pending && time_after_eq(jiffies, d->due)) {
		d->pending = false;
		d->work.func(&d->work);
	}
}

/*
 * Time passes one tick (4 ms) at a time; the PIX output completes test_fps frames per second meanwhile (0 = none:
 * the test adds them with frames()). Due work runs at every tick, as the kernel's would.
 */
static unsigned int test_fps = 30, frame_phase;

static void frames(unsigned int n)
{
	vfe.line[VFE_LINE_PIX].output.sequence += n;
}

static void advance_ms(unsigned int ms)
{
	unsigned long n = msecs_to_jiffies(ms);

	while (n--) {
		jiffies++;
		frame_phase += test_fps * (1000 / HZ);
		if (frame_phase >= 1000) {
			frame_phase -= 1000;
			frames(1);
		}
		run_due_work();
	}
}

static u32 get_state(void)
{
	struct v4l2_ctrl *c = find_ctrl(A6L_CID_ISP_STATE);

	if (!c || vfe48_isp_ctrl_ops.g_volatile_ctrl != vfe48_isp_g_ctrl || vfe48_isp_g_ctrl(c))
		return 0xffffffff;
	return (u32)c->val;
}

static u32 reg(u32 r)
{
	return kshim_regs[r / 4];
}

#define CHECK(name, got, want) do { \
	unsigned long long g_ = (unsigned long long)(got), w_ = (unsigned long long)(want); \
	checks++; \
	if (g_ != w_) { \
		failures++; \
		printf("FAIL %s: got 0x%llx (%llu), expected 0x%llx (%llu)\n", name, g_, g_, w_, w_); \
	} \
} while (0)

static void fresh(u32 w, u32 h)
{
	memset(kshim_regs, 0, sizeof(kshim_regs));
	memset(dmi_mem, 0, sizeof(dmi_mem));
	memset(dmi_count, 0, sizeof(dmi_count));
	memset(&vfe, 0, sizeof(vfe));
	ctrl_used = 0;
	reg_updates = 0;
	frame_phase = 0;
	vfe.camss = &fake_camss;
	vfe.base = kshim_regs;
	vfe.res = &fake_res;
	vfe.power_count = 1;
	line.fmt[MSM_VFE_PAD_SINK].width = w;
	line.fmt[MSM_VFE_PAD_SINK].height = h;
	line.fmt[MSM_VFE_PAD_SINK].code = MEDIA_BUS_FMT_SRGGB10_1X10;
	CHECK("init_ctrls", vfe48_isp_init_ctrls(&vfe, &sd), 0);
}

/*
 * Item A (patch 0005). ABF noise table entry i for strength n (abf48.c noise_std_lut_gen with the driver's 8x
 * reference profile scaled by n / 192, edge softness 3.0): x = min(round(8192 * 192 / (std[i] * n * 3)), 511),
 * entry = x | |x(i+1) - x(i)| << 9. std[1] = 28, std[2] = 40.
 *   n = 96:  x1 = round(1572864 / 8064) = 195, x2 = round(1572864 / 11520) = 137 -> entry1 = 195 | 58 << 9
 *   n = 160: x1 = round(1572864 / 13440) = 117, x2 = round(1572864 / 19200) = 82 -> entry1 = 117 | 35 << 9
 *   n = 224: x1 = round(1572864 / 18816) = 84,  x2 = round(1572864 / 26880) = 59 -> entry1 = 84 | 25 << 9
 *   n = 32:  x1 = 511 (585 capped),             x2 = round(1572864 / 3840) = 410 -> entry1 = 511 | 101 << 9
 * Preserve weight register 0x644 / 0x648 = shift 10 << 24 | weight (abf48_reg.h ISP_ABF34_NoisePrsvCfg).
 */
static void test_abf_sessions(void)
{
	const u32 prsv = 10U << 24;

	/* Session 1 starts after a bright session left strength 0: the ABF must still be on, filtering nothing */
	fresh(2880, 2156);
	CHECK("A1 caps control", find_ctrl(A6L_CID_ISP_CAPS) ? find_ctrl(A6L_CID_ISP_CAPS)->val & 1 : 0, 1);
	CHECK("A1 set 0 stored", set_ctrl(A6L_CID_ISP_NOISE, 0), 0);
	CHECK("A1 nothing written before the stream", reg(0x644), 0);
	vfe48_isp_configure(&vfe, &line);
	CHECK("A1 ABF enabled (LENS_EN bit 7)", reg(0x040) >> 7 & 1, 1);
	CHECK("A1 table in bank 0 (DMI channel 0x0c), 64 entries", dmi_count[0x0c], 64);
	CHECK("A1 table built for the default 96", dmi_mem[0x0c][1], 195 | (58 << 9));
	CHECK("A1 entry 0", dmi_mem[0x0c][0], 511 | (316 << 9));
	CHECK("A1 bank bit clear", reg(0x5e8), 0x06363005);
	CHECK("A1 preserve 256 = filter nothing", reg(0x644), prsv | 256);
	CHECK("A1 preserve rb", reg(0x648), prsv | 256);

	/* the scene gets dark 50 ms later: the table switch has to wait for the guard, the blend already follows */
	advance_ms(50);
	CHECK("A2 set 160", set_ctrl(A6L_CID_ISP_NOISE, 160), 0);
	CHECK("A2 no bank 1 load yet", dmi_count[0x0d], 0);
	CHECK("A2 interim preserve 80 * 96 / 160", reg(0x644), prsv | 48);
	CHECK("A2 work pending", vfe.a6l_isp.bank_work.pending, 1);
	advance_ms(100);
	CHECK("A2 still waiting at 150 ms", dmi_count[0x0d], 0);
	advance_ms(60);
	CHECK("A2 table for 160 in bank 1", dmi_mem[0x0d][1], 117 | (35 << 9));
	CHECK("A2 bank bit set", reg(0x5e8), 0x06363005 | 2);
	CHECK("A2 preserve back to the reference 80", reg(0x644), prsv | 80);
	CHECK("A2 reg updates (control + work)", reg_updates, 2);

	/* bright again: nothing filtered, no table traffic */
	advance_ms(1000);
	CHECK("A3 set 0", set_ctrl(A6L_CID_ISP_NOISE, 0), 0);
	CHECK("A3 preserve 256", reg(0x644), prsv | 256);
	CHECK("A3 bank unchanged", reg(0x5e8), 0x06363005 | 2);
	vfe48_isp_disable(&vfe);
	CHECK("A3 ABF off after stop", reg(0x040) >> 7 & 1, 0);

	/* Session 2 starts after a night session left 224, in bright light: the first control write corrects it */
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_NOISE, 224);
	vfe48_isp_configure(&vfe, &line);
	CHECK("A4 table for 224", dmi_mem[0x0c][1], 84 | (25 << 9));
	CHECK("A4 preserve 80", reg(0x644), prsv | 80);
	advance_ms(40);
	set_ctrl(A6L_CID_ISP_NOISE, 0);
	CHECK("A4 bright: preserve 256 at once (old code: 0 = full blend of the 8x profile)", reg(0x644), prsv | 256);
	advance_ms(400);
	set_ctrl(A6L_CID_ISP_NOISE, 32);
	CHECK("A4 table for 32 in bank 1, no wait", dmi_mem[0x0d][1], 511 | (101 << 9));
	CHECK("A4 preserve 80", reg(0x644), prsv | 80);
	advance_ms(10);
	set_ctrl(A6L_CID_ISP_NOISE, 96);
	CHECK("A4 second change inside the guard: bank 0 not rewritten", dmi_mem[0x0c][1], 84 | (25 << 9));
	CHECK("A4 interim preserve 80 * 32 / 96", reg(0x644), prsv | 27);
	advance_ms(250);
	CHECK("A4 bank 0 rewritten after the guard", dmi_mem[0x0c][1], 195 | (58 << 9));
	CHECK("A4 bank bit clear again", reg(0x5e8), 0x06363005);
	vfe48_isp_disable(&vfe);

	/* a6l_isp_abf_live = 0: one table per stream for the default strength, whatever was left behind */
	a6l_isp_abf_live = 0;
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_NOISE, 224);
	vfe48_isp_configure(&vfe, &line);
	CHECK("A5 table for 96 although 224 was left", dmi_mem[0x0c][1], 195 | (58 << 9));
	CHECK("A5 preserve 80 * 96 / 224", reg(0x644), prsv | 34);
	advance_ms(500);
	set_ctrl(A6L_CID_ISP_NOISE, 32);
	CHECK("A5 no bank 1 load", dmi_count[0x0d], 0);
	CHECK("A5 weaker: preserve 80 * 96 / 32 = 240", reg(0x644), prsv | 240);
	vfe48_isp_disable(&vfe);
	a6l_isp_abf_live = 1;

	/* a6l_isp_nf bit 0 clear: no ABF at all */
	a6l_isp_nf = 2;
	fresh(2880, 2156);
	vfe48_isp_configure(&vfe, &line);
	CHECK("A6 kill switch", reg(0x040) >> 7 & 1, 0);
	CHECK("A6 BPC still on", reg(0x040) >> 6 & 1, 1);
	vfe48_isp_disable(&vfe);
	a6l_isp_nf = 3;

	/* a control write after power-down must not touch registers, and pending work must not either */
	fresh(2880, 2156);
	vfe48_isp_configure(&vfe, &line);
	advance_ms(20);
	set_ctrl(A6L_CID_ISP_NOISE, 200);
	vfe48_isp_disable(&vfe);
	vfe48_isp_power(&vfe, false);
	CHECK("A7 pending work cancelled at power-down", vfe.a6l_isp.bank_work.pending, 0);
	vfe.power_count = 0;
	kshim_regs[0x644 / 4] = 0xdead;
	set_ctrl(A6L_CID_ISP_NOISE, 64);
	CHECK("A7 no register write when off", reg(0x644), 0xdead);
}

/* ---- item C (patch 0006): lens shading ---- */

static int set_mesh(const u16 *mesh)
{
	struct v4l2_ctrl *c = find_ctrl(A6L_CID_ISP_LSC_MESH);
	unsigned int i;

	if (!c || c->elems != A6L_ISP_LSC_MESH_ENTRIES)
		return -EINVAL;
	for (i = 0; i < c->elems; i++)
		if (mesh[i] < c->minimum || mesh[i] > c->maximum)
			return -ERANGE;
	memcpy(c->p_new.p_u16, mesh, c->elems * sizeof(u16));
	return vfe48_isp_s_ctrl(c);
}

/*
 * Independent reference for the resampling, in floating point and written from the method (not from the driver's
 * integer code): the mesh gets a border of one cell by linear extrapolation; grid point (i, j) of the hardware
 * table lies at tx = (j * block_w - dh) / ((w - 1) / 16) + 1 cells of that extended mesh (same in y with 12);
 * border points are interpolated bilinearly, inner points with a Catmull-Rom spline; the result is clamped to
 * 1.0 .. 7.9 and rounded to Q10.
 */
static double ref_ext(const u16 *m, int x, int y)
{
	const int W = 17, H = 13;

	if (x >= 1 && x <= W && y >= 1 && y <= H)
		return m[(y - 1) * W + (x - 1)] / 4096.0;
	if (y >= 1 && y <= H)
		return x == 0 ? 2 * ref_ext(m, 1, y) - ref_ext(m, 2, y) : 2 * ref_ext(m, W, y) - ref_ext(m, W - 1, y);
	if (x >= 1 && x <= W)
		return y == 0 ? 2 * ref_ext(m, x, 1) - ref_ext(m, x, 2) : 2 * ref_ext(m, x, H) - ref_ext(m, x, H - 1);
	/* corners: along the diagonal */
	return 2 * ref_ext(m, x ? W : 1, y ? H : 1) - ref_ext(m, x ? W - 1 : 2, y ? H - 1 : 2);
}

static double ref_spline(double p0, double p1, double p2, double p3, double t)
{
	return 0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t +
		      (-p0 + 3 * p1 - 3 * p2 + p3) * t * t * t);
}

static unsigned int ref_point(const u16 *m, u32 cw, u32 ch, const struct isp48_lsc_grid *g, int i, int j)
{
	double w = cw / 2, h = ch / 2;
	double tx = (j * (double)(g->sgh << g->level) - g->dh) / ((w - 1) / 16.0) + 1.0;
	double ty = (i * (double)(g->sgv << g->level) - g->dv) / ((h - 1) / 12.0) + 1.0;
	int ix = (int)floor(tx), iy = (int)floor(ty), k;
	double fx = tx - ix, fy = ty - iy, v, row[4];

	if (i == 0 || j == 0 || i == (int)g->ny || j == (int)g->nx) {
		v = (1 - fy) * ((1 - fx) * ref_ext(m, ix, iy) + fx * ref_ext(m, ix + 1, iy)) +
		    fy * ((1 - fx) * ref_ext(m, ix, iy + 1) + fx * ref_ext(m, ix + 1, iy + 1));
	} else {
		for (k = 0; k < 4; k++)
			row[k] = ref_spline(ref_ext(m, ix - 1, iy - 1 + k), ref_ext(m, ix, iy - 1 + k),
					    ref_ext(m, ix + 1, iy - 1 + k), ref_ext(m, ix + 2, iy - 1 + k), fx);
		v = ref_spline(row[0], row[1], row[2], row[3], fy);
	}
	v = v < 1.0 ? 1.0 : v > 7.9 ? 7.9 : v;
	return (unsigned int)floor(v * 1024.0 + 0.5);
}

/* a lens-like mesh: gain rises with the 2nd and 4th power of the distance from a slightly off-centre point */
static void lens_mesh(u16 *m, double a2, double a4, double cx, double cy)
{
	int x, y;

	for (y = 0; y < 13; y++) {
		for (x = 0; x < 17; x++) {
			double dx = (x - cx) / 8.0, dy = (y - cy) / 8.0, r2 = dx * dx + dy * dy;

			m[y * 17 + x] = (u16)floor((1.0 + a2 * r2 + a4 * r2 * r2) * 4096.0 + 0.5);
		}
	}
}

static void check_grid(const char *name, u32 w, u32 h, bool ok, u32 level, u32 sgh, u32 sgv, u32 dh, u32 dv, u32 nx,
		       u32 ny)
{
	struct isp48_lsc_grid g = { 0 };
	char label[96];

	snprintf(label, sizeof(label), "C1 grid %s valid", name);
	CHECK(label, isp48_lsc_grid(w, h, &g), ok);
	if (!ok)
		return;
	snprintf(label, sizeof(label), "C1 grid %s level/sgh/sgv", name);
	CHECK(label, g.level << 24 | g.sgh << 12 | g.sgv, level << 24 | sgh << 12 | sgv);
	snprintf(label, sizeof(label), "C1 grid %s dh/dv/nx/ny", name);
	CHECK(label, g.dh << 24 | g.dv << 16 | g.nx << 8 | g.ny, dh << 24 | dv << 16 | nx << 8 | ny);
}

static void test_lsc(void)
{
	static u16 mesh[A6L_ISP_LSC_MESH_ENTRIES], hw[221];
	static s32 ext[19 * 15];
	static const struct { u32 w, h; } sizes[] = { { 2880, 2156 }, { 3264, 2448 }, { 1920, 1080 }, { 5760, 4312 },
						      { 2592, 1940 }, { 640, 480 } };
	struct isp48_lsc_grid g;
	unsigned int s, c, i, j, worst = 0, n = 0;

	/*
	 * C1. Grid, worked by hand from mesh_rolloff44_calc_grid_config (per-channel size, try 8, 4, 2, 1 subgrids):
	 * 2880x2156: 1440x1078; 8: block 96, overhang 96 >= block, no; 4: subgrid 23, block 92, overhang 32, half 16,
	 *            23 - 16 = 7 < 9, no; 2: subgrid 45, block 90, overhang 0 / 2 -> level 1, 45 x 45, dh 0, dv 1.
	 * 3264x2448: 1632x1224; 8: subgrid 13, block 104, overhang 32 / 24 -> level 3, 13 x 13, dh 16, dv 12.
	 * 1920x1080: 960x540; 8: subgrid 8 < 9, no; 4: 15 x 12, block 60 x 48, overhang 0 / 36 -> level 2, dv 18.
	 */
	check_grid("2880x2156", 2880, 2156, true, 1, 45, 45, 0, 1, 16, 12);
	check_grid("3264x2448", 3264, 2448, true, 3, 13, 13, 16, 12, 16, 12);
	check_grid("1920x1080", 1920, 1080, true, 2, 15, 12, 0, 18, 16, 12);
	check_grid("64x48", 64, 48, false, 0, 0, 0, 0, 0, 0, 0);

	/* C2. Resampling against the floating-point reference: three lens-like channels on six frame sizes */
	for (s = 0; s < ARRAY_SIZE(sizes); s++) {
		if (!isp48_lsc_grid(sizes[s].w, sizes[s].h, &g)) {
			CHECK("C2 grid", 0, 1);
			continue;
		}
		for (c = 0; c < 3; c++) {
			lens_mesh(mesh, 1.1 + 0.2 * c, 0.25 - 0.1 * c, 8.0 + 0.3 * c, 6.0 - 0.2 * c);
			isp48_lsc_resample(mesh, sizes[s].w, sizes[s].h, &g, ext, hw);
			for (i = 0; i <= g.ny; i++) {
				for (j = 0; j <= g.nx; j++) {
					unsigned int want = ref_point(mesh, sizes[s].w, sizes[s].h, &g, i, j);
					unsigned int got = hw[i * (g.nx + 1) + j];
					unsigned int d = got > want ? got - want : want - got;

					worst = d > worst ? d : worst;
					n++;
				}
			}
		}
	}
	CHECK("C2 points compared", n, 6 * 3 * 221);
	CHECK("C2 worst difference to the reference is at most 1 (Q10)", worst <= 1, 1);
	printf("  lens shading resample: %u points, worst difference to the float reference %u / 1024\n", n, worst);

	/*
	 * C3. Register stream for a known mesh at 2880x2156. R rises 1/16 per mesh column (1.0 .. 2.0), Gr = 1.5,
	 * Gb = 2.0, B rises 1/16 per mesh row (1.0 .. 1.75). Both interpolations reproduce a straight line, so by hand:
	 *   R(j) = 1024 + 1024 x 90 j / 1439: j = 0: 1024, 1: 1088.04, 8: 1536.4, 16: 2048.7 -> 1024, 1088, 1536, 2049
	 *   B(i) = 1024 + 64 x (90 i - 1) x 12 / 1077: i = 0: 1023.3 (clamped), 1: 1087.5, 6: 1408.4, 12: 1793.4
	 *          -> 1024, 1087, 1408, 1793
	 *   table words R | Gr << 13 (Gr 1536 -> 0x00c00000) and B | Gb << 13 (Gb 2048 -> 0x01000000)
	 *   config (mesh_rolloff_reg.h): w0 = 15 << 18 | 11 << 24; w1 = 89 | 89 << 16; w2 = 44 | 23301 << 12 | 1 << 30
	 *   (23301 = 2^20 / 45); w3 = 44 | 23301 << 12; w7 = (23301 x 1) << 12; w8 = 1 << 12; the rest 0
	 */
	fresh(2880, 2156);
	CHECK("C3 caps bit", find_ctrl(A6L_CID_ISP_CAPS)->val & A6L_ISP_CAP_LSC, A6L_ISP_CAP_LSC);
	for (i = 0; i < 221; i++) {
		mesh[i] = 4096 + 256 * (i % 17);
		mesh[221 + i] = 6144;
		mesh[442 + i] = 8192;
		mesh[663 + i] = 4096 + 256 * (i / 17);
	}
	CHECK("C3 set mesh", set_mesh(mesh), 0);
	CHECK("C3 nothing written before the stream", reg(0x6bc), 0);
	vfe48_isp_configure(&vfe, &line);
	CHECK("C3 rolloff enabled (LENS_EN bit 8)", reg(0x040) >> 8 & 1, 1);
	CHECK("C3 clock override released (0x2c bit 8)", reg(0x02c) >> 8 & 1, 0);
	CHECK("C3 GR_R bank 0 words", dmi_count[0x0e], 221);
	CHECK("C3 GB_B bank 0 words", dmi_count[0x0f], 221);
	CHECK("C3 R(0,0)", dmi_mem[0x0e][0], 0x00c00000 | 1024);
	CHECK("C3 R(0,1)", dmi_mem[0x0e][1], 0x00c00000 | 1088);
	CHECK("C3 R(0,8)", dmi_mem[0x0e][8], 0x00c00000 | 1536);
	CHECK("C3 R(0,16)", dmi_mem[0x0e][16], 0x00c00000 | 2049);
	CHECK("C3 R(6,8) inner point", dmi_mem[0x0e][6 * 17 + 8], 0x00c00000 | 1536);
	CHECK("C3 R(12,16)", dmi_mem[0x0e][220], 0x00c00000 | 2049);
	CHECK("C3 B(0,0)", dmi_mem[0x0f][0], 0x01000000 | 1024);
	CHECK("C3 B(1,0)", dmi_mem[0x0f][17], 0x01000000 | 1087);
	CHECK("C3 B(6,5) inner point", dmi_mem[0x0f][6 * 17 + 5], 0x01000000 | 1408);
	CHECK("C3 B(12,16)", dmi_mem[0x0f][220], 0x01000000 | 1793);
	CHECK("C3 cfg 0", reg(0x6bc), 0x0b3c0000);
	CHECK("C3 cfg 1", reg(0x6c0), 0x00590059);
	CHECK("C3 cfg 2", reg(0x6c4), 0x45b0502c);
	CHECK("C3 cfg 3", reg(0x6c8), 0x05b0502c);
	CHECK("C3 cfg 4-6", reg(0x6cc) | reg(0x6d0) | reg(0x6d4), 0);
	CHECK("C3 cfg 7", reg(0x6d8), 0x05b05000);
	CHECK("C3 cfg 8", reg(0x6dc), 0x00001000);
	CHECK("C3 cfg 9-10", reg(0x6e0) | reg(0x6e4), 0);
	CHECK("C3 next register untouched by the block (GIC 0x6e8)", reg(0x6e8), 0);

	/* C4. a new mesh while streaming: other bank, bank bit; a second one inside the guard time waits */
	advance_ms(300);
	for (i = 0; i < 221; i++)
		mesh[i] = 8192;
	reg_updates = 0;
	CHECK("C4 set mesh live", set_mesh(mesh), 0);
	CHECK("C4 GR_R bank 1 words (channel 0x12)", dmi_count[0x12], 221);
	CHECK("C4 GB_B bank 1 words (channel 0x13)", dmi_count[0x13], 221);
	CHECK("C4 R now 2.0", dmi_mem[0x12][5], 0x00c00000 | 2048);
	CHECK("C4 bank bit", reg(0x6bc), 0x0b3c0000 | 1 << 16);
	CHECK("C4 bank 0 not rewritten", dmi_mem[0x0e][16], 0x00c00000 | 2049);
	CHECK("C4 reg update", reg_updates, 1);
	advance_ms(20);
	for (i = 0; i < 221; i++)
		mesh[i] = 4096;
	set_mesh(mesh);
	CHECK("C4 inside the guard: bank 0 still old", dmi_mem[0x0e][16], 0x00c00000 | 2049);
	CHECK("C4 work pending", vfe.a6l_isp.bank_work.pending, 1);
	advance_ms(250);
	CHECK("C4 after the guard: bank 0 has R 1.0", dmi_mem[0x0e][16], 0x00c00000 | 1024);
	CHECK("C4 bank bit clear", reg(0x6bc), 0x0b3c0000);
	vfe48_isp_disable(&vfe);
	CHECK("C4 rolloff off after stop", reg(0x040) >> 8 & 1, 0);

	/* C5. switches: a6l_isp_lsc = 1 keeps the mesh of the stream start; 0 and an all-1.0 mesh leave the block off */
	a6l_isp_lsc = 1;
	fresh(2880, 2156);
	for (i = 0; i < 884; i++)
		mesh[i] = 6144;
	set_mesh(mesh);
	vfe48_isp_configure(&vfe, &line);
	CHECK("C5 on at stream start", reg(0x040) >> 8 & 1, 1);
	advance_ms(500);
	mesh[0] = 8192;
	set_mesh(mesh);
	advance_ms(500);
	CHECK("C5 no live table load with a6l_isp_lsc = 1", dmi_count[0x12], 0);
	vfe48_isp_disable(&vfe);
	a6l_isp_lsc = 0;
	fresh(2880, 2156);
	set_mesh(mesh);
	vfe48_isp_configure(&vfe, &line);
	CHECK("C5 kill switch: block off", reg(0x040) >> 8 & 1, 0);
	CHECK("C5 kill switch: no table", dmi_count[0x0e], 0);
	vfe48_isp_disable(&vfe);
	a6l_isp_lsc = 2;
	fresh(2880, 2156);
	vfe48_isp_configure(&vfe, &line);
	CHECK("C5 default mesh (all 1.0): block off", reg(0x040) >> 8 & 1, 0);
	CHECK("C5 the other blocks still on (ABF bit 7, demosaic bit 10)", reg(0x040) & 0x480, 0x480);
	vfe48_isp_disable(&vfe);

	/*
	 * C6. a small frame, 432x324 (216x162 per channel): 16 blocks give a block of 14 < 18 pixels, 12 x 9 blocks with
	 * 2 subgrids of 9 fit exactly. 13 x 10 points fill the first 130 words, the rest is 1.0.
	 */
	fresh(432, 324);
	for (i = 0; i < 884; i++)
		mesh[i] = 8192;
	set_mesh(mesh);
	vfe48_isp_configure(&vfe, &line);
	isp48_lsc_grid(432, 324, &g);
	CHECK("C6 432x324 blocks", g.nx << 8 | g.ny, 12 << 8 | 9);
	CHECK("C6 point 129 = 2.0", dmi_mem[0x0e][129], 2048 | 2048 << 13);
	CHECK("C6 point 130 = 1.0 filler", dmi_mem[0x0e][130], 1024 | 1024 << 13);
	CHECK("C6 cfg 0 blocks - 1", reg(0x6bc), 11 << 18 | 8 << 24);
	vfe48_isp_disable(&vfe);
}

/* "resample W H": 884 mesh values (Q12) on stdin -> the four hardware tables (Q10), one channel per line */
static int resample_cli(u32 w, u32 h)
{
	static u16 mesh[A6L_ISP_LSC_MESH_ENTRIES], hw[221];
	static s32 ext[19 * 15];
	struct isp48_lsc_grid g;
	unsigned int c, i, v;

	for (i = 0; i < A6L_ISP_LSC_MESH_ENTRIES; i++) {
		if (scanf("%u", &v) != 1 || v > 65535)
			return 2;
		mesh[i] = (u16)v;
	}
	if (!isp48_lsc_grid(w, h, &g))
		return 3;
	printf("%u %u %u %u %u %u %u\n", g.level, g.sgh, g.sgv, g.dh, g.dv, g.nx, g.ny);
	for (c = 0; c < 4; c++) {
		isp48_lsc_resample(&mesh[c * 221], w, h, &g, ext, hw);
		for (i = 0; i < (g.nx + 1) * (g.ny + 1); i++)
			printf("%u%c", hw[i], i + 1 == (g.nx + 1) * (g.ny + 1) ? '\n' : ' ');
	}
	return 0;
}

/* ---- item D (patch 0007): ABF noise profile ---- */

static int set_profile(const u16 *np)
{
	struct v4l2_ctrl *c = find_ctrl(A6L_CID_ISP_NOISE_PROFILE);

	if (!c || c->elems != A6L_ISP_NP_ENTRIES)
		return -EINVAL;
	memcpy(c->p_new.p_u16, np, c->elems * sizeof(u16));
	return vfe48_isp_s_ctrl(c);
}

/*
 * Expected values, by hand from abf48.c (table: 691-697 and 512-540; noise preserve: 700-760).
 * Profile 1: product (noise std x edge softness) of bin i = 8 + 2 i, sent as Q5. Table value = min(round(8192 /
 * product), 511): bins 0..4 -> 1024, 819, 683, 585, 512 all capped to 511; bin 5 -> 8192 / 18 = 455.1 -> 455;
 * bin 6 -> 409.6 -> 410; bin 7 -> 372.4 -> 372; bin 63 -> 8192 / 134 = 61.1 -> 61; bin 64 -> 60.2 -> 60.
 * Entry = value | |next - value| << 9: [0] 511, [4] 511 | 56 << 9, [5] 455 | 45 << 9, [6] 410 | 38 << 9,
 * [63] 61 | 1 << 9.
 *   Noise preserve GrGb lo 192 (0.75) hi 230 (0.9), anchors 160 and 226: gap 66, difference 38;
 *   38 << 10 / 66 = 589, << 9: 294, << 8: 147 (first not above 256) -> shift 8, slope round(147.39) = 147.
 *   RB lo = hi = 51: slope 0 at shift 10.
 * Profile 2: bin 0 product 0 (-> 8192, capped 511), bin 1 16.5 (Q5 528: 262144 / 528 = 496.5 -> 496), bin 2 31.25
 * (Q5 1000: 262.1 -> 262), the rest 64 (-> 128). Entries [0] 511 | 15 << 9, [1] 496 | 234 << 9, [2] 262 | 134 << 9.
 *   GrGb lo 128 hi 90 (falling), anchors 160 and 224: gap 64, difference 38; << 8: 152 -> shift 8, slope -152 in
 *   10 bits = 872.  RB lo 100 hi 228 with both anchors 300 -> anchor_hi 301, gap 1; 128 << 1 = 256 -> shift 1,
 *   slope 256. This profile's anchors are tested separately (anchor word 300 | 1 << 16).
 */
static void test_noise_profile(void)
{
	u16 p1[A6L_ISP_NP_ENTRIES] = { 0 }, p2[A6L_ISP_NP_ENTRIES] = { 0 }, p3[A6L_ISP_NP_ENTRIES] = { 0 };
	u32 w[3];
	unsigned int i;

	for (i = 0; i < A6L_ISP_NP_STD_ENTRIES; i++) {
		p1[i] = 32 * (8 + 2 * i);
		p2[i] = 32 * 64;
	}
	p1[A6L_ISP_NP_LO_GRGB] = 192;
	p1[A6L_ISP_NP_HI_GRGB] = 230;
	p1[A6L_ISP_NP_LO_RB] = 51;
	p1[A6L_ISP_NP_HI_RB] = 51;
	p1[A6L_ISP_NP_ANCHOR_LO] = 160;
	p1[A6L_ISP_NP_ANCHOR_HI] = 226;
	p1[A6L_ISP_NP_VALID] = 1;
	p2[0] = 0;
	p2[1] = 528;
	p2[2] = 1000;
	p2[A6L_ISP_NP_LO_GRGB] = 128;
	p2[A6L_ISP_NP_HI_GRGB] = 90;
	p2[A6L_ISP_NP_LO_RB] = 100;
	p2[A6L_ISP_NP_HI_RB] = 228;
	p2[A6L_ISP_NP_ANCHOR_LO] = 160;
	p2[A6L_ISP_NP_ANCHOR_HI] = 224;
	p2[A6L_ISP_NP_VALID] = 1;

	/* D0. the arithmetic alone */
	memcpy(p3, p2, sizeof(p3));
	p3[A6L_ISP_NP_ANCHOR_LO] = 300;
	p3[A6L_ISP_NP_ANCHOR_HI] = 300;
	isp48_np_preserve(p3, w);
	CHECK("D0 equal anchors: gap 1", w[0], 300 | (1 << 16));
	CHECK("D0 rb lo 100 hi 228 over gap 1", w[2], 100 | (256 << 12) | (1U << 24));
	p3[A6L_ISP_NP_ANCHOR_LO] = 2000;
	p3[A6L_ISP_NP_ANCHOR_HI] = 5000;
	p3[A6L_ISP_NP_LO_RB] = 300;
	p3[A6L_ISP_NP_HI_RB] = 400;
	isp48_np_preserve(p3, w);
	CHECK("D0 anchor and gap limits 1023", w[0], 1023 | (1023 << 16));
	CHECK("D0 weights limited to 256", w[2], 256 | (10U << 24));

	/* D1. a profile set before the stream: the stream starts with it */
	fresh(2880, 2156);
	CHECK("D1 caps bit", find_ctrl(A6L_CID_ISP_CAPS)->val & A6L_ISP_CAP_NOISE_PROFILE, A6L_ISP_CAP_NOISE_PROFILE);
	CHECK("D1 set profile", set_profile(p1), 0);
	set_ctrl(A6L_CID_ISP_NOISE, 96);
	vfe48_isp_configure(&vfe, &line);
	CHECK("D1 64 entries in bank 0", dmi_count[0x0c], 64);
	CHECK("D1 entry 0", dmi_mem[0x0c][0], 511);
	CHECK("D1 entry 4", dmi_mem[0x0c][4], 511 | (56 << 9));
	CHECK("D1 entry 5", dmi_mem[0x0c][5], 455 | (45 << 9));
	CHECK("D1 entry 6", dmi_mem[0x0c][6], 410 | (38 << 9));
	CHECK("D1 entry 63", dmi_mem[0x0c][63], 61 | (1 << 9));
	CHECK("D1 anchors", reg(0x640), 160 | (66 << 16));
	CHECK("D1 preserve GrGb", reg(0x644), 192 | (147 << 12) | (8U << 24));
	CHECK("D1 preserve RB", reg(0x648), 51 | (10U << 24));
	CHECK("D1 ABF config unchanged, bank 0", reg(0x5e8), 0x06363005);

	/* D2. the gain changes 50 ms later: the other bank after the guard, table and weights together */
	advance_ms(50);
	CHECK("D2 set profile 2", set_profile(p2), 0);
	CHECK("D2 no bank 1 load yet", dmi_count[0x0d], 0);
	CHECK("D2 weights still those of the loaded table", reg(0x644), 192 | (147 << 12) | (8U << 24));
	advance_ms(160);
	CHECK("D2 bank 1 loaded", dmi_count[0x0d], 64);
	CHECK("D2 entry 0", dmi_mem[0x0d][0], 511 | (15 << 9));
	CHECK("D2 entry 1", dmi_mem[0x0d][1], 496 | (234 << 9));
	CHECK("D2 entry 2", dmi_mem[0x0d][2], 262 | (134 << 9));
	CHECK("D2 entry 3", dmi_mem[0x0d][3], 128);
	CHECK("D2 bank bit", reg(0x5e8), 0x06363005 | 2);
	CHECK("D2 anchors", reg(0x640), 160 | (64 << 16));
	CHECK("D2 falling weight GrGb", reg(0x644), 128 | (872 << 12) | (8U << 24));
	CHECK("D2 bank 0 untouched", dmi_mem[0x0c][5], 455 | (45 << 9));

	/* D3. strength 0 = bright light: nothing filtered; back on: the profile's weights again */
	advance_ms(300);
	set_ctrl(A6L_CID_ISP_NOISE, 0);
	CHECK("D3 preserve 256", reg(0x644), 256 | (10U << 24));
	CHECK("D3 no table traffic", dmi_count[0x0c], 64);
	set_ctrl(A6L_CID_ISP_NOISE, 96);
	CHECK("D3 profile weights back", reg(0x644), 128 | (872 << 12) | (8U << 24));
	CHECK("D3 still bank 1", reg(0x5e8), 0x06363005 | 2);

	/* D4. user space withdraws the profile: the reference table for the strength, reference weights */
	p3[A6L_ISP_NP_VALID] = 0;
	CHECK("D4 withdraw", set_profile(p3), 0);
	CHECK("D4 reference table for 96 in bank 0", dmi_mem[0x0c][1], 195 | (58 << 9));
	CHECK("D4 bank bit clear", reg(0x5e8), 0x06363005);
	CHECK("D4 reference anchors", reg(0x640), 160 | (64 << 16));
	CHECK("D4 reference weight", reg(0x644), 80 | (10U << 24));
	vfe48_isp_disable(&vfe);

	/* D5. a6l_isp_np = 0: the profile is ignored */
	a6l_isp_np = 0;
	fresh(2880, 2156);
	set_profile(p1);
	set_ctrl(A6L_CID_ISP_NOISE, 96);
	vfe48_isp_configure(&vfe, &line);
	CHECK("D5 reference table", dmi_mem[0x0c][1], 195 | (58 << 9));
	CHECK("D5 reference weight", reg(0x644), 80 | (10U << 24));
	advance_ms(500);
	set_profile(p2);
	CHECK("D5 no live load", dmi_count[0x0d], 0);
	vfe48_isp_disable(&vfe);
	a6l_isp_np = 1;

	/* D6. no profile from user space (old libcamera): exactly the behaviour of patch 0005 */
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_NOISE, 160);
	vfe48_isp_configure(&vfe, &line);
	CHECK("D6 table for 160", dmi_mem[0x0c][1], 117 | (35 << 9));
	CHECK("D6 weight 80", reg(0x644), 80 | (10U << 24));
	CHECK("D6 anchors", reg(0x640), 160 | (64 << 16));
	vfe48_isp_disable(&vfe);
}

/*
 * ---- patch 0008: bank guard counted in frames, and the state control ----
 *
 * The bank bit takes effect at the first frame start after the REG_UPDATE. Until then the hardware reads the old
 * bank, so the old bank may be rewritten only after that frame start. At 5 fps a frame lasts 200 ms and at 1 fps
 * (persist.vendor.a6l.hwisp.minfps accepts 1..30) a second: the 200 ms of patch 0005 alone let a second change
 * rewrite the bank in use. Expected: no rewrite before 200 ms AND three completed frames.
 */
static void test_bank_guard_frames(void)
{
	static u16 mesh[A6L_ISP_LSC_MESH_ENTRIES];
	unsigned int i;

	test_fps = 0;	/* frames only where the test says so */

	/* E1. ABF, 5 fps: a second change one frame (240 ms) after a switch */
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_NOISE, 96);
	vfe48_isp_configure(&vfe, &line);
	advance_ms(1000);
	frames(5);
	set_ctrl(A6L_CID_ISP_NOISE, 160);
	CHECK("E1 first switch: bank 1 has the table for 160", dmi_mem[0x0d][1], 117 | (35 << 9));
	advance_ms(240);
	frames(1);
	set_ctrl(A6L_CID_ISP_NOISE, 224);
	CHECK("E1 one frame later (240 ms): bank 0 not rewritten", dmi_mem[0x0c][1], 195 | (58 << 9));
	CHECK("E1 bank bit still set", reg(0x5e8), 0x06363005 | 2);
	CHECK("E1 work pending", vfe.a6l_isp.bank_work.pending, 1);
	advance_ms(200);
	frames(1);
	advance_ms(100);
	CHECK("E1 two frames later: still not", dmi_mem[0x0c][1], 195 | (58 << 9));
	CHECK("E1 still looking", vfe.a6l_isp.bank_work.pending, 1);
	frames(1);
	advance_ms(60);
	CHECK("E1 three frames later: bank 0 has the table for 224", dmi_mem[0x0c][1], 84 | (25 << 9));
	CHECK("E1 bank bit clear", reg(0x5e8), 0x06363005);
	CHECK("E1 nothing left to do", vfe.a6l_isp.bank_work.pending, 0);
	vfe48_isp_disable(&vfe);

	/* E2. frames stop coming (no buffer, sensor stalled): the change waits, however long */
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_NOISE, 96);
	vfe48_isp_configure(&vfe, &line);
	advance_ms(400);
	frames(2);
	set_ctrl(A6L_CID_ISP_NOISE, 160);
	advance_ms(5000);
	CHECK("E2 two frames in 5.4 s: no bank 1 load", dmi_count[0x0d], 0);
	CHECK("E2 the blend follows meanwhile (80 * 96 / 160)", reg(0x644), (10U << 24) | 48);
	CHECK("E2 still looking", vfe.a6l_isp.bank_work.pending, 1);
	frames(1);
	advance_ms(60);
	CHECK("E2 third frame: bank 1 loaded", dmi_mem[0x0d][1], 117 | (35 << 9));
	/* the stream stops with a change waiting: the work must stop looking and write nothing */
	frames(3);
	advance_ms(300);
	set_ctrl(A6L_CID_ISP_NOISE, 224);
	advance_ms(100);
	set_ctrl(A6L_CID_ISP_NOISE, 32);
	CHECK("E2 change waiting", vfe.a6l_isp.bank_work.pending, 1);
	vfe48_isp_disable(&vfe);
	frames(10);
	advance_ms(1000);
	CHECK("E2 after the stop: nothing pending", vfe.a6l_isp.bank_work.pending, 0);
	CHECK("E2 after the stop: bank 1 untouched", dmi_mem[0x0d][1], 117 | (35 << 9));

	/* E3. many frames but little time (the 200 ms still hold at high frame rates) */
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_NOISE, 96);
	vfe48_isp_configure(&vfe, &line);
	advance_ms(60);
	frames(10);
	set_ctrl(A6L_CID_ISP_NOISE, 160);
	CHECK("E3 ten frames in 60 ms: no load", dmi_count[0x0d], 0);
	advance_ms(160);
	CHECK("E3 loaded after 200 ms", dmi_mem[0x0d][1], 117 | (35 << 9));
	vfe48_isp_disable(&vfe);

	/* E4. lens shading at 1 fps: the same rule for the mesh tables */
	fresh(2880, 2156);
	for (i = 0; i < 884; i++)
		mesh[i] = 6144;
	set_mesh(mesh);
	vfe48_isp_configure(&vfe, &line);
	advance_ms(3000);
	frames(3);
	for (i = 0; i < 221; i++)
		mesh[i] = 8192;
	set_mesh(mesh);
	CHECK("E4 first new mesh: bank 1, R 2.0", dmi_mem[0x12][5], 2048 | 1536 << 13);
	advance_ms(1100);
	frames(1);
	for (i = 0; i < 221; i++)
		mesh[i] = 4096;
	set_mesh(mesh);
	CHECK("E4 one frame (1.1 s) later: bank 0 not rewritten", dmi_mem[0x0e][5], 1536 | 1536 << 13);
	CHECK("E4 bank bit still set", reg(0x6bc) >> 16 & 1, 1);
	advance_ms(1000);
	frames(1);
	advance_ms(60);
	CHECK("E4 two frames later: still not", dmi_mem[0x0e][5], 1536 | 1536 << 13);
	advance_ms(1000);
	frames(1);
	advance_ms(60);
	CHECK("E4 three frames later: bank 0 has R 1.0", dmi_mem[0x0e][5], 1024 | 1536 << 13);
	CHECK("E4 bank bit clear", reg(0x6bc) >> 16 & 1, 0);
	vfe48_isp_disable(&vfe);

	/* E5. a new stream starts the count again (vfe_enable_output() sets the frame counter to 0 first) */
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_NOISE, 96);
	vfe48_isp_configure(&vfe, &line);
	frames(500);
	advance_ms(1000);
	vfe48_isp_disable(&vfe);
	vfe.line[VFE_LINE_PIX].output.sequence = 0;
	vfe48_isp_configure(&vfe, &line);
	advance_ms(300);
	frames(2);
	set_ctrl(A6L_CID_ISP_NOISE, 160);
	CHECK("E5 second stream, two frames: no load", dmi_count[0x0d], 0);
	frames(1);
	advance_ms(60);
	CHECK("E5 second stream, three frames: loaded", dmi_mem[0x0d][1], 117 | (35 << 9));
	vfe48_isp_disable(&vfe);

	test_fps = 30;
}

/*
 * F (patch 0008). "ISP State": what user space reads instead of the module parameters. Lens shading is reported on
 * only when this stream really runs with the block on.
 */
static void test_state(void)
{
	static u16 mesh[A6L_ISP_LSC_MESH_ENTRIES];
	u16 np[A6L_ISP_NP_ENTRIES] = { 0 };
	struct v4l2_ctrl *c;
	unsigned int i;

	for (i = 0; i < 884; i++)
		mesh[i] = 6144;
	for (i = 0; i < A6L_ISP_NP_STD_ENTRIES; i++)
		np[i] = 32 * 64;
	np[A6L_ISP_NP_LO_GRGB] = np[A6L_ISP_NP_HI_GRGB] = np[A6L_ISP_NP_LO_RB] = np[A6L_ISP_NP_HI_RB] = 128;
	np[A6L_ISP_NP_ANCHOR_LO] = 160;
	np[A6L_ISP_NP_ANCHOR_HI] = 224;
	np[A6L_ISP_NP_VALID] = 1;

	fresh(2880, 2156);
	c = find_ctrl(A6L_CID_ISP_STATE);
	CHECK("F1 state control exists", c != NULL, 1);
	CHECK("F1 read only and volatile", c ? c->flags : 0, V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_VOLATILE);
	CHECK("F1 capability bits", find_ctrl(A6L_CID_ISP_CAPS)->val, 0x1f);
	CHECK("F1 a write is refused", set_ctrl(A6L_CID_ISP_STATE, 1), -EINVAL);
	CHECK("F1 no stream: only 'allowed'", get_state(), A6L_ISP_STATE_LSC_ALLOWED);
	set_mesh(mesh);
	CHECK("F1 mesh stored, no stream: still not on", get_state(), A6L_ISP_STATE_LSC_ALLOWED);
	vfe48_isp_configure(&vfe, &line);
	CHECK("F1 streaming with a mesh", get_state(),
	      A6L_ISP_STATE_STREAMING | A6L_ISP_STATE_LSC_ALLOWED | A6L_ISP_STATE_LSC_ON | A6L_ISP_STATE_LSC_LIVE |
	      A6L_ISP_STATE_ABF_ON);
	CHECK("F1 and the block is on in the hardware", reg(0x040) >> 8 & 1, 1);
	vfe48_isp_disable(&vfe);
	CHECK("F1 after the stop", get_state(), A6L_ISP_STATE_LSC_ALLOWED);

	/* the kernel switch at 0 with a mesh sent: the block is off and the state says so */
	a6l_isp_lsc = 0;
	fresh(2880, 2156);
	set_mesh(mesh);
	CHECK("F2 switch 0, no stream", get_state(), 0);
	vfe48_isp_configure(&vfe, &line);
	CHECK("F2 switch 0, streaming: not on", get_state(), A6L_ISP_STATE_STREAMING | A6L_ISP_STATE_ABF_ON);
	CHECK("F2 block off in the hardware", reg(0x040) >> 8 & 1, 0);
	vfe48_isp_disable(&vfe);

	/* switch 1: on, but a new mesh waits for the next stream */
	a6l_isp_lsc = 1;
	fresh(2880, 2156);
	set_mesh(mesh);
	vfe48_isp_configure(&vfe, &line);
	CHECK("F3 switch 1: on, not live", get_state(),
	      A6L_ISP_STATE_STREAMING | A6L_ISP_STATE_LSC_ALLOWED | A6L_ISP_STATE_LSC_ON | A6L_ISP_STATE_ABF_ON);
	vfe48_isp_disable(&vfe);
	a6l_isp_lsc = 2;

	/* allowed, but nothing to apply: the default mesh, and a frame too small for the hardware grid */
	fresh(2880, 2156);
	vfe48_isp_configure(&vfe, &line);
	CHECK("F4 all-1.0 mesh: not on", get_state(),
	      A6L_ISP_STATE_STREAMING | A6L_ISP_STATE_LSC_ALLOWED | A6L_ISP_STATE_ABF_ON);
	vfe48_isp_disable(&vfe);
	fresh(64, 48);
	set_mesh(mesh);
	vfe48_isp_configure(&vfe, &line);
	CHECK("F4 64x48 (no grid): not on", get_state(),
	      A6L_ISP_STATE_STREAMING | A6L_ISP_STATE_LSC_ALLOWED | A6L_ISP_STATE_ABF_ON);
	CHECK("F4 block off in the hardware", reg(0x040) >> 8 & 1, 0);
	vfe48_isp_disable(&vfe);

	/* the mesh arrives after the stream start: off for this stream (the driver applies it at the next one) */
	fresh(2880, 2156);
	vfe48_isp_configure(&vfe, &line);
	set_mesh(mesh);
	frames(10);
	advance_ms(500);
	CHECK("F5 mesh after the stream start: not on", get_state(),
	      A6L_ISP_STATE_STREAMING | A6L_ISP_STATE_LSC_ALLOWED | A6L_ISP_STATE_ABF_ON);
	vfe48_isp_disable(&vfe);

	/* noise filter bits */
	fresh(2880, 2156);
	set_profile(np);
	vfe48_isp_configure(&vfe, &line);
	CHECK("F6 ABF with a profile", get_state() & (A6L_ISP_STATE_ABF_ON | A6L_ISP_STATE_ABF_PROFILE),
	      A6L_ISP_STATE_ABF_ON | A6L_ISP_STATE_ABF_PROFILE);
	vfe48_isp_disable(&vfe);
	a6l_isp_nf = 2;
	fresh(2880, 2156);
	vfe48_isp_configure(&vfe, &line);
	CHECK("F6 ABF switched off in the kernel", get_state(), A6L_ISP_STATE_STREAMING | A6L_ISP_STATE_LSC_ALLOWED);
	vfe48_isp_disable(&vfe);
	a6l_isp_nf = 3;

	/* powered down with "live" left set (a failed stream start): not streaming */
	fresh(2880, 2156);
	set_mesh(mesh);
	vfe48_isp_configure(&vfe, &line);
	vfe.power_count = 0;
	CHECK("F7 no power: not streaming", get_state(), A6L_ISP_STATE_LSC_ALLOWED);
}

/* "test_isp nplut": 72 control values on stdin -> the 64 table words, then the 3 noise-preserve words */
static int nplut_cli(void)
{
	u16 np[A6L_ISP_NP_ENTRIES];
	u32 lut[A6L_ISP_ABF_LUT_ENTRIES], w[3];
	unsigned int i, v;

	for (i = 0; i < A6L_ISP_NP_ENTRIES; i++) {
		if (scanf("%u", &v) != 1)
			return 2;
		np[i] = (u16)v;
	}
	isp48_np_lut(np, lut);
	isp48_np_preserve(np, w);
	for (i = 0; i < A6L_ISP_ABF_LUT_ENTRIES; i++)
		printf("%u%c", lut[i], i + 1 == A6L_ISP_ABF_LUT_ENTRIES ? '\n' : ' ');
	printf("%u %u %u\n", w[0], w[1], w[2]);
	return 0;
}

/*
 * Item G (patch 0009, review K3 and K2): the RGB LUT while streaming. Table word i of a LUT t is
 * ((t[i + 1] - t[i]) << 14) + t[i], with 16384 after the last entry (gamma44_get_hi_lo_gamma_bits). The test LUTs are
 * t[i] = k * i: word 1 = (k << 14) + k, word 511 = ((16384 - 511 k) << 14) + 511 k.
 *   k = 32: word 1 = 0x80020, word 511 = (32 << 14) + 16352 = 0x83fe0
 *   k = 24: word 1 = 0x60018, word 511 = (4120 << 14) + 12264 = 0x4062fe8
 *   k = 16: word 1 = 0x40010, word 511 = (8208 -> limited to 8191) << 14 + 8176 = 0x7ffdff0
 *   k = 28: word 1 = 0x7001c
 * RGB LUT table channels: bank 0 = 0x1a (G), 0x1c (B), 0x1e (R); bank 1 = 0x1b, 0x1d, 0x1f. Bank select 0x798:
 * 0 = bank 0, 7 = bank 1.
 * What the single-threaded shim cannot show: that the lock really excludes the interrupt handler and a second
 * writer (K2). It shows what is written inside one locked section and what happens when something acts between
 * two sections (between_sections).
 */
static u16 test_lut[A6L_ISP_LUT_ENTRIES];

static int set_lut(unsigned int k)
{
	struct v4l2_ctrl *c = find_ctrl(A6L_CID_ISP_GAMMA_LUT);
	unsigned int i;

	if (!c || c->elems != A6L_ISP_LUT_ENTRIES)
		return -EINVAL;
	for (i = 0; i < A6L_ISP_LUT_ENTRIES; i++)
		test_lut[i] = (u16)(k * i);
	memcpy(c->p_new.p_u16, test_lut, sizeof(test_lut));
	return vfe48_isp_s_ctrl(c);
}

static u32 lut_state(unsigned int i)
{
	struct v4l2_ctrl *c = find_ctrl(A6L_CID_ISP_LUT_STATE);

	if (!c || i >= A6L_ISP_LUT_STATE_ENTRIES || vfe48_isp_g_ctrl(c))
		return 0xdeadbeef;
	return c->p_new.p_u32[i];
}

static void g_stop_stream(void)
{
	vfe48_isp_disable(&vfe);
}

static void g_write_lut_16(void)
{
	set_lut(16);
}

static void g_restart_stream(void)
{
	vfe48_isp_disable(&vfe);
	vfe48_isp_configure(&vfe, &line);
}

static void test_lut_live(void)
{
	struct v4l2_ctrl *c;
	unsigned int i, same;

	test_fps = 0;

	/* G1. the controls; a library that does not ask (r14 .. 0125) keeps what it had: nothing while streaming */
	fresh(2880, 2156);
	CHECK("G1 capability bit", find_ctrl(A6L_CID_ISP_CAPS)->val & A6L_ISP_CAP_LUT_LIVE, 0x10);
	c = find_ctrl(A6L_CID_ISP_LUT_STATE);
	CHECK("G1 LUT state control: u32[4]", c ? c->elems : 0, 4);
	CHECK("G1 read only and volatile", c ? c->flags : 0, V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_VOLATILE);
	CHECK("G1 live request control exists, default 0", find_ctrl(A6L_CID_ISP_LUT_LIVE) ?
	      find_ctrl(A6L_CID_ISP_LUT_LIVE)->val : -1, 0);
	CHECK("G1 module parameter default", a6l_isp_live_lut, 2);
	CHECK("G1 custom gamma", set_ctrl(A6L_CID_ISP_GAMMA, 2), 0);
	CHECK("G1 LUT k = 32 before the stream", set_lut(32), 0);
	CHECK("G1 nothing written before the stream", dmi_count[0x1a], 0);
	CHECK("G1 generation 2 stored (mode, table)", lut_state(0), 2);
	CHECK("G1 hardware generation still 0", lut_state(1), 0);
	vfe48_isp_configure(&vfe, &line);
	CHECK("G1 stream start: bank 0 G", dmi_mem[0x1a][1], 0x80020);
	CHECK("G1 stream start: bank 0 B", dmi_mem[0x1c][511], 0x83fe0);
	CHECK("G1 stream start: bank 0 R, 512 words", dmi_count[0x1e], 512);
	CHECK("G1 bank 0 selected", reg(ISP48_RGB_LUT_CFG), 0);
	CHECK("G1 hardware generation = stored", lut_state(1), 2);
	CHECK("G1 at frame 0", lut_state(2), 0);
	CHECK("G1 state: not live", get_state() & A6L_ISP_STATE_LUT_LIVE, 0);
	frames(30);
	advance_ms(1000);
	CHECK("G1 frames now", lut_state(3), 30);
	CHECK("G1 LUT k = 24 while streaming, not asked for", set_lut(24), 0);
	frames(30);
	advance_ms(1000);
	CHECK("G1 no bank 1 load", dmi_count[0x1b] + dmi_count[0x1d] + dmi_count[0x1f], 0);
	CHECK("G1 bank 0 not rewritten", dmi_mem[0x1a][1], 0x80020);
	CHECK("G1 bank 0 still selected", reg(ISP48_RGB_LUT_CFG), 0);
	CHECK("G1 stored generation 3", lut_state(0), 3);
	CHECK("G1 hardware generation still 2: user space sees the LUT is not in use", lut_state(1), 2);
	vfe48_isp_disable(&vfe);
	CHECK("G1 no stream: frames now 0", lut_state(3), 0);
	vfe48_isp_configure(&vfe, &line);
	CHECK("G1 next stream start: bank 0 has k = 24", dmi_mem[0x1a][1], 0x60018);
	CHECK("G1 hardware generation 3", lut_state(1), 3);
	vfe48_isp_disable(&vfe);

	/* G2. asked for: other bank, bank select, state; all table words inside the lock, one channel per section */
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_GAMMA, 2);
	set_lut(32);
	CHECK("G2 ask for live LUT", set_ctrl(A6L_CID_ISP_LUT_LIVE, 1), 0);
	vfe48_isp_configure(&vfe, &line);
	CHECK("G2 state: live", get_state() & A6L_ISP_STATE_LUT_LIVE, A6L_ISP_STATE_LUT_LIVE);
	advance_ms(40);
	frames(1);
	hold_dmi_max = 0;
	reg_updates = 0;
	CHECK("G2 LUT k = 24, 40 ms and one frame into the stream", set_lut(24), 0);
	advance_ms(120);
	frames(3);
	advance_ms(20);
	CHECK("G2 180 ms, four frames: the guard of the stream start still holds", dmi_count[0x1b], 0);
	CHECK("G2 looking again", vfe.a6l_isp.bank_work.pending, 1);
	advance_ms(80);
	CHECK("G2 after 200 ms and three frames: bank 1 G", dmi_mem[0x1b][1], 0x60018);
	CHECK("G2 bank 1 B", dmi_mem[0x1d][511], 0x4062fe8);
	CHECK("G2 bank 1 R", dmi_mem[0x1f][1], 0x60018);
	CHECK("G2 512 words each", dmi_count[0x1b] + dmi_count[0x1d] + dmi_count[0x1f], 1536);
	CHECK("G2 bank 0 untouched", dmi_mem[0x1a][1], 0x80020);
	CHECK("G2 bank 1 selected", reg(ISP48_RGB_LUT_CFG), 7);
	CHECK("G2 LUT still enabled", reg(ISP48_MODULE_COLOR_EN) & ISP48_COLOR_EN_GAMMA, ISP48_COLOR_EN_GAMMA);
	CHECK("G2 clock override released", reg(ISP48_COLOR_CGC_OVERRIDE) & ISP48_COLOR_CGC_GAMMA, 0);
	CHECK("G2 one register update", reg_updates, 1);
	CHECK("G2 at most one channel (512 words) per section of the lock", hold_dmi_max, 512);
	CHECK("G2 hardware generation 3", lut_state(1), 3);
	CHECK("G2 switched at frame 4", lut_state(2), 4);
	CHECK("G2 nothing left to do", vfe.a6l_isp.bank_work.pending, 0);

	/* G3 (K3). a second LUT inside the guard of that switch must not touch bank 0, which the hardware reads */
	advance_ms(40);
	frames(1);
	CHECK("G3 LUT k = 16, 40 ms and one frame after the switch", set_lut(16), 0);
	advance_ms(8);
	CHECK("G3 bank 0 not rewritten", dmi_mem[0x1a][1], 0x80020);
	CHECK("G3 bank 1 still selected", reg(ISP48_RGB_LUT_CFG), 7);
	CHECK("G3 hardware generation still 3", lut_state(1), 3);
	CHECK("G3 waiting", vfe.a6l_isp.bank_work.pending, 1);
	advance_ms(400);
	frames(1);
	advance_ms(60);
	CHECK("G3 448 ms but only two frames: still not", dmi_mem[0x1a][1], 0x80020);
	frames(1);
	advance_ms(60);
	CHECK("G3 third frame: bank 0 has k = 16", dmi_mem[0x1a][1], 0x40010);
	CHECK("G3 last word, difference limited", dmi_mem[0x1e][511], 0x7ffdff0);
	CHECK("G3 bank 0 selected", reg(ISP48_RGB_LUT_CFG), 0);
	CHECK("G3 bank 1 keeps k = 24", dmi_mem[0x1b][1], 0x60018);
	CHECK("G3 hardware generation 4", lut_state(1), 4);
	CHECK("G3 switched at frame 7", lut_state(2), 7);

	/* G4. several writes while waiting: one load, of the last table */
	frames(1);
	set_lut(24);
	advance_ms(40);
	set_lut(28);
	advance_ms(40);
	set_lut(32);
	memset(dmi_count, 0, sizeof(dmi_count));
	frames(2);
	advance_ms(200);
	CHECK("G4 one load into bank 1", dmi_count[0x1b] + dmi_count[0x1d] + dmi_count[0x1f], 1536);
	CHECK("G4 the last table (k = 32)", dmi_mem[0x1b][1], 0x80020);
	CHECK("G4 hardware generation 7", lut_state(1), 7);
	CHECK("G4 nothing left to do", vfe.a6l_isp.bank_work.pending, 0);

	/* G5. the stream stops between two channels of a load: no further table word, no bank select */
	frames(3);
	advance_ms(300);
	memset(dmi_count, 0, sizeof(dmi_count));
	set_lut(24);
	/* the work's first section takes the snapshot; the hook runs when it gives the lock back: stop the stream there */
	vfe.a6l_isp.bank_work.pending = false;
	between_sections = g_stop_stream;
	isp48_bank_work(&vfe.a6l_isp.bank_work.work);
	CHECK("G5 stopped after the first section: no table word", dmi_count[0x1a] + dmi_count[0x1c] + dmi_count[0x1e], 0);
	CHECK("G5 bank select unchanged", reg(ISP48_RGB_LUT_CFG), 7);
	CHECK("G5 hardware generation unchanged", lut_state(1), 7);
	vfe48_isp_configure(&vfe, &line);
	CHECK("G5 next stream: bank 0 has k = 24", dmi_mem[0x1a][1], 0x60018);
	CHECK("G5 bank 0 selected", reg(ISP48_RGB_LUT_CFG), 0);
	CHECK("G5 hardware generation 8 at frame 0", lut_state(1) * 1000 + lut_state(2), 8000);

	/* G6. the stream restarts between two channels: the old load must not continue into the new stream */
	frames(3);
	advance_ms(300);
	set_lut(32);
	vfe.a6l_isp.bank_work.pending = false;
	memset(dmi_count, 0, sizeof(dmi_count));
	between_sections = g_restart_stream;
	isp48_bank_work(&vfe.a6l_isp.bank_work.work);
	CHECK("G6 no bank 1 word after the restart", dmi_count[0x1b] + dmi_count[0x1d] + dmi_count[0x1f], 0);
	CHECK("G6 the new stream started with k = 32 in bank 0", dmi_mem[0x1a][1], 0x80020);
	CHECK("G6 bank 0 selected", reg(ISP48_RGB_LUT_CFG), 0);
	CHECK("G6 hardware generation 9 at frame 0", lut_state(1) * 1000 + lut_state(2), 9000);

	/* G7. the control is written between two channels: the three channels hold one and the same table */
	frames(3);
	advance_ms(300);
	set_lut(24);
	vfe.a6l_isp.bank_work.pending = false;
	between_sections = g_write_lut_16;
	isp48_bank_work(&vfe.a6l_isp.bank_work.work);
	same = 0;
	for (i = 0; i < 512; i++)
		same += dmi_mem[0x1b][i] == dmi_mem[0x1d][i] && dmi_mem[0x1d][i] == dmi_mem[0x1f][i];
	CHECK("G7 G, B and R tables equal", same, 512);
	CHECK("G7 they hold the table of the snapshot (k = 24)", dmi_mem[0x1f][511], 0x4062fe8);
	CHECK("G7 hardware generation 10, not 11", lut_state(1), 10);
	CHECK("G7 stored generation 11", lut_state(0), 11);
	CHECK("G7 the later table is waiting", vfe.a6l_isp.bank_work.pending, 1);
	frames(3);
	advance_ms(300);
	CHECK("G7 and follows after the guard, into bank 0", dmi_mem[0x1c][1], 0x40010);
	CHECK("G7 hardware generation 11", lut_state(1), 11);

	/* G8. gamma off and on while streaming; the request withdrawn */
	frames(3);
	advance_ms(300);
	set_ctrl(A6L_CID_ISP_GAMMA, 0);
	advance_ms(8);
	CHECK("G8 gamma 0: LUT block off", reg(ISP48_MODULE_COLOR_EN) & ISP48_COLOR_EN_GAMMA, 0);
	CHECK("G8 hardware generation 12", lut_state(1), 12);
	set_ctrl(A6L_CID_ISP_GAMMA, 2);
	frames(3);
	advance_ms(300);
	CHECK("G8 gamma 2: on again", reg(ISP48_MODULE_COLOR_EN) & ISP48_COLOR_EN_GAMMA, ISP48_COLOR_EN_GAMMA);
	CHECK("G8 hardware generation 13", lut_state(1), 13);
	CHECK("G8 withdraw the request", set_ctrl(A6L_CID_ISP_LUT_LIVE, 0), 0);
	CHECK("G8 state: not live", get_state() & A6L_ISP_STATE_LUT_LIVE, 0);
	memset(dmi_count, 0, sizeof(dmi_count));
	set_lut(28);
	frames(3);
	advance_ms(300);
	CHECK("G8 no load", dmi_count[0x1a] + dmi_count[0x1b], 0);
	CHECK("G8 ask again: the stored table is loaded", set_ctrl(A6L_CID_ISP_LUT_LIVE, 1), 0);
	frames(3);
	advance_ms(300);
	CHECK("G8 k = 28 in use", lut_state(1) == lut_state(0) && dmi_count[0x1a] + dmi_count[0x1b] == 512, 1);
	vfe48_isp_disable(&vfe);
	advance_ms(300);
	CHECK("G8 stop: nothing pending", vfe.a6l_isp.bank_work.pending, 0);

	/* G9. the module parameter: 0 = never, also when asked; 1 = always, also when not asked */
	a6l_isp_live_lut = 0;
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_GAMMA, 2);
	set_lut(32);
	set_ctrl(A6L_CID_ISP_LUT_LIVE, 1);
	vfe48_isp_configure(&vfe, &line);
	CHECK("G9 parameter 0: state not live", get_state() & A6L_ISP_STATE_LUT_LIVE, 0);
	frames(10);
	advance_ms(500);
	set_lut(24);
	frames(10);
	advance_ms(500);
	CHECK("G9 parameter 0: no load", dmi_count[0x1b], 0);
	vfe48_isp_disable(&vfe);
	a6l_isp_live_lut = 1;
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_GAMMA, 2);
	set_lut(32);
	vfe48_isp_configure(&vfe, &line);
	CHECK("G9 parameter 1: state live", get_state() & A6L_ISP_STATE_LUT_LIVE, A6L_ISP_STATE_LUT_LIVE);
	frames(10);
	advance_ms(500);
	set_lut(24);
	advance_ms(8);
	CHECK("G9 parameter 1: loaded without being asked", dmi_mem[0x1b][1], 0x60018);
	/* and guarded all the same (this is the case the review called K3) */
	frames(1);
	set_lut(16);
	advance_ms(100);
	CHECK("G9 parameter 1: the second write waits for the guard", dmi_mem[0x1a][1], 0x80020);
	vfe48_isp_disable(&vfe);
	a6l_isp_live_lut = 2;

	/* G10. the sRGB table (gamma mode 1): a stored LUT is not in use and does not count as a change */
	fresh(2880, 2156);
	set_ctrl(A6L_CID_ISP_LUT_LIVE, 1);
	vfe48_isp_configure(&vfe, &line);
	frames(10);
	advance_ms(500);
	set_lut(24);
	advance_ms(8);
	CHECK("G10 mode 1: no load for a LUT write", dmi_count[0x1b], 0);
	CHECK("G10 generations equal", lut_state(0) == lut_state(1), 1);
	set_ctrl(A6L_CID_ISP_GAMMA, 2);
	advance_ms(8);
	CHECK("G10 mode 2: the stored LUT goes into bank 1", dmi_mem[0x1b][1], 0x60018);
	vfe48_isp_disable(&vfe);
	test_fps = 30;
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "nplut"))
		return nplut_cli();
	if (argc == 4 && !strcmp(argv[1], "resample"))
		return resample_cli((u32)atoi(argv[2]), (u32)atoi(argv[3]));
	if (argc > 1)
		kshim_log = fopen(argv[1], "w");
	a6l_isp_dbg = 0;
	test_abf_sessions();
	test_lsc();
	test_noise_profile();
	test_bank_guard_frames();
	test_state();
	test_lut_live();
#ifdef A6L_TEST_EXTRA
	A6L_TEST_EXTRA();
#endif
	printf("%s: %u checks, %u failed\n", failures ? "FAILED" : "PASS", checks, failures);
	return failures ? 1 : 0;
}
