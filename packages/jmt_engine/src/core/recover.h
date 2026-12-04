#pragma once
#include "common.h"

namespace jmt {

/// Partial recovery when a complete repair is impossible.
/// request: {input, outputDir, baseName, export: ["video", "segments",
///   "audio", "frames", "thumbnails"], audioFormat (wav|flac|mp3|m4a),
///   frames: {interval, format, maxFrames}, minSegmentSeconds}
/// Exports only content that really decodes; the report lists the
/// unavailable sections. Nothing is generated to fill gaps.
json runRecover(Job& job, const json& request);

/// Video Decoder report: what can be read and decoded, separately for the
/// container, video, audio, timestamps and frames.
json runDecoderReport(Job& job, const json& request);

}  // namespace jmt
