#pragma once
#include "common.h"

namespace jmt {

/// One recognised structure in a file.
struct Finding {
  int64_t offset = 0;
  std::string kind;   // "signature", "mp4-atom", "ebml", "ts-sync", "annexb-nal", "avcc-nal", "mp3-frame", ...
  std::string name;   // human label
  std::string format; // media / archive / document / executable / encryption / ...
  int count = 1;      // repetitions supporting it
};

/// Shannon entropy (bits / byte, 0..8) and chi-square uniformity of a block.
struct EntropyStat {
  double entropy = 0, chi2 = 0;
  double zeroFraction = 0, printableFraction = 0;
};
EntropyStat entropyOf(const uint8_t* d, size_t n);

/// Scans a byte buffer (taken at file offset `base`) for media structures.
/// Bounded work; returns findings with absolute offsets.
std::vector<Finding> scanStructures(const uint8_t* d, size_t n, int64_t base, int maxFindings = 200);

/// Magic-byte signature at the very start of a buffer ("" if none).
std::string signatureAt(const uint8_t* d, size_t n, std::string* format = nullptr, std::string* ext = nullptr);

/// Identifies a file from its contents. Never modifies or renames it.
/// Result: {classification, confidence (high|medium|low), title, evidence[],
/// signature, suggestedExtension, entropy{mean, min, max, profile[]},
/// structures[], media (probe result if FFmpeg reads it), nextSteps[]}
/// classification: media | damaged-media | non-media | compressed |
///   possibly-encrypted | obfuscated-media | partially-readable | unknown | empty
json identifyFile(const std::string& path, const std::atomic<bool>* cancel = nullptr);

/// XOR / header-obfuscation search on the first bytes: tries a single-byte
/// key and repeating keys (1..16 bytes) derived from typical media headers,
/// and keeps only keys confirmed by the following container structure.
/// Returns {found, keyHex, keyLength, coverage: "header"|"whole"|"unknown",
/// format, evidence[]} - no key is guessed without structural confirmation.
json detectXorObfuscation(const std::string& path);

/// Readable strings (ASCII / UTF-16LE, length >= minLen) in a region.
json readableStrings(const std::string& path, int64_t offset, int64_t length, int minLen, int maxCount);

}  // namespace jmt
