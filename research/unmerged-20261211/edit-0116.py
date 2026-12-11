#!/usr/bin/env python3
"""camera-iq-20261008: libcamera core + HAL patch 0116 (on the r13 tree = lc-c + 0104-0107 + 0109 + 0111 + 0112 + 0113
+ 0115): preview-only frames skip the luma detail pass and the second chroma pass (camera CPU / thermal).

usage: edit-0116.py <libcamera source tree of the r13 recipe>

Why: the HAL serves preview and JPEG from ONE libcamera stream (0104), so in photo mode every preview frame is a
2880x2156 frame that DebayerHwIsp runs through the 0111/0112 two-scale detail enhancer (+ luma band shrink) and, from
4x gain, the second chroma pass, only for the HAL to bilinear-downscale it to ~1600x1200 for the screen. The still
(JPEG) frame is one request in hundreds.

Design (per request, no IPA change, no DebayerParams/IPA ABI change):
1. HAL (camera_device.cpp processControls): on cameras that list controls::Sharpness, every request carries a quality
   hint in controls::Sharpness: 1.0 = full (a BLOB/JPEG buffer in the request, a buffer of any other non-PRIVATE stream
   (YUV_420_888 ImageReader: the app may save it), or any intent other than PREVIEW and VIDEO_RECORD: still, snapshot,
   ZSL, manual, ...; also when the intent is missing), 0.5 = video (VIDEO_RECORD intent, or a buffer of a stream with
   GRALLOC_USAGE_HW_VIDEO_ENCODER), 0.0 = preview-only request (PREVIEW intent, PRIVATE display buffers only).
2. simple pipeline: the hw-ISP cameras list controls::Sharpness [0, 1], default 1 (so the Request validator accepts it;
   the Android static metadata does not use it).
3. SoftwareIsp::queueRequest() records level changes per frame (as 0109's AF windows); processNext() hands the level of
   the frame it is about to process to the debayer (Debayer::setA6lFrameQuality, queued on the worker thread before
   that frame's process(), same ordering as setAfWindow). start() resets the level to full on both sides (blocking).
4. DebayerHwIsp::process(): "light" frames (persist.vendor.a6l.hwisp.light: 0 = never, 1 = preview frames (default),
   2 = preview + video frames) copy the luma plane (no 0107/0111/0112 pass) and skip the second (a trous) chroma pass;
   the first chroma pass (NEON, half resolution) stays. The fine-band noise histogram the 0112 coring/shrink uses is
   still collected on light frames (a6lNoiseHistRow, bit-identical bins, host test), so the first still after a long
   preview uses a current noise estimate. Statistics, AF, LUT/WB/CCM and the VFE noise filters are unchanged.
Logs: "A6L_HWISP: 0116 light frames ..." at configure, "A6L_HWISP: 0116 frame N seq S full|light" at the first 24
transitions, "A6L_HWISP: 0116 frames full N light M" at stop.
"""
import sys

T = sys.argv[1].rstrip('/')
F = {
    'h': T + '/src/libcamera/software_isp/debayer_hwisp.h',
    'c': T + '/src/libcamera/software_isp/debayer_hwisp.cpp',
    'd': T + '/src/libcamera/software_isp/debayer.h',
    'si': T + '/src/libcamera/software_isp/software_isp.cpp',
    'sih': T + '/include/libcamera/internal/software_isp/software_isp.h',
    'sp': T + '/src/libcamera/pipeline/simple/simple.cpp',
    'hal': T + '/src/android/camera_device.cpp',
}
src = {k: open(v).read() for k, v in F.items()}


def sub(key, old, new):
    n = src[key].count(old)
    if n != 1:
        sys.exit('edit-0116: %s: anchor found %d times: %r' % (F[key], n, old[:80]))
    src[key] = src[key].replace(old, new)


