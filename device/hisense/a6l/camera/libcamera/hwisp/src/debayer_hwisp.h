/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * A6L: "debayer" for the SDM660 VFE hardware ISP.
 *
 * The VFE PIX path already delivers NV12. This class keeps the SoftwareIsp/IPA plumbing (simple IPA
 * algorithms, delayed sensor controls, metadata, AF) and replaces the CPU debayer with:
 *  - statistics computed from the NV12 frame and converted back to the RAW-domain SwIspStats that the
 *    simple IPA expects (inverse LUT, inverse CCM, inverse WB of the parameters in effect),
 *  - the IPA's DebayerParams applied to the hardware through the msm_vfeN_pix subdev controls
 *    (black level, WB gains, CCM, gamma/contrast LUT),
 *  - a copy of the NV12 frame into the output buffer (zero-copy is a later step).
 */

#pragma once

#include <array>
#include <memory>
#include <optional>
#include <stdint.h>
#include <string>
#include <vector>

#include <libcamera/camera_manager.h>

#include "libcamera/internal/a6l_frame_mapping_cache.h"
#include "libcamera/internal/software_isp/debayer_params.h"
#include "libcamera/internal/software_isp/swstats_cpu.h"

#include "a6l_abf.h"
#include "a6l_look.h"
#include "a6l_lsc.h"
#include "a6l_lut_session.h"
#include "a6l_preview_sharp.h"
#include "a6l_tone_follow.h"
#include "debayer.h"

namespace libcamera {

class A6lVfeIspControls
{
public:
	explicit A6lVfeIspControls(const std::string &entityName);
	~A6lVfeIspControls();

	bool valid() const { return fd_ >= 0; }
	bool hasLut() const { return hasLut_; }

	/* Writes only what changed; returns false if any write failed */
	bool apply(int black14, const std::array<int, 3> &wbQ7, const std::array<int, 9> &ccmQ7,
		   const std::array<uint16_t, 512> *lut);

	/* A6L round 6: VFE noise filters (kernel 0004); false if the kernel lacks them or a write failed */
	bool hasNoiseFilters() const { return hasNr_; }
	bool applyNoise(int nr, int bpc);

	/*
	 * A6L camera-iq 0105: the VFE0 PIX controls are shared by every camera, so the cache of this camera's last
	 * values says nothing about the hardware after another camera streamed: force a full write at the next apply.
	 */
	void invalidate() { first_ = true; nr_ = -1; bpc_ = -1; }
	/* A6L 0120: only the noise filter cache (a stream restart without configure()) */
	void invalidateNoise() { nr_ = -1; bpc_ = -1; }
	/* A6L 0120: capability bits of the kernel driver (camss 0005), 0 on older modules */
	uint32_t caps() const { return caps_; }
	/* A6L 0122: lens shading mesh (camss 0006) */
	bool hasLsc() const;
	bool applyLsc(const a6l_lsc::Control &mesh);
	/* A6L 0125: what the driver does right now (camss 0008, bits a6l_lsc::kState*); false on older modules */
	bool readIspState(uint32_t &state) const;
	/* A6L 0123: ABF noise profile (camss 0007) */
	bool hasNoiseProfile() const;
	bool applyNoiseProfile(const a6l_abf::Control &profile);
	/* A6L camera-iq 0105: the LUT and gamma mode (0 bypass, 1 sRGB, 2 custom) the kernel replays at stream start */
	bool readLut(std::array<uint16_t, 512> &lut, int &mode) const;
	/* A6L camera-iq 0112: the ABF strength control as the kernel will latch it at the next stream start */
	bool readNoise(int &nr) const;
	/* A6L camera-iq 0113: black, WB and CCM as the kernel programmed them at this stream start */
	bool readState(int &black14, std::array<int, 3> &wbQ7, std::array<int, 9> &ccmQ7) const;
	/*
	 * A6L round 2 (0126, camss 0009): ask the kernel to load LUT changes while streaming; and which LUT the
	 * hardware uses: {generation stored, generation in use, frame counter at its switch, frame counter now}
	 */
	bool hasLutLive() const;
	bool setLutLive(bool on);
	bool readLutState(std::array<uint32_t, 4> &state) const;

private:
	int fd_ = -1;
	bool hasLut_ = false;
	bool hasNr_ = false;
	uint32_t caps_ = 0;
	int nr_ = -1;
	int bpc_ = -1;
	bool first_ = true;
	int black_ = -1;
	std::array<int, 3> wb_{};
	std::array<int, 9> ccm_{};
	std::array<uint16_t, 512> lut_{};
};

class DebayerHwIsp : public Debayer
{
public:
	DebayerHwIsp(std::unique_ptr<SwStatsCpu> stats, const CameraManager &cm);
	~DebayerHwIsp();

