// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * a6l_lccap: minimal libcamera capture (stage 2 of the hw-ISP trial, between a6l_ispcap and the Android HAL).
 * Uses the installed / bind-mounted /vendor/lib64/libcamera.so, the installed IPA and tuning files. The camera
 * provider must be stopped (exclusive access).
 *
 *   a6l_lccap [-l] [-c <id substring, default camera@1a>] [-s WxH (default 1440x1080)] [-n frames (60)]
 *             [-t timeout_s (15)] [-o out.nv12]
 *             [-a]  continuous AF (AfMode Continuous, as the HAL sets for CONTINUOUS_PICTURE); prints AfState/LensPosition
 *             [-f MINFPS,MAXFPS]  FrameDurationLimits like the round-7 HAL sends for ANDROID_CONTROL_AE_TARGET_FPS_RANGE
 *                   (-f 30,30 = Aperture video mode, -f 15,30 = photo/preview template; the IPA keeps the last value)
 *   a6l_lccap -H [-c <id substring, default: every camera>]
 *
 * -H emulates the Android HAL's camera initialisation (CameraCapabilities::initialize) without streaming:
 * StillCapture default -> Android format mapping (NV12/NV21 for YUV, *16 Bayer for RAW16) -> Raw-role
 * default -> per-resolution validate + configure + FrameDurationLimits -> the untouched Viewfinder default
 * configured as-is (camera_capabilities.cpp:~804, where round 3 failed). Prints A6L_LCCAP_HALINIT_PASS/FAIL.
 *
 * Prints the configuration that libcamera validated, every 10th frame's metadata (exposure, gain, colour gains,
 * sensor timestamp), the measured frame rate, and saves the last frame. Bounded: stops after -t seconds whatever
 * happens.
 */
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#include <libcamera/libcamera.h>

using namespace libcamera;

static const char *statusName(CameraConfiguration::Status st)
{
	return st == CameraConfiguration::Valid ? "valid" : st == CameraConfiguration::Adjusted ? "adjusted" : "INVALID";
}

