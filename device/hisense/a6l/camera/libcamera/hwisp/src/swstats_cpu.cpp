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

#include "libcamera/internal/software_isp/swstats_cpu.h"

#include <libcamera/base/log.h>

#include <libcamera/stream.h>

#include "libcamera/internal/bayer_format.h"
#include "libcamera/internal/mapped_framebuffer.h"

#include "a6l_lsc_stats.h"

#include <algorithm>
#include <cmath>
#include <stdlib.h>
#include <libcamera/formats.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

namespace libcamera {

/**
 * \class SwStatsCpu
 * \brief Class for gathering statistics on the CPU
 *
 * CPU based software ISP statistics implementation.
 *
 * This class offers a configure function + functions to gather statistics on a
 * line by line basis. This allows CPU based software debayering to interleave
 * debayering and statistics gathering on a line by line basis while the input
 * data is still hot in the cache.
 *
 * It is also possible to specify a window over which to gather statistics
 * instead of processing the whole frame.
 */

/**
 * \fn SwStatsCpu::SwStatsCpu(const CameraManager &cm)
 * \brief Construct a SwStatsCpu object
 * \param[in] cm The camera manager
 *
 * Creates a SwStatsCpu object and initialises shared memory for statistics
 * exchange.
 */

/**
 * \fn bool SwStatsCpu::isValid() const
 * \brief Gets whether the statistics object is valid
 *
 * \return True if it's valid, false otherwise
 */

/**
 * \fn const SharedFD &SwStatsCpu::getStatsFD()
 * \brief Get the file descriptor for the statistics
 *
 * \return The file descriptor
 */

/**
 * \fn const Size &SwStatsCpu::patternSize()
 * \brief Get the pattern size
 *
 * For some input-formats, e.g. Bayer data, processing is done multiple lines
 * and/or columns at a time. Get width and height at which the (bayer) pattern
 * repeats. Window values are rounded down to a multiple of this and the height
 * also indicates if processLine2() should be called or not.
 * This may only be called after a successful configure() call.
 *
 * Valid sizes are: 1x1, 2x2, 4x2 or 4x4.
 *
 * \return The pattern size
 */

/**
 * \fn void SwStatsCpu::processLine0(uint32_t frame, unsigned int y, const uint8_t *src[], unsigned int statsBufferIndex = 0)
 * \brief Process line 0
 * \param[in] frame The frame number
 * \param[in] y The y coordinate
 * \param[in] src The input data
 * \param[in] statsBufferIndex Index of stats buffer to use for multi-threading
 *
 * This function processes line 0 for input formats with
 * patternSize height == 1.
 * It'll process line 0 and 1 for input formats with patternSize height >= 2.
 * This function may only be called after a successful setWindow() call.
 *
 * This function takes an array of src pointers each pointing to a line in
 * the source image.
 *
 * Bayer input data requires (patternSize_.height + 1) src pointers, with
 * the middle element of the array pointing to the actual line being processed.
 * Earlier element(s) will point to the previous line(s) and later element(s)
 * to the next line(s). See the DebayerCpu::debayerFn documentation for details.
 *
 * Planar input data requires a src pointer for each plane, with src[0] pointing
 * to the line in plane 0, etc.
 *
 * For non Bayer single plane input data only a single src pointer is required.
 *
 * The statsBufferIndex value must be less than the statsBufferCount value passed
 * to configure().
 */

/**
 * \fn void SwStatsCpu::processLine2(uint32_t frame, unsigned int y, const uint8_t *src[], unsigned int statsBufferIndex = 0)
 * \brief Process line 2 and 3
 * \param[in] frame The frame number
 * \param[in] y The y coordinate
 * \param[in] src The input data
 * \param[in] statsBufferIndex Index of stats buffer to use for multi-threading
 *
 * This function processes line 2 and 3 for input formats with
 * patternSize height == 4.
 * This function may only be called after a successful setWindow() call.
 */

/**
 * \var Signal<> SwStatsCpu::statsReady
 * \brief Signals that the statistics are ready
 */

/**
 * \var SwStatsCpu::kStatPerNumFrames
 * \brief Run stats once every kStatPerNumFrames frames
 */

/**
 * \typedef SwStatsCpu::statsProcessFn
 * \brief Called when there is data to get statistics from
 * \param[in] src The input data
 *
 * These functions take an array of (patternSize_.height + 1) src
 * pointers each pointing to a line in the source image. The middle
 * element of the array will point to the actual line being processed.
 * Earlier element(s) will point to the previous line(s) and later
 * element(s) to the next line(s).
 *
 * See the documentation of DebayerCpu::debayerFn for more details.
 */

/**
 * \var unsigned int SwStatsCpu::ySkipMask_
 * \brief Skip lines where this bitmask is set in y
 */

/**
 * \var Rectangle SwStatsCpu::window_
 * \brief Statistics window, set by setWindow(), used every line
 */

/**
 * \var unsigned int SwStatsCpu::xShift_
 * \brief The offset of x, applied to window_.x for bayer variants
 *
 * This can either be 0 or 1.
 */

LOG_DEFINE_CATEGORY(SwStatsCpu)

SwStatsCpu::SwStatsCpu(const CameraManager &cm)
	: sharedStats_("softIsp_stats"), bench_(cm, "CPU stats")
{
	if (!sharedStats_)
		LOG(SwStatsCpu, Error)
			<< "Failed to create shared memory for statistics";
}

static constexpr unsigned int kRedYMul = 77; /* 0.299 * 256 */
static constexpr unsigned int kGreenYMul = 150; /* 0.587 * 256 */
static constexpr unsigned int kBlueYMul = 29; /* 0.114 * 256 */

#define SWSTATS_START_LINE_STATS(pixel_t) \
	pixel_t r, g, g2, b;              \
	uint64_t yVal;                    \
                                          \
	uint64_t sumR = 0;                \
	uint64_t sumG = 0;                \
	uint64_t sumB = 0;

#define SWSTATS_ACCUMULATE_LINE_STATS(div) \
	sumR += r;                         \
	sumG += g;                         \
	sumB += b;                         \
                                           \
	yVal = r * kRedYMul;               \
	yVal += g * kGreenYMul;            \
	yVal += b * kBlueYMul;             \
	stats.yHistogram[yVal * SwIspStats::kYHistogramSize / (256 * 256 * (div))]++;

#define SWSTATS_FINISH_LINE_STATS() \
	stats.sum_.r() += sumR;     \
	stats.sum_.g() += sumG;     \
	stats.sum_.b() += sumB;

void SwStatsCpu::statsBGGR8Line0(const uint8_t *src[], SwIspStats &stats)
{
	const uint8_t *src0 = src[1] + window_.x;
	const uint8_t *src1 = src[2] + window_.x;

	SWSTATS_START_LINE_STATS(uint8_t)

	if (swapLines_)
		std::swap(src0, src1);

	/* x += 4 sample every other 2x2 block */
	for (unsigned int x = 0; x < window_.width; x += 4) {
		b = src0[x];
		g = src0[x + 1];
		g2 = src1[x];
		r = src1[x + 1];

		g = (g + g2) / 2;

		SWSTATS_ACCUMULATE_LINE_STATS(1)
	}

	SWSTATS_FINISH_LINE_STATS()
}

void SwStatsCpu::statsBGGR10Line0(const uint8_t *src[], SwIspStats &stats)
{
	const uint16_t *src0 = (const uint16_t *)src[1] + window_.x;
	const uint16_t *src1 = (const uint16_t *)src[2] + window_.x;

	SWSTATS_START_LINE_STATS(uint16_t)

	if (swapLines_)
		std::swap(src0, src1);

	/* x += 4 sample every other 2x2 block */
	for (unsigned int x = 0; x < window_.width; x += 4) {
		b = src0[x];
		g = src0[x + 1];
		g2 = src1[x];
		r = src1[x + 1];

		g = (g + g2) / 2;

		/* divide Y by 4 for 10 -> 8 bpp value */
		SWSTATS_ACCUMULATE_LINE_STATS(4)
	}

	SWSTATS_FINISH_LINE_STATS()
}

void SwStatsCpu::statsBGGR12Line0(const uint8_t *src[], SwIspStats &stats)
{
	const uint16_t *src0 = (const uint16_t *)src[1] + window_.x;
	const uint16_t *src1 = (const uint16_t *)src[2] + window_.x;

	SWSTATS_START_LINE_STATS(uint16_t)

	if (swapLines_)
		std::swap(src0, src1);

	/* x += 4 sample every other 2x2 block */
	for (unsigned int x = 0; x < window_.width; x += 4) {
		b = src0[x];
		g = src0[x + 1];
		g2 = src1[x];
		r = src1[x + 1];

		g = (g + g2) / 2;

		/* divide Y by 16 for 12 -> 8 bpp value */
		SWSTATS_ACCUMULATE_LINE_STATS(16)
	}

	SWSTATS_FINISH_LINE_STATS()
}

void SwStatsCpu::statsBGGR10PLine0(const uint8_t *src[], SwIspStats &stats)
{
	const uint8_t *src0 = src[1] + window_.x * 5 / 4;
	const uint8_t *src1 = src[2] + window_.x * 5 / 4;
	const unsigned int widthInBytes = window_.width * 5 / 4;
	/* A6L AF: centre half of the columns, on the centre half of the rows */
	const bool sharp = sharpRow(stats);
	const unsigned int sx0 = widthInBytes / 4 / 5 * 5;
	const unsigned int sx1 = widthInBytes * 3 / 4 / 5 * 5;
	int prevG = -1;
	uint64_t sharpSum = 0;
	uint32_t sharpCount = 0;

	if (swapLines_)
		std::swap(src0, src1);

	SWSTATS_START_LINE_STATS(uint8_t)

	/* x += 5 sample every other 2x2 block */
	for (unsigned int x = 0; x < widthInBytes; x += 5) {
		/* BGGR */
		b = src0[x];
		g = src0[x + 1];
		g2 = src1[x];
		r = src1[x + 1];
		g = (g + g2) / 2;
		if (sharp && x >= sx0 && x < sx1) {
			if (prevG >= 0) {
				const int d = static_cast<int>(g) - prevG;
				sharpSum += static_cast<uint64_t>(d * d);
				sharpCount++;
			}
			prevG = g;
		}
		/* Data is already 8 bits, divide by 1 */
		SWSTATS_ACCUMULATE_LINE_STATS(1)
	}

	SWSTATS_FINISH_LINE_STATS()
	stats.sharpness += sharpSum;
	stats.sharpnessCount += sharpCount;
}

void SwStatsCpu::statsGBRG10PLine0(const uint8_t *src[], SwIspStats &stats)
{
	const uint8_t *src0 = src[1] + window_.x * 5 / 4;
	const uint8_t *src1 = src[2] + window_.x * 5 / 4;
	const unsigned int widthInBytes = window_.width * 5 / 4;
	/* A6L AF: centre half of the columns, on the centre half of the rows */
	const bool sharp = sharpRow(stats);
	const unsigned int sx0 = widthInBytes / 4 / 5 * 5;
	const unsigned int sx1 = widthInBytes * 3 / 4 / 5 * 5;
	int prevG = -1;
	uint64_t sharpSum = 0;
	uint32_t sharpCount = 0;

	if (swapLines_)
		std::swap(src0, src1);

	SWSTATS_START_LINE_STATS(uint8_t)

	/* x += 5 sample every other 2x2 block */
	for (unsigned int x = 0; x < widthInBytes; x += 5) {
		/* GBRG */
		g = src0[x];
		b = src0[x + 1];
		r = src1[x];
		g2 = src1[x + 1];
		g = (g + g2) / 2;
		if (sharp && x >= sx0 && x < sx1) {
			if (prevG >= 0) {
				const int d = static_cast<int>(g) - prevG;
				sharpSum += static_cast<uint64_t>(d * d);
				sharpCount++;
			}
			prevG = g;
		}
		/* Data is already 8 bits, divide by 1 */
		SWSTATS_ACCUMULATE_LINE_STATS(1)
	}

	SWSTATS_FINISH_LINE_STATS()
	stats.sharpness += sharpSum;
	stats.sharpnessCount += sharpCount;
}

void SwStatsCpu::statsBGGR12PLine0(const uint8_t *src[], SwIspStats &stats)
{
	const uint8_t *src0 = src[1] + window_.x * 3 / 2;
	const uint8_t *src1 = src[2] + window_.x * 3 / 2;
	const unsigned int widthInBytes = window_.width * 3 / 2;

	SWSTATS_START_LINE_STATS(uint8_t)

	if (swapLines_)
		std::swap(src0, src1);

	/* x += 6 sample every other 2x2 block */
	for (unsigned int x = 0; x < widthInBytes; x += 6) {
		b = src0[x];
		g = src0[x + 1];
		g2 = src1[x];
		r = src1[x + 1];

		g = (g + g2) / 2;

		SWSTATS_ACCUMULATE_LINE_STATS(1)
	}

	SWSTATS_FINISH_LINE_STATS()
}

void SwStatsCpu::statsGBRG12PLine0(const uint8_t *src[], SwIspStats &stats)
{
	const uint8_t *src0 = src[1] + window_.x * 3 / 2;
	const uint8_t *src1 = src[2] + window_.x * 3 / 2;
	const unsigned int widthInBytes = window_.width * 3 / 2;

	SWSTATS_START_LINE_STATS(uint8_t)

	if (swapLines_)
		std::swap(src0, src1);

	/* x += 6 sample every other 2x2 block */
	for (unsigned int x = 0; x < widthInBytes; x += 6) {
		g = src0[x];
		b = src0[x + 1];
		r = src1[x];
		g2 = src1[x + 1];

		g = (g + g2) / 2;

		SWSTATS_ACCUMULATE_LINE_STATS(1)
	}

	SWSTATS_FINISH_LINE_STATS()
}

/**
 * \brief Reset state to start statistics gathering for a new frame
 * \param[in] frame The frame number
 *
 * This may only be called after a successful setWindow() call.
 */
void SwStatsCpu::startFrame(uint32_t frame)
{
	if (frame % kStatPerNumFrames)
		return;

	if (window_.width == 0)
		LOG(SwStatsCpu, Error) << "Calling startFrame() without setWindow()";

	for (auto &s : stats_) {
		s.sum_ = RGB<uint64_t>({ 0, 0, 0 });
		s.yHistogram.fill(0);
		s.sharpness = 0;
		s.sharpnessCount = 0;
	}
}

/**
 * \brief Finish statistics calculation for the current frame
 * \param[in] frame The frame number
 * \param[in] bufferId ID of the statistics buffer
 *
 * This may only be called after a successful setWindow() call.
 */
void SwStatsCpu::finishFrame(uint32_t frame, uint32_t bufferId)
{
	bool valid = frame % kStatPerNumFrames == 0;

	if (valid) {
		sharedStats_->sum_ = RGB<uint64_t>({ 0, 0, 0 });
		sharedStats_->yHistogram.fill(0);
		sharedStats_->sharpness = 0;
		sharedStats_->sharpnessCount = 0;
		for (const auto &s : stats_) {
			sharedStats_->sum_ += s.sum_;
			sharedStats_->sharpness += s.sharpness;
			sharedStats_->sharpnessCount += s.sharpnessCount;
			for (unsigned int j = 0; j < SwIspStats::kYHistogramSize; j++)
				sharedStats_->yHistogram[j] += s.yHistogram[j];
		}

		sharedStats_->sum_ >>= sumShift_;
	}

	sharedStats_->valid = valid;
	sharedStats_->a6lFlags = valid ? a6lFlags_ : 0;	/* A6L camera-iq 0113 */
	/* A6L round 2 (0126) */
	if (valid && toneLive_) {
		sharedStats_->a6lFlags |= SwIspStats::kA6lToneLive;
		sharedStats_->a6lToneGain = toneGain_;
	}
	if (afMeasured_) {
		sharedStats_->a6lFlags |= SwIspStats::kA6lAfEveryFrame;
		sharedStats_->a6lAfLuma = afLuma_;
		sharedStats_->a6lAfFrame = static_cast<uint16_t>(frame);
		afMeasured_ = false;
	}
	statsReady.emit(frame, bufferId);
}

/**
 * \brief Setup SwStatsCpu object for standard Bayer orders
 * \param[in] order The Bayer order
 *
 * Check if order is a standard Bayer order and setup xShift_ and swapLines_
 * so that a single BGGR stats function can be used for all 4 standard orders.
 */
int SwStatsCpu::setupStandardBayerOrder(BayerFormat::Order order)
{
	switch (order) {
	case BayerFormat::BGGR:
		xShift_ = 0;
		swapLines_ = false;
		break;
	case BayerFormat::GBRG:
		xShift_ = 1; /* BGGR -> GBRG */
		swapLines_ = false;
		break;
	case BayerFormat::GRBG:
		xShift_ = 0;
		swapLines_ = true; /* BGGR -> GRBG */
		break;
	case BayerFormat::RGGB:
		xShift_ = 1; /* BGGR -> GBRG */
		swapLines_ = true; /* GBRG -> RGGB */
		break;
	default:
		return -EINVAL;
	}

	patternSize_.height = 2;
	patternSize_.width = 2;
	ySkipMask_ = 0x02; /* Skip every 3th and 4th line */
	return 0;
}

/**
 * \brief Configure the statistics object for the passed in input format
 * \param[in] inputCfg The input format
 * \param[in] statsBufferCount number of internal stats buffers to use for multi-threading
 *
 * \return 0 on success, a negative errno value on failure
 */
int SwStatsCpu::configure(const StreamConfiguration &inputCfg, unsigned int statsBufferCount)
{
	stride_ = inputCfg.stride;
	stats_.resize(statsBufferCount);
	sharpRow_.assign(statsBufferCount, 0);
	afWindow_ = Rectangle();	/* A6L camera-iq 0109 */

	/* A6L hw-ISP: NV12 from the VFE PIX path, converted back to RAW-domain statistics */
	if (inputCfg.pixelFormat == formats::NV12) {
		patternSize_ = Size(2, 2);
		ySkipMask_ = 0;
		xShift_ = 0;
		swapLines_ = false;
		sumShift_ = 0;
		yuvHeight_ = inputCfg.size.height;
		processFrame_ = &SwStatsCpu::processNv12Frame;
		return 0;
	}

	BayerFormat bayerFormat =
		BayerFormat::fromPixelFormat(inputCfg.pixelFormat);

	if (bayerFormat.packing == BayerFormat::Packing::None &&
	    setupStandardBayerOrder(bayerFormat.order) == 0) {
		processFrame_ = &SwStatsCpu::processBayerFrame2;
		switch (bayerFormat.bitDepth) {
		case 8:
			stats0_ = &SwStatsCpu::statsBGGR8Line0;
			sumShift_ = 0;
			return 0;
		case 10:
			stats0_ = &SwStatsCpu::statsBGGR10Line0;
			sumShift_ = 2;
			return 0;
		case 12:
			stats0_ = &SwStatsCpu::statsBGGR12Line0;
			sumShift_ = 4;
			return 0;
		}
	}

	uint8_t bitDepth = bayerFormat.bitDepth;

	if ((bitDepth == 10 || bitDepth == 12) &&
	    bayerFormat.packing == BayerFormat::Packing::CSI2) {
		if (bitDepth == 10)
			patternSize_.width = 4; /* 5 bytes per *4* pixels */
		else
			patternSize_.width = 2; /* 3 bytes for *2* pixels */

		patternSize_.height = 2;

		/* Skip every 3th and 4th line, sample every other 2x2 block */
		ySkipMask_ = 0x02;
		xShift_ = 0;
		sumShift_ = 0;
		processFrame_ = &SwStatsCpu::processBayerFrame2;

		switch (bayerFormat.order) {
		case BayerFormat::BGGR:
		case BayerFormat::GRBG:
			stats0_ = (bitDepth == 10) ? &SwStatsCpu::statsBGGR10PLine0 : &SwStatsCpu::statsBGGR12PLine0;
			swapLines_ = bayerFormat.order == BayerFormat::GRBG;
			return 0;
		case BayerFormat::GBRG:
		case BayerFormat::RGGB:
			stats0_ = (bitDepth == 10) ? &SwStatsCpu::statsGBRG10PLine0 : &SwStatsCpu::statsGBRG12PLine0;
			swapLines_ = bayerFormat.order == BayerFormat::RGGB;
			return 0;
		default:
			break;
		}
	}

	LOG(SwStatsCpu, Info)
		<< "Unsupported input format " << inputCfg.pixelFormat.toString();
	return -EINVAL;
}

/**
 * \brief Specify window coordinates over which to gather statistics
 * \param[in] window The window object.
 *
 * This method specifies the image area over which to gather the statistics.
 * It must be called to set the area, otherwise the default zero-sized
 * \a Rectangle is used and no statistics is gathered.
 *
 * The specified \a window is relative to what is passed to the processLine*
 * methods. For example, if statistics are to be gathered from the entire
 * processed area, then \a window should be a rectangle with the top-left corner
 * of (0,0) and the same size as the processed area. If only a part of the
 * processed area (e.g. its centre) is to be considered for statistics, then
 * \a window should specify such a restriction accordingly.
 *
 * It is the responsibility of the callers to provide sensible \a window values,
 * most notably not exceeding the original image boundaries. This means, among
 * other, that neither coordinate of the top-left corner shall be negative.
 *
 * Due to limitations of the implementation, the method may adjust the window
 * slightly if it is not aligned according to the bayer pattern determined in
 * \a SwStatsCpu::configure(). In that case the window will be modified such that
 * the sides are no larger than the original, and that the new bottom-left
 * corner will be no further from (0,0) (along either axis) than the original
 * was.
 */
void SwStatsCpu::setWindow(const Rectangle &window)
{
	ASSERT(window.x >= 0 && window.y >= 0);

	window_ = window;

	window_.x &= ~(patternSize_.width - 1);
	window_.x += xShift_;
	window_.y &= ~(patternSize_.height - 1);

	/* width_ - xShift_ to make sure the window fits */
	window_.width = (window_.width > xShift_ ? window_.width - xShift_ : 0);
	window_.width &= ~(patternSize_.width - 1);
	window_.height &= ~(patternSize_.height - 1);
}

/**
 * \brief A6L camera-iq 0109: set the AF sharpness window
 * \param[in] window The window in statistics frame coordinates, a null rectangle for the default
 *
 * Used by the NV12 (hw-ISP) statistics only. The default is the centre half x half of the statistics window. A
 * window is enlarged to at least 1/5 of the statistics window in each direction around its centre and moved inside
 * it. Call after setWindow(); configure() restores the default.
 */
void SwStatsCpu::setAfWindow(const Rectangle &window)
{
	if (window.isNull() || window_.width < 10 || window_.height < 10) {
		afWindow_ = Rectangle();
		LOG(SwStatsCpu, Info) << "A6L_AFWIN stats window default (centre half)";
		return;
	}

	const int64_t fx = window_.x, fy = window_.y;
	const int64_t fw = window_.width, fh = window_.height;
	const int64_t w = std::clamp<int64_t>(window.width, fw / 5, fw);
	const int64_t h = std::clamp<int64_t>(window.height, fh / 5, fh);
	const int64_t cx = static_cast<int64_t>(window.x) + window.width / 2;
	const int64_t cy = static_cast<int64_t>(window.y) + window.height / 2;
	const int64_t x = std::clamp<int64_t>(cx - w / 2, fx, fx + fw - w);
	const int64_t y = std::clamp<int64_t>(cy - h / 2, fy, fy + fh - h);

	afWindow_ = Rectangle(static_cast<int>(x & ~1LL), static_cast<int>(y & ~1LL),
			      static_cast<unsigned int>(w & ~1LL), static_cast<unsigned int>(h & ~1LL));
	LOG(SwStatsCpu, Info) << "A6L_AFWIN stats window " << afWindow_ << " (requested " << window
			      << ", frame " << window_ << ")";
}

void SwStatsCpu::processBayerFrame2(MappedFrameBuffer &in)
{
	const uint8_t *src = in.planes()[0].data();
	const uint8_t *linePointers[3];

	/* Adjust src for starting at window_.y */
	src += window_.y * stride_;

	for (unsigned int y = 0; y < window_.height; y += 2) {
		if (y & ySkipMask_) {
			src += stride_ * 2;
			continue;
		}

		/* linePointers[0] is not used by any stats0_ functions */
		linePointers[1] = src;
		linePointers[2] = src + stride_;
		setSharpRow(window_.y + y, 0);
		(this->*stats0_)(linePointers, stats_[0]);
		src += stride_ * 2;
	}
}

/**
 * \brief A6L hw-ISP: set the inverse of the hardware transfer for NV12 statistics
 * \param[in] lin Display code (0..255) to linear post-BLS value (0..1) of the active RGB LUT
 * \param[in] invCcm Inverse of the active colour correction matrix
 * \param[in] invGains Inverse of the active white-balance gains
 * \param[in] black8 Black level in 8-bit RAW units (the IPA subtracts it again)
 */
void SwStatsCpu::setYuvInverse(const std::array<float, 256> &lin, const Matrix<float, 3, 3> &invCcm,
			       const RGB<float> &invGains, float black8)
{
	yuvLin_ = lin;
	yuvInvCcm_ = invCcm;
	yuvInvGains_ = invGains;
	yuvBlack8_ = black8;
	yuvInverseValid_ = true;
}

/*
 * A6L hw-ISP: statistics on the NV12 output of the VFE. Each sample (YCbCr full-range BT.601, as programmed
 * in CHROMA_ENHAN) is converted to display RGB, linearised through the inverse of the active LUT, taken back
 * through the inverse CCM and WB gains to the RAW domain, and accumulated in the same units as the Bayer
 * statistics (8-bit RAW including the black level; Y histogram of 0.299R + 0.587G + 0.114B).
 * The focus statistic (round 4) is computed in the linear RAW-green domain (see below), like the Bayer one.
 *
 * A6L 0125: with lens shading correction on (setA6lLscGain() above 1) the colour sums and the focus statistic are
 * divided by the frame-mean gain, as patch 0122 did through the inverse gains; the luminance histogram is built from
 * the real luminances and then brought to "mean / gain, top bins unchanged" by a6l_lsc_stats::remap(). Without the
 * correction nothing changes.
 */
/* A6L camera-iq 0106: chromaticity grey world for the hw-ISP NV12 statistics (0 = legacy RAW sums) */
static bool a6lRobustAwb()
{
	static const bool on = [] {
		if (const char *e = getenv("LIBCAMERA_A6L_HWISP_AWB"); e && e[0])
			return e[0] != '0';
#if defined(__ANDROID__)
		char prop[PROP_VALUE_MAX] = {};
		if (__system_property_get("persist.vendor.a6l.hwisp.awb", prop) > 0 && prop[0])
			return prop[0] != '0';
#endif
		return false;	/* opt-in: colour after 0105 is close to stock warmth */
	}();
	return on;
}

void SwStatsCpu::processNv12Frame(MappedFrameBuffer &in)
{
	if (!yuvInverseValid_ || stats_.empty())
		return;

	const uint8_t *yPlane = in.planes()[0].data();
	const uint8_t *uvPlane = in.planes().size() >= 2 ? in.planes()[1].data()
							   : yPlane + static_cast<size_t>(stride_) * yuvHeight_;
	SwIspStats &stats = stats_[0];
	const unsigned int step = window_.width > 2000 ? 8 : 4;
	const float range = 255.0f - yuvBlack8_;
	uint64_t sumR = 0, sumG = 0, sumB = 0;
	/* A6L 0125 */
	const bool lsc = lscGain_ > 1.0f;
	const float lscInv = lsc ? 1.0f / std::min(lscGain_, a6l_lsc_stats::kGainMax) : 1.0f;
	const float lscRange = range * lscInv;
	if (lsc)
		lscFine_.assign(a6l_lsc_stats::kFineBins, 0);
	/* A6L 0106: per-sample chromaticity sums, all usable samples (a*) and grey-zone samples (z*) */
	/* A6L 0113: |log(c / g)| < 0.9 tested as g e^-0.9 < c < g e^0.9 (no logf per sample) */
	constexpr float kZoneLo = 0.40656966f;	/* e^-0.9 */
	constexpr float kZoneHi = 2.45960311f;	/* e^0.9 */
	const bool robust = robustAwb_ >= 0 ? robustAwb_ != 0 : a6lRobustAwb();
	double aR = 0, aG = 0, aB = 0, zR = 0, zG = 0, zB = 0;
	uint64_t nAll = 0, nUse = 0, nZone = 0;

	/*
	 * A6L 0113: centre-weighted AE histogram (aemeter 1). Class of a sample from its normalised position
	 * (u, v in -1..1 across the window): centre r^2 < 0.25 counts 2, outer r^2 > 1 (outside the inscribed
	 * ellipse) counts 0 for nCentre of the nOuter outer samples, evenly spread; the histogram total is unchanged.
	 */
	const float cx = window_.x + window_.width * 0.5f, cy = window_.y + window_.height * 0.5f;
	const float ix = 2.0f / std::max(window_.width, 2U), iy = 2.0f / std::max(window_.height, 2U);
	auto sampleClass = [&](unsigned int x, unsigned int y) {
		const float u = (static_cast<float>(x) - cx) * ix, v = (static_cast<float>(y) - cy) * iy;
		const float r2 = u * u + v * v;
		return r2 < 0.25f ? 2 : r2 > 1.0f ? 0 : 1;
	};
	bool meter = aeMeter_ == 1;
	uint64_t nCentre = 0, nOuter = 0, meterAcc = 0;
	if (meter) {
		for (unsigned int y = window_.y; y < static_cast<unsigned int>(window_.y + window_.height); y += step)
			for (unsigned int x = window_.x; x + 2 < static_cast<unsigned int>(window_.x + window_.width); x += step) {
				const int c = sampleClass(x, y);
				nCentre += c == 2;
				nOuter += c == 0;
			}
		meter = nOuter > 0 && nCentre <= nOuter;
	}

	for (unsigned int y = window_.y; y < static_cast<unsigned int>(window_.y + window_.height); y += step) {
		const uint8_t *row = yPlane + static_cast<size_t>(y) * stride_;
		const uint8_t *uvRow = uvPlane + static_cast<size_t>(y / 2) * stride_;

		for (unsigned int x = window_.x; x + 2 < static_cast<unsigned int>(window_.x + window_.width); x += step) {
			const int Y = row[x];
			const int U = uvRow[x & ~1U] - 128;
			const int V = uvRow[(x & ~1U) + 1] - 128;
			const float disp[3] = { Y + 1.402f * V, Y - 0.344136f * U - 0.714136f * V, Y + 1.772f * U };
			float lin[3], raw[3], wb[3];

			for (unsigned int k = 0; k < 3; k++)
				lin[k] = yuvLin_[std::clamp(static_cast<int>(disp[k] + 0.5f), 0, 255)];
			for (unsigned int k = 0; k < 3; k++) {
				const float pre = yuvInvCcm_[k][0] * lin[0] + yuvInvCcm_[k][1] * lin[1] +
						  yuvInvCcm_[k][2] * lin[2];
				wb[k] = pre;
				raw[k] = std::clamp(pre * yuvInvGains_[k], 0.0f, 1.0f);
			}
			if (robust) {
				nAll++;
				const float dmax = std::max({ disp[0], disp[1], disp[2] });
				const float s = raw[0] + raw[1] + raw[2];
				if (dmax < 245.0f && dmax > 6.0f && s > 1e-4f) {
					const float inv = 1.0f / s;
					aR += raw[0] * inv;
					aG += raw[1] * inv;
					aB += raw[2] * inv;
					nUse++;
					const float g = std::max(wb[1], 1e-4f);
					const float cr = std::max(wb[0], 1e-4f);
					const float cb = std::max(wb[2], 1e-4f);
					if (cr > g * kZoneLo && cr < g * kZoneHi && cb > g * kZoneLo && cb < g * kZoneHi) {
						zR += raw[0] * inv;
						zG += raw[1] * inv;
						zB += raw[2] * inv;
						nZone++;
					}
				}
			}
			const uint64_t r = static_cast<uint64_t>(yuvBlack8_ + raw[0] * range + 0.5f);
			const uint64_t g = static_cast<uint64_t>(yuvBlack8_ + raw[1] * range + 0.5f);
			const uint64_t b = static_cast<uint64_t>(yuvBlack8_ + raw[2] * range + 0.5f);

			if (lsc) {
				sumR += static_cast<uint64_t>(yuvBlack8_ + raw[0] * lscRange + 0.5f);
				sumG += static_cast<uint64_t>(yuvBlack8_ + raw[1] * lscRange + 0.5f);
				sumB += static_cast<uint64_t>(yuvBlack8_ + raw[2] * lscRange + 0.5f);
			} else {
				sumR += r;
				sumG += g;
				sumB += b;
			}
			const uint64_t yVal = r * kRedYMul + g * kGreenYMul + b * kBlueYMul;
			uint32_t weight = 1;
			if (meter) {
				const int c = sampleClass(x, y);
				if (c == 2) {
					weight = 2;
				} else if (c == 0) {
					meterAcc += nCentre;
					if (meterAcc >= nOuter) {
						meterAcc -= nOuter;
						weight = 0;
					}
				}
			}
			if (lsc)
				lscFine_[std::min<uint64_t>(yVal >> a6l_lsc_stats::kFineShift,
							    a6l_lsc_stats::kFineBins - 1)] += weight;
			else
				stats.yHistogram[std::min<uint64_t>(yVal * SwIspStats::kYHistogramSize / (256 * 256),
								    SwIspStats::kYHistogramSize - 1)] += weight;
		}
	}

	if (lsc) {
		/*
		 * A6L 0125. Black as the loop above codes it; white = what a clipped neutral output pixel (Y 255, no
		 * chroma) reads through the same inverse, and not more than the exposure control's own white level
		 * (agc.cpp: min(1, gr, gb) x (77 / gr + 150 + 29 / gb) / 256 of the range).
		 */
		const uint64_t blackCode = static_cast<uint64_t>(yuvBlack8_ + 0.5f);
		const double blackY = static_cast<double>(blackCode * (kRedYMul + kGreenYMul + kBlueYMul));
		double whiteY = 0.0;
		const uint32_t mul[3] = { kRedYMul, kGreenYMul, kBlueYMul };
		for (unsigned int k = 0; k < 3; k++) {
			const float pre = (yuvInvCcm_[k][0] + yuvInvCcm_[k][1] + yuvInvCcm_[k][2]) * yuvLin_[255];
			const float raw = std::clamp(pre * yuvInvGains_[k], 0.0f, 1.0f);
			whiteY += mul[k] * static_cast<double>(static_cast<uint64_t>(yuvBlack8_ + raw * range + 0.5f));
		}
		whiteY -= blackY;
		const double ig = std::max(static_cast<double>(yuvInvGains_[1]), 1e-6);
		const double ir = std::max(yuvInvGains_[0] / ig, 1e-6), ib = std::max(yuvInvGains_[2] / ig, 1e-6);
		const double agcWhite = std::min({ 1.0, 1.0 / ir, 1.0 / ib }) *
					(kRedYMul * ir + kGreenYMul + kBlueYMul * ib) * range;
		whiteY = std::max(0.0, std::min(whiteY, agcWhite));
		const a6l_lsc_stats::Result res =
			a6l_lsc_stats::remap(lscFine_.data(), blackY, whiteY, std::min(lscGain_, a6l_lsc_stats::kGainMax),
					     lscQuantile_, stats.yHistogram.data());
		if (!(lscLogCount_++ % 75))
			LOG(SwStatsCpu, Info) << "A6L_LSCSTATS gain " << lscGain_ << " samples " << res.samples << " kept at "
					      << "their luminance " << res.kept << " (from 0.88 x white up: " << res.bright
					      << "), the others x " << res.scale;
	}

	/* A6L AF focus measure (round 2: a6lFocusMeasure() below, unchanged arithmetic) */
	double sharpSum = 0.0, lumaSum = 0.0;
	uint32_t sharpCount = 0, lumaCount = 0;
	a6lFocusMeasure(yPlane, sharpSum, sharpCount, lumaSum, lumaCount);
	afLuma_ = lumaCount ? static_cast<float>(lumaSum / lumaCount) : 0.0f;
	afMeasured_ = afEvery_;

	/*
	 * A6L 0106: keep sumG (AF / quality log use it); give R and B the sums whose ratios to the black-subtracted G
	 * sum are the chromaticity grey-world ratios. The IPA subtracts black * samples from each sum.
	 */
	if (robust && nAll) {
		const bool zone = nZone * 4 >= nAll;
		const double cR = zone ? zR : aR, cG = zone ? zG : aG, cB = zone ? zB : aB;
		if ((zone || nUse * 10 >= nAll) && cR > 0 && cG > 0 && cB > 0) {
			const double blackSum = static_cast<double>(yuvBlack8_) * static_cast<double>(nAll);
			const double gNet = std::max(static_cast<double>(sumG) - blackSum, 1.0);
			sumR = static_cast<uint64_t>(blackSum + gNet * cR / cG + 0.5);
			sumB = static_cast<uint64_t>(blackSum + gNet * cB / cG + 0.5);
		}
		if (!(logCount_++ % 75))
			LOG(SwStatsCpu, Info) << "A6L_AWBSTATS samples " << nAll << " usable " << nUse << " grey-zone "
					      << nZone << (zone ? " (zone)" : " (no zone)") << " chroma r/g "
					      << (cG > 0 ? cR / cG : 0) << " b/g " << (cG > 0 ? cB / cG : 0);
	}

	stats.sum_.r() += sumR;
	stats.sum_.g() += sumG;
	stats.sum_.b() += sumB;
	stats.sharpness += static_cast<uint64_t>(sharpSum + 0.5);
	stats.sharpnessCount += sharpCount;
}

/*
 * A6L round 2 (0126): the focus measure of the NV12 statistics as a function of its own, so that it can run on the
 * frames between two statistics frames too. lumaSum / lumaCount = mean of the linearised block values of the focus
 * window, in the units of the measure.
 */
void SwStatsCpu::a6lFocusMeasure(const uint8_t *yPlane, double &sharpSum, uint32_t &sharpCount, double &lumaSum,
				 uint32_t &lumaCount) const
{
	/*
	 * A6L AF focus measure, in the units of the Bayer statistic (8-bit RAW green; the IPA normalises by
	 * (mean G - black)^2): 2x2-averaged luma, linearised through the inverse of the session LUT and the
	 * green WB gain, squared difference of consecutive blocks 4 sensor pixels apart (2 output pixels at the
	 * usual 2:1 PIX scaling, 4 above 2000 px wide), on the centre half x half of the window.
	 * Round 3 differenced the gamma-encoded Y codes instead: that measure falls by ~2x per EV of exposure
	 * increase once divided by the linear mean, so AE convergence during a sweep (dim scenes, stream start)
	 * biased the scan towards the first, far positions, and single-pixel differences amplified noise.
	 */
	const unsigned int step = window_.width > 2000 ? 8 : 4;
	const unsigned int dist = window_.width > 2000 ? 4 : 2;
	/* A6L 0125: as the green sum, divided by the frame-mean gain of the lens shading correction */
	const float lscInv = lscGain_ > 1.0f ? 1.0f / std::min(lscGain_, a6l_lsc_stats::kGainMax) : 1.0f;
	const float linScale = (255.0f - yuvBlack8_) * lscInv * yuvInvGains_[1];
	unsigned int sx0 = (window_.x + window_.width / 4) & ~1U;
	unsigned int sx1 = window_.x + window_.width * 3 / 4;
	unsigned int sy0 = (window_.y + window_.height / 4) & ~1U;
	unsigned int sy1 = window_.y + window_.height * 3 / 4;
	unsigned int sharpStep = step;
	/*
	 * A6L camera-iq 0109: tap to focus: the AF window of this frame (clamped and at least 1/5 of the frame each way
	 * by setAfWindow()). A window less than half the frame high samples twice as many rows, so the number of
	 * differences stays close to the centre-window case.
	 */
	if (!afWindow_.isNull()) {
		sx0 = static_cast<unsigned int>(afWindow_.x) & ~1U;
		sx1 = afWindow_.x + afWindow_.width;
		sy0 = static_cast<unsigned int>(afWindow_.y) & ~1U;
		sy1 = afWindow_.y + afWindow_.height;
		if (afWindow_.height * 2 < window_.height)
			sharpStep = std::max(2U, step / 2);
	}
	const auto linY = [&](float code) {
		const int i = std::clamp(static_cast<int>(code), 0, 254);
		const float f = code - static_cast<float>(i);
		return (yuvLin_[i] + (yuvLin_[i + 1] - yuvLin_[i]) * f) * linScale;
	};
	for (unsigned int y = sy0; y + 1 < sy1; y += sharpStep) {
		const uint8_t *r0 = yPlane + static_cast<size_t>(y) * stride_;
		const uint8_t *r1 = r0 + stride_;
		float prev = -1.0f;
		for (unsigned int x = sx0; x + 1 < sx1; x += dist) {
			const float v = linY((r0[x] + r0[x + 1] + r1[x] + r1[x + 1]) * 0.25f);
			lumaSum += v;
			lumaCount++;
			if (prev >= 0.0f) {
				const double d = static_cast<double>(v) - prev;
				sharpSum += d * d;
				sharpCount++;
			}
			prev = v;
		}
	}
}

/* A6L round 2 (0126): a frame that is not a statistics frame: only the focus measure, straight into the shared buffer */
void SwStatsCpu::processNv12Focus(MappedFrameBuffer &in)
{
	if (!yuvInverseValid_ || stats_.empty())
		return;
	double sharpSum = 0.0, lumaSum = 0.0;
	uint32_t sharpCount = 0, lumaCount = 0;
	a6lFocusMeasure(in.planes()[0].data(), sharpSum, sharpCount, lumaSum, lumaCount);
	sharedStats_->sharpness = static_cast<uint64_t>(sharpSum + 0.5);
	sharedStats_->sharpnessCount = sharpCount;
	afLuma_ = lumaCount ? static_cast<float>(lumaSum / lumaCount) : 0.0f;
	afMeasured_ = true;
}

/**
 * \brief Calculate statistics for a frame in one go
 * \param[in] frame The frame number
 * \param[in] bufferId ID of the statistics buffer
 * \param[in] input The frame to process
 *
 * This may only be called after a successful setWindow() call.
 */
void SwStatsCpu::processFrame(uint32_t frame, uint32_t bufferId, MappedFrameBuffer &input)
{
	if (frame % kStatPerNumFrames) {
		if (afEvery_ && processFrame_ == &SwStatsCpu::processNv12Frame)
			processNv12Focus(input);
		finishFrame(frame, bufferId);
		return;
	}

	bench_.startFrame();
	startFrame(frame);
	(this->*processFrame_)(input);
	finishFrame(frame, bufferId);
	bench_.finishFrame();
}

} /* namespace libcamera */
