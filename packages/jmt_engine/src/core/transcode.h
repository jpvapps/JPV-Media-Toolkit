// Conversion / compression / remux / extraction pipeline.
#pragma once
#include "common.h"

namespace jmt {

/// Bitrate / resolution plan for a conversion (also used for size estimates
/// in the interface). Target-size budget, adaptive audio, automatic
/// resolution and feasibility follow JPV Video Editor 1.1.0 (planExport),
/// with the dance-compression priorities added.
/// request: {duration, srcWidth, srcHeight, fps, videoCodec, quality,
///   motion (0..1), audio, video, autoResolution, allowUpscale, height,
///   audioBitrate, targetMB, priority: balanced|size|video|audio,
///   allowFrameRateReduction}
json planConversion(const json& request);

/// Motion (0..1) and brightness (0..1) of a video, measured by decoding
/// pairs of consecutive frames at `samples` points (small luma images).
json analyzeVideo(const std::string& path, int samples, const std::atomic<bool>* cancel = nullptr);

/// Checks an output file: readable, expected streams / codecs / size /
/// duration, every packet decodable, audio-video end difference.
/// expect: {video, audio, width, height, videoCodec, audioCodec, duration,
///   maxBytes, fullDecode (default true), format}
json validateOutput(const std::string& path, const json& expect, Job* job = nullptr, double progBase = 0, double progSpan = 0);

/// Runs a conversion job (see docs/ENGINE_API.md for the request).
json runTranscode(Job& job, const json& request);

}  // namespace jmt