	int configure(const StreamConfiguration &inputCfg,
		      const std::vector<std::reference_wrapper<const StreamConfiguration>> &outputCfgs,
		      bool ccmEnabled) override;
	std::vector<PixelFormat> formats(PixelFormat inputFormat) override;
	std::tuple<unsigned int, unsigned int>
	strideAndFrameSize(const PixelFormat &outputFormat, const Size &size) override;
	void process(uint32_t frame, FrameBuffer *input, FrameBuffer *output, const DebayerParams &params) override;
	void setAfWindow(const Rectangle &window) override { stats_->setAfWindow(window); }	/* A6L camera-iq 0109 */
	void setA6lFrameQuality(unsigned int level) override { frameQuality_ = level; }	/* A6L camera-iq 0116 */
	int start() override;	/* A6L 0120 */
	void stop() override;
	/* A6L camera-iq 0115: this camera's tuning file (its LUT before its first parameters in this process) */
	void setA6lTuning(const std::string &tuningFile);
	SizeRange sizes(PixelFormat inputFormat, const Size &inputSize) override;
	const SharedFD &getStatsFD() override { return stats_->getStatsFD(); }

private:
	Size patternSize(PixelFormat inputFormat) override;
	void applyParams(const DebayerParams &params);
	void beginNoiseSession();	/* A6L 0120 */
	/* A6L 0122 */
	void loadA6lStockTables(const std::string &tuningFile);
	void configureLsc();
	void confirmLsc();	/* A6L 0125 */
	void updateLsc(float gain);
	/* A6L 0123 */
	void configureAbfProfile();
	void updateAbfProfile(float gain);
	void confirmTone();	/* A6L round 2 (0126) */

	struct HwState {
		float black8 = 16.0f;	/* sensor black (8-bit RAW units) programmed into the BLS */
		float toe = 0.0f;	/* A6L 0105: post-WB black point, applied inside the LUT */
		RGB<float> gains = RGB<float>({ 1.0f, 1.0f, 1.0f });
		Matrix<float, 3, 3> ccm = { { 1, 0, 0, 0, 1, 0, 0, 0, 1 } };
		std::array<float, 512> lutNorm{};	/* LUT output 0..1 for linear input i/512 */
		bool valid = false;
	};

