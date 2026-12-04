#pragma once
#include "common.h"

namespace jmt {

/// RGBA frame (straight alpha) at time t, fitted into maxW x maxH, display
/// rotation applied. tolerant: also works on damaged files / raw streams.
/// Returns 0 on success.
int frameRGBA(const std::string& path, double t, int maxW, int maxH, std::vector<uint8_t>& out, int& w, int& h, bool tolerant,
              double* actualTime = nullptr);

/// Frame-accurate stepping for previews: the frame after / before time t.
/// Returns {t, ok} where t is the timestamp of the shown frame.
json frameStep(const std::string& path, double t, int direction);

/// Exports decoded frames as image files (PNG / JPEG) into a folder.
/// request: {input, outputDir, prefix, format: png|jpg, interval (s, 0 = every frame),
///   from, to, maxFrames, maxWidth, tolerant}
json runExportFrames(Job& job, const json& request);

/// Saves embedded pictures (cover art streams, JPEG thumbnails inside the file).
json exportEmbeddedImages(Job& job, const std::string& input, const std::string& dir, const std::string& prefix);

/// Next free file name: dir/stem.ext, dir/stem_01.ext, ... (never an existing file).
std::string uniquePath(const std::string& dir, const std::string& stem, const std::string& ext, bool numberFirst = false);

}  // namespace jmt