# ---- debayer.h: the hook (default no-op: DebayerCpu/DebayerEgl ignore it)
sub('d', '\tvirtual void setAfWindow([[maybe_unused]] const Rectangle &window) {}\n',
    '\tvirtual void setAfWindow([[maybe_unused]] const Rectangle &window) {}\n'
    '\t/* A6L camera-iq 0116: quality of the next process() calls: 0 preview, 1 video record, 2 full (still) */\n'
    '\tvirtual void setA6lFrameQuality([[maybe_unused]] unsigned int level) {}\n')

# ---- debayer_hwisp.h
sub('h', '\tvoid setAfWindow(const Rectangle &window) override { stats_->setAfWindow(window); }\t/* A6L camera-iq 0109 */\n',
    '\tvoid setAfWindow(const Rectangle &window) override { stats_->setAfWindow(window); }\t/* A6L camera-iq 0109 */\n'
    '\tvoid setA6lFrameQuality(unsigned int level) override { frameQuality_ = level; }\t/* A6L camera-iq 0116 */\n')
sub('h', '\tint controlsNr_ = -1;\n\tint controlsBpc_ = -1;\n',
    '\tint controlsNr_ = -1;\n\tint controlsBpc_ = -1;\n'
    '\t/* A6L camera-iq 0116: preview-only frames skip the luma detail pass and the second chroma pass */\n'
    '\tunsigned int frameQuality_ = 2;\t/* level of the next frames (SoftwareIsp): 0 preview, 1 video, 2 full */\n'
    '\tint lightMode_ = 1;\t\t/* persist.vendor.a6l.hwisp.light: 0 never, 1 preview frames, 2 preview + video */\n'
    '\tunsigned int lightFrames_ = 0;\n'
    '\tunsigned int fullFrames_ = 0;\n'
    '\tunsigned int qualityLogs_ = 0;\n'
    '\tint lastLight_ = -1;\n')

# ---- debayer_hwisp.cpp: noise histogram of one row without the enhancer
sub('c', 'int openSubdevByName(const std::string &name)\n',
    '/*\n'
    ' * A6L 0116: the fine-band noise histogram a6lDetailBand() collects on row y (callers: y % 8 == 0), without the\n'
    ' * enhancer: |16 c - B3| (Q4, clipped to 255) on columns x % 4 == 0, rows and columns replicated at the plane edges\n'
    ' * as there. Same bins as the detail pass (host test cam/host-0116), so light frames keep the noise estimate current.\n'
    ' */\n'
    'void a6lNoiseHistRow(const uint8_t *src, size_t stride, unsigned int w, unsigned int h, unsigned int y,\n'
    '\t\t     uint32_t *hist)\n'
    '{\n'
    '\tconst uint8_t *r3 = src + static_cast<size_t>(y > 0 ? y - 1 : 0) * stride;\n'
    '\tconst uint8_t *r4 = src + static_cast<size_t>(y) * stride;\n'
    '\tconst uint8_t *r5 = src + static_cast<size_t>(y + 1 < h ? y + 1 : h - 1) * stride;\n'
    '\tconst int last = static_cast<int>(w) - 1;\n'
    '\tauto v3 = [&](int x) {\n'
    '\t\tconst int cx = std::clamp(x, 0, last);\n'
    '\t\treturn r3[cx] + 2 * r4[cx] + r5[cx];\n'
    '\t};\n'
    '\tfor (unsigned int x = 0; x < w; x += 4) {\n'
    '\t\tconst int xi = static_cast<int>(x);\n'
    '\t\tconst int b3 = v3(xi - 1) + 2 * v3(xi) + v3(xi + 1);\n'
    '\t\tconst int d = 16 * r4[x] - b3;\n'
    '\t\thist[std::min(d >= 0 ? d : -d, 255)]++;\n'
    '\t}\n'
    '}\n'
    '\n'
    'int openSubdevByName(const std::string &name)\n')

