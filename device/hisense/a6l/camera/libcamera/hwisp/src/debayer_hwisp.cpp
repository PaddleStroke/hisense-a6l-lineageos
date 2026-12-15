/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L: SDM660 VFE hardware ISP backend for the SoftwareIsp (see debayer_hwisp.h).
 */

#include "debayer_hwisp.h"

#include <algorithm>
#include <cmath>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <thread>
#include <time.h>
#include <unistd.h>

#include <linux/v4l2-controls.h>
#include <linux/videodev2.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

#include <libcamera/base/file.h>
#include <libcamera/base/log.h>
#include <libcamera/formats.h>

#include "libcamera/internal/a6l_chroma_denoise_neon.h"
#include "libcamera/internal/dma_buf_allocator.h"
#include "libcamera/internal/framebuffer.h"
#include "libcamera/internal/mapped_framebuffer.h"
#include "libcamera/internal/yaml_parser.h"

#include "a6l_hwstate_timing.h"

namespace libcamera {

namespace {

/* camss-vfe-4-8-isp.h (0001/0002 kernel patches) */
constexpr uint32_t kCidIspBase = V4L2_CID_USER_BASE + 0x1f80;
constexpr uint32_t kCidIspBlack = kCidIspBase + 0;
constexpr uint32_t kCidIspGreen = kCidIspBase + 1;
constexpr uint32_t kCidIspGamma = kCidIspBase + 2;
constexpr uint32_t kCidIspLut = kCidIspBase + 3;
constexpr uint32_t kCidIspCcm0 = kCidIspBase + 0x10;
/* camss 0004 (round 6): VFE noise filters, 0 = off, 1..255 strength */
constexpr uint32_t kCidIspNoise = kCidIspBase + 4;
constexpr uint32_t kCidIspBpc = kCidIspBase + 5;
/* camss 0005 (A6L 0120): read-only bit mask of what the kernel driver does; absent on modules up to m4 */
constexpr uint32_t kCidIspCaps = kCidIspBase + 6;
constexpr uint32_t kCapAbfStrength = 0x1;	/* noise control = wanted strength, table and blend follow it live */
/* camss 0006 (A6L 0122): lens shading mesh, u16[884] = R, Gr, Gb, B x 17 x 13, Q12 */
constexpr uint32_t kCapLsc = 0x2;
constexpr uint32_t kCapNoiseProfile = 0x4;		/* A6L 0123 (camss 0007) */
constexpr uint32_t kCidIspNoiseProfile = kCidIspBase + 8;
constexpr float kAbfSessionGain = 2.8f;		/* profile of a session's first frames when no gain is known yet */
constexpr uint32_t kCidIspLsc = kCidIspBase + 7;
/* camss 0008 (A6L 0125): read-only bit mask of what the driver does right now (bits: a6l_lsc.h kState*) */
constexpr uint32_t kCapState = 0x8;
constexpr uint32_t kCidIspState = kCidIspBase + 9;
/* A6L round 2 (0126, camss 0009) */
constexpr uint32_t kCapLutLive = 0x10;
constexpr uint32_t kStateLutLive = 0x40;
constexpr uint32_t kCidIspLutLive = kCidIspBase + 10;
constexpr uint32_t kCidIspLutState = kCidIspBase + 11;
/* how the tone curve follows the exposure control's wish (a6l_tone_follow.h) */
constexpr a6l_tone::FollowTuning kToneFollow{};
/*
 * A6L 0120: kernels without kCapAbfStrength latch the ABF noise table at stream start from the control. Every
 * session now starts from this fixed strength (the module's own boot default) instead of what the previous session
 * of any camera left there (0 after a bright session = no ABF for the whole next session).
 */
constexpr int kAbfSessionStrength = 96;

/*
 * VFE noise filter strength from the analogue gain: off up to 1.4x, then 64 per doubling
 * (2x = 32, 4x = 96, 8x = 160, 16x = 224), times scale percent. BPC threshold follows the same curve with a floor
 * (hot pixels exist at every gain, more with long exposures).
 */
/* A6L 0112: integer knob from env (first) or Android property, def if neither is set */
int a6lKnob(const char *env, [[maybe_unused]] const char *prop, int def)
{
	if (const char *e = getenv(env); e && e[0])
		return atoi(e);
#if defined(__ANDROID__)
	char v[PROP_VALUE_MAX] = {};
	if (__system_property_get(prop, v) > 0 && v[0])
		return atoi(v);
#endif
	return def;
}

/* A6L camera-iq 0113: CLOCK_MONOTONIC in ns (the vb2 buffer timestamps use ktime_get_ns, the same clock) */
int64_t a6lMonoNs()
{
	struct timespec ts = {};
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

/* A6L camera-iq 0113: margin between a write and the earliest possible start of the next frame (VFE latency) */
constexpr int64_t kA6lStateMarginNs = 2000000;

int a6lNoiseStrength(float gain, int scale)
{
	if (!(gain > 1.4f) || scale <= 0)
		return 0;
	const double s = 64.0 * std::log2(gain / 1.4f) + 32.0;
	return std::clamp<int>(std::lround(s * scale / 100.0), 0, 255);
}
constexpr unsigned int kLutEntries = 512;

/*
 * A6L 0107: one output luma row = row c sharpened with rows u (above) and d (below):
 * out = c + amount * core(c - blur), blur = 3x3 binomial, core(x) = sign(x) * max(|x| - th, 0).
 * amountQ8 in 1/256, th in 8-bit codes. Edge columns are copied.
 */
void a6lSharpenRow(const uint8_t *u, const uint8_t *c, const uint8_t *d, uint8_t *out, unsigned int w, int amountQ8,
		   int th)
{
	out[0] = c[0];
	for (unsigned int x = 1; x + 1 < w; x++) {
		const int blur16 = 4 * c[x] + 2 * (c[x - 1] + c[x + 1] + u[x] + d[x]) + u[x - 1] + u[x + 1] + d[x - 1] +
				   d[x + 1];
		int diff16 = 16 * c[x] - blur16;	/* (c - blur) * 16 */
		const int th16 = th * 16;
		if (diff16 > th16)
			diff16 -= th16;
		else if (diff16 < -th16)
			diff16 += th16;
		else
			diff16 = 0;
		const int v = c[x] + ((diff16 * amountQ8 + (diff16 >= 0 ? 2048 : -2048)) >> 12);
		out[x] = static_cast<uint8_t>(std::clamp(v, 0, 255));
	}
	if (w > 1)
		out[w - 1] = c[w - 1];
}

/*
 * A6L 0111 + 0112: two-scale luma detail enhancer with band shrinkage (luma NR). Q4 = 1/16 code, amounts Q4.
 * Every pass is a simple loop on 8/16-bit row buffers so that clang vectorises it (NEON, 8-16 lanes).
 */
struct A6lDetailParams {
	int a1;		/* fine band (c - B3) amount, Q4 */
	int a2;		/* mid band (B3 - B9) amount, Q4; 0 with k2 = 0: fine band only (B9 not computed) */
	int th1;	/* coring / shrink thresholds, Q4 (<= 64 when k1/k2 are used) */
	int th2;
	int lim;	/* soft limit of the delta, Q4 */
	int k1 = 0;	/* A6L 0112: shrink of the fine band below th1, Q4 (<= 16) */
	int k2 = 0;	/* A6L 0112: shrink of the mid band below th2, Q4 (<= 16) */
};

/* ramp coring (0 below th, 2 (|d| - th) up to 2 th, then d), result clipped to +-255 (16 codes) */
inline int16_t a6lCore(int16_t d, int16_t th)
{
	const int16_t a = static_cast<int16_t>(d >= 0 ? d : -d);
	int16_t r = static_cast<int16_t>(2 * a - 2 * th);
	r = r < 0 ? 0 : r;
	r = r > a ? a : r;
	r = r > 255 ? 255 : r;
	return static_cast<int16_t>(d >= 0 ? r : -r);
}

/* A6L 0112: the part coring leaves out (d below th, fading to 0 at 2 th); |result| <= th */
inline int16_t a6lShrink(int16_t d, int16_t th)
{
	const int16_t a = static_cast<int16_t>(d >= 0 ? d : -d);
	int16_t r = static_cast<int16_t>(2 * th - a);
	r = r > a ? a : r;
	r = r < 0 ? 0 : r;
	return static_cast<int16_t>(d >= 0 ? r : -r);
}

/*
 * Output rows [y0, y1) of a w x h luma plane. Rows and columns outside the plane are replicated. One call per band
 * thread; scratch is per call. B9 = vertical 9-tap binomial (Q8 -> Q4) then two horizontal [1 4 6 4 1]/16 passes
 * (Q4, rounded after each). int16 accumulator: a1 + a2 <= 128 without shrink, a1 + a2 <= 120 and th <= 64, k <= 16
 * with it. hist (256 bins, may be null): |d1| (Q4, clipped) on rows y % 8 == 0, columns x % 4 == 0 (noise estimate).
 */
template<bool kMid>
void a6lDetailBand(const uint8_t *src, size_t srcStride, uint8_t *dst, size_t dstStride, unsigned int w,
		   unsigned int h, unsigned int y0, unsigned int y1, const A6lDetailParams &p, uint32_t *hist)
{
	const unsigned int pw = w + 8;	/* 4 replicated columns on each side */
	std::vector<uint8_t> ring(9 * pw), vmnBuf(pw), vmxBuf(pw), hmnBuf(w), hmxBuf(w);
	std::vector<uint16_t> v9Buf(pw), h5Buf(pw), v3Buf(pw), b3Buf(w);
	std::vector<int16_t> accBuf(w);
	auto slot = [&](int row) { return ring.data() + static_cast<size_t>((row + 9) % 9) * pw; };
	auto load = [&](int row) {
		const int sr = std::clamp(row, 0, static_cast<int>(h) - 1);
		uint8_t *q = slot(row);
		memcpy(q + 4, src + static_cast<size_t>(sr) * srcStride, w);
		for (unsigned int k = 0; k < 4; k++) {
			q[k] = q[4];
			q[w + 4 + k] = q[w + 3];
		}
	};
	for (int r = static_cast<int>(y0) - 4; r < static_cast<int>(y0) + 4; r++)
		load(r);
	uint16_t *__restrict v9 = v9Buf.data();
	uint16_t *__restrict h5 = h5Buf.data();
	uint16_t *__restrict v3 = v3Buf.data();
	uint16_t *__restrict b3 = b3Buf.data();
	uint8_t *__restrict vmn = vmnBuf.data();
	uint8_t *__restrict vmx = vmxBuf.data();
	uint8_t *__restrict hmn = hmnBuf.data();
	uint8_t *__restrict hmx = hmxBuf.data();
	int16_t *__restrict acc = accBuf.data();
	const int16_t a1 = static_cast<int16_t>(p.a1), a2 = static_cast<int16_t>(p.a2);
	const int16_t k1 = static_cast<int16_t>(p.k1), k2 = static_cast<int16_t>(p.k2);
	const int16_t th1 = static_cast<int16_t>(p.th1), th2 = static_cast<int16_t>(p.th2);
	const int16_t lim = static_cast<int16_t>(p.lim);
	const int iw = static_cast<int>(w), ipw = static_cast<int>(pw);
	for (unsigned int y = y0; y < y1; y++) {
		const int yi = static_cast<int>(y);
		load(yi + 4);
		const uint8_t *__restrict r0 = slot(yi - 4), *__restrict r1 = slot(yi - 3), *__restrict r2 = slot(yi - 2);
		const uint8_t *__restrict r3 = slot(yi - 1), *__restrict r4 = slot(yi), *__restrict r5 = slot(yi + 1);
		const uint8_t *__restrict r6 = slot(yi + 2), *__restrict r7 = slot(yi + 3), *__restrict r8 = slot(yi + 4);
		/* vertical: 3-tap sum, 5-row min/max, 9-tap binomial (all fit 16 bits) */
		for (int x = 0; x < ipw; x++) {
			v3[x] = static_cast<uint16_t>(r3[x] + 2 * r4[x] + r5[x]);
			const uint8_t m0 = r2[x] < r3[x] ? r2[x] : r3[x], m1 = r4[x] < r5[x] ? r4[x] : r5[x];
			const uint8_t m2 = m0 < m1 ? m0 : m1;
			vmn[x] = m2 < r6[x] ? m2 : r6[x];
			const uint8_t n0 = r2[x] > r3[x] ? r2[x] : r3[x], n1 = r4[x] > r5[x] ? r4[x] : r5[x];
			const uint8_t n2 = n0 > n1 ? n0 : n1;
			vmx[x] = n2 > r6[x] ? n2 : r6[x];
		}
		if (kMid) {
			for (int x = 0; x < ipw; x++) {
				const uint16_t s = static_cast<uint16_t>(
					static_cast<uint16_t>(r0[x] + r8[x]) + static_cast<uint16_t>(8 * (r1[x] + r7[x])) +
					static_cast<uint16_t>(28 * (r2[x] + r6[x])) + static_cast<uint16_t>(56 * (r3[x] + r5[x])) +
					static_cast<uint16_t>(70 * r4[x]));	/* <= 65280 */
				v9[x] = static_cast<uint16_t>((s + 8) >> 4);	/* Q4 */
			}
			for (int x = 2; x + 2 < ipw; x++)
				h5[x] = static_cast<uint16_t>(
					static_cast<uint16_t>(v9[x - 2] + v9[x + 2] + 4 * (v9[x - 1] + v9[x + 1]) + 6 * v9[x] + 8) >> 4);
		}
		/* horizontal: B3 (Q4), 5-column min/max */
		for (int x = 0; x < iw; x++) {
			const int X = x + 4;
			b3[x] = static_cast<uint16_t>(v3[X - 1] + 2 * v3[X] + v3[X + 1]);
			const uint8_t m0 = vmn[X - 2] < vmn[X - 1] ? vmn[X - 2] : vmn[X - 1];
			const uint8_t m1 = vmn[X] < vmn[X + 1] ? vmn[X] : vmn[X + 1];
			const uint8_t m2 = m0 < m1 ? m0 : m1;
			hmn[x] = m2 < vmn[X + 2] ? m2 : vmn[X + 2];
			const uint8_t n0 = vmx[X - 2] > vmx[X - 1] ? vmx[X - 2] : vmx[X - 1];
			const uint8_t n1 = vmx[X] > vmx[X + 1] ? vmx[X] : vmx[X + 1];
			const uint8_t n2 = n0 > n1 ? n0 : n1;
			hmx[x] = n2 > vmx[X + 2] ? n2 : vmx[X + 2];
		}
		/* cored bands times amounts minus shrunk bands, Q8 */
		for (int x = 0; x < iw; x++) {
			const int16_t c16 = static_cast<int16_t>(16 * r4[x + 4]);
			const int16_t d1 = static_cast<int16_t>(c16 - b3[x]);
			int16_t s = static_cast<int16_t>(a1 * a6lCore(d1, th1) - k1 * a6lShrink(d1, th1));
			if (kMid) {
				const int X = x + 4;
				const uint16_t b9 = static_cast<uint16_t>(
					static_cast<uint16_t>(h5[X - 2] + h5[X + 2] + 4 * (h5[X - 1] + h5[X + 1]) + 6 * h5[X] + 8) >> 4);
				const int16_t d2 = static_cast<int16_t>(b3[x] - b9);
				s = static_cast<int16_t>(s + a2 * a6lCore(d2, th2) - k2 * a6lShrink(d2, th2));
			}
			acc[x] = s;
		}
		if (hist && (y & 7) == 0) {
			for (int x = 0; x < iw; x += 4) {
				const int d = 16 * r4[x + 4] - b3[x];
				hist[std::min(d >= 0 ? d : -d, 255)]++;
			}
		}
		/* delta (symmetric rounding, soft limit), halo clamp */
		uint8_t *__restrict out = dst + static_cast<size_t>(y) * dstStride;
		for (int x = 0; x < iw; x++) {
			const int16_t s = acc[x];
			int16_t ad = static_cast<int16_t>(((s >= 0 ? s : -s) + 8) >> 4);	/* |delta|, Q4 */
			ad = ad > lim ? static_cast<int16_t>(lim + ((ad - lim) >> 2)) : ad;
			const int16_t d8 = static_cast<int16_t>((ad + 8) >> 4);
			const int16_t c = r4[x + 4];
			int16_t v = static_cast<int16_t>(s >= 0 ? c + d8 : c - d8);
			const int16_t mn = hmn[x], mx = hmx[x];
			const int16_t range = static_cast<int16_t>(mx - mn);
			const int16_t o1 = static_cast<int16_t>(2 + (range >> 4)), o2 = static_cast<int16_t>((48 - range) * 4);
			const int16_t o = o1 > o2 ? o1 : o2;
			const int16_t lo = static_cast<int16_t>(mn - o), hi = static_cast<int16_t>(mx + o);
			v = v < lo ? lo : v;
			v = v > hi ? hi : v;
			v = v < 0 ? 0 : v;
			v = v > 255 ? 255 : v;
			out[x] = static_cast<uint8_t>(v);
		}
	}
}

/*
 * A6L 0112: second chroma pass, the round-6 5x5 binomial "a trous" (taps 2 samples apart). r[0..4] = CbCr rows
 * y-4, y-2, y, y+2, y+4 (replicated at the plane edges by the caller); horizontal taps 4 bytes apart in the
 * interleaved row (same channel), replicated at the row ends; out = c + clamp(((f - c) * strength) >> 8, +-limit).
 */
void a6lChromaDilatedRow(const uint8_t *const r[5], uint8_t *out, unsigned int width, uint16_t *tmp, int strength256,
			 int limit)
{
	const uint8_t *__restrict r0 = r[0], *__restrict r1 = r[1], *__restrict r2 = r[2], *__restrict r3 = r[3],
		      *__restrict r4 = r[4];
	uint16_t *__restrict t = tmp;
	for (unsigned int x = 0; x < width; x++)
		t[x] = static_cast<uint16_t>(r0[x] + r4[x] + 4 * (r1[x] + r3[x]) + 6 * r2[x]);
	auto px = [&](unsigned int i) {
		const unsigned int a = i >= 8 ? i - 8 : (i & 1);
		const unsigned int b = i >= 4 ? i - 4 : (i & 1);
		const unsigned int d = i + 4 < width ? i + 4 : width - 2 + (i & 1);
		const unsigned int e = i + 8 < width ? i + 8 : width - 2 + (i & 1);
		const int f = static_cast<int>((t[a] + t[e] + 4 * (t[b] + t[d]) + 6 * t[i] + 128) >> 8);
		const int c = r2[i];
		const int dl = std::clamp(((f - c) * strength256) >> 8, -limit, limit);
		out[i] = static_cast<uint8_t>(c + dl);
	};
	const unsigned int x0 = std::min(8U, width), x1 = width > 16 ? width - 8 : x0;
	for (unsigned int i = 0; i < x0; i++)
		px(i);
	for (unsigned int x = x0; x < x1; x++) {
		const int f = (t[x - 8] + t[x + 8] + 4 * (t[x - 4] + t[x + 4]) + 6 * t[x] + 128) >> 8;
		const int c = r2[x];
		int dl = ((f - c) * strength256) >> 8;
		dl = dl < -limit ? -limit : (dl > limit ? limit : dl);
		out[x] = static_cast<uint8_t>(c + dl);
	}
	for (unsigned int i = std::max(x1, x0); i < width; i++)
		px(i);
}

/*
 * A6L 0112 detail/NR gain table (camera-iq README "Blacks and grain"): knots at analogue gain 1, 2, 4, 8, 16,
 * interpolated on log2 gain. th in codes.
 */
struct A6lDetailKnots {
	float a1[5], a2[5], th1[5], th2[5], m[5], k1[5], k2[5];
};
constexpr A6lDetailKnots kA6lDetail0112 = {
	{ 0.60f, 0.60f, 0.50f, 0.50f, 0.35f },	/* a1 */
	{ 2.00f, 2.00f, 1.70f, 1.25f, 0.80f },	/* a2 */
	{ 0.25f, 0.35f, 0.70f, 2.40f, 3.60f },	/* th1 nominal */
	{ 0.18f, 0.25f, 0.40f, 0.80f, 1.20f },	/* th2 nominal */
	{ 1.00f, 1.00f, 1.20f, 2.00f, 2.00f },	/* th1 = m x measured sigma1 (clamped 0.6..1.6 x nominal) */
	{ 0.00f, 0.00f, 0.25f, 0.80f, 0.85f },	/* k1 */
	{ 0.00f, 0.00f, 0.00f, 0.50f, 0.60f },	/* k2 */
};

inline float a6lKnot(const float (&v)[5], float g)
{
	const float t = std::clamp(std::log2(g), 0.0f, 4.0f);
	const int i = std::min(static_cast<int>(t), 3);
	const float f = t - static_cast<float>(i);
	return v[i] + (v[i + 1] - v[i]) * f;
}

/* 0112 parameters for gain g, sharp/lnr percent, fine-band noise estimate sigma1 (Q4, < 0 = none) */
A6lDetailParams a6lDetailParams0112(float g, int sharpScale, int lnrScale, int sigma1)
{
	const A6lDetailKnots &K = kA6lDetail0112;
	g = std::isfinite(g) && g > 1.0f ? g : 1.0f;
	const float s = sharpScale / 100.0f, n = lnrScale / 100.0f;
	A6lDetailParams p{};
	p.a2 = std::min(static_cast<int>(std::lround(a6lKnot(K.a2, g) * s * 16.0f)), 96);
	p.a1 = std::min(static_cast<int>(std::lround(a6lKnot(K.a1, g) * s * 16.0f)), 120 - p.a2);
	const float th1n = a6lKnot(K.th1, g) * 16.0f;
	const float th1 = sigma1 < 0 ? th1n : std::clamp(a6lKnot(K.m, g) * static_cast<float>(sigma1), 0.6f * th1n, 1.6f * th1n);
	const float th2 = a6lKnot(K.th2, g) * 16.0f * th1 / th1n;
	p.th1 = std::clamp(static_cast<int>(std::lround(th1)), 2, 64);
	p.th2 = std::clamp(static_cast<int>(std::lround(th2)), 2, 64);
	p.k1 = std::min(static_cast<int>(std::lround(a6lKnot(K.k1, g) * n * 16.0f)), 16);
	p.k2 = std::min(static_cast<int>(std::lround(a6lKnot(K.k2, g) * n * 16.0f)), 16);
	p.lim = 24 * 16;
	return p;
}

/* fine-band noise from the |d1| histogram: 15th percentile / 0.1891 (Gaussian), Q4; -1 if empty */
int a6lNoiseFromHist(const uint32_t *hist)
{
	uint64_t total = 0;
	for (unsigned int i = 0; i < 256; i++)
		total += hist[i];
	if (total < 1000)
		return -1;
	const uint64_t want = (15 * total + 99) / 100;
	uint64_t cum = 0;
	for (unsigned int i = 0; i < 256; i++) {
		cum += hist[i];
		if (cum >= want)
			return static_cast<int>(i * 1000 / 189);
	}
	return 255 * 1000 / 189;
}

/*
 * A6L 0116: the fine-band noise histogram a6lDetailBand() collects on row y (callers: y % 8 == 0), without the
 * enhancer: |16 c - B3| (Q4, clipped to 255) on columns x % 4 == 0, rows and columns replicated at the plane edges
 * as there. Same bins as the detail pass (host test cam/host-0116), so light frames keep the noise estimate current.
 */
void a6lNoiseHistRow(const uint8_t *src, size_t stride, unsigned int w, unsigned int h, unsigned int y,
		     uint32_t *hist)
{
	const uint8_t *r3 = src + static_cast<size_t>(y > 0 ? y - 1 : 0) * stride;
	const uint8_t *r4 = src + static_cast<size_t>(y) * stride;
	const uint8_t *r5 = src + static_cast<size_t>(y + 1 < h ? y + 1 : h - 1) * stride;
	const int last = static_cast<int>(w) - 1;
	auto v3 = [&](int x) {
		const int cx = std::clamp(x, 0, last);
		return r3[cx] + 2 * r4[cx] + r5[cx];
	};
	for (unsigned int x = 0; x < w; x += 4) {
		const int xi = static_cast<int>(x);
		const int b3 = v3(xi - 1) + 2 * v3(xi) + v3(xi + 1);
		const int d = 16 * r4[x] - b3;
		hist[std::min(d >= 0 ? d : -d, 255)]++;
	}
}

int openSubdevByName(const std::string &name)
{
	DIR *dir = opendir("/sys/class/video4linux");
	if (!dir)
		return -1;

	int fd = -1;
	struct dirent *ent;
	while ((ent = readdir(dir)) != nullptr) {
		if (strncmp(ent->d_name, "v4l-subdev", 10))
			continue;
		std::string path = std::string("/sys/class/video4linux/") + ent->d_name + "/name";
		int nfd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
		if (nfd < 0)
			continue;
		char buf[64] = {};
		ssize_t n = read(nfd, buf, sizeof(buf) - 1);
		close(nfd);
		if (n <= 0)
			continue;
		while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
			buf[--n] = 0;
		if (name == buf) {
			fd = open((std::string("/dev/") + ent->d_name).c_str(), O_RDWR | O_CLOEXEC);
			break;
		}
	}
	closedir(dir);
	return fd;
}

void srgbLut(std::array<float, kLutEntries> &lut)
{
	for (unsigned int i = 0; i < kLutEntries; i++) {
		double x = i / 512.0;
		lut[i] = x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - 0.055;
	}
}

} /* namespace */

A6lVfeIspControls::A6lVfeIspControls(const std::string &entityName)
{
	fd_ = openSubdevByName(entityName);
	if (fd_ < 0) {
		LOG(Debayer, Warning) << "A6L_HWISP: subdev " << entityName << " not found, ISP controls disabled";
		return;
	}
	struct v4l2_queryctrl q = {};
	q.id = kCidIspLut;
	hasLut_ = ioctl(fd_, VIDIOC_QUERYCTRL, &q) == 0;
	q = {};
	q.id = kCidIspNoise;
	hasNr_ = ioctl(fd_, VIDIOC_QUERYCTRL, &q) == 0;
	/* A6L 0120 */
	struct v4l2_control caps = {};
	caps.id = kCidIspCaps;
	caps_ = ioctl(fd_, VIDIOC_G_CTRL, &caps) == 0 ? static_cast<uint32_t>(caps.value) : 0;
	LOG(Debayer, Info) << "A6L_HWISP: controls on " << entityName
			   << (hasLut_ ? " (custom gamma LUT)" : " (sRGB LUT only, kernel without 0002)")
			   << (hasNr_ ? " (VFE noise filters)" : " (no VFE noise filters, kernel without 0004)")
			   << ", kernel capabilities 0x" << std::hex << caps_ << std::dec;
}

bool A6lVfeIspControls::applyNoise(int nr, int bpc)
{
	if (fd_ < 0 || !hasNr_)
		return false;
	if (nr == nr_ && bpc == bpc_)
		return true;

	struct v4l2_ext_control c[2] = {};
	c[0].id = kCidIspNoise;
	c[0].value = nr;
	c[1].id = kCidIspBpc;
	c[1].value = bpc;
	struct v4l2_ext_controls cs = {};
	cs.which = V4L2_CTRL_WHICH_CUR_VAL;
	cs.count = 2;
	cs.controls = c;
	if (ioctl(fd_, VIDIOC_S_EXT_CTRLS, &cs) < 0) {
		LOG(Debayer, Error) << "A6L_HWISP: noise filter controls failed: " << strerror(errno);
		return false;
	}
	nr_ = nr;
	bpc_ = bpc;
	return true;
}

/* A6L 0122 */
bool A6lVfeIspControls::hasLsc() const
{
	return fd_ >= 0 && (caps_ & kCapLsc);
}

bool A6lVfeIspControls::applyLsc(const a6l_lsc::Control &mesh)
{
	if (!hasLsc())
		return false;

	a6l_lsc::Control copy = mesh;
	struct v4l2_ext_control c = {};
	c.id = kCidIspLsc;
	c.size = sizeof(copy);
	c.p_u16 = copy.data();
	struct v4l2_ext_controls cs = {};
	cs.which = V4L2_CTRL_WHICH_CUR_VAL;
	cs.count = 1;
	cs.controls = &c;
	if (ioctl(fd_, VIDIOC_S_EXT_CTRLS, &cs) < 0) {
		LOG(Debayer, Error) << "A6L_HWISP: lens shading mesh control failed: " << strerror(errno);
		return false;
	}
	return true;
}

/* A6L 0125 */
bool A6lVfeIspControls::readIspState(uint32_t &state) const
{
	if (fd_ < 0 || !(caps_ & kCapState))
		return false;
	struct v4l2_control c = {};
	c.id = kCidIspState;
	if (ioctl(fd_, VIDIOC_G_CTRL, &c) < 0) {
		LOG(Debayer, Warning) << "A6L_HWISP: reading the ISP state control failed: " << strerror(errno);
		return false;
	}
	state = static_cast<uint32_t>(c.value);
	return true;
}

/* A6L 0123 */
bool A6lVfeIspControls::hasNoiseProfile() const
{
	return fd_ >= 0 && hasNr_ && (caps_ & kCapNoiseProfile);
}

bool A6lVfeIspControls::applyNoiseProfile(const a6l_abf::Control &profile)
{
	if (!hasNoiseProfile())
		return false;

	a6l_abf::Control copy = profile;
	struct v4l2_ext_control c = {};
	c.id = kCidIspNoiseProfile;
	c.size = sizeof(copy);
	c.p_u16 = copy.data();
	struct v4l2_ext_controls cs = {};
	cs.which = V4L2_CTRL_WHICH_CUR_VAL;
	cs.count = 1;
	cs.controls = &c;
	if (ioctl(fd_, VIDIOC_S_EXT_CTRLS, &cs) < 0) {
		LOG(Debayer, Error) << "A6L_HWISP: noise profile control failed: " << strerror(errno);
		return false;
	}
	return true;
}

bool A6lVfeIspControls::readLut(std::array<uint16_t, 512> &lut, int &mode) const
{
	if (fd_ < 0 || !hasLut_)
		return false;
	struct v4l2_ext_control c[2] = {};
	c[0].id = kCidIspGamma;
	c[1].id = kCidIspLut;
	c[1].size = sizeof(lut);
	c[1].p_u16 = lut.data();
	struct v4l2_ext_controls cs = {};
	cs.which = V4L2_CTRL_WHICH_CUR_VAL;
	cs.count = 2;
	cs.controls = c;
	if (ioctl(fd_, VIDIOC_G_EXT_CTRLS, &cs) < 0) {
		LOG(Debayer, Warning) << "A6L_HWISP: reading the kernel LUT failed: " << strerror(errno);
		return false;
	}
	mode = c[0].value;
	return true;
}

/* A6L round 2 (0126) */
bool A6lVfeIspControls::hasLutLive() const
{
	return fd_ >= 0 && hasLut_ && (caps_ & kCapLutLive);
}

bool A6lVfeIspControls::setLutLive(bool on)
{
	if (!hasLutLive())
		return false;
	struct v4l2_control c = {};
	c.id = kCidIspLutLive;
	c.value = on ? 1 : 0;
	if (ioctl(fd_, VIDIOC_S_CTRL, &c) < 0) {
		LOG(Debayer, Warning) << "A6L_TONE: the live LUT control failed: " << strerror(errno);
		return false;
	}
	return true;
}

bool A6lVfeIspControls::readLutState(std::array<uint32_t, 4> &state) const
{
	if (!hasLutLive())
		return false;
	struct v4l2_ext_control c = {};
	c.id = kCidIspLutState;
	c.size = sizeof(state);
	c.p_u32 = state.data();
	struct v4l2_ext_controls cs = {};
	cs.which = V4L2_CTRL_WHICH_CUR_VAL;
	cs.count = 1;
	cs.controls = &c;
	return ioctl(fd_, VIDIOC_G_EXT_CTRLS, &cs) == 0;
}

bool A6lVfeIspControls::readNoise(int &nr) const
{
	if (fd_ < 0 || !hasNr_)
		return false;
	struct v4l2_ext_control c = {};
	c.id = kCidIspNoise;
	struct v4l2_ext_controls cs = {};
	cs.which = V4L2_CTRL_WHICH_CUR_VAL;
	cs.count = 1;
	cs.controls = &c;
	if (ioctl(fd_, VIDIOC_G_EXT_CTRLS, &cs) < 0)
		return false;
	nr = c.value;
	return true;
}

bool A6lVfeIspControls::readState(int &black14, std::array<int, 3> &wbQ7, std::array<int, 9> &ccmQ7) const
{
	if (fd_ < 0)
		return false;
	struct v4l2_ext_control c[13] = {};
	c[0].id = kCidIspBlack;
	c[1].id = V4L2_CID_RED_BALANCE;
	c[2].id = kCidIspGreen;
	c[3].id = V4L2_CID_BLUE_BALANCE;
	for (unsigned int i = 0; i < 9; i++)
		c[4 + i].id = kCidIspCcm0 + i;
	struct v4l2_ext_controls cs = {};
	cs.which = V4L2_CTRL_WHICH_CUR_VAL;
	cs.count = 13;
	cs.controls = c;
	if (ioctl(fd_, VIDIOC_G_EXT_CTRLS, &cs) < 0) {
		LOG(Debayer, Warning) << "A6L_HWSTATE: reading the kernel WB/CCM failed: " << strerror(errno);
		return false;
	}
	black14 = c[0].value;
	for (unsigned int i = 0; i < 3; i++)
		wbQ7[i] = c[1 + i].value;
	for (unsigned int i = 0; i < 9; i++)
		ccmQ7[i] = c[4 + i].value;
	return true;
}

A6lVfeIspControls::~A6lVfeIspControls()
{
	if (fd_ >= 0)
		close(fd_);
}

bool A6lVfeIspControls::apply(int black14, const std::array<int, 3> &wbQ7, const std::array<int, 9> &ccmQ7,
			      const std::array<uint16_t, 512> *lut)
{
	if (fd_ < 0)
		return false;

	std::vector<struct v4l2_ext_control> ctrls;
	auto add = [&ctrls](uint32_t id, int32_t value) {
		struct v4l2_ext_control c = {};
		c.id = id;
		c.value = value;
		ctrls.push_back(c);
	};

	if (first_ || black14 != black_)
		add(kCidIspBlack, black14);
	if (first_ || wbQ7[0] != wb_[0])
		add(V4L2_CID_RED_BALANCE, wbQ7[0]);
	if (first_ || wbQ7[1] != wb_[1])
		add(kCidIspGreen, wbQ7[1]);
	if (first_ || wbQ7[2] != wb_[2])
		add(V4L2_CID_BLUE_BALANCE, wbQ7[2]);
	for (unsigned int i = 0; i < 9; i++)
		if (first_ || ccmQ7[i] != ccm_[i])
			add(kCidIspCcm0 + i, ccmQ7[i]);

	std::array<uint16_t, 512> lutCopy;
	bool lutChanged = false;
	if (hasLut_ && lut && (first_ || *lut != lut_)) {
		lutCopy = *lut;
		struct v4l2_ext_control c = {};
		c.id = kCidIspLut;
		c.size = sizeof(lutCopy);
		c.p_u16 = lutCopy.data();
		ctrls.push_back(c);
		lutChanged = true;
	}
	if (first_)
		add(kCidIspGamma, hasLut_ && lut ? 2 : 1);

	if (ctrls.empty())
		return true;

	struct v4l2_ext_controls cs = {};
	cs.which = V4L2_CTRL_WHICH_CUR_VAL;
	cs.count = ctrls.size();
	cs.controls = ctrls.data();
	if (ioctl(fd_, VIDIOC_S_EXT_CTRLS, &cs) < 0) {
		LOG(Debayer, Error) << "A6L_HWISP: S_EXT_CTRLS failed: " << strerror(errno)
				    << " (error_idx " << cs.error_idx << ")";
		return false;
	}

	first_ = false;
	black_ = black14;
	wb_ = wbQ7;
	ccm_ = ccmQ7;
	if (lutChanged)
		lut_ = lutCopy;
	return true;
}

DebayerHwIsp::DebayerHwIsp(std::unique_ptr<SwStatsCpu> stats, const CameraManager &cm)
	: Debayer(cm), stats_(std::move(stats))
{
	swapRedBlueGains_ = false;
}

DebayerHwIsp::~DebayerHwIsp() = default;

/*
 * A6L 0123: the "abf" section of <tuning>_stock.yaml: the six regions of the stock ABF tuning, as parallel lists
 * (noise_std is 6 x 65 values). Used only when stock itself selected the region by the sensor gain.
 */
static a6l_abf::Tables a6lReadStockAbf(const ValueNode &root, std::string &why)
{
	a6l_abf::Tables t;

	if (!root.contains("abf")) {
		why = "no abf section";
		return t;
	}
	const ValueNode &abf = root["abf"];
	if (abf["enable"].get<int>().value_or(0) == 0 || abf["control_gain"].get<int>().value_or(0) == 0) {
		why = "stock ABF off or controlled by the lux index";
		return t;
	}
	auto list = [&](const char *name, size_t n) {
		auto v = abf[name].get<std::vector<double>>();
		if (!v || v->size() != n)
			v.reset();
		return v;
	};
	const auto gs = list("gain_start", a6l_abf::kSets), ge = list("gain_end", a6l_abf::kSets);
	const auto es = list("edge_softness", a6l_abf::kSets);
	const auto lo0 = list("strength_lo_0", a6l_abf::kSets), lo1 = list("strength_lo_1", a6l_abf::kSets);
	const auto hi0 = list("strength_hi_0", a6l_abf::kSets), hi1 = list("strength_hi_1", a6l_abf::kSets);
	const auto al = list("anchor_lo", a6l_abf::kSets), ah = list("anchor_hi", a6l_abf::kSets);
	const auto ns = list("noise_std", a6l_abf::kSets * a6l_abf::kBins);
	if (!gs || !ge || !es || !lo0 || !lo1 || !hi0 || !hi1 || !al || !ah || !ns) {
		why = "abf lists missing or of the wrong length";
		return t;
	}
	for (unsigned int i = 0; i < a6l_abf::kSets; i++) {
		a6l_abf::Set &s = t.sets[i];
		s.gainStart = static_cast<float>((*gs)[i]);
		s.gainEnd = static_cast<float>((*ge)[i]);
		s.edgeSoftness = static_cast<float>((*es)[i]);
		s.strengthLo[0] = static_cast<float>((*lo0)[i]);
		s.strengthLo[1] = static_cast<float>((*lo1)[i]);
		s.strengthHi[0] = static_cast<float>((*hi0)[i]);
		s.strengthHi[1] = static_cast<float>((*hi1)[i]);
		s.anchorLo = static_cast<float>((*al)[i]);
		s.anchorHi = static_cast<float>((*ah)[i]);
		for (unsigned int k = 0; k < a6l_abf::kBins; k++)
			s.noiseStd[k] = static_cast<float>((*ns)[i * a6l_abf::kBins + k]);
	}
	if (!a6l_abf::plausible(t)) {
		why = "abf values out of range";
		return t;
	}
	t.valid = true;
	return t;
}

/*
 * A6L 0122: the stock tuning tables of this camera, <tuning>_stock.yaml beside <tuning>_hwisp.yaml (generated by
 * hwisp/tools/extract_stock_tuning.py; not part of the build). Without the file there is no lens shading correction.
 */
void DebayerHwIsp::loadA6lStockTables(const std::string &tuningFile)
{
	static const char *const channels[4] = { "r", "gr", "gb", "b" };

	lscTables_ = a6l_lsc::Tables();
	abfTables_ = a6l_abf::Tables();
	std::string path = tuningFile;
	const std::string suffix = "_hwisp.yaml";
	if (path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
		path.replace(path.size() - suffix.size(), suffix.size(), "_stock.yaml");
	else
		path.clear();
	if (const char *env = getenv("LIBCAMERA_A6L_HWISP_STOCK"); env && env[0])
		path = env;
	File file(path);
	if (path.empty() || !file.open(File::OpenModeFlag::ReadOnly)) {
		LOG(Debayer, Info) << "A6L_HWISP: 0122 no stock tuning tables ('" << path << "'): no lens shading correction";
		return;
	}
	std::unique_ptr<ValueNode> data = YamlParser::parse(file);
	if (data) {
		std::string why;
		abfTables_ = a6lReadStockAbf(*data, why);
		LOG(Debayer, Info) << "A6L_HWISP: 0123 stock ABF noise profiles "
				   << (abfTables_.valid ? "read (6 gain regions from " +
								  std::to_string(abfTables_.sets[0].gainStart) + " to " +
								  std::to_string(abfTables_.sets[a6l_abf::kSets - 2].gainEnd) + ")"
							: "not used: " + why);
	}
	if (!data || !data->contains("lsc") || !(*data)["lsc"].contains("meshes")) {
		LOG(Debayer, Warning) << "A6L_HWISP: 0122 '" << path << "' has no lsc meshes";
		return;
	}
	const ValueNode &lsc = (*data)["lsc"];
	if (lsc["width"].get<unsigned int>().value_or(0) != a6l_lsc::kWidth ||
	    lsc["height"].get<unsigned int>().value_or(0) != a6l_lsc::kHeight) {
		LOG(Debayer, Warning) << "A6L_HWISP: 0122 '" << path << "': mesh is not 17 x 13";
		return;
	}
	auto read = [&](const char *name, a6l_lsc::Mesh &mesh) {
		if (!lsc["meshes"].contains(name))
			return false;
		for (unsigned int c = 0; c < 4; c++) {
			const auto v = lsc["meshes"][name][channels[c]].get<std::vector<double>>();
			if (!v || v->size() != a6l_lsc::kPoints)
				return false;
			for (unsigned int i = 0; i < a6l_lsc::kPoints; i++) {
				if (!((*v)[i] >= 0.5 && (*v)[i] <= 16.0))
					return false;
				mesh[c * a6l_lsc::kPoints + i] = static_cast<float>((*v)[i]);
			}
		}
		return true;
	};
	lscTables_.valid = lsc["enable"].get<int>().value_or(1) != 0 && read("normal_tl84", lscTables_.normal);
	lscTables_.hasLowLight = lscTables_.valid && read("lowlight_tl84", lscTables_.lowLight);
	/* stock low-light points apply only when stock itself went by the sensor gain */
	lscStockGain_ = lsc["lowlight"]["control_enable"].get<int>().value_or(0) != 0 &&
			lsc["lowlight"]["control_gain"].get<int>().value_or(0) != 0;
	lscStockStart_ = lsc["lowlight"]["gain_start"].get<float>().value_or(0.0f);
	lscStockEnd_ = lsc["lowlight"]["gain_end"].get<float>().value_or(0.0f);
	LOG(Debayer, Info) << "A6L_HWISP: 0122 stock tables " << path << ": lens shading mesh "
			   << (lscTables_.valid ? "normal" : "missing") << (lscTables_.hasLowLight ? " + low light" : "")
			   << ", stock low-light control " << (lscStockGain_ ? "sensor gain" : "lux index (not available here)");
}

void DebayerHwIsp::setA6lTuning(const std::string &tuningFile)
{
	loadA6lStockTables(tuningFile);

	/* A6L camera-iq 0115: the Adjust tone of the tuning file, with the IPA's defaults and clamps (adjust.cpp) */
	tone_ = a6l_tone::TuningTone();
	aeQuantile_ = 0.0f;
	File file(tuningFile);
	if (tuningFile.empty() || !file.open(File::OpenModeFlag::ReadOnly)) {
		LOG(Debayer, Warning) << "A6L_HWISP: 0115 tuning '" << tuningFile
				      << "' not readable: no own LUT before the first parameters";
		return;
	}
	std::unique_ptr<ValueNode> data = YamlParser::parse(file);
	if (!data || !data->contains("algorithms")) {
		LOG(Debayer, Warning) << "A6L_HWISP: 0115 tuning '" << tuningFile
				      << "' without algorithms: no own LUT before the first parameters";
		return;
	}
	for (const ValueNode &algo : (*data)["algorithms"].asList()) {
		/* A6L 0125: the quantile of the exposure control's highlight limit (the statistics keep its samples) */
		if (algo.contains("Agc")) {
			const double q = algo["Agc"]["highlightQuantile"].get<double>().value_or(0.0);
			aeQuantile_ = q > 0.0 && q < 1.0 ? static_cast<float>(q) : 0.0f;
		}
		if (!algo.contains("Adjust"))
			continue;
		const ValueNode &adj = algo["Adjust"];
		tone_.gamma = std::clamp(adj["gamma"].get<float>().value_or(2.2f), 0.1f, 10.0f);
		tone_.contrast = std::clamp(adj["contrast"].get<float>().value_or(1.0f), 0.0f, 2.0f);
		tone_.blackPoint = std::clamp(adj["blackPoint"].get<float>().value_or(0.0f), 0.0f, 0.1f);
	}
	tone_.valid = true;
	toneYaml_ = tone_;
	LOG(Debayer, Info) << "A6L_HWISP: 0115 tuning tone gamma " << tone_.gamma << " contrast " << tone_.contrast
			   << " blackPoint " << tone_.blackPoint << " (" << tuningFile << ")";
}

Size DebayerHwIsp::patternSize([[maybe_unused]] PixelFormat inputFormat)
{
	return Size(2, 2);
}

std::vector<PixelFormat> DebayerHwIsp::formats(PixelFormat inputFormat)
{
	if (inputFormat == formats::NV12)
		return { formats::NV12 };
	return {};
}

std::tuple<unsigned int, unsigned int>
DebayerHwIsp::strideAndFrameSize(const PixelFormat &outputFormat, const Size &size)
{
	if (outputFormat != formats::NV12)
		return std::make_tuple(0, 0);

	/* Same contract as DebayerCpu (8-byte aligned lines); process() copies row by row from the VFE stride */
	const unsigned int stride = (size.width + 7) & ~7U;
	return std::make_tuple(stride, stride * size.height * 3 / 2);
}

SizeRange DebayerHwIsp::sizes(PixelFormat inputFormat, const Size &inputSize)
{
	if (inputFormat != formats::NV12)
		return {};

	/*
	 * The VFE encoder scaler downscales up to 16x. Widths are kept to multiples of 16 (the line size every
	 * phone-tested PIX stream used: 1440, 2880) and heights even; anything else is adjusted by validate().
	 */
	const Size min(std::max(64U, (inputSize.width / 16 + 15) & ~15U),
		       std::max(64U, (inputSize.height / 16 + 1) & ~1U));
	return SizeRange(min, Size(inputSize.width & ~15U, inputSize.height & ~1U), 16, 2);
}

int DebayerHwIsp::configure(const StreamConfiguration &inputCfg,
			    const std::vector<std::reference_wrapper<const StreamConfiguration>> &outputCfgs,
			    [[maybe_unused]] bool ccmEnabled)
{
	if (inputCfg.pixelFormat != formats::NV12 || outputCfgs.size() != 1) {
		LOG(Debayer, Error) << "A6L_HWISP: needs NV12 input and one output";
		return -EINVAL;
	}

	const StreamConfiguration &outputCfg = outputCfgs[0];
	if (outputCfg.pixelFormat != formats::NV12 || outputCfg.size != inputCfg.size) {
		LOG(Debayer, Error) << "A6L_HWISP: output " << outputCfg.toString()
				    << " must be NV12 at the VFE output size " << inputCfg.size;
		return -EINVAL;
	}

	size_ = inputCfg.size;
	inputStride_ = inputCfg.stride;
	inputPixelFormat_ = formats::NV12;
	outputPixelFormat_ = formats::NV12;
	outputSize_ = size_;

	inputConfig_.patternSize = Size(2, 2);
	inputConfig_.bpp = 8;
	inputConfig_.stride = inputStride_;
	inputConfig_.outputFormats = { formats::NV12 };

	const auto [stride, frameSize] = strideAndFrameSize(formats::NV12, size_);
	outputConfig_.bpp = 8;
	outputConfig_.stride = stride;
	outputConfig_.frameSize = frameSize;

	int ret = stats_->configure(inputCfg);
	if (ret)
		return ret;
	stats_->setWindow(Rectangle(size_));

	if (!controls_)
		controls_ = std::make_unique<A6lVfeIspControls>("msm_vfe0_pix");
	controls_->invalidate();	/* A6L 0105: another camera may have written the shared controls since */

	/*
	 * Hardware state at stream start: the kernel re-programs the last control values. The RGB LUT written during
	 * the previous session is only programmed at this stream start (qcom_camss.a6l_isp_live_lut=0, default).
	 */
	liveLut_ = false;
	if (FILE *f = fopen("/sys/module/qcom_camss/parameters/a6l_isp_live_lut", "re")) {
		char v[4] = {};
		liveLut_ = fgets(v, sizeof(v), f) && v[0] == '1';
		fclose(f);
	}
	active_ = HwState();
	/*
	 * A6L camera-iq 0115: the kernel programs the RGB LUT only at STREAMON, from the value written last by ANY
	 * camera (during a session a LUT write is stored for the next stream start), and process() writes only after
	 * STREAMON: a session rendered with the previous session's LUT (main -> wide: main's toe and gamma for the whole
	 * wide session). configure() runs before STREAMON: write this camera's own state now, i.e. its last LUT, black,
	 * WB and CCM, or the LUT of its tuning file before its first parameters in this process.
	 */
	toeOverride_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_TOE", "persist.vendor.a6l.hwisp.toe", -1), -1, 1000);
	softToe_ = a6lKnob("LIBCAMERA_A6L_HWISP_SOFTTOE", "persist.vendor.a6l.hwisp.softtoe", 1) != 0;
	/*
	 * A6L round 2 (0126): persist.vendor.a6l.hwisp.tone (percent, default 0 = off): the tone curve follows the
	 * exposure control while streaming. The kernel (camss 0009) loads a LUT into a running stream only when asked
	 * here; with the switch at 0 the request is withdrawn and everything is as before. A kernel with that patch
	 * is followed by its LUT generations, never by the sysfs parameter.
	 */
	toneKnob_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_TONE", "persist.vendor.a6l.hwisp.tone", 0), 0, 200);
	/*
	 * persist.vendor.a6l.hwisp.look (percent, default 0): a little more contrast and a black point on the
	 * tuning file's tone (a6l_look.h; the IPA module applies the same to its parameters and adds saturation).
	 */
	lookKnob_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_LOOK", "persist.vendor.a6l.hwisp.look", 0), 0, 200);
	if (toneYaml_.valid) {
		const a6l_look::Tone lk = a6l_look::apply({ toneYaml_.contrast, toneYaml_.blackPoint, 1.0f }, lookKnob_);
		tone_ = toneYaml_;
		tone_.contrast = lk.contrast;
		tone_.blackPoint = lk.blackPoint;
		if (lookKnob_ > 0)
			LOG(Debayer, Info) << "A6L_LOOK: switch " << lookKnob_ << ": contrast " << toneYaml_.contrast << " -> "
					   << tone_.contrast << ", blackPoint " << toneYaml_.blackPoint << " -> " << tone_.blackPoint;
	}
	const bool lutLiveCap = controls_->hasLutLive();
	bool toneAsked = false;
	if (lutLiveCap) {
		liveLut_ = false;
		toneAsked = controls_->setLutLive(toneKnob_ > 0) && toneKnob_ > 0;
	}
	/* the lift of the last session stays only for a quick restart with the switch still on */
	if (own_.lut && !own_.boot && ownGainEv_ != 0.0 && ownBaseValid_ &&
	    (!toneAsked || lastStopNs_ == 0 || a6lMonoNs() - lastStopNs_ > 5000000000LL)) {
		a6l_tone::toneLut(ownGammaExp_, ownContrastExp_, ownToe_, softToe_, own_.norm, own_.lut16);
		ownGainEv_ = 0.0;
	}
	if ((!own_.lut || own_.boot) && tone_.valid && controls_->hasLut()) {
		a6l_tone::tuningLut(tone_, toeOverride_, softToe_, own_.norm, own_.lut16);
		own_.lut = own_.boot = true;
	}
	const a6l_tone::StartWrite ownWrite = a6l_tone::programOwnState(*controls_, own_);
	/*
	 * A6L 0105: model the LUT the kernel will actually program at this stream start (after the write above, this
	 * camera's own). The read-back is never kept as this camera's LUT.
	 */
	std::array<uint16_t, kLutEntries> klut;
	int kmode = -1;
	const char *lutSource = "assumed";
	if (controls_->valid() && controls_->readLut(klut, kmode) && kmode >= 0 && kmode <= 2) {
		if (kmode == 2) {
			for (unsigned int i = 0; i < kLutEntries; i++)
				active_.lutNorm[i] = klut[i] / 16383.0f;
		} else if (kmode == 1) {
			srgbLut(active_.lutNorm);
		} else {
			for (unsigned int i = 0; i < kLutEntries; i++)
				active_.lutNorm[i] = i / 512.0f;
		}
		lutSource = kmode == 2 ? "kernel custom" : kmode == 1 ? "kernel sRGB" : "kernel bypass";
	} else if (own_.lut) {
		active_.lutNorm = own_.norm;
	} else {
		srgbLut(active_.lutNorm);
	}
	LOG(Debayer, Info) << "A6L_HWISP: stream-start LUT " << lutSource << ", 0115 own state "
			   << a6l_tone::startWriteName(ownWrite)
			   << (!own_.lut ? " (no own LUT yet)" : own_.boot ? " (tuning LUT)" : " (last session's LUT)");
	active_.valid = true;
	/*
	 * A6L camera-iq 0113: the kernel also replays the last black/WB/CCM written by any camera at stream start: the
	 * first frames are produced with those, not with gains 1 and an identity CCM.
	 */
	assoc_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_ASSOC", "persist.vendor.a6l.hwisp.assoc", 1), 0, 1);
	aeMeter_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_AEMETER", "persist.vendor.a6l.hwisp.aemeter", 0), 0, 1);
	stats_->setA6lAeMeter(aeMeter_);
	stats_->setA6lRobustAwb(a6lKnob("LIBCAMERA_A6L_HWISP_AWB", "persist.vendor.a6l.hwisp.awb", 0) != 0 ? 1 : 0);
	stats_->setA6lFlags(0);
	/* A6L round 2 (0126): whether the kernel follows is read at the first frame (it reports it while streaming) */
	ownStart_ = ownWrite == a6l_tone::StartWrite::Written;
	lutFollow_ = false;
	lutBusy_ = false;
	lutPending_ = -1;
	toneStateDue_ = lutLiveCap;
	toneStateTries_ = 0;
	toneWrites_ = 0;
	toneLogs_ = 0;
	toneUncertain_ = 0;
	follower_.reset(ownStart_ ? ownGainEv_ : 0.0);
	stats_->setA6lTone(false, 1.0f);
	/*
	 * persist.vendor.a6l.hwisp.affast (default 0): the focus measure on every frame (the IPA reads the same
	 * switch and then focuses on them); .lightsharp (percent, default 100; 0 = the plain copy of 0116): a light
	 * sharpening of preview-only frames (a6l_preview_sharp.h).
	 */
	afEvery_ = a6lKnob("LIBCAMERA_A6L_HWISP_AFFAST", "persist.vendor.a6l.hwisp.affast", 0) != 0 ? 1 : 0;
	stats_->setA6lAfEveryFrame(afEvery_ != 0);
	lightSharp_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_LIGHTSHARP", "persist.vendor.a6l.hwisp.lightsharp", 100), 0, 200);
	lastLightSharp_ = -1;
	LOG(Debayer, Info) << "A6L_HWISP: round 2 switches: tone " << toneKnob_
			   << (toneKnob_ == 0 ? " (off)" : lutLiveCap ? (toneAsked ? " (asked the kernel for live LUT loads)"
									       : " (the kernel refused the request)")
							     : " (kernel without live LUT loads: no effect)")
			   << ", focus measure " << (afEvery_ ? "on every frame" : "on statistics frames")
			   << ", preview sharpening " << lightSharp_ << "%";
	timed_.clear();
	lastTs_ = 0;
	lastSeq_ = 0;
	intervalNs_ = 0;
	writes_ = 0;
	statsFrames_ = 0;
	uncertainFrames_ = 0;
	modelDiffFrames_ = 0;
	hwLogs_ = 0;
	lagMaxNs_ = 0;
	lagSumNs_ = 0;
	if (assoc_) {
		int b14 = 0;
		std::array<int, 3> wbK{};
		std::array<int, 9> ccmK{};
		const bool rb = controls_->valid() && controls_->readState(b14, wbK, ccmK);
		if (rb) {
			active_.black8 = b14 / 64.0f;
			for (unsigned int i = 0; i < 3; i++)
				active_.gains[i] = wbK[i] / 128.0f;
			for (unsigned int r = 0; r < 3; r++)
				for (unsigned int c = 0; c < 3; c++)
					active_.ccm[r][c] = ccmK[r * 3 + c] / 128.0f;
		}
		TimedState first;
		first.t0 = first.t1 = INT64_MIN;
		first.s = active_;
		timed_.reserve(16);
		timed_.push_back(first);
		LOG(Debayer, Info) << "A6L_HWSTATE: timestamp association on, stream-start state "
				   << (rb ? "read from the kernel" : "assumed (read-back failed)") << ": black "
				   << b14 << " wb " << wbK[0] << "/" << wbK[1] << "/" << wbK[2] << ", AE metering "
				   << (aeMeter_ ? "centre-weighted" : "flat");
	} else {
		LOG(Debayer, Info) << "A6L_HWSTATE: r11 frame model (assoc 0), AE metering "
				   << (aeMeter_ ? "centre-weighted" : "flat");
	}
	pending_ = active_;
	lastParams_.reset();
	frames_ = 0;
	ctrlFailures_ = 0;
	nrFailures_ = 0;
	lastChroma_ = -1;
	controlsNr_ = -1;
	controlsBpc_ = -1;
	nrScale_ = 100;
	if (const char *env = getenv("LIBCAMERA_A6L_HWISP_NR"); env && env[0]) {
		nrScale_ = atoi(env);
	} else {
#if defined(__ANDROID__)
		char prop[PROP_VALUE_MAX] = {};
		if (__system_property_get("persist.vendor.a6l.hwisp.nr", prop) > 0 && prop[0])
			nrScale_ = atoi(prop);
#endif
	}
	nrScale_ = std::clamp(nrScale_, 0, 400);
	sharpScale_ = 100;
	if (const char *env = getenv("LIBCAMERA_A6L_HWISP_SHARP"); env && env[0]) {
		sharpScale_ = atoi(env);
	} else {
#if defined(__ANDROID__)
		char sprop[PROP_VALUE_MAX] = {};
		if (__system_property_get("persist.vendor.a6l.hwisp.sharp", sprop) > 0 && sprop[0])
			sharpScale_ = atoi(sprop);
#endif
	}
	sharpScale_ = std::clamp(sharpScale_, 0, 300);
	lastSharp_ = -1;
	detailMode_ = 2;
	if (const char *env = getenv("LIBCAMERA_A6L_HWISP_DETAIL"); env && env[0]) {
		detailMode_ = atoi(env);
	} else {
#if defined(__ANDROID__)
		char dprop[PROP_VALUE_MAX] = {};
		if (__system_property_get("persist.vendor.a6l.hwisp.detail", dprop) > 0 && dprop[0])
			detailMode_ = atoi(dprop);
#endif
	}
	detailMode_ = std::clamp(detailMode_, 0, 3);
	/* A6L 0112 */
	lnrScale_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_LNR", "persist.vendor.a6l.hwisp.lnr", 100), 0, 200);
	cnrScale_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_CNR", "persist.vendor.a6l.hwisp.cnr", 100), 0, 200);
	/* A6L 0116 */
	lightMode_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_LIGHT", "persist.vendor.a6l.hwisp.light", 1), 0, 2);
	frameQuality_ = 2;
	lightFrames_ = 0;
	fullFrames_ = 0;
	qualityLogs_ = 0;
	lastLight_ = -1;
	LOG(Debayer, Info) << "A6L_HWISP: 0116 light frames ("
			   << (lightMode_ == 0 ? "off" : lightMode_ == 1 ? "preview" : "preview + video")
			   << "): no luma detail pass, no second chroma pass";
	abfFix_ = a6lKnob("LIBCAMERA_A6L_HWISP_ABFFIX", "persist.vendor.a6l.hwisp.abffix", 1) != 0;
	/* A6L 0117: vb2 (MMAP queue) already invalidates the capture buffer at buffer done and cleans it at QBUF */
	inSync_ = a6lKnob("LIBCAMERA_A6L_HWISP_INSYNC", "persist.vendor.a6l.hwisp.insync", 0) != 0;
	LOG(Debayer, Info) << "A6L_HWISP: 0117 input dma-buf sync " << (inSync_ ? "on" : "off (vb2 MMAP finish/prepare)");
	noiseQ4_ = -1;
	lastNoiseLog_ = -1;
	nrTarget_ = -1;
	/*
	 * A6L 0120 (11 Dec review K1/L1). Kernel with camss 0005: the noise control is the wanted strength, nothing is
	 * latched, so no workaround; this camera's last strength is written now so that the first frames do not use
	 * another camera's. Older kernel: the table is latched at STREAMON from the control, so write a fixed session
	 * strength before it (configure() runs before STREAMON) instead of reading what the last session left.
	 */
	abfTrue_ = controls_->valid() && (controls_->caps() & kCapAbfStrength);
	/*
	 * A6L 0125: persist.vendor.a6l.hwisp.abf.live=0 (first runs, no root needed): the kernel's noise table is never
	 * changed while streaming. One strength for the whole stream (the fixed session strength, written before
	 * STREAMON), no stock profile; the bad pixel correction still follows the gain (it has no table).
	 */
	abfLive_ = a6lKnob("LIBCAMERA_A6L_HWISP_ABF_LIVE", "persist.vendor.a6l.hwisp.abf.live", 1) != 0;
	if (controls_->valid() && controls_->hasNoiseFilters()) {
		if (abfTrue_) {
			if (!abfLive_)
				controls_->applyNoise(nrScale_ > 0 ? kAbfSessionStrength : 0, nrScale_ > 0 ? 64 : 0);
			else if (ownNr_ >= 0)
				controls_->applyNoise(ownNr_, nrScale_ > 0 ? std::max(ownNr_, 64) : 0);
		} else if (abfFix_) {
			controls_->applyNoise(kAbfSessionStrength, nrScale_ > 0 ? 64 : 0);
		}
	}
	beginNoiseSession();
	configureAbfProfile();
	configureLsc();
	LOG(Debayer, Info) << "A6L_HWISP: 0112 toe " << (softToe_ ? "soft" : "hard")
			   << (toeOverride_ >= 0 ? " override " + std::to_string(toeOverride_) + "e-4" : std::string())
			   << ", luma NR " << lnrScale_ << "%, chroma pass 2 " << cnrScale_ << "%, ABF "
			   << (abfTrue_ && !abfLive_ ? "fixed strength per stream (abf.live 0)"
			       : abfTrue_ ? "follows the control (kernel 0005)"
					: "session " + std::to_string(nrSession_) +
						  (abfFix_ ? " (0120 fixed start, 0112 strength fix)" : " (strength fix off)"));
	threads_ = 4;
	if (const char *env = getenv("LIBCAMERA_A6L_HWISP_THREADS"); env && env[0])
		threads_ = std::clamp(atoi(env), 1, 8);

	LOG(Debayer, Info) << "A6L_HWISP: " << size_ << " NV12, input stride " << inputStride_
			   << ", output stride " << stride << ", LUT " << (own_.lut ? "custom" : "sRGB")
			   << (liveLut_ ? " (live LUT updates)" : " (LUT updates at stream start)");
	return 0;
}

void DebayerHwIsp::applyParams(const DebayerParams &params)
{
	auto sameMatrix = [](const Matrix<float, 3, 3> &a, const Matrix<float, 3, 3> &b) {
		for (unsigned int r = 0; r < 3; r++)
			for (unsigned int c = 0; c < 3; c++)
				if (a[r][c] != b[r][c])
					return false;
		return true;
	};
	/* A6L round 2 (0126): with a LUT that follows, every frame may bring a step of the tone curve */
	if (!lutFollow_ && lastParams_ &&
	    lastParams_->blackLevel == params.blackLevel && lastParams_->gains == params.gains &&
	    lastParams_->gamma == params.gamma && lastParams_->contrastExp == params.contrastExp &&
	    sameMatrix(lastParams_->combinedMatrix, params.combinedMatrix))
		return;
	lastParams_ = params;

	HwState s;
	/*
	 * A6L 0105: the IPA gives per-channel black levels bl_i = b + k / g_i (sensor black b, Adjust blackPoint
	 * k = bp (1 - b), AWB gain g_i). The BLS has one offset for all channels, so programming bl_r there (as before)
	 * made the black point a common pre-WB offset: post-WB losses bp, bp/g_r and bp g_b/g_r for R, G, B, i.e. blue
	 * crushed under warm light. Solve for b and k, program b, and apply bp as an equal post-WB toe in the LUT
	 * (the CCM rows sum to 1, so an equal offset before the CCM equals the same offset after it).
	 */
	{
		const float blg = params.blackLevel.g(), gg = std::max(params.gains.g(), 0.25f);
		const float dr = 1.0f / gg - 1.0f / std::max(params.gains.r(), 0.25f);
		const float db = 1.0f / gg - 1.0f / std::max(params.gains.b(), 0.25f);
		const bool useR = std::abs(dr) >= std::abs(db);
		const float d = useR ? dr : db;
		const float blx = useR ? params.blackLevel.r() : params.blackLevel.b();
		float k = std::abs(d) > 1e-3f ? (blg - blx) / d : 0.0f;
		k = std::clamp(k, 0.0f, 0.25f);
		const float blMin = std::min({ params.blackLevel.r(), blg, params.blackLevel.b() });
		const float b = std::clamp(blg - k / gg, 0.0f, blMin);
		s.black8 = b * 255.0f;
		s.toe = b < 0.99f ? std::clamp(k / (1.0f - b), 0.0f, 0.2f) : 0.0f;
		if (toeOverride_ >= 0)
			s.toe = toeOverride_ / 10000.0f;	/* A6L 0112 */
		/* round 2: rounding noise of the solve above must not make a new LUT (each one is loaded now) */
		if (lutFollow_)
			s.toe = std::round(s.toe * 10000.0f) / 10000.0f;
	}
	s.gains = params.gains;
	s.ccm = params.combinedMatrix;
	s.valid = true;

	const int black14 = std::clamp<int>(std::lround(s.black8 * 64.0f), 0, 4095);
	std::array<int, 3> wb;
	for (unsigned int i = 0; i < 3; i++)
		wb[i] = std::clamp<int>(std::lround(s.gains[i] * 128.0f), 0, 4095);
	std::array<int, 9> ccm;
	for (unsigned int r = 0; r < 3; r++)
		for (unsigned int c = 0; c < 3; c++)
			ccm[r * 3 + c] = std::clamp<int>(std::lround(s.ccm[r][c] * 128.0f), -2048, 2047);

	/*
	 * debayer_cpu.cpp updateGammaTable(): S-curve tan(contrast*pi/4) exponent, then ^gamma.
	 * A6L 0112 (toe > 0 and softtoe): quadratic toe (x^2 / 4t below 2t, x - t above) instead of 0105's hard
	 * max(0, x - t), and a soft slope limit near black, v = (C^-4 + (kToeSlope u)^-4)^(-1/4): the power curve alone
	 * has an infinite slope at 0 and turned the dark floor (veil, black plastic) into 25-35 codes.
	 */
	std::array<uint16_t, 512> lut;
	/*
	 * A6L round 2 (0126): the tone gain. One step of the follower towards the exposure control's wish (towards
	 * no lift when the switch is off), at most one LUT per kToneFollow.minInterval frames and none while the
	 * last one is not certainly in use; a change of the base curve waits for the same conditions.
	 */
	const a6l_tone::Follower followerBefore = follower_;
	double gainEv = 0.0;
	bool lutLoad = false;
	if (lutFollow_ && controls_ && controls_->valid() && controls_->hasLut()) {
		follower_.step(toneKnob_ > 0 ? static_cast<double>(params.a6lToneGain) : 1.0, frames_, lutBusy_, kToneFollow);
		gainEv = follower_.appliedEv;
	}
	a6l_tone::toneLut(static_cast<double>(params.gamma), params.contrastExp, s.toe, softToe_, s.lutNorm, lut,
			  std::exp2(gainEv));	/* A6L 0115 */
	if (lutFollow_ && controls_ && controls_->valid() && controls_->hasLut()) {
		if (!own_.lut || lut != own_.lut16) {
			if (!own_.lut || follower_.mayWrite(frames_, lutBusy_, kToneFollow)) {
				lutLoad = true;
			} else {
				/* not now: keep the LUT that is loaded */
				lut = own_.lut16;
				s.lutNorm = own_.norm;
				gainEv = ownGainEv_;
			}
		}
	}

	if (!controls_ || !controls_->valid() || ctrlFailures_ >= 3) {
		follower_ = followerBefore;
		return;
	}
	if (!controls_->hasLut())
		srgbLut(s.lutNorm);	/* the kernel keeps its sRGB table */
	const int64_t t0 = a6lMonoNs();
	if (controls_->apply(black14, wb, ccm, &lut)) {
		const int64_t t1 = a6lMonoNs();
		ctrlFailures_ = 0;
		if (controls_->hasLut()) {
			/* A6L 0115: this camera's own LUT, written again before its next STREAMON */
			own_.norm = s.lutNorm;
			own_.lut16 = lut;
			own_.lut = true;
			own_.boot = false;
			/* round 2: its tone gain, and what rebuilds it without the gain */
			ownGainEv_ = gainEv;
			ownGammaExp_ = static_cast<double>(params.gamma);
			ownContrastExp_ = params.contrastExp;
			ownToe_ = s.toe;
			ownBaseValid_ = true;
		}
		if (lutLoad) {
			/* the kernel loads it when its bank guard allows; remember its generation */
			std::array<uint32_t, 4> ls{};
			if (!controls_->readLutState(ls)) {
				lutBusy_ = true;	/* unknown: no further LUT before the state can be read again */
			} else if (ls[0] == lutTrack_.hwGen) {
				/* the kernel saw no change: the table equals the one it holds and the hardware uses */
				lutSlots_[lutTrack_.now].gainEv = gainEv;
				lutSlots_[lutTrack_.now].norm = s.lutNorm;
			} else {
				int slot = 0;
				while (slot < 2 && (slot == lutTrack_.now || slot == lutTrack_.before))
					slot++;
				lutSlots_[slot].gen = ls[0];
				lutSlots_[slot].gainEv = gainEv;
				lutSlots_[slot].norm = s.lutNorm;
				lutPending_ = slot;
				lutPendingFrame_ = frames_;
				lutBusy_ = true;
			}
			follower_.wrote(frames_);
			toneWrites_++;
			if (toneLogs_ < 30 || toneWrites_ % 40 == 0) {
				toneLogs_++;
				LOG(Debayer, Info) << "A6L_TONE frame " << frames_ << ": LUT " << toneWrites_ << " with tone gain "
						   << gainEv << " EV (wish "
						   << (params.a6lToneGain >= 1.0f ? std::log2(params.a6lToneGain) : -1.0f)
						   << " EV), generation " << ls[0];
			}
		}
		own_.black14 = black14;
		own_.wb = wb;
		own_.ccm = ccm;
		own_.hw = true;
		if (!liveLut_)
			s.lutNorm = active_.lutNorm;	/* this session keeps the LUT it started with */
		pending_ = s;
		/* A6L camera-iq 0113: remember when the hardware state changed (only real changes) */
		if (assoc_ && !timed_.empty()) {
			const HwState &b = timed_.back().s;
			bool same = b.black8 == s.black8 && b.gains == s.gains && (!liveLut_ || b.lutNorm == s.lutNorm);
			for (unsigned int r = 0; r < 3 && same; r++)
				for (unsigned int c = 0; c < 3 && same; c++)
					same = b.ccm[r][c] == s.ccm[r][c];
			if (!same) {
				if (timed_.size() >= 16)
					timed_.erase(timed_.begin() + 1);	/* never in practice: pruned per frame */
				TimedState e;
				e.t0 = t0;
				e.t1 = t1;
				e.s = s;
				timed_.push_back(e);
				writes_++;
			}
		}
		if (frames_ <= 8)
			LOG(Debayer, Info) << "A6L_HWISP: params applied at frame " << frames_ << ": black " << black14
					   << " toe " << s.toe << " wb " << wb[0] << "/" << wb[1] << "/" << wb[2];
	} else {
		follower_ = followerBefore;	/* round 2: the step was not written */
		if (++ctrlFailures_ >= 3)
			LOG(Debayer, Error) << "A6L_HWISP: ISP controls failed 3 times, stopped writing them";
	}
}

/*
 * A6L round 2 (0126): first frame of a stream: does the kernel load LUT changes into it? Its "ISP State" says so
 * only while streaming. If it does, the stream's LUT (generation and gain) is the start of the track.
 */
void DebayerHwIsp::confirmTone()
{
	uint32_t state = 0;
	std::array<uint32_t, 4> ls{};
	const bool known = controls_ && controls_->readIspState(state) && controls_->readLutState(ls);
	if (known && !(state & a6l_lsc::kStateStreaming) && ++toneStateTries_ < 3)
		return;	/* not streaming yet in the kernel's eyes: look again at the next frame */
	toneStateDue_ = false;
	lutFollow_ = known && (state & a6l_lsc::kStateStreaming) && (state & kStateLutLive);
	if (lutFollow_) {
		lutSlots_[0].gen = ls[1];
		lutSlots_[0].gainEv = ownStart_ ? ownGainEv_ : 0.0;
		lutSlots_[0].norm = active_.lutNorm;
		lutTrack_.start(ls[1], 0);
		lutPending_ = -1;
		follower_.reset(lutSlots_[0].gainEv);
	}
	LOG(Debayer, Info) << "A6L_TONE: " << (lutFollow_ ? "the kernel loads LUT changes into this stream" :
					       known ? "no live LUT loads in this stream" : "kernel LUT state not readable")
			   << (lutFollow_ && toneKnob_ > 0 ? ", tone curve follows the exposure control" : "")
			   << " (switch " << toneKnob_ << ", start gain " << follower_.appliedEv << " EV, generation " << ls[1]
			   << ")";
}

void DebayerHwIsp::process(uint32_t frame, FrameBuffer *input, FrameBuffer *output, const DebayerParams &params)
{
	bench_.startFrame();

	FrameMetadata &metadata = output->_d()->metadata();
	metadata.status = input->metadata().status;
	metadata.sequence = input->metadata().sequence;
	metadata.timestamp = input->metadata().timestamp;

	std::vector<DmaSyncer> dmaSyncers;
	/*
	 * A6L 0117: the input is a V4L2 MMAP capture buffer (simple pipeline allocateBuffers()), mapped read only:
	 * vb2 invalidated it at buffer done (vb2_buffer_done -> finish) and cleans it at QBUF (prepare), on the same
	 * device and sg table as the dma-buf sync. Sync only the output (CPU writes), unless the knob asks for the r13
	 * behaviour or the buffers alias. A DMABUF-imported capture queue would need the input sync again.
	 */
	bool outputOnly = !inSync_;
	std::vector<SharedFD> outFds;
	for (const FrameBuffer::Plane &plane : output->planes()) {
		for (const FrameBuffer::Plane &in : input->planes())
			outputOnly &= plane.fd != in.fd;
		if (std::find(outFds.begin(), outFds.end(), plane.fd) == outFds.end())
			outFds.push_back(plane.fd);
	}
	if (outputOnly) {
		dmaSyncers.reserve(outFds.size());
		for (const SharedFD &fd : outFds)
			dmaSyncers.emplace_back(fd, DmaSyncer::SyncType::Write);
	} else {
		dmaSyncBegin(dmaSyncers, input, output);
	}

	const auto inputMapping = inputMappings_.get(*input);
	const auto outputMapping = outputMappings_.get(*output);
	const size_t inLuma = static_cast<size_t>(inputStride_) * size_.height;
	const size_t outLuma = static_cast<size_t>(outputConfig_.stride) * size_.height;

	auto fail = [&]() {
		metadata.status = FrameMetadata::FrameError;
		dmaSyncers.clear();
		outputBufferReady.emit(output);
		inputBufferReady.emit(input);
	};

	if (!inputMapping || !outputMapping) {
		LOG(Debayer, Error) << "A6L_HWISP: mmap-ing buffer(s) failed";
		fail();
		return;
	}

	const MappedFrameBuffer &in = inputMapping->mapping();
	const MappedFrameBuffer &out = outputMapping->mapping();
	const uint8_t *srcY = in.planes()[0].data();
	const uint8_t *srcUV = in.planes().size() >= 2 ? in.planes()[1].data() : srcY + inLuma;
	uint8_t *dstY = out.planes()[0].data();
	uint8_t *dstUV = out.planes().size() >= 2 ? out.planes()[1].data() : dstY + outLuma;

	if ((in.planes().size() < 2 && in.planes()[0].size() < inLuma * 3 / 2) ||
	    (out.planes().size() < 2 && out.planes()[0].size() < outLuma * 3 / 2)) {
		LOG(Debayer, Error) << "A6L_HWISP: NV12 buffer too small";
		fail();
		return;
	}

	/*
	 * Statistics with the hardware state this frame was produced with. A6L camera-iq 0113: from the frame's
	 * buffer-done timestamp and the times of the control writes (a6l_hwstate_timing.h); the r11 model
	 * (active_ = state written at the process() before the previous one) only holds while the CPU keeps up.
	 */
	const HwState *st = &active_;
	const int64_t ts = static_cast<int64_t>(input->metadata().timestamp);
	const uint32_t seq = input->metadata().sequence;
	const bool statsFrame = frame % SwStatsCpu::kStatPerNumFrames == 0;
	bool timedUsed = false, uncertain = false;
	/*
	 * A6L round 2 (0126): the LUT of this frame, from the kernel's LUT state (which generation the hardware uses
	 * since which frame) and the frame's sequence number.
	 */
	const a6l_tone::ToneLutNorm *frameLut = nullptr;
	bool lutEither = false;
	float frameToneGain = 1.0f;
	if (toneStateDue_)
		confirmTone();
	if (lutFollow_) {
		std::array<uint32_t, 4> ls{};
		if (controls_->readLutState(ls) && ls[1] != lutTrack_.hwGen) {
			int slot = lutPending_ >= 0 ? lutPending_ : lutTrack_.now;
			for (int i = 0; i < 3; i++)
				if (lutSlots_[i].gen == ls[1] && (i == lutPending_ || i == lutTrack_.now))
					slot = i;
			lutTrack_.observe(ls[1], ls[2], slot);
			if (lutPending_ >= 0 && lutSlots_[lutPending_].gen == ls[1])
				lutPending_ = -1;
		}
		const a6l_tone::LutTrack::Which which = lutTrack_.which(seq);
		const LutSlot &slot = lutSlots_[which == a6l_tone::LutTrack::Which::Before ? lutTrack_.before : lutTrack_.now];
		lutEither = which == a6l_tone::LutTrack::Which::Either;
		toneUncertain_ += lutEither && statsFrame;
		frameLut = &slot.norm;
		frameToneGain = static_cast<float>(std::exp2(slot.gainEv));
		lutBusy_ = lutPending_ >= 0 || !lutTrack_.settled(lutTrack_.hwGen, seq);
		/* a LUT the kernel never loads: nothing more is written, the statistics keep the LUT in use */
		if (lutPending_ >= 0 && frames_ - lutPendingFrame_ == 90)
			LOG(Debayer, Warning) << "A6L_TONE: LUT generation " << lutSlots_[lutPending_].gen
					      << " not loaded after 90 frames (hardware at " << lutTrack_.hwGen
					      << "): the tone curve stays as it is";
	}
	int64_t interval = 33333333;
	if (assoc_ && !timed_.empty() && ts > 0) {
		if (lastTs_ > 0 && ts > lastTs_ && seq > lastSeq_) {
			const int64_t d = (ts - lastTs_) / static_cast<int64_t>(seq - lastSeq_);
			if (d >= 4000000 && d <= 500000000)
				intervalNs_ = d;
		}
		if (intervalNs_ > 0)
			interval = intervalNs_;
		size_t certain = 0;
		const size_t sel = a6l::selectState(timed_, ts, interval, kA6lStateMarginNs, certain, uncertain);
		st = &timed_[sel].s;
		timedUsed = true;
		if (statsFrame) {
			const int64_t lag = a6lMonoNs() - ts;
			bool diff = active_.gains != st->gains;
			for (unsigned int r = 0; r < 3 && !diff; r++)
				for (unsigned int c = 0; c < 3 && !diff; c++)
					diff = active_.ccm[r][c] != st->ccm[r][c];
			statsFrames_++;
			uncertainFrames_ += uncertain;
			modelDiffFrames_ += diff;
			lagMaxNs_ = std::max(lagMaxNs_, lag);
			lagSumNs_ += lag;
			if (hwLogs_ < 40 || statsFrames_ % 75 == 0) {
				hwLogs_++;
				LOG(Debayer, Info) << "A6L_HWSTATE frame " << frame << " seq " << seq << " lag "
						   << lag / 100000 / 10.0 << " ms interval " << interval / 100000 / 10.0
						   << " ms state " << sel << "/" << timed_.size() - 1
						   << (uncertain ? " UNCERTAIN" : " certain") << " wb "
						   << st->gains.r() << "/" << st->gains.b()
						   << (diff ? " (r11 model DIFFERENT: wb " : " (r11 model same")
						   << (diff ? std::to_string(active_.gains.r()) + "/" +
								      std::to_string(active_.gains.b()) + ")"
							    : std::string(")"));
			}
		}
		/* entries before the newest certainly latched one can never be selected again */
		if (certain > 0) {	/* sel >= certain always */
			timed_.erase(timed_.begin(), timed_.begin() + certain);
			st = &timed_[sel - certain].s;
		}
	}
	if (ts > 0) {
		lastTs_ = ts;
		lastSeq_ = seq;
	}
	stats_->setA6lFlags(static_cast<uint8_t>((timedUsed ? SwIspStats::kA6lStateTimed : 0) |
						 ((timedUsed && uncertain) || lutEither ? SwIspStats::kA6lStateUncertain : 0)));
	stats_->setA6lTone(lutFollow_ && toneKnob_ > 0, frameToneGain);
	/* A6L 0125: first frame of a stream: is the lens shading correction really applied? */
	if (lscStateDue_)
		confirmLsc();
	if (st->valid) {
		const a6l_tone::ToneLutNorm &lutNorm = frameLut ? *frameLut : st->lutNorm;
		std::array<float, 256> lin;
		unsigned int j = 0;
		for (unsigned int v = 0; v < 256; v++) {
			const float t = v / 255.0f;
			while (j < kLutEntries - 1 && lutNorm[j + 1] < t)
				j++;
			const float a = lutNorm[j];
			const float b = j < kLutEntries - 1 ? lutNorm[j + 1] : 1.0f;
			const float f = b > a ? std::clamp((t - a) / (b - a), 0.0f, 1.0f) : 0.0f;
			lin[v] = (j + f) / 512.0f;
		}
		bool ok = false;
		Matrix<float, 3, 3> inv = st->ccm.inverse(&ok);
		if (!ok)
			inv = Matrix<float, 3, 3>::identity();
		RGB<float> invGains({ 1.0f / std::max(st->gains.r(), 1e-3f),
				      1.0f / std::max(st->gains.g(), 1e-3f),
				      1.0f / std::max(st->gains.b(), 1e-3f) });
		stats_->setYuvInverse(lin, inv, invGains, st->black8);
	}
	/*
	 * A6L 0122: the lens shading correction brightens the frame mean; the exposure targets of the tuning files
	 * were set without it (their "missing-LSC" factor), so the mean brightness is reported divided by that mean
	 * gain. A6L 0125: by the statistics themselves, which leave the top of the luminance histogram where it is
	 * (0122 divided every sample through the inverse gains: a clipped pixel read 1 / gain of white and the
	 * exposure control's highlight limit and clip detection could not trigger). 1 when the kernel does not
	 * report the correction on.
	 */
	stats_->setA6lLscGain(lscStatsGain_, aeQuantile_);
	stats_->processFrame(frame, 0, const_cast<MappedFrameBuffer &>(in));

	/*
	 * NV12 copy (row by row: input and output strides may differ). A6L round 6: the CbCr plane goes through the
	 * camera round 3 chroma low-pass (5x5 binomial on the half-resolution plane, edge-limited; NEON) while it is
	 * copied, strength from the IPA (Adjust chromaDenoise* keys, gain dependent). Copy and filter run in row bands
	 * on threads_ threads (the capture memory is slow to read and the CPU runs without cpufreq scaling).
	 */
	const unsigned int uvRows = size_.height / 2;
	const int chromaStrength = std::clamp<int>(std::lround(params.chromaDenoise * 256.0f), 0, 256);
	const int chromaLimit = std::clamp<int>(std::lround(params.chromaDenoiseLimit), 0, 255);
	const bool chroma = chromaStrength > 0 && chromaLimit > 0 && uvRows >= 4 && size_.width >= 32;
	const size_t w = size_.width;
	const size_t outStride = outputConfig_.stride;
	/*
	 * A6L 0116: preview-only frames (HAL hint, controls::Sharpness -> SoftwareIsp -> setA6lFrameQuality()) are only
	 * shown downscaled: copy the luma plane and skip the second chroma pass. Stills (JPEG requests) stay full.
	 */
	const bool light = (lightMode_ >= 1 && frameQuality_ == 0) || (lightMode_ >= 2 && frameQuality_ == 1);
	if (light)
		lightFrames_++;
	else
		fullFrames_++;
	if (static_cast<int>(light) != lastLight_) {
		if (qualityLogs_ < 24) {
			qualityLogs_++;
			LOG(Debayer, Info) << "A6L_HWISP: 0116 frame " << frame << " seq " << seq
					   << (light ? " light (preview)" : " full") << " (hint " << frameQuality_ << ")";
		}
		lastLight_ = light;
	}
	/* A6L 0107: luma sharpening strength from the analogue gain */
	int sharpQ8 = 0, sharpTh = 2;
	if (sharpScale_ > 0) {
		const float g = std::isfinite(params.analogueGain) && params.analogueGain > 1.0f ? params.analogueGain : 1.0f;
		const float t = std::clamp(std::log2(g / 2.0f) / 3.0f, 0.0f, 1.0f);	/* 0 at <= 2x, 1 at >= 16x */
		sharpQ8 = std::lround((0.9f - 0.55f * t) * 256.0f * sharpScale_ / 100.0f);
		sharpTh = std::max(2, static_cast<int>(std::lround(2.0f + 1.5f * std::log2(g))));
	}
	/* A6L 0111: two-scale detail enhancer parameters (detailMode_ 0 keeps the 0107 sharpener above) */
	A6lDetailParams detail{};
	const bool useDetail = detailMode_ > 0 && sharpScale_ > 0 && w >= 9 && size_.height >= 9;
	if (useDetail && detailMode_ == 2) {
		/* A6L 0112: revised table, band shrink, coring from the measured noise */
		detail = a6lDetailParams0112(params.analogueGain, sharpScale_, lnrScale_, noiseQ4_);
		sharpQ8 = detail.a1 + detail.a2 + 8 * detail.k1 + 256 * detail.th1;	/* change detector for the log */
		sharpTh = detail.th1;
	} else if (useDetail) {
		const float g = std::isfinite(params.analogueGain) && params.analogueGain > 1.0f ? params.analogueGain : 1.0f;
		const float t = std::clamp(std::log2(g / 2.0f) / 3.0f, 0.0f, 1.0f);	/* 0 at <= 2x, 1 at >= 16x */
		const float s = sharpScale_ / 100.0f;
		const float a1 = detailMode_ == 1 ? 0.9f * (1.0f - 0.6f * t) * s : 0.6f * (1.0f - 0.65f * t) * s;	/* 3 = 0111 */
		const float a2 = detailMode_ == 1 ? 0.0f : 2.0f * (1.0f - 0.4f * t) * s;
		/* Q4 amounts; a1 + a2 <= 128 keeps the kernel's int16 accumulator in range (300 % uses at most 125) */
		detail.a2 = std::min(static_cast<int>(std::lround(a2 * 16.0f)), 96);
		detail.a1 = std::min(static_cast<int>(std::lround(a1 * 16.0f)), 128 - detail.a2);
		detail.th1 = static_cast<int>(std::lround(0.25f * std::sqrt(g) * 16.0f));
		detail.th2 = static_cast<int>(std::lround(0.18f * std::sqrt(g) * 16.0f));
		detail.lim = 24 * 16;
		sharpQ8 = detail.a1 + detail.a2;	/* for the change-detecting log below */
		sharpTh = detail.th1;
	}
	if (sharpQ8 != lastSharp_ && (lastSharp_ < 0 || frames_ % 150 == 0)) {
		if (useDetail)
			LOG(Debayer, Info) << "A6L_HWISP: detail mode " << detailMode_ << " fine " << detail.a1 << "/16 mid "
					   << detail.a2 << "/16 coring " << detail.th1 << "/" << detail.th2
					   << " shrink " << detail.k1 << "/" << detail.k2 << " noise " << noiseQ4_
					   << " (1/16 code) (gain " << params.analogueGain << ", scale " << sharpScale_ << "%)";
		else
			LOG(Debayer, Info) << "A6L_HWISP: luma sharpen " << sharpQ8 << "/256 threshold " << sharpTh
					   << " (gain " << params.analogueGain << ", scale " << sharpScale_ << "%)";
		lastSharp_ = sharpQ8;
	}
	/* A6L 0112: second (a trous) chroma pass from 4x gain, full at 8x */
	int chroma2 = 0;
	if (chroma && cnrScale_ > 0 && uvRows >= 16 && w >= 32 && !light) {	/* A6L 0116: not on light frames */
		const float g = std::isfinite(params.analogueGain) && params.analogueGain > 1.0f ? params.analogueGain : 1.0f;
		const float t2 = std::clamp(std::log2(g / 4.0f), 0.0f, 1.0f);
		chroma2 = std::clamp<int>(std::lround(chromaStrength * t2 * cnrScale_ / 100.0f), 0, 256);
	}
	const int chromaLimit2 = std::max(1, chromaLimit * 2 / 3);
	if (chroma2 > 0)
		chromaPass_.resize(static_cast<size_t>(uvRows) * w);
	uint8_t *const uvOut = chroma2 > 0 ? chromaPass_.data() : dstUV;
	const size_t uvOutStride = chroma2 > 0 ? w : outStride;
	/* A6L round 2 (0126): light sharpening of preview-only frames instead of the plain copy */
	const a6l_preview::Params lightSharp =
		light && sharpScale_ > 0 ? a6l_preview::params(params.analogueGain, lightSharp_ * sharpScale_ / 100)
					 : a6l_preview::Params{};
	if (light && lightSharp.amountQ6 != lastLightSharp_) {
		if (lastLightSharp_ < 0 || frames_ % 150 == 0) {
			LOG(Debayer, Info) << "A6L_HWISP: preview sharpening " << lightSharp.amountQ6 << "/64 coring "
					   << lightSharp.th16 << "/16 (gain " << params.analogueGain << ", switch " << lightSharp_
					   << "%)";
			lastLightSharp_ = lightSharp.amountQ6;
		}
	}
	const unsigned int nParts = std::clamp(threads_, 1U, 8U);
	std::vector<std::array<uint32_t, 256>> hists(useDetail && detailMode_ == 2 ? nParts : 0);
	for (auto &hh : hists)
		hh.fill(0);
	auto band = [&, srcY, srcUV, dstY, dstUV](unsigned int part, unsigned int parts) {
		const unsigned int y0 = size_.height * part / parts, y1 = size_.height * (part + 1) / parts;
		const unsigned int h = size_.height;
		uint32_t *hist = hists.empty() ? nullptr : hists[part].data();
		if (useDetail && !light) {
			if (detail.a2 > 0 || detail.k2 > 0)
				a6lDetailBand<true>(srcY, inputStride_, dstY, outStride, w, h, y0, y1, detail, hist);
			else
				a6lDetailBand<false>(srcY, inputStride_, dstY, outStride, w, h, y0, y1, detail, hist);
		}
		for (unsigned int y = y0; y < y1 && (!useDetail || light); y++) {
			const uint8_t *c = srcY + static_cast<size_t>(y) * inputStride_;
			if (light && lightSharp.amountQ6 > 0 && y >= 2 && y + 2 < h) {
				a6l_preview::sharpenRow(c - 2 * inputStride_, c, c + 2 * inputStride_, dstY + y * outStride, w,
							lightSharp);
				if (hist && (y & 7) == 0)
					a6lNoiseHistRow(srcY, inputStride_, w, h, y, hist);
				continue;
			}
			if (light || sharpQ8 <= 0 || y == 0 || y + 1 >= h || w < 3) {
				memcpy(dstY + y * outStride, c, w);
				if (hist && (y & 7) == 0)
					a6lNoiseHistRow(srcY, inputStride_, w, h, y, hist);	/* A6L 0116: light frame */
				continue;
			}
			a6lSharpenRow(c - inputStride_, c, c + inputStride_, dstY + y * outStride, w, sharpQ8, sharpTh);
		}
		const unsigned int u0 = uvRows * part / parts, u1 = uvRows * (part + 1) / parts;
		if (!chroma) {
			for (unsigned int y = u0; y < u1; y++)
				memcpy(dstUV + y * outStride, srcUV + static_cast<size_t>(y) * inputStride_, w);
			return;
		}
		std::vector<uint8_t> ring(5 * w);
		std::vector<uint16_t> tmp(w);
		auto slot = [&](int row) { return ring.data() + static_cast<size_t>(row % 5) * w; };
		int loaded = std::max(static_cast<int>(u0) - 3, -1);
		for (unsigned int y = u0; y < u1; y++) {
			const int need = std::min(static_cast<int>(y) + 2, static_cast<int>(uvRows) - 1);
			while (loaded < need) {
				loaded++;
				memcpy(slot(loaded), srcUV + static_cast<size_t>(loaded) * inputStride_, w);
			}
			const uint8_t *r[5];
			for (int k = -2; k <= 2; k++) {
				const int yy = std::clamp(static_cast<int>(y) + k, 0, static_cast<int>(uvRows) - 1);
				r[k + 2] = slot(yy);
			}
			a6l_chroma_denoise_row_fast(r, uvOut + y * uvOutStride, size_.width, tmp.data(), chromaStrength,
						    chromaLimit);
		}
	};
	{
		std::vector<std::thread> workers;
		for (unsigned int i = 1; i < nParts; i++)
			workers.emplace_back(band, i, nParts);
		band(0, nParts);
		for (auto &t : workers)
			t.join();
	}
	if (chroma2 > 0) {
		/* A6L 0112: second pass, first-pass plane (chromaPass_) -> output buffer */
		auto band2 = [&, dstUV](unsigned int part, unsigned int parts2) {
			const unsigned int u0 = uvRows * part / parts2, u1 = uvRows * (part + 1) / parts2;
			std::vector<uint16_t> tmp(w);
			const int last = static_cast<int>(uvRows) - 1;
			for (unsigned int y = u0; y < u1; y++) {
				const uint8_t *r[5];
				for (int k = -2; k <= 2; k++)
					r[k + 2] = chromaPass_.data() +
						   static_cast<size_t>(std::clamp(static_cast<int>(y) + 2 * k, 0, last)) * w;
				a6lChromaDilatedRow(r, dstUV + y * outStride, w, tmp.data(), chroma2, chromaLimit2);
			}
		};
		std::vector<std::thread> workers;
		for (unsigned int i = 1; i < nParts; i++)
			workers.emplace_back(band2, i, nParts);
		band2(0, nParts);
		for (auto &t : workers)
			t.join();
	}
	if (!hists.empty()) {
		/* A6L 0112: fine-band noise of this frame, used for the next frames' coring/shrink thresholds */
		std::array<uint32_t, 256> all{};
		for (const auto &hh : hists)
			for (unsigned int i = 0; i < 256; i++)
				all[i] += hh[i];
		const int n = a6lNoiseFromHist(all.data());
		if (n >= 0)
			noiseQ4_ = noiseQ4_ < 0 ? n : (3 * noiseQ4_ + n + 2) / 4;
		if (noiseQ4_ >= 0 && (lastNoiseLog_ < 0 || (frames_ % 150 == 0 && std::abs(noiseQ4_ - lastNoiseLog_) >= 2))) {
			LOG(Debayer, Info) << "A6L_HWISP: luma noise " << noiseQ4_ << "/16 code, chroma pass 2 " << chroma2
					   << "/256 limit " << chromaLimit2 << " (gain " << params.analogueGain << ")";
			lastNoiseLog_ = noiseQ4_;
		}
	}
	if ((chromaStrength > 0) != (lastChroma_ > 0) || (frames_ % 150 == 0 && chromaStrength != lastChroma_)) {
		LOG(Debayer, Info) << "A6L_HWISP: chroma denoise " << chromaStrength << "/256 limit " << chromaLimit
				   << " (gain " << params.analogueGain << ")";
		lastChroma_ = chromaStrength;
	}

	for (unsigned int i = 0; i < metadata.planes().size() && i < out.planes().size(); i++)
		metadata.planes()[i].bytesused = out.planes()[i].size();
	dmaSyncers.clear();

	if (++frames_ == 1)
		LOG(Debayer, Info) << "A6L_HWISP: first frame (sequence " << input->metadata().sequence << ")";

	/* New parameters reach the hardware at the next REG_UPDATE */
	active_ = pending_;
	applyParams(params);

	/* A6L round 6: VFE noise filters (ABF + BPC, kernel 0004) from the AE gain, written only when they change */
	if (controls_ && controls_->hasNoiseFilters() && nrFailures_ < 3) {
		int nr = a6lNoiseStrength(params.analogueGain, nrScale_);
		nr = (nr + 8) & ~15;	/* 16-step quantisation: no register traffic for small gain changes */
		/*
		 * A6L 0123: with a stock profile in the kernel the strength control only says "on": the amount comes
		 * from the profile of the gain, at every gain (stock's main camera filters from gain 1.0 on).
		 */
		if (abfProfileOn_ && nrScale_ > 0)
			nr = std::max(nr, 16);
		const int bpc = nrScale_ > 0 ? std::max(nr, 64) : 0;
		/* A6L 0125: abf.live 0: the strength of the stream start, so the kernel never loads another table */
		if (abfTrue_ && !abfLive_)
			nr = nrScale_ > 0 ? kAbfSessionStrength : 0;
		nrTarget_ = nr;
		/*
		 * A6L 0112: kernel 0004 latches the ABF noise LUT at stream start (nrSession_) and then only sets the blend
		 * register to 80 nr / nrSession_, which is abf48's noise-PRESERVE weight: a higher control value weakened
		 * the filter, 0 made it maximal. Write nrSession_^2 / target instead (blend 80 nrSession_ / target);
		 * stop() restores the true target for the next stream start.
		 */
		if (!abfTrue_ && abfFix_ && nrSession_ > 0)
			nr = std::clamp<int>(std::lround(static_cast<double>(nrSession_) * nrSession_ / std::max(nr, 16)), 1, 255);
		if (abfTrue_)
			ownNr_ = nr;	/* A6L 0120 */
		const bool changed = nr != controlsNr_ || bpc != controlsBpc_;
		if (!changed) {
		} else if (controls_->applyNoise(std::min(nr, 255), std::min(bpc, 255))) {
			if (frames_ <= 8 || frames_ % 30 == 0)
				LOG(Debayer, Info) << "A6L_HWISP: VFE noise filter " << nr << " bpc " << bpc << " (gain "
						   << params.analogueGain << ", scale " << nrScale_ << "%, target " << nrTarget_
						   << ", session " << nrSession_ << ")";
			controlsNr_ = nr;
			controlsBpc_ = bpc;
			nrFailures_ = 0;
		} else if (++nrFailures_ >= 3) {
			LOG(Debayer, Error) << "A6L_HWISP: noise filter controls failed 3 times, stopped writing them";
		}
	}

	updateAbfProfile(params.analogueGain);
	updateLsc(params.analogueGain);

	bench_.finishFrame();
	outputBufferReady.emit(output);
	inputBufferReady.emit(input);
}

/*
 * A6L 0122: lens shading. Switches: persist.vendor.a6l.hwisp.lsc (percent of the correction, 0 = off, default 100),
 * .lsc.llstart / .lsc.llend (sensor gain x 100 between which the low-light mesh takes over; start 0 = never;
 * defaults 800 / 1200, or stock's own points where stock went by gain), .lsc.ae (1 = keep the exposure of the
 * centre as it was without the correction), .lsc.live (1 = follow the gain with the low-light mesh while streaming;
 * 0 = the mesh of the stream start only). Called from configure(): the mesh must be in the control before STREAMON.
 * A6L 0125: whether the kernel applies it is read from its state control (camss 0008), before the stream (is the
 * kernel switch on?) and at the first frame (confirmLsc(): is the block on in this stream?). A kernel without that
 * control gets the all-1.0 mesh: its switch cannot be known, and statistics are never divided for a correction
 * that may not be there.
 */
/*
 * A6L 0123: the stock tuning's ABF noise profile for the sensor gain, in place of the reference profile scaled by
 * the strength. Needs camss 0007 (capability bit), the stock tables and persist.vendor.a6l.hwisp.abf.stock != 0
 * (default 1). The kernel keeps the control between sessions and cameras, so it is written at every configure():
 * the profile of this camera's last gain (2.8 before the first frame ever), or all 0 to withdraw another
 * camera's when this one has none.
 */
void DebayerHwIsp::configureAbfProfile()
{
	abfStock_ = a6lKnob("LIBCAMERA_A6L_HWISP_ABF_STOCK", "persist.vendor.a6l.hwisp.abf.stock", 1) != 0;
	abfProfileOn_ = false;
	abfProfileFailures_ = 0;
	if (!controls_ || !controls_->valid() || !controls_->hasNoiseProfile()) {
		LOG(Debayer, Info) << "A6L_HWISP: 0123 stock ABF profiles off (kernel without the noise profile control)";
		return;
	}
	const bool want = abfStock_ && abfLive_ && abfTables_.valid && nrScale_ > 0;
	if (!abfStepValid_)
		abfStep_ = a6l_abf::gainStep(kAbfSessionGain);
	const a6l_abf::Control profile =
		a6l_abf::control(want ? abfTables_ : a6l_abf::Tables(), a6l_abf::stepGain(abfStep_), nrScale_);
	if (!controls_->applyNoiseProfile(profile)) {
		abfProfileFailures_ = 3;
		return;
	}
	abfProfileOn_ = want;
	abfStepValid_ = want;
	LOG(Debayer, Info) << "A6L_HWISP: 0123 stock ABF profiles " << (want ? "on" : "off") << " (switch " << abfStock_
			   << ", live " << abfLive_
			   << ", tables " << (abfTables_.valid ? "read" : "none") << ", scale " << nrScale_ << "%"
			   << (want ? ", session start gain " + std::to_string(a6l_abf::stepGain(abfStep_)) : std::string())
			   << ")";
}

void DebayerHwIsp::updateAbfProfile(float gain)
{
	if (!abfProfileOn_ || abfProfileFailures_ >= 3)
		return;
	const int step = a6l_abf::gainStep(std::isfinite(gain) ? gain : 1.0f);
	if (step == abfStep_)
		return;
	const a6l_abf::Control profile = a6l_abf::control(abfTables_, a6l_abf::stepGain(step), nrScale_);
	if (!controls_->applyNoiseProfile(profile)) {
		if (++abfProfileFailures_ >= 3)
			LOG(Debayer, Error) << "A6L_HWISP: noise profile control failed 3 times, stopped writing it";
		return;
	}
	abfProfileFailures_ = 0;
	abfStep_ = step;
	const a6l_abf::Region r = a6l_abf::region(abfTables_, a6l_abf::stepGain(step));
	if (frames_ <= 8 || frames_ % 30 == 0)
		LOG(Debayer, Info) << "A6L_HWISP: 0123 ABF profile for gain " << a6l_abf::stepGain(step) << " (stock region "
				   << r.index + 1 << " + " << r.ratio << " of the next, keep-noise weight "
				   << profile[a6l_abf::kNpLoGrGb] << "/256)";
}

void DebayerHwIsp::configureLsc()
{
	lscStrength_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_LSC", "persist.vendor.a6l.hwisp.lsc", 100), 0, 100);
	int start = a6lKnob("LIBCAMERA_A6L_HWISP_LSC_LLSTART", "persist.vendor.a6l.hwisp.lsc.llstart", -1);
	int end = a6lKnob("LIBCAMERA_A6L_HWISP_LSC_LLEND", "persist.vendor.a6l.hwisp.lsc.llend", -1);
	if (start < 0)
		start = lscStockGain_ ? static_cast<int>(std::lround(lscStockStart_ * 100.0f)) : 800;
	if (end < 0)
		end = lscStockGain_ ? static_cast<int>(std::lround(lscStockEnd_ * 100.0f)) : std::max(1200, start * 3 / 2);
	lscLlStart_ = start / 100.0f;
	lscLlEnd_ = std::max(end, start + 1) / 100.0f;
	lscAe_ = a6lKnob("LIBCAMERA_A6L_HWISP_LSC_AE", "persist.vendor.a6l.hwisp.lsc.ae", 1) != 0;
	lscLiveKnob_ = a6lKnob("LIBCAMERA_A6L_HWISP_LSC_LIVE", "persist.vendor.a6l.hwisp.lsc.live", 1) != 0;

	/* nothing is taken as applied before the kernel says so (confirmLsc()) */
	lscWanted_ = false;
	lscStateDue_ = false;
	lscStateTries_ = 0;
	lscMeshGain_ = 1.0f;
	lscLive_ = false;
	lscOn_ = false;
	lscStatsGain_ = 1.0f;
	lscFailures_ = 0;
	if (!controls_ || !controls_->hasLsc()) {
		LOG(Debayer, Info) << "A6L_HWISP: 0122 lens shading: kernel without camss 0006, off";
		return;
	}
	uint32_t state = 0;
	const bool known = controls_->readIspState(state);
	/* always written: the controls are shared, the last camera's mesh must not stay */
	const bool want = a6l_lsc::sendMesh(lscTables_.valid, lscStrength_, known, state);
	a6l_lsc::Control mesh;
	a6l_lsc::controlMesh(want ? lscTables_ : a6l_lsc::Tables(), lscLevel_, lscStrength_, mesh);
	if (!controls_->applyLsc(mesh)) {
		lscFailures_ = 3;
		return;
	}
	lscSent_ = lscLevel_;
	lscWanted_ = want && !a6l_lsc::isUnity(mesh);
	if (lscWanted_) {
		lscMeshGain_ = a6l_lsc::frameGain(lscTables_, mesh);
		lscStateDue_ = true;
	}
	LOG(Debayer, Info) << "A6L_HWISP: 0122 lens shading "
			   << (lscWanted_ ? "mesh sent (applied or not: see the first frame)"
			       : !lscTables_.valid ? "off (no stock tables)"
			       : lscStrength_ <= 0 ? "off (switch persist.vendor.a6l.hwisp.lsc 0)"
			       : !known ? "off (kernel without the state control of camss 0008: cannot know what it applies)"
			       : !(state & a6l_lsc::kStateLscAllowed) ? "off (kernel switch a6l_isp_lsc 0)"
			       : "off (the mesh is all 1.0)")
			   << ", strength " << lscStrength_ << "%, normal-mesh weight " << lscLevel_ << "/" << a6l_lsc::kLevels
			   << ", low light from gain " << lscLlStart_ << " to " << lscLlEnd_
			   << (lscTables_.hasLowLight ? "" : " (no low-light mesh)")
			   << ", frame-mean gain " << lscMeshGain_;
}

/*
 * A6L 0125: at the first frame of a stream (the stream runs, so the kernel has decided): the exposure statistics
 * are divided by the mesh's frame-mean gain only when the kernel reports the block on in this stream. A read that
 * fails, or a state that does not show the stream yet, is tried again on the next two frames; until then, and after
 * that, the correction counts as not applied.
 */
void DebayerHwIsp::confirmLsc()
{
	lscStateDue_ = false;
	uint32_t state = 0;
	const bool known = lscWanted_ && controls_ && controls_->readIspState(state);
	const a6l_lsc::Applied a = a6l_lsc::applied(lscWanted_, known, state, lscAe_, lscLiveKnob_, lscMeshGain_);
	lscOn_ = a.on;
	lscLive_ = a.live;
	lscStatsGain_ = a.statsGain;
	if (lscWanted_ && !(known && (state & a6l_lsc::kStateStreaming)) && ++lscStateTries_ < 3) {
		lscStateDue_ = true;
		return;
	}
	LOG(Debayer, Info) << "A6L_HWISP: 0125 lens shading in this stream: "
			   << (lscOn_ ? "on" : lscWanted_ ? "NOT applied by the kernel" : "off") << " (kernel state "
			   << (known ? "0x" : "unknown, read as 0x") << std::hex << state << std::dec << ")"
			   << (lscOn_ ? (lscLive_ ? ", follows the gain" : ", the mesh of the stream start") : "")
			   << ", exposure statistics / " << lscStatsGain_;
}

/* A6L 0122: per frame, after the noise filters: follow the gain with the normal / low-light weight */
void DebayerHwIsp::updateLsc(float gain)
{
	if (!lscTables_.hasLowLight)
		return;
	/* A6L 0125: a gain that is not a number is treated as updateAbfProfile() treats it */
	if (!std::isfinite(gain))
		gain = 1.0f;
	const int level = lscLlStart_ > 0.0f ? a6l_lsc::normalLevel(gain, lscLlStart_, lscLlEnd_) : a6l_lsc::kLevels;
	/* the next configure() starts from it (A6L 0125: also while this stream runs without the correction) */
	lscLevel_ = level;
	if (!lscOn_ || !lscLive_ || lscFailures_ >= 3 || level == lscSent_)
		return;
	a6l_lsc::Control mesh;
	a6l_lsc::controlMesh(lscTables_, level, lscStrength_, mesh);
	if (!controls_->applyLsc(mesh)) {
		if (++lscFailures_ >= 3)
			LOG(Debayer, Error) << "A6L_HWISP: lens shading control failed 3 times, stopped writing it";
		return;
	}
	lscFailures_ = 0;
	lscSent_ = level;
	lscMeshGain_ = a6l_lsc::frameGain(lscTables_, mesh);
	if (lscAe_)
		lscStatsGain_ = std::max(lscMeshGain_, 1.0f);
	LOG(Debayer, Info) << "A6L_HWISP: 0122 lens shading normal-mesh weight " << level << "/" << a6l_lsc::kLevels
			   << " (gain " << gain << "), exposure statistics / " << lscStatsGain_;
}

/*
 * A6L 0120: the per-session noise filter state, from configure() and again from start(): a restart without
 * configure() (HAL flush) used to leave nrSession_ at -1, which switched the 0112 fix off for that session (L1).
 */
void DebayerHwIsp::beginNoiseSession()
{
	nrSession_ = -1;
	controlsNr_ = -1;
	controlsBpc_ = -1;
	nrFailures_ = 0;
	if (!controls_ || !controls_->valid() || !controls_->hasNoiseFilters() || abfTrue_)
		return;
	if (!controls_->readNoise(nrSession_))
		nrSession_ = -1;
}

int DebayerHwIsp::start()
{
	if (controls_)
		controls_->invalidateNoise();
	beginNoiseSession();
	/* A6L 0125: a new stream: what the kernel applies is read again at its first frame */
	lscOn_ = false;
	lscLive_ = false;
	lscStatsGain_ = 1.0f;
	lscStateTries_ = 0;
	lscStateDue_ = lscWanted_;
	return 0;
}

void DebayerHwIsp::stop()
{
	LOG(Debayer, Info) << "A6L_HWISP: stop after " << frames_ << " frames";
	LOG(Debayer, Info) << "A6L_HWISP: 0116 frames full " << fullFrames_ << " light " << lightFrames_;
	/* A6L round 2 (0126) */
	lastStopNs_ = a6lMonoNs();
	if (lutFollow_)
		LOG(Debayer, Info) << "A6L_TONE: " << toneWrites_ << " LUTs loaded in this stream, last tone gain "
				   << follower_.appliedEv << " EV, " << toneUncertain_
				   << " statistics frames left out around a LUT switch";
	lutFollow_ = false;
	if (assoc_ && statsFrames_)
		LOG(Debayer, Info) << "A6L_HWSTATE summary: " << statsFrames_ << " stats frames, " << writes_
				   << " state writes, " << uncertainFrames_ << " uncertain, " << modelDiffFrames_
				   << " where the r11 model used another state; lag mean "
				   << lagSumNs_ / statsFrames_ / 100000 / 10.0 << " ms, max "
				   << lagMaxNs_ / 100000 / 10.0 << " ms";
	/*
	 * A6L 0120: older kernels latch the ABF table at the next stream start, which may come without a configure()
	 * (the HAL restarts after a flush): leave the fixed session strength, not this session's last target (0112 left
	 * the target: 0 after bright light meant no ABF at all in the next session).
	 */
	if (!abfTrue_ && abfFix_ && controls_ && controls_->hasNoiseFilters() && nrFailures_ < 3) {
		const int bpc = controlsBpc_ >= 0 ? controlsBpc_ : (nrScale_ > 0 ? 64 : 0);
		if (controls_->applyNoise(kAbfSessionStrength, std::min(bpc, 255))) {
			controlsNr_ = kAbfSessionStrength;
			LOG(Debayer, Info) << "A6L_HWISP: VFE noise filter " << kAbfSessionStrength
					   << " for the next stream start";
		}
	}
	nrSession_ = -1;
	inputMappings_.clear();
	outputMappings_.clear();
}

} /* namespace libcamera */
