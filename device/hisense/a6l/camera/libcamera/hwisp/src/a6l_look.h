/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L round 2: the "look" switch (persist.vendor.a6l.hwisp.look, percent, default 0 = the tuning file as it is).
 *
 * The owner found the colours a little washed out against the real scene and does not want the stock phone's
 * look, which is more vivid than the scene. Which of contrast, saturation or a veil in the blacks it is was not
 * measured (no picture pairs), so this is a proposal to look at, not a tuning: at 100 the contrast of the tuning
 * file goes up by 0.03, the saturation by 5 %, and the black point is at least 0.003 (front and wide have none; with their
 * gamma of 3.2 any black point brings in the soft toe of the LUT, whose slope limit takes a level of 2 % of the
 * range from code 39 to about 17: on those two cameras the switch is mostly this, at any value above 0).
 * The core (the tone LUT of the session) and the IPA module (the per-frame parameters and the colour matrix) both
 * apply it to the values of the tuning file; the same file is in both trees.
 */

#pragma once

#include <algorithm>

namespace a6l_look {

struct Tone {
	float contrast;
	float blackPoint;
	float saturation;
};

inline Tone apply(Tone t, int percent)
{
	if (percent <= 0)
		return t;
	const float k = std::min(percent, 200) / 100.0f;
	t.contrast = std::min(t.contrast + 0.03f * k, 2.0f);
	t.saturation = std::min(t.saturation * (1.0f + 0.05f * k), 2.0f);
	t.blackPoint = std::max(t.blackPoint, std::min(0.003f * k, 0.1f));
	return t;
}

} /* namespace a6l_look */