# configure(): knob, reset
sub('c', '\tcnrScale_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_CNR", "persist.vendor.a6l.hwisp.cnr", 100), 0, 200);\n',
    '\tcnrScale_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_CNR", "persist.vendor.a6l.hwisp.cnr", 100), 0, 200);\n'
    '\t/* A6L 0116 */\n'
    '\tlightMode_ = std::clamp(a6lKnob("LIBCAMERA_A6L_HWISP_LIGHT", "persist.vendor.a6l.hwisp.light", 1), 0, 2);\n'
    '\tframeQuality_ = 2;\n'
    '\tlightFrames_ = 0;\n'
    '\tfullFrames_ = 0;\n'
    '\tqualityLogs_ = 0;\n'
    '\tlastLight_ = -1;\n'
    '\tLOG(Debayer, Info) << "A6L_HWISP: 0116 light frames ("\n'
    '\t\t\t   << (lightMode_ == 0 ? "off" : lightMode_ == 1 ? "preview" : "preview + video")\n'
    '\t\t\t   << "): no luma detail pass, no second chroma pass";\n')

# process(): decide light, log transitions
sub('c', '\t/* A6L 0107: luma sharpening strength from the analogue gain */\n',
    '\t/*\n'
    '\t * A6L 0116: preview-only frames (HAL hint, controls::Sharpness -> SoftwareIsp -> setA6lFrameQuality()) are only\n'
    '\t * shown downscaled: copy the luma plane and skip the second chroma pass. Stills (JPEG requests) stay full.\n'
    '\t */\n'
    '\tconst bool light = (lightMode_ >= 1 && frameQuality_ == 0) || (lightMode_ >= 2 && frameQuality_ == 1);\n'
    '\tif (light)\n'
    '\t\tlightFrames_++;\n'
    '\telse\n'
    '\t\tfullFrames_++;\n'
    '\tif (static_cast<int>(light) != lastLight_) {\n'
    '\t\tif (qualityLogs_ < 24) {\n'
    '\t\t\tqualityLogs_++;\n'
    '\t\t\tLOG(Debayer, Info) << "A6L_HWISP: 0116 frame " << frame << " seq " << seq\n'
    '\t\t\t\t\t   << (light ? " light (preview)" : " full") << " (hint " << frameQuality_ << ")";\n'
    '\t\t}\n'
    '\t\tlastLight_ = light;\n'
    '\t}\n'
    '\t/* A6L 0107: luma sharpening strength from the analogue gain */\n')

sub('c', '\tif (chroma && cnrScale_ > 0 && uvRows >= 16 && w >= 32) {\n',
    '\tif (chroma && cnrScale_ > 0 && uvRows >= 16 && w >= 32 && !light) {\t/* A6L 0116: not on light frames */\n')

sub('c', '\t\tif (useDetail) {\n'
         '\t\t\tif (detail.a2 > 0 || detail.k2 > 0)\n',
    '\t\tif (useDetail && !light) {\n'
    '\t\t\tif (detail.a2 > 0 || detail.k2 > 0)\n')
sub('c', '\t\tfor (unsigned int y = y0; y < y1 && !useDetail; y++) {\n'
         '\t\t\tconst uint8_t *c = srcY + static_cast<size_t>(y) * inputStride_;\n'
         '\t\t\tif (sharpQ8 <= 0 || y == 0 || y + 1 >= h || w < 3) {\n'
         '\t\t\t\tmemcpy(dstY + y * outStride, c, w);\n'
         '\t\t\t\tcontinue;\n'
         '\t\t\t}\n',
    '\t\tfor (unsigned int y = y0; y < y1 && (!useDetail || light); y++) {\n'
    '\t\t\tconst uint8_t *c = srcY + static_cast<size_t>(y) * inputStride_;\n'
    '\t\t\tif (light || sharpQ8 <= 0 || y == 0 || y + 1 >= h || w < 3) {\n'
    '\t\t\t\tmemcpy(dstY + y * outStride, c, w);\n'
    '\t\t\t\tif (hist && (y & 7) == 0)\n'
    '\t\t\t\t\ta6lNoiseHistRow(srcY, inputStride_, w, h, y, hist);\t/* A6L 0116: light frame */\n'
    '\t\t\t\tcontinue;\n'
    '\t\t\t}\n')

