#pragma once
#include "common.h"

namespace jmt {

/// Health check: container structure (MP4 boxes), demux + full decode of
/// every audio / video packet, timestamp continuity, truncation, duration,
/// audio-video alignment. Never writes anything.
/// Verdicts: healthy | playable-with-warnings | repair-possible |
///   partial-recovery-possible | unsupported-format | possibly-encrypted |
///   insufficient-data
/// request: {input, quick (bool), reference?}
json runHealthCheck(Job& job, const json& request);

/// Same analysis without a job (used by repair to choose a strategy).
json healthAnalysis(const std::string& path, bool quick, Job* job, double progBase, double progSpan);

}  // namespace jmt
