/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L round 2 (0126): a light sharpening for preview-only frames.
 *
 * Since 0116 a frame that is only shown in the live view gets no luma detail pass at all (a plain copy), so the
 * live view is softer than the saved picture. The live view is the 2880 x 2156 frame scaled down about 1.8 times by
 * the HAL, so the finest detail of the full frame does not reach the screen anyway: this pass lifts the band one
 * octave below it. out = c + amount x core(c - blur), blur = 3 x 3 binomial on rows and columns two pixels apart.
 * That kernel passes the pixel-to-pixel alternation unchanged (no boost of the finest noise) and has its largest
 * effect at a period of four pixels, about two pixels on the screen. core() takes "th" off the difference (small
 * differences, i.e. noise, are left alone) and the correction is limited to "lim" (no bright or dark fringes).
 * One loop on 16-bit values so that the compiler vectorises it. Header only: the host test compiles it.
 */

#pragma once

#include <algorithm>
#include <stdint.h>
#include <string.h>

namespace libcamera {

namespace a6l_preview {

struct Params {
	int amountQ6 = 0;	/* 1/64; 0 = off; at most 128 */
	int th16 = 24;		/* coring threshold in 1/16 code */
	int lim16 = 160;	/* largest |c - blur| used after coring, 1/16 code; at most 255 */
};

/*
 * The amount for an analogue gain and the switch value in percent (100 = the default strength). Less at high gain,
 * like the 0107 sharpener: 0.55 up to gain 2, falling to 0.2 at gain 16; the threshold grows with the gain.
 */
inline Params params(float gain, int percent)
{
	Params p;
	if (percent <= 0)
		return p;
	const float g = gain > 1.0f && gain < 1024.0f ? gain : 1.0f;
	float l2 = 0.0f;
	for (float v = g; v >= 2.0f; v *= 0.5f)
		l2 += 1.0f;	/* whole stops are enough here */
	const float t = std::clamp((l2 - 1.0f) / 3.0f, 0.0f, 1.0f);
	p.amountQ6 = std::clamp(static_cast<int>((0.55f - 0.35f * t) * 64.0f * percent / 100.0f + 0.5f), 0, 128);
	p.th16 = std::clamp(static_cast<int>(24.0f + 12.0f * l2), 16, 96);
	p.lim16 = 160;
	return p;
}

/* u2, d2: the rows two above and two below c. The two edge columns on each side are copied. */
inline void sharpenRow(const uint8_t *u2, const uint8_t *c, const uint8_t *d2, uint8_t *out, unsigned int w,
		       const Params &p)
{
	if (w < 5 || p.amountQ6 <= 0) {
		memcpy(out, c, w);
		return;
	}
	out[0] = c[0];
	out[1] = c[1];
	const int16_t th = static_cast<int16_t>(p.th16), lim = static_cast<int16_t>(std::min(p.lim16, 255));
	const int16_t amount = static_cast<int16_t>(std::min(p.amountQ6, 128));
	for (unsigned int x = 2; x + 2 < w; x++) {
		const int16_t blur16 = static_cast<int16_t>(4 * c[x] + 2 * (c[x - 2] + c[x + 2] + u2[x] + d2[x]) +
							    u2[x - 2] + u2[x + 2] + d2[x - 2] + d2[x + 2]);
		const int16_t diff = static_cast<int16_t>(16 * c[x] - blur16);	/* (c - blur) x 16, |diff| <= 4080 */
		const int16_t a = static_cast<int16_t>(diff >= 0 ? diff : -diff);
		int16_t r = static_cast<int16_t>(a - th);
		r = r < 0 ? 0 : r;
		r = r > lim ? lim : r;
		/* r <= 255, amount <= 128: the product fits 16 bits; 1/16 code x 1/64 -> codes */
		const int16_t delta = static_cast<int16_t>((r * amount + 512) >> 10);
		const int16_t v = static_cast<int16_t>(c[x] + (diff >= 0 ? delta : -delta));
		out[x] = static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
	}
	out[w - 2] = c[w - 2];
	out[w - 1] = c[w - 1];
}

} /* namespace a6l_preview */

} /* namespace libcamera */
