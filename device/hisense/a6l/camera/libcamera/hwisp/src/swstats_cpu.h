/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Copyright (C) 2023, Linaro Ltd
 * Copyright (C) 2023, Red Hat Inc.
 *
 * Authors:
 * Hans de Goede <hdegoede@redhat.com>
 *
 * CPU based software statistics implementation
 */

#pragma once

#include <array>
#include <stdint.h>
#include <vector>

#include <libcamera/base/signal.h>

#include <libcamera/framebuffer.h>
#include <libcamera/geometry.h>

#include "libcamera/internal/bayer_format.h"
#include "libcamera/internal/matrix.h"
#include "libcamera/internal/shared_mem_object.h"
#include "libcamera/internal/software_isp/swisp_stats.h"

#include "benchmark.h"

namespace libcamera {

class CameraManager;
class MappedFrameBuffer;
class PixelFormat;
struct StreamConfiguration;

class SwStatsCpu
{
public:
	SwStatsCpu(const CameraManager &cm);
	~SwStatsCpu() = default;

	/*
	 * The combination of pipeline + sensor delays means that
	 * exposure changes can take up to 3 frames to get applied,
	 * Run stats once every 4 frames to ensure any previous
	 * exposure changes have been applied.
	 */
	static constexpr uint32_t kStatPerNumFrames = 4;

	bool isValid() const { return sharedStats_.fd().isValid(); }

	const SharedFD &getStatsFD() { return sharedStats_.fd(); }

	const Size &patternSize() { return patternSize_; }

	int configure(const StreamConfiguration &inputCfg, unsigned int statsBufferCount = 1);
	void setWindow(const Rectangle &window);
	/* A6L camera-iq 0109: AF sharpness window (statistics frame coordinates), null = centre half x half */
	void setAfWindow(const Rectangle &window);
	void startFrame(uint32_t frame);
	void finishFrame(uint32_t frame, uint32_t bufferId);
	void processFrame(uint32_t frame, uint32_t bufferId, MappedFrameBuffer &input);
	/* A6L hw-ISP: NV12 input; inverse of the hardware transfer that produced it */
	void setYuvInverse(const std::array<float, 256> &lin, const Matrix<float, 3, 3> &invCcm,
			   const RGB<float> &invGains, float black8);
	/* A6L camera-iq 0113: SwIspStats::a6lFlags of the next statistics frame */
	void setA6lFlags(uint8_t flags) { a6lFlags_ = flags; }
	/* A6L camera-iq 0113: robust AWB statistics (0106) on/off per session (-1 = process-wide property) */
	void setA6lRobustAwb(int on) { robustAwb_ = on; }
	/* A6L camera-iq 0113: AE histogram metering, 0 = flat, 1 = centre-weighted */
	void setA6lAeMeter(int mode) { aeMeter_ = mode; }
	/*
	 * A6L 0125: frame-mean gain of the lens shading correction the hardware applies (1 or less = none) and the
	 * tuning's highlightQuantile. NV12 statistics: the mean brightness is reported divided by the gain, the top of
	 * the luminance histogram where it really is (a6l_lsc_stats.h).
	 */
	void setA6lLscGain(float gain, float highlightQuantile)
	{
		lscGain_ = gain;
		lscQuantile_ = highlightQuantile;
	}
	/*
	 * A6L round 2 (0126): the tone curve follows the exposure control while streaming (live) and the gain of the
	 * curve the next frame was made with; reported in SwIspStats (kA6lToneLive, a6lToneGain).
	 */
	void setA6lTone(bool live, float gain)
	{
		toneLive_ = live;
		toneGain_ = gain;
	}
	/*
	 * A6L round 2 (0126): the focus measure on every frame, not only on the statistics frames (NV12 input only).
	 * Frames between two statistics frames then carry sharpness, sharpnessCount and a6lAfLuma and nothing else.
	 */
	void setA6lAfEveryFrame(bool on) { afEvery_ = on; }

	void processLine0(uint32_t frame, unsigned int y, const uint8_t *src[], unsigned int statsBufferIndex = 0)
	{
		if (frame % kStatPerNumFrames)
			return;

		if ((y & ySkipMask_) || y < static_cast<unsigned int>(window_.y) ||
		    y >= (window_.y + window_.height))
			return;

		setSharpRow(y, statsBufferIndex);
		(this->*stats0_)(src, stats_[statsBufferIndex]);
	}

