// ISO-BMFF (MP4 / MOV / 3GP / M4A) structure analysis. Bounded, read-only,
// tolerant of damaged files: every size is checked against the file size and
// recursion depth / box counts are limited.
#pragma once
#include "common.h"

namespace jmt {

struct Box {
  std::string type;
  int64_t offset = 0;      // absolute file offset of the box header
  int64_t size = 0;        // declared size (to end of file when 0)
  int headerSize = 8;
  bool truncated = false;  // declared size reaches beyond the end of the file
  std::vector<Box> children;
};

struct Mp4Layout {
  bool isoLike = false;   // at least one plausible top-level box
  std::vector<Box> top;   // top-level boxes in file order
  json issues = json::array();
  int64_t fileSize = 0;
  int64_t ftyp = -1, moov = -1, mdat = -1, moof = -1;
  int64_t mdatData = -1, mdatEnd = -1;  // payload range of the first mdat
  bool moovComplete = false;
  bool fragmented = false;
  int64_t firstValidBox = -1;  // when the file start is damaged
};

/// Parses top-level boxes (and the moov tree). If the start of the file is not
/// a valid box, scans forward (bounded) for the first valid top-level box.
Mp4Layout parseMp4(const std::string& path, bool scanIfDamaged = true);

/// JSON description: box tree (limited), issues, offsets.
json mp4Report(const Mp4Layout& l, int maxDepth = 6);

/// Searches the whole file (bounded chunk reads) for top-level boxes of the
/// given types with plausible headers, e.g. a 'moov' after a damaged header.
std::vector<Box> findBoxes(const std::string& path, const std::vector<std::string>& types, int maxHits);

/// When the 'moov' box header itself was destroyed but its contents survive:
/// finds the movie header ('mvhd') followed by track boxes and returns the
/// box the index must have been ({offset, size}; offset < 0 when not found).
Box findOrphanMoov(const std::string& path, const Mp4Layout& layout);

}  // namespace jmt
