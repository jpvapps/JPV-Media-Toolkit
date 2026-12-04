#pragma once
#include "common.h"

namespace jmt {

/// Full technical report of a media file, from its contents (not the
/// extension): format, every stream (video / audio / subtitle / data /
/// attachment), rotation, colour, HDR, spherical metadata, chapters, tags,
/// encoder, plus a quick structural scan (first packets, timestamps).
/// Always returns JSON; {"ok": false, "error": ...} when unreadable.
json inspectMedia(const std::string& path, bool scanPackets = true);

/// Beginner summary lines for an inspection result.
json summarize(const json& report);

}  // namespace jmt