/* Emulation of CameraCapabilities::initializeStreamConfigurations() + initializeStaticMetadata()'s first step */
static bool halInit(const std::shared_ptr<Camera> &cam)
{
	const std::string idStr = cam->id();
	const char *id = idStr.c_str();
	bool ok = true;

	if (cam->acquire()) {
		printf("A6L_LCCAP_HALINIT %s FAIL acquire\n", id);
		return false;
	}

	auto still = cam->generateConfiguration({ StreamRole::StillCapture });
	if (!still || still->empty()) {
		printf("A6L_LCCAP_HALINIT %s FAIL generateConfiguration(StillCapture)\n", id);
		cam->release();
		return false;
	}
	StreamConfiguration &cfg = still->at(0);
	const Size maxRes = cfg.size;
	printf("A6L_LCCAP_HALINIT %s still default %s\n", id, cfg.toString().c_str());

	/* Android format -> first libcamera format that validates without a format change */
	struct Candidates {
		const char *android;
		std::vector<PixelFormat> formats;
	};
	const std::vector<Candidates> map = {
		{ "IMPLEMENTATION_DEFINED", { formats::NV12, formats::NV21 } },
		{ "YCbCr_420_888", { formats::NV12, formats::NV21 } },
		{ "RAW16", { formats::SBGGR16, formats::SGBRG16, formats::SGRBG16, formats::SRGGB16 } },
	};
	PixelFormat yuv;
	for (const auto &c : map) {
		PixelFormat mapped;
		for (const PixelFormat &f : c.formats) {
			cfg.pixelFormat = f;
			CameraConfiguration::Status st = still->validate();
			printf("A6L_LCCAP_HALINIT %s   %s try %s -> %s %s\n", id, c.android, f.toString().c_str(),
			       statusName(st), cfg.toString().c_str());
			if (st != CameraConfiguration::Invalid && cfg.pixelFormat == f) {
				mapped = f;
				break;
			}
		}
		printf("A6L_LCCAP_HALINIT %s map %s -> %s\n", id, c.android,
		       mapped.isValid() ? mapped.toString().c_str() : "(none)");
		if (!yuv.isValid() && mapped.isValid() && strcmp(c.android, "RAW16"))
			yuv = mapped;
	}
	if (!yuv.isValid()) {
		printf("A6L_LCCAP_HALINIT %s FAIL no mandatory YUV mapping\n", id);
		ok = false;
	}

	auto raw = cam->generateConfiguration({ StreamRole::Raw });
	if (raw && !raw->empty()) {
		CameraConfiguration::Status st = raw->validate();
		printf("A6L_LCCAP_HALINIT %s raw-role default %s (validate %s)\n", id,
		       raw->at(0).toString().c_str(), statusName(st));
	} else {
		printf("A6L_LCCAP_HALINIT %s raw-role: no configuration\n", id);
	}

	/* camera3Resolutions below maxRes, maxRes/2^n down to 320x240, maxRes */
	std::vector<Size> sizes;
	for (const Size &s : { Size(320, 240), Size(640, 480), Size(1280, 720), Size(1920, 1080) })
		if (s < maxRes)
			sizes.push_back(s);
	for (unsigned int d = 2; maxRes.width / d >= 320 && maxRes.height / d >= 240; d <<= 1)
		sizes.push_back(Size(maxRes.width / d, maxRes.height / d));
	sizes.push_back(maxRes);

	unsigned int supported = 0;
	if (yuv.isValid()) {
		auto vf = cam->generateConfiguration({ StreamRole::Viewfinder });
		for (const Size &s : sizes) {
			if (!vf || vf->empty())
				break;
			vf->at(0).pixelFormat = yuv;
			vf->at(0).size = s;
			if (vf->validate() != CameraConfiguration::Valid) {
				printf("A6L_LCCAP_HALINIT %s   %s not supported\n", id, vf->at(0).toString().c_str());
				continue;
			}
			cfg.pixelFormat = yuv;
			cfg.size = s;
			if (cam->configure(still.get())) {
				printf("A6L_LCCAP_HALINIT %s FAIL configure %s\n", id, cfg.toString().c_str());
				ok = false;
				continue;
			}
			const ControlInfoMap &controls = cam->controls();
			auto fd = controls.find(&controls::FrameDurationLimits);
			if (fd == controls.end()) {
				printf("A6L_LCCAP_HALINIT %s FAIL no FrameDurationLimits\n", id);
				ok = false;
				continue;
			}
			printf("A6L_LCCAP_HALINIT %s   %s supported, frame duration %lld-%lld us\n", id,
			       cfg.toString().c_str(), (long long)fd->second.min().get<int64_t>(),
			       (long long)fd->second.max().get<int64_t>());
			supported++;
		}
	}
	if (!supported) {
		printf("A6L_LCCAP_HALINIT %s FAIL no supported YUV resolution\n", id);
		ok = false;
	}

	/* initializeStaticMetadata(): the untouched Viewfinder default, configured as-is */
	auto vfDefault = cam->generateConfiguration({ StreamRole::Viewfinder });
	if (!vfDefault || vfDefault->empty()) {
		printf("A6L_LCCAP_HALINIT %s FAIL generateConfiguration(Viewfinder)\n", id);
		ok = false;
	} else {
		printf("A6L_LCCAP_HALINIT %s viewfinder default %s\n", id, vfDefault->at(0).toString().c_str());
		if (cam->configure(vfDefault.get())) {
			printf("A6L_LCCAP_HALINIT %s FAIL configure(viewfinder default)\n", id);
			ok = false;
		}
	}
	for (StreamRole role : { StreamRole::VideoRecording, StreamRole::StillCapture }) {
		auto c = cam->generateConfiguration({ role });
		if (!c || c->empty()) {
			printf("A6L_LCCAP_HALINIT %s role %d: no configuration\n", id, static_cast<int>(role));
			continue;
		}
		CameraConfiguration::Status st = c->validate();
		printf("A6L_LCCAP_HALINIT %s %s default %s validate %s\n", id,
		       role == StreamRole::VideoRecording ? "video" : "still", c->at(0).toString().c_str(),
		       statusName(st));
	}

	cam->release();
	printf("A6L_LCCAP_HALINIT_%s %s (%u YUV sizes)\n", ok ? "PASS" : "FAIL", id, supported);
	return ok;
}

static std::shared_ptr<Camera> gCamera;
static std::mutex gLock;
static std::condition_variable gCv;
static unsigned int gDone, gWanted, gErrors;
static int64_t gFirstTs, gLastTs;
static Request *gLast;
static std::atomic<bool> gStopping{ false };

