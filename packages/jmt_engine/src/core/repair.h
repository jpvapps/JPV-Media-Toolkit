#pragma once
#include "common.h"

namespace jmt {

/// Non-destructive repair. Analyses first, picks the least invasive strategy
/// (or the one requested), writes a new file, validates it by decoding it
/// completely, and reports every step. Never modifies the original.
/// request: {input, output, strategy: auto|remux|header|rawstream|wav|mp3|
///   reference|reencode|deobfuscate, reference?, container?, dropDamaged
///   (default true), frameRate (raw streams), wav: {sampleRate, channels,
///   bits, dataOffset}}
json runRepair(Job& job, const json& request);

/// The strategy the analysis recommends (without repairing).
json recommendStrategy(const std::string& path);

/// Lower-level steps, also used by recovery.
json salvageRemux(Job& job, const std::string& in, const std::string& part, const std::string& muxer, const json& opts, double progBase,
                  double progSpan);

}  // namespace jmt
