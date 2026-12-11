#!/usr/bin/env python3
"""A6L venus "prod5c" = prod5b + decoder/encoder coexistence on SDM660's single video subcore (pm_helpers.c only).
b10b concurrent run (out10b): the encoder session started 2.4 s after a decoder session closed, on the same (warm)
firmware boot, exactly when the decoder device's 2 s runtime autosuspend fired. The encoder coded 2 frames, then the
firmware stopped answering (encoder stall, decoder REQBUFS/session_init -ETIMEDOUT, 1 s session timeouts until the
last session closed and the cold suspend rebooted it). Every other b10b session started on a freshly cold-booted
firmware with only one codec device powered.
SDM660 has ONE video subcore: video-decoder and video-encoder both use VIDEO_SUBCORE0_CLK and VENUS_CORE0_GDSC (DT).
Upstream's v3 power callbacks assume one subcore per codec (msm8996): vdec_power_v3 / venc_power_v3 toggle
WRAPPER_{VDEC,VENC}_VCODEC_POWER_CONTROL (0 -> clock on/off -> 1) every time their device runtime-resumes or suspends,
i.e. the decoder going idle for 2 s (paused playback) toggled the power control of the subcore the encoder runs on.
prod5c (venus_core.a6l_vcodec_mode, default 1):
  0 = upstream (always toggle; reproduces b10b)
  1 = shared subcore (clk_is_match(vcodec0, vcodec1)): the power-control toggles happen only when the subcore goes
      from 0 to 1 user or from 1 to 0 users; a codec joining or leaving while the other one is powered only takes or
      drops its clock reference (refcounted). Single-codec use = exactly the previous (proven) sequence.
  2 = shared subcore, never touch the power-control registers (clock references only; diagnostic)
Every shared-mode transition is logged once (KERN_INFO, ratelimited): "A6L venus vcodec: dec on (enc powered) ...".
usage: apply_prod5c.py <venus dir copy (prod5b applied)>"""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

sub('pm_helpers.c', '''static int vdec_get_v3(struct device *dev)
{''', '''/* A6L prod5c: shared video subcore (SDM660: decoder and encoder on VIDEO_SUBCORE0 / VENUS_CORE0_GDSC) */
static int a6l_vcodec_mode = 1;
module_param(a6l_vcodec_mode, int, 0644);
MODULE_PARM_DESC(a6l_vcodec_mode, "A6L: 0 upstream per-codec power control, 1 shared subcore refcount (default), 2 shared, clocks only");
static DEFINE_MUTEX(a6l_vcodec_lock);
static unsigned int a6l_vcodec_users;	/* bit 0: decoder powered, bit 1: encoder powered */

static int a6l_vcodec_power(struct device *dev, u32 type, int on)
{
	struct venus_core *core = dev_get_drvdata(dev);
	const bool dec = type == VIDC_SESSION_TYPE_DEC;
	const unsigned int me = dec ? 1 : 2, other = dec ? 2 : 1;
	struct clk **clks = dec ? core->vcodec0_clks : core->vcodec1_clks;
	bool shared, others, toggle;
	int ret = 0;

	mutex_lock(&a6l_vcodec_lock);
	shared = a6l_vcodec_mode && core->vcodec0_clks[0] && core->vcodec1_clks[0] &&
		 clk_is_match(core->vcodec0_clks[0], core->vcodec1_clks[0]);
	if (on == POWER_ON)
		a6l_vcodec_users |= me;
	else
		a6l_vcodec_users &= ~me;
	others = a6l_vcodec_users & other;
	toggle = !shared || (a6l_vcodec_mode == 1 && !others);

	if (toggle)
		vcodec_control_v3(core, type, true);
	if (on == POWER_ON)
		ret = vcodec_clks_enable(core, clks);
	else
		vcodec_clks_disable(core, clks);
	if (toggle)
		vcodec_control_v3(core, type, false);
	if (on == POWER_ON && ret)
		a6l_vcodec_users &= ~me;
	if (shared && !toggle)
		dev_info_ratelimited(core->dev, "A6L venus vcodec: %s %s (%s powered, mode %d): clock reference only\\n",
				     dec ? "dec" : "enc", on == POWER_ON ? "on" : "off", dec ? "enc" : "dec", a6l_vcodec_mode);
	mutex_unlock(&a6l_vcodec_lock);

	return ret;
}

static int vdec_get_v3(struct device *dev)
{''')

sub('pm_helpers.c', '''static int vdec_power_v3(struct device *dev, int on)
{
	struct venus_core *core = dev_get_drvdata(dev);
	int ret = 0;

	vcodec_control_v3(core, VIDC_SESSION_TYPE_DEC, true);

	if (on == POWER_ON)
		ret = vcodec_clks_enable(core, core->vcodec0_clks);
	else
		vcodec_clks_disable(core, core->vcodec0_clks);

	vcodec_control_v3(core, VIDC_SESSION_TYPE_DEC, false);

	return ret;
}''', '''static int vdec_power_v3(struct device *dev, int on)
{
	return a6l_vcodec_power(dev, VIDC_SESSION_TYPE_DEC, on);
}''')

sub('pm_helpers.c', '''static int venc_power_v3(struct device *dev, int on)
{
	int a6l_m_ __maybe_unused = a6l_mark(__func__, __LINE__);
	struct venus_core *core = dev_get_drvdata(dev);
	int ret = 0;

	vcodec_control_v3(core, VIDC_SESSION_TYPE_ENC, true);

	if (on == POWER_ON)
		ret = vcodec_clks_enable(core, core->vcodec1_clks);
	else
		vcodec_clks_disable(core, core->vcodec1_clks);

	vcodec_control_v3(core, VIDC_SESSION_TYPE_ENC, false);

	return ret;
}''', '''static int venc_power_v3(struct device *dev, int on)
{
	int a6l_m_ __maybe_unused = a6l_mark(__func__, __LINE__);

	return a6l_vcodec_power(dev, VIDC_SESSION_TYPE_ENC, on);
}''')
print('prod5c applied')
