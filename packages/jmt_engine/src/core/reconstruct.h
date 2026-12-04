// Reference-assisted reconstruction of MP4 / MOV recordings whose index
// ('moov') is missing - interrupted recordings (battery, crash, storage full).
// Original implementation for JPV Media Toolkit (no third-party recovery code).
#pragma once
#include "common.h"

namespace jmt {

/// request: {input (damaged), reference (healthy file from the same device),
///   output, container ("mp4" | "mkv" | "mov"), audioCodec ("aac" default)}
/// Video samples are copied bit-exactly; audio is decoded from the
/// recovered chunks and re-encoded (its frame boundaries are not stored
/// without the index). The result is decoded completely before it is saved.
json runReconstruct(Job& job, const json& request);

/// Compatibility of a reference with a damaged file (codec, resolution,
/// stream layout) - shown before the reconstruction starts.
json compareReference(const std::string& damaged, const std::string& reference);

#ifdef JMT_TEST_INTERNALS
json testH264OverlappingIdr(const std::string& fixture);
json testH264ForeignSliceBoundary(const std::string& source, const std::string& scratch);
#endif

}  // namespace jmt