static void requestComplete(Request *request)
{
	if (request->status() == Request::RequestCancelled)
		return;

	const ControlList &md = request->metadata();
	const FrameBuffer *fb = request->buffers().begin()->second;
	const bool ok = fb->metadata().status == FrameMetadata::FrameSuccess;
	const int64_t ts = md.get(controls::SensorTimestamp).value_or(0);
	unsigned int n;

	{
		std::lock_guard<std::mutex> l(gLock);
		n = gDone++;
		if (!ok)
			gErrors++;
		if (!gFirstTs)
			gFirstTs = ts;
		gLastTs = ts;
	}

	if (n < 3 || n % 10 == 0) {
		auto exp = md.get(controls::ExposureTime);
		auto gain = md.get(controls::AnalogueGain);
		auto cg = md.get(controls::ColourGains);
		auto ct = md.get(controls::ColourTemperature);
		auto afs = md.get(controls::AfState);
		auto lens = md.get(controls::LensPosition);
		auto fdur = md.get(controls::FrameDuration);
		printf("A6L_LCCAP frame %u seq %u %s ts %lld exp_us %d again %.2f gains %.2f/%.2f cct %d af %d lens %.2f fdur_us %lld\n", n,
		       fb->metadata().sequence, ok ? "ok" : "ERROR", (long long)ts, exp ? *exp : -1,
		       gain ? *gain : -1.0, cg ? (*cg)[0] : 0.0f, cg ? (*cg)[1] : 0.0f, ct ? *ct : -1,
		       afs ? *afs : -1, lens ? *lens : -1.0f, (long long)(fdur ? *fdur : -1));
		fflush(stdout);
	}

	if (n + 1 >= gWanted || gStopping) {
		std::lock_guard<std::mutex> l(gLock);
		gLast = request;
		gCv.notify_all();
		return;
	}
	request->reuse(Request::ReuseBuffers);
	gCamera->queueRequest(request);
}

