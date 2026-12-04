#pragma once
#include "common.h"

namespace jmt {

/// Real capabilities of this FFmpeg build: containers (read / write), video
/// and audio codecs (decode / encode, software / hardware), hardware probes.
/// Nothing is assumed: every entry is looked up in the linked libraries and,
/// with probeHardware, hardware encoders are opened once to see if they work.
json capabilities(bool probeHardware);

/// Ordered encoder candidates for a codec family ("h264", "hevc", "vp9",
/// "av1", "mpeg4", "mjpeg", "mpeg2", "vp8" or an audio codec name).
/// hwMode: "auto" | "hardware" | "software".
std::vector<std::string> encoderCandidates(const std::string& codec, const std::string& hwMode);

bool isHardwareEncoder(const std::string& name);
std::string encoderFamily(const std::string& name);

/// Can `container` (muxer name) hold codec `codec` (AVCodecID name)?
bool containerSupports(const std::string& muxer, const std::string& codec);

/// Muxer name for a file extension / container label ("mp4", "mkv", ...).
std::string muxerForContainer(const std::string& container);

}  // namespace jmt