# stop(): summary
sub('c', '\tLOG(Debayer, Info) << "A6L_HWISP: stop after " << frames_ << " frames";\n',
    '\tLOG(Debayer, Info) << "A6L_HWISP: stop after " << frames_ << " frames";\n'
    '\tLOG(Debayer, Info) << "A6L_HWISP: 0116 frames full " << fullFrames_ << " light " << lightFrames_;\n')

# ---- SoftwareIsp
sub('sih', '\tstd::deque<std::pair<uint32_t, Rectangle>> afChanges_;\t/* (first frame, window) */\n',
    '\tstd::deque<std::pair<uint32_t, Rectangle>> afChanges_;\t/* (first frame, window) */\n'
    '\t/* A6L camera-iq 0116: frame quality hint (controls::Sharpness from the HAL): 0 preview, 1 video, 2 full */\n'
    '\tunsigned int qualityQueued_ = 2;\t/* level of the last queued request */\n'
    '\tunsigned int qualityCurrent_ = 2;\t/* level of the frame being processed */\n'
    '\tunsigned int qualityApplied_ = 2;\t/* last level sent to the debayer */\n'
    '\tstd::deque<std::pair<uint32_t, unsigned int>> qualityChanges_;\t/* (first frame, level) */\n')

sub('si', '\tipa_->queueRequest(frame, controls);\n}\n',
    '\t/* A6L camera-iq 0116: per-request quality hint, sticky like the AF window */\n'
    '\tif (const auto sharp = controls.get(controls::Sharpness)) {\n'
    '\t\tconst unsigned int q = *sharp < 0.25f ? 0 : *sharp < 0.75f ? 1 : 2;\n'
    '\t\tif (q != qualityQueued_) {\n'
    '\t\t\tqualityQueued_ = q;\n'
    '\t\t\tqualityChanges_.emplace_back(frame, q);\n'
    '\t\t}\n'
    '\t}\n'
    '\n'
    '\tipa_->queueRequest(frame, controls);\n}\n')

sub('si', '\tdebayer_->invokeMethod(&Debayer::process, ConnectionTypeQueued,\n'
          '\t\t\t       job.frame, job.input, job.output, debayerParams_);\n',
    '\t/* A6L camera-iq 0116: quality level of this frame, queued before its process() (same thread, in order) */\n'
    '\twhile (!qualityChanges_.empty() && qualityChanges_.front().first <= job.frame) {\n'
    '\t\tqualityCurrent_ = qualityChanges_.front().second;\n'
    '\t\tqualityChanges_.pop_front();\n'
    '\t}\n'
    '\tif (qualityCurrent_ != qualityApplied_) {\n'
    '\t\tqualityApplied_ = qualityCurrent_;\n'
    '\t\tdebayer_->invokeMethod(&Debayer::setA6lFrameQuality, ConnectionTypeQueued, qualityApplied_);\n'
    '\t}\n'
    '\tdebayer_->invokeMethod(&Debayer::process, ConnectionTypeQueued,\n'
    '\t\t\t       job.frame, job.input, job.output, debayerParams_);\n')

sub('si', '\tret = debayer_->invokeMethod(&Debayer::start, ConnectionTypeBlocking);\n',
    '\t/* A6L camera-iq 0116: every session starts at full quality on both sides (a HAL flush restarts without configure) */\n'
    '\tqualityQueued_ = qualityCurrent_ = qualityApplied_ = 2;\n'
    '\tqualityChanges_.clear();\n'
    '\tdebayer_->invokeMethod(&Debayer::setA6lFrameQuality, ConnectionTypeBlocking, 2U);\n'
    '\tret = debayer_->invokeMethod(&Debayer::start, ConnectionTypeBlocking);\n')

