// SPDX-License-Identifier: LGPL-2.1-or-later
// A6L round 2: host test and timing of the preview sharpening (hwisp/src/a6l_preview_sharp.h, patch 0126).
// Checks what the pass must not do (touch flat areas or noise under the threshold, boost the pixel-to-pixel
// pattern, leave the 8-bit range, make fringes larger than its limit) and what it must do (lift a period of four
// pixels, steepen an edge, less at high gain, nothing at switch 0). Then times a 2880 x 2156 frame against the
// plain copy of patch 0116 on this machine, one thread (printed; the phone's figure is an estimate, see README).
// run-tests.sh also builds it against a copy of the header without the coring: the noise check must then fail.
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <random>
#include <vector>

#include "a6l_preview_sharp.h"

using namespace libcamera;

static int fails = 0, checks = 0;
static void check(bool ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(bool ok, const char *fmt, ...)
{
	checks++;
	if (ok)
		return;
	fails++;
	char buf[300];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	printf("FAIL %s\n", buf);
}

static constexpr unsigned int kW = 64, kH = 32;
using Img = std::vector<uint8_t>;

static Img run(const Img &in, const a6l_preview::Params &p)
{
	Img out(in);
	for (unsigned int y = 2; y + 2 < kH; y++)
		a6l_preview::sharpenRow(&in[(y - 2) * kW], &in[y * kW], &in[(y + 2) * kW], &out[y * kW], kW, p);
	return out;
}

template<typename F>
static Img make(F f)
{
	Img im(kW * kH);
	for (unsigned int y = 0; y < kH; y++)
		for (unsigned int x = 0; x < kW; x++)
			im[y * kW + x] = static_cast<uint8_t>(std::clamp(f(x, y), 0, 255));
	return im;
}

static int maxDiff(const Img &a, const Img &b)
{
	int m = 0;
	for (size_t i = 0; i < a.size(); i++)
		m = std::max(m, std::abs(a[i] - b[i]));
	return m;
}

int main()
{
	const a6l_preview::Params p1 = a6l_preview::params(1.0f, 100), p16 = a6l_preview::params(16.0f, 100);
	check(p1.amountQ6 == 35 && p1.th16 == 24, "gain 1: amount %d/64, threshold %d/16", p1.amountQ6, p1.th16);
	check(p16.amountQ6 < p1.amountQ6 && p16.amountQ6 >= 12 && p16.th16 > p1.th16, "gain 16: less (%d/64) and a higher threshold (%d/16)",
	      p16.amountQ6, p16.th16);
	check(a6l_preview::params(1.0f, 0).amountQ6 == 0 && a6l_preview::params(4.0f, -5).amountQ6 == 0, "switch 0: off");
	check(a6l_preview::params(1.0f, 50).amountQ6 == 18 && a6l_preview::params(1.0f, 200).amountQ6 == 70, "the switch scales the amount");
	check(a6l_preview::params(1.0f, 1000).amountQ6 <= 128, "the amount is bounded");

	std::mt19937 rng(4);
	const Img flat = make([](int, int) { return 97; });
	check(run(flat, p1) == flat, "a flat area is unchanged");
	const Img ramp = make([](int x, int y) { return 20 + 2 * x + y; });
	check(maxDiff(run(ramp, p1), ramp) == 0, "a ramp is unchanged");
	/* noise of +-1 code: |c - blur| stays under the threshold of 1.5 codes */
	std::uniform_int_distribution<int> pm(-1, 1);
	const Img noise = make([&](int, int) { return 120 + pm(rng); });
	check(run(noise, p1) == noise, "noise of one code is left alone (coring)");
	/* the finest pattern, columns alternating: the kernel does not see it */
	const Img alt = make([](int x, int) { return x & 1 ? 140 : 100; });
	check(run(alt, p1) == alt, "the pixel-to-pixel alternation is not boosted");
	/* period four: lifted */
	const Img p4 = make([](int x, int) { return (x & 3) < 2 ? 110 : 130; });
	const Img p4s = run(p4, p1);
	const int a0 = 130 - 110, a1 = p4s[10 * kW + 14] - p4s[10 * kW + 12];
	check(a1 > a0 && a1 <= a0 + 12, "a period of four pixels is lifted (amplitude %d -> %d)", a0, a1);
	check(run(p4, a6l_preview::Params{}) == p4, "amount 0 is a copy");
	/* an edge: steeper, and the fringe is bounded by lim x amount */
	const Img edge = make([](int x, int) { return x < 32 ? 60 : 200; });
	const Img es = run(edge, p1);
	const int over = es[10 * kW + 32] - 200, under = 60 - es[10 * kW + 31];
	const int bound = (std::min(p1.lim16, 255) * p1.amountQ6 + 512) >> 10;
	check(over > 0 && under > 0 && over <= bound && under <= bound, "an edge gets a fringe of %d / %d codes, at most %d", over, under, bound);
	check(es[10 * kW + 20] == 60 && es[10 * kW + 44] == 200, "away from the edge nothing changes");
	/* range */
	std::uniform_int_distribution<int> any(0, 255);
	const Img wild = make([&](int, int) { return any(rng) < 128 ? 0 : 255; });
	const Img ws = run(wild, a6l_preview::params(1.0f, 200));
	bool edges = true;
	for (unsigned int y = 2; y + 2 < kH; y++)
		edges = edges && ws[y * kW] == wild[y * kW] && ws[y * kW + 1] == wild[y * kW + 1] && ws[y * kW + kW - 1] == wild[y * kW + kW - 1];
	check(edges, "the two edge columns are copied");
	check(maxDiff(ws, wild) <= ((255 * 70 + 512) >> 10), "black and white noise: no change larger than the bound, no wrap-round (%d)", maxDiff(ws, wild));

	/* timing: one 2880 x 2156 luma plane, one thread */
	constexpr unsigned int W = 2880, H = 2156;
	std::vector<uint8_t> src(W * H), dst(W * H);
	for (auto &v : src)
		v = static_cast<uint8_t>(any(rng));
	volatile unsigned int sink = 0;	/* the frame written is read: the copy cannot be dropped */
	const auto timeIt = [&](bool sharpen) {
		double best = 1e9;
		for (int rep = 0; rep < 7; rep++) {
			const auto t0 = std::chrono::steady_clock::now();
			for (unsigned int y = 0; y < H; y++) {
				if (sharpen && y >= 2 && y + 2 < H)
					a6l_preview::sharpenRow(&src[(y - 2) * W], &src[y * W], &src[(y + 2) * W], &dst[y * W], W, p1);
				else
					memcpy(&dst[y * W], &src[y * W], W);
			}
			best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
			sink = sink + dst[(rep * 7919u + 13u) % dst.size()] + dst[dst.size() / 2];
		}
		return best;
	};
	const double tCopy = timeIt(false), tSharp = timeIt(true);
	printf("timing on this machine, one thread, 2880 x 2156 luma: plain copy %.2f ms, preview sharpening %.2f ms (%.1f x)\n", tCopy, tSharp,
	       tSharp / tCopy);
	printf("%s: preview-sharp %d checks, %d failed\n", fails ? "FAILED" : "PASS", checks, fails);
	return fails ? 1 : 0;
}