	std::unique_ptr<SwStatsCpu> stats_;
	std::unique_ptr<A6lVfeIspControls> controls_;
	A6LFrameMappingCache inputMappings_{ MappedFrameBuffer::MapFlag::Read };
	A6LFrameMappingCache outputMappings_{ MappedFrameBuffer::MapFlag::Write };
	Size size_;
	unsigned int inputStride_ = 0;
	HwState active_;	/* state the frame being processed was produced with */
	HwState pending_;	/* state written to the hardware at the previous process() */
	/* A6L camera-iq 0113: VFE state per frame from timestamps (a6l_hwstate_timing.h) */
	struct TimedState {
		int64_t t0 = 0;	/* CLOCK_MONOTONIC ns before and after the S_EXT_CTRLS that wrote it */
		int64_t t1 = 0;
		HwState s;
	};
	std::vector<TimedState> timed_;	/* write order; [0] = state in effect before the later writes */
	int assoc_ = 1;			/* persist.vendor.a6l.hwisp.assoc: 1 timestamps, 0 = r11 model */
	int aeMeter_ = 0;		/* persist.vendor.a6l.hwisp.aemeter */
	int64_t lastTs_ = 0;
	uint32_t lastSeq_ = 0;
	int64_t intervalNs_ = 0;
	unsigned int writes_ = 0;	/* hardware state changes written this session */
	unsigned int statsFrames_ = 0;
	unsigned int uncertainFrames_ = 0;
	unsigned int modelDiffFrames_ = 0;
	unsigned int hwLogs_ = 0;
	int64_t lagMaxNs_ = 0;
	int64_t lagSumNs_ = 0;
	std::optional<DebayerParams> lastParams_;
	/* A6L camera-iq 0115: this camera's own state, written before each STREAMON (replaces 0105's sessionLut_) */
	a6l_tone::OwnState own_;
	a6l_tone::TuningTone tone_;
	bool liveLut_ = false;
	unsigned int ctrlFailures_ = 0;
	unsigned int frames_ = 0;
	/* A6L round 6 */
	std::vector<uint16_t> chromaTmp_;
	a6l_tone::TuningTone toneYaml_;	/* round 2: the tuning file's tone, before the look switch */
	int lookKnob_ = 0;
	unsigned int threads_ = 4;	/* NV12 copy / chroma filter bands (LIBCAMERA_A6L_HWISP_THREADS) */
	int nrScale_ = 100;		/* persist.vendor.a6l.hwisp.nr, percent */
	int sharpScale_ = 100;		/* A6L 0107: persist.vendor.a6l.hwisp.sharp, percent (0 = off) */
	int lastSharp_ = -1;
	int detailMode_ = 2;		/* A6L 0111/0112: persist.vendor.a6l.hwisp.detail, 2 0112, 3 0111, 1 fine, 0 = 0107 */
	/* A6L 0112 */
	int lnrScale_ = 100;		/* persist.vendor.a6l.hwisp.lnr: luma band shrink, percent */
	int cnrScale_ = 100;		/* persist.vendor.a6l.hwisp.cnr: second chroma pass, percent */
	int toeOverride_ = -1;		/* persist.vendor.a6l.hwisp.toe: 1/10000 linear, -1 = tuning */
	bool softToe_ = true;		/* persist.vendor.a6l.hwisp.softtoe */
	bool abfFix_ = true;		/* persist.vendor.a6l.hwisp.abffix */
	int noiseQ4_ = -1;		/* fine-band luma noise estimate (EMA over frames), 1/16 code */
	int nrSession_ = -1;		/* ABF control value latched by the kernel at this stream start */
	int nrTarget_ = -1;		/* ABF strength wanted for the current gain */
	/* A6L 0120 */
	bool abfTrue_ = false;		/* kernel with camss 0005: the control is the wanted strength, no workaround */
	int ownNr_ = -1;		/* this camera's last strength, written before its next STREAMON (0005 kernels) */
	/* A6L 0123: stock ABF noise profiles (from <tuning>_stock.yaml) */
	a6l_abf::Tables abfTables_;
	bool abfStock_ = true;		/* persist.vendor.a6l.hwisp.abf.stock */
	bool abfLive_ = true;		/* A6L 0125: persist.vendor.a6l.hwisp.abf.live; false = one strength per stream */
	bool abfProfileOn_ = false;	/* a stock profile is in the kernel control for this stream */
	bool abfStepValid_ = false;
	int abfStep_ = 0;		/* gain step (1/8 stop) of the profile in the control */
	unsigned int abfProfileFailures_ = 0;
	/* A6L 0122: lens shading (stock meshes from <tuning>_stock.yaml) */
	a6l_lsc::Tables lscTables_;
	bool lscStockGain_ = false;	/* stock's low-light control went by sensor gain: use its points */
	float lscStockStart_ = 0.0f;
	float lscStockEnd_ = 0.0f;
	int lscStrength_ = 100;		/* persist.vendor.a6l.hwisp.lsc, percent */
	float lscLlStart_ = 8.0f;	/* persist.vendor.a6l.hwisp.lsc.llstart / 100 */
	float lscLlEnd_ = 12.0f;	/* persist.vendor.a6l.hwisp.lsc.llend / 100 */
	bool lscAe_ = true;		/* persist.vendor.a6l.hwisp.lsc.ae */
	/* A6L 0125: lscOn_, lscLive_ and lscStatsGain_ come from the kernel's state control at the first frame */
	bool lscLiveKnob_ = true;	/* persist.vendor.a6l.hwisp.lsc.live */
	bool lscWanted_ = false;	/* a correcting mesh of this camera is in the control */
	bool lscStateDue_ = false;	/* the kernel state of this stream has not been read yet */
	unsigned int lscStateTries_ = 0;
	float lscMeshGain_ = 1.0f;	/* frame-mean gain of the mesh in the control */
	float aeQuantile_ = 0.0f;	/* the tuning's Agc highlightQuantile (0 = not given) */
	bool lscLive_ = false;		/* the kernel follows mesh changes while streaming, and the switch allows it */
	bool lscOn_ = false;		/* the kernel reports the lens shading block on for this stream */
	int lscLevel_ = a6l_lsc::kLevels;	/* weight of the normal mesh wanted for the current gain */
	int lscSent_ = -1;		/* weight of the mesh in the control */
	float lscStatsGain_ = 1.0f;	/* what the exposure statistics are divided by (1 = none / not compensated) */
	unsigned int lscFailures_ = 0;
	int lastNoiseLog_ = -1;
	std::vector<uint8_t> chromaPass_;	/* first chroma pass output when the second pass runs */
	unsigned int nrFailures_ = 0;
	int lastChroma_ = -1;
	int controlsNr_ = -1;
	int controlsBpc_ = -1;
	bool inSync_ = false;		/* A6L 0117: persist.vendor.a6l.hwisp.insync (DMA-BUF sync of the VFE buffer) */
	/* A6L camera-iq 0116: preview-only frames skip the luma detail pass and the second chroma pass */
	unsigned int frameQuality_ = 2;	/* level of the next frames (SoftwareIsp): 0 preview, 1 video, 2 full */
	int lightMode_ = 1;		/* persist.vendor.a6l.hwisp.light: 0 never, 1 preview frames, 2 preview + video */
	unsigned int lightFrames_ = 0;
	unsigned int fullFrames_ = 0;
	unsigned int qualityLogs_ = 0;
	int lastLight_ = -1;
	/*
	 * A6L round 2 (0126): the tone curve follows the exposure control while streaming (a6l_tone_follow.h).
	 * Only when persist.vendor.a6l.hwisp.tone is not 0 and the kernel (camss 0009) reports live LUT loads.
	 */
	struct LutSlot {
		uint32_t gen = 0;	/* the kernel's generation of this LUT */
		double gainEv = 0.0;	/* its tone gain */
		a6l_tone::ToneLutNorm norm{};
	};
	int toneKnob_ = 0;		/* persist.vendor.a6l.hwisp.tone, percent (the IPA scales by it); 0 = off */
	bool toneStateDue_ = false;	/* the kernel state of this stream has not been read yet */
	unsigned int toneStateTries_ = 0;
	bool lutFollow_ = false;	/* the kernel loads LUT changes into this stream */
	bool lutBusy_ = false;		/* the last LUT written is not certainly in use for the frame in process() */
	bool ownStart_ = false;		/* this stream started with own_.lut16 */
	int lutPending_ = -1;		/* slot of a LUT written and not yet seen in the hardware */
	unsigned int lutPendingFrame_ = 0;
	std::array<LutSlot, 3> lutSlots_;
	a6l_tone::LutTrack lutTrack_;
	a6l_tone::Follower follower_;
	double ownGainEv_ = 0.0;	/* tone gain inside own_.lut16 */
	bool ownBaseValid_ = false;	/* the curve of own_.lut16 without the gain can be rebuilt from: */
	double ownGammaExp_ = 1.0;
	double ownContrastExp_ = 1.0;
	double ownToe_ = 0.0;
	int64_t lastStopNs_ = 0;
	unsigned int toneWrites_ = 0;
	unsigned int toneLogs_ = 0;
	unsigned int toneUncertain_ = 0;
	/* A6L round 2 (0126) */
	int afEvery_ = 0;		/* persist.vendor.a6l.hwisp.affast: focus measure on every frame */
	int lightSharp_ = 100;		/* persist.vendor.a6l.hwisp.lightsharp, percent; 0 = plain copy (0116) */
	int lastLightSharp_ = -1;
};

} /* namespace libcamera */