sub('si', '\tafChanges_.clear();\n\n\tfor (auto buffer : queuedOutputBuffers_) {\n',
    '\tafChanges_.clear();\n\tqualityChanges_.clear();\t/* A6L camera-iq 0116 */\n\n'
    '\tfor (auto buffer : queuedOutputBuffers_) {\n')

# ---- simple pipeline: list the hint control on the hw-ISP cameras
sub('sp', '\t\t\tdata->a6lTiming_ = { true, pixelRate, lineLength, static_cast<int64_t>(format.size.height) };\n',
    '\t\t\tdata->a6lTiming_ = { true, pixelRate, lineLength, static_cast<int64_t>(format.size.height) };\n'
    '\t\t\t/* A6L camera-iq 0116: per-request quality hint from the Android HAL (0 preview, 0.5 video, 1 still) */\n'
    '\t\t\tcontrols.insert_or_assign(&controls::Sharpness, ControlInfo(0.0f, 1.0f, 1.0f));\n')

# ---- HAL: set the hint on every request
sub('hal', '\tdescriptor->a6lAfTriggered_ = afTriggered_;\n\tif (!settings.isValid())\n\t\treturn 0;\n',
    '\tdescriptor->a6lAfTriggered_ = afTriggered_;\n'
    '\n'
    '\t/*\n'
    '\t * A6L camera-iq 0116: frame quality hint for the hw-ISP debayer (only on cameras that list controls::Sharpness):\n'
    '\t * 1.0 = full (a JPEG buffer in the request, a buffer of any non-PRIVATE stream such as a YUV_420_888 ImageReader\n'
    '\t * the app may encode itself, or any intent but PREVIEW / VIDEO_RECORD, or no intent), 0.5 = video (VIDEO_RECORD\n'
    '\t * intent or a video-encoder stream buffer), 0.0 = preview-only request (PRIVATE display buffers only). Preview\n'
    '\t * and JPEG share one libcamera stream (0104), so this is the only way the debayer can tell the frame that feeds\n'
    '\t * a still.\n'
    '\t */\n'
    '\tif (camera_->controls().count(&controls::Sharpness)) {\n'
    '\t\tbool full = false, encoder = false;\n'
    '\t\tfor (const auto &buffer : descriptor->buffers_) {\n'
    '\t\t\tconst camera3_stream_t *s = buffer.stream ? buffer.stream->camera3Stream() : nullptr;\n'
    '\t\t\tif (!s)\n'
    '\t\t\t\tcontinue;\n'
    '\t\t\tfull |= s->format != HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED;\t/* BLOB (JPEG), YUV_420_888, RAW */\n'
    '\t\t\tencoder |= (s->usage & GRALLOC_USAGE_HW_VIDEO_ENCODER) != 0;\n'
    '\t\t}\n'
    '\t\tfloat quality = 1.0f;\n'
    '\t\tcamera_metadata_ro_entry_t intent;\n'
    '\t\tif (!full && settings.isValid() &&\n'
    '\t\t    settings.getEntry(ANDROID_CONTROL_CAPTURE_INTENT, &intent) && intent.count) {\n'
    '\t\t\tif (intent.data.u8[0] == ANDROID_CONTROL_CAPTURE_INTENT_PREVIEW)\n'
    '\t\t\t\tquality = encoder ? 0.5f : 0.0f;\n'
    '\t\t\telse if (intent.data.u8[0] == ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_RECORD)\n'
    '\t\t\t\tquality = 0.5f;\n'
    '\t\t}\n'
    '\t\tdescriptor->request_->controls().set(controls::Sharpness, quality);\n'
    '\t}\n'
    '\n'
    '\tif (!settings.isValid())\n'
    '\t\treturn 0;\n')

for k, v in F.items():
    open(v, 'w').write(src[k])
print('edit-0116: 7 files edited')