int main(int argc, char **argv)
{
	const char *id = "camera@1a", *out = "/data/local/tmp/lccap.nv12";
	unsigned int w = 1440, h = 1080, timeout = 15;
	bool listOnly = false, hal = false, idSet = false, afCont = false;
	int fpsMin = 0, fpsMax = 0;
	int o;

	gWanted = 60;
	while ((o = getopt(argc, argv, "laHc:s:n:t:o:f:")) != -1) {
		switch (o) {
		case 'l': listOnly = true; break;
		case 'a': afCont = true; break;
		case 'H': hal = true; break;
		case 'c': id = optarg; idSet = true; break;
		case 's': sscanf(optarg, "%ux%u", &w, &h); break;
		case 'n': gWanted = atoi(optarg); break;
		case 't': timeout = atoi(optarg); break;
		case 'o': out = optarg; break;
		case 'f': sscanf(optarg, "%d,%d", &fpsMin, &fpsMax); break;
		default: fprintf(stderr, "see source header for usage\n"); return 2;
		}
	}

	auto cm = std::make_unique<CameraManager>();
	if (cm->start()) {
		fprintf(stderr, "A6L_LCCAP_FAIL camera manager start\n");
		return 1;
	}
	for (const auto &c : cm->cameras())
		printf("A6L_LCCAP camera %s\n", c->id().c_str());
	if (listOnly)
		return 0;

	if (hal) {
		unsigned int n = 0, fail = 0;
		for (const auto &c : cm->cameras()) {
			if (idSet && c->id().find(id) == std::string::npos)
				continue;
			n++;
			fail += !halInit(c);
		}
		cm->stop();
		printf("A6L_LCCAP_HALINIT_%s %u/%u cameras\n", n && !fail ? "ALL_PASS" : "SOME_FAIL", n - fail, n);
		return n && !fail ? 0 : 1;
	}

	for (const auto &c : cm->cameras())
		if (c->id().find(id) != std::string::npos)
			gCamera = c;
	if (!gCamera || gCamera->acquire()) {
		fprintf(stderr, "A6L_LCCAP_FAIL no camera '%s' or acquire failed\n", id);
		return 1;
	}

	auto config = gCamera->generateConfiguration({ StreamRole::Viewfinder });
	if (!config) {
		fprintf(stderr, "A6L_LCCAP_FAIL generateConfiguration\n");
		return 1;
	}
	StreamConfiguration &cfg = config->at(0);
	cfg.pixelFormat = formats::NV12;
	cfg.size = Size(w, h);
	cfg.bufferCount = 4;
	CameraConfiguration::Status st = config->validate();
	printf("A6L_LCCAP validate %s -> %s stride %u frame %u buffers %u\n", statusName(st),
	       cfg.toString().c_str(), cfg.stride, cfg.frameSize, cfg.bufferCount);
	if (st == CameraConfiguration::Invalid || gCamera->configure(config.get())) {
		fprintf(stderr, "A6L_LCCAP_FAIL configure\n");
		gCamera->release();
		return 1;
	}

	Stream *stream = cfg.stream();
	FrameBufferAllocator alloc(gCamera);
	if (alloc.allocate(stream) < 0) {
		fprintf(stderr, "A6L_LCCAP_FAIL buffer allocation\n");
		gCamera->release();
		return 1;
	}
	std::vector<std::unique_ptr<Request>> requests;
	for (const auto &buf : alloc.buffers(stream)) {
		auto req = gCamera->createRequest();
		if (!req || req->addBuffer(stream, buf.get())) {
			fprintf(stderr, "A6L_LCCAP_FAIL request\n");
			return 1;
		}
		/* -a: continuous AF like the HAL's CONTINUOUS_PICTURE (the IPA keeps the mode once set) */
		if (afCont && gCamera->controls().count(&controls::AfMode))
			req->controls().set(controls::AfMode, controls::AfModeContinuous);
		/* -f: the round-7 HAL mapping of the AE target fps range */
		if (fpsMin > 0 && fpsMax >= fpsMin && gCamera->controls().count(&controls::FrameDurationLimits)) {
			const int64_t fd[2] = { 1000000 / fpsMax, 1000000 / fpsMin };
			req->controls().set(controls::FrameDurationLimits, Span<const int64_t, 2>(fd));
		}
		requests.push_back(std::move(req));
	}

	gCamera->requestCompleted.connect(requestComplete);
	if (gCamera->start()) {
		fprintf(stderr, "A6L_LCCAP_FAIL start\n");
		gCamera->release();
		return 1;
	}
	printf("A6L_LCCAP streaming %s\n", cfg.toString().c_str());
	fflush(stdout);
	for (auto &r : requests)
		gCamera->queueRequest(r.get());

	bool finished;
	{
		std::unique_lock<std::mutex> l(gLock);
		finished = gCv.wait_for(l, std::chrono::seconds(timeout), [] { return gLast != nullptr; });
	}
	gStopping = true;
	gCamera->stop();

	unsigned int done, errors;
	int64_t t0, t1;
	Request *last;
	{
		std::lock_guard<std::mutex> l(gLock);
		done = gDone; errors = gErrors; t0 = gFirstTs; t1 = gLastTs; last = gLast;
	}
	if (done > 1 && t1 > t0)
		printf("A6L_LCCAP_FPS %.2f over %u frames, %u errors\n", (done - 1) * 1e9 / (t1 - t0), done, errors);

	if (last) {
		const FrameBuffer *fb = last->buffers().begin()->second;
		const FrameBuffer::Plane &p = fb->planes()[0];
		const size_t len = p.offset + p.length;
		void *m = mmap(nullptr, len, PROT_READ, MAP_SHARED, p.fd.get(), 0);
		if (m != MAP_FAILED) {
			FILE *f = fopen(out, "wb");
			if (f) {
				fwrite(static_cast<const uint8_t *>(m) + p.offset, 1, std::min<size_t>(p.length, cfg.frameSize), f);
				fclose(f);
				printf("A6L_LCCAP_FRAME_SAVED %s %ux%u stride %u\n", out, cfg.size.width, cfg.size.height, cfg.stride);
			}
			munmap(m, len);
		}
	}

	alloc.free(stream);
	gCamera->release();
	gCamera.reset();
	cm->stop();
	if (finished && !errors)
		printf("A6L_LCCAP_PASS\n");
	else
		printf("A6L_LCCAP_%s done %u/%u errors %u\n", finished ? "ERRORS" : "TIMEOUT", done, gWanted, errors);
	return finished && !errors ? 0 : 1;
}