	void processLine2(uint32_t frame, unsigned int y, const uint8_t *src[], unsigned int statsBufferIndex = 0)
	{
		if (frame % kStatPerNumFrames)
			return;

		if ((y & ySkipMask_) || y < static_cast<unsigned int>(window_.y) ||
		    y >= (window_.y + window_.height))
			return;

		setSharpRow(y, statsBufferIndex);
		(this->*stats2_)(src, stats_[statsBufferIndex]);
	}

	Signal<uint32_t, uint32_t> statsReady;

private:
	using statsProcessFn = void (SwStatsCpu::*)(const uint8_t *src[], SwIspStats &stats);
	using processFrameFn = void (SwStatsCpu::*)(MappedFrameBuffer &in);

	int setupStandardBayerOrder(BayerFormat::Order order);

	/* A6L AF: the sharpness statistic only uses the centre half of the window rows */
	void setSharpRow(unsigned int y, unsigned int statsBufferIndex)
	{
		const unsigned int ry = y - window_.y;
		sharpRow_[statsBufferIndex] = ry >= window_.height / 4 && ry < window_.height * 3 / 4;
	}
	bool sharpRow(const SwIspStats &stats) const
	{
		return sharpRow_[&stats - stats_.data()];
	}
	/* Bayer 8 bpp unpacked */
	void statsBGGR8Line0(const uint8_t *src[], SwIspStats &stats);
	/* Bayer 10 bpp unpacked */
	void statsBGGR10Line0(const uint8_t *src[], SwIspStats &stats);
	/* Bayer 12 bpp unpacked */
	void statsBGGR12Line0(const uint8_t *src[], SwIspStats &stats);
	/* Bayer 10 bpp packed */
	void statsBGGR10PLine0(const uint8_t *src[], SwIspStats &stats);
	void statsGBRG10PLine0(const uint8_t *src[], SwIspStats &stats);
	/* Bayer 12 bpp packed */
	void statsBGGR12PLine0(const uint8_t *src[], SwIspStats &stats);
	void statsGBRG12PLine0(const uint8_t *src[], SwIspStats &stats);

	void processBayerFrame2(MappedFrameBuffer &in);
	void processNv12Frame(MappedFrameBuffer &in);
	/* A6L round 2 (0126) */
	void a6lFocusMeasure(const uint8_t *yPlane, double &sharpSum, uint32_t &sharpCount, double &lumaSum,
			     uint32_t &lumaCount) const;
	void processNv12Focus(MappedFrameBuffer &in);

	/* A6L hw-ISP NV12 statistics state */
	std::array<float, 256> yuvLin_{};
	Matrix<float, 3, 3> yuvInvCcm_ = Matrix<float, 3, 3>::identity();
	RGB<float> yuvInvGains_ = RGB<float>({ 1.0f, 1.0f, 1.0f });
	float yuvBlack8_ = 16.0f;
	unsigned int yuvHeight_ = 0;
	bool yuvInverseValid_ = false;
	unsigned int logCount_ = 0;	/* A6L 0106: A6L_AWBSTATS log rate */
	unsigned int lscLogCount_ = 0;	/* A6L 0125: A6L_LSCSTATS log rate */
	uint8_t a6lFlags_ = 0;		/* A6L 0113 */
	int robustAwb_ = -1;		/* A6L 0113: -1 = a6lRobustAwb() */
	int aeMeter_ = 0;		/* A6L 0113 */
	float lscGain_ = 1.0f;		/* A6L 0125 */
	float lscQuantile_ = 0.0f;	/* A6L 0125: 0 = the default of a6l_lsc_stats.h */
	std::vector<uint32_t> lscFine_;	/* A6L 0125: fine luminance histogram of the frame being processed */
	/* A6L round 2 (0126) */
	bool toneLive_ = false;
	float toneGain_ = 1.0f;
	bool afEvery_ = false;
	bool afMeasured_ = false;	/* the focus fields of the frame being finished were measured */
	float afLuma_ = 0.0f;

	processFrameFn processFrame_;

	/* Variables set by configure(), used every line */
	statsProcessFn stats0_;
	statsProcessFn stats2_;
	bool swapLines_;

	unsigned int ySkipMask_;

	Rectangle window_;
	/* A6L camera-iq 0109: AF sharpness window (NV12 statistics), null = centre half x half of window_ */
	Rectangle afWindow_;

	Size patternSize_;

	unsigned int xShift_;
	unsigned int stride_;
	unsigned int sumShift_;

	std::vector<SwIspStats> stats_;
	std::vector<uint8_t> sharpRow_;
	SharedMemObject<SwIspStats> sharedStats_;
	Benchmark bench_;
};

} /* namespace libcamera */
