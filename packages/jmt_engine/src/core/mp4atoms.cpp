#include "mp4atoms.h"

#include <algorithm>
#include <cstring>
#include <set>

namespace jmt {

static const std::set<std::string>& topTypes() {
  static const std::set<std::string> s = {"ftyp", "moov", "mdat", "moof", "mfra", "free", "skip", "wide", "uuid", "meta", "pnot", "sidx", "styp", "pdin", "junk", "prfl", "emsg", "PICT"};
  return s;
}
static const std::set<std::string>& containerTypes() {
  static const std::set<std::string> s = {"moov", "trak", "mdia", "minf", "stbl", "edts", "dinf", "udta", "moof", "traf", "mvex", "mfra", "sinf", "schi", "tref", "gmhd"};
  return s;
}

static bool printable4(const uint8_t* p) {
  for (int i = 0; i < 4; ++i)
    if (!((p[i] >= 'a' && p[i] <= 'z') || (p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= '0' && p[i] <= '9') || p[i] == ' ' || p[i] == 0xA9)) return false;
  return true;
}

static bool readHeader(FileReader& fr, int64_t off, int64_t limit, Box& b) {
  uint8_t h[16];
  if (off + 8 > limit || fr.read(off, h, 8) != 8) return false;
  if (!printable4(h + 4)) return false;
  b.type.assign((const char*)h + 4, 4);
  b.offset = off;
  uint64_t sz = (uint64_t)h[0] << 24 | (uint64_t)h[1] << 16 | (uint64_t)h[2] << 8 | h[3];
  b.headerSize = 8;
  if (sz == 1) {
    if (off + 16 > limit || fr.read(off + 8, h + 8, 8) != 8) return false;
    sz = 0;
    for (int i = 8; i < 16; ++i) sz = sz << 8 | h[i];
    b.headerSize = 16;
    if (sz < 16) return false;
  } else if (sz == 0) {
    sz = (uint64_t)(limit - off);  // extends to the end
  } else if (sz < 8) {
    return false;
  }
  b.size = (int64_t)sz;
  b.truncated = off + b.size > limit;
  return true;
}

static void parseChildren(FileReader& fr, Box& parent, int64_t limit, int depth, int& budget) {
  if (depth > 12 || budget <= 0) return;
  int64_t start = parent.offset + parent.headerSize;
  int64_t end = std::min(parent.offset + parent.size, limit);
  if (parent.type == "meta") {
    // ISO 'meta' is a full box (4 bytes version / flags); QuickTime's is not
    Box probe;
    if (!readHeader(fr, start, end, probe)) start += 4;
  }
  int64_t off = start;
  while (off + 8 <= end && budget-- > 0) {
    Box c;
    if (!readHeader(fr, off, end, c)) break;
    if (containerTypes().count(c.type) || c.type == "meta") parseChildren(fr, c, std::min(end, c.offset + c.size), depth + 1, budget);
    int64_t next = c.offset + c.size;
    parent.children.push_back(std::move(c));
    if (next <= off) break;
    off = next;
  }
}

std::vector<Box> findBoxes(const std::string& path, const std::vector<std::string>& types, int maxHits) {
  std::vector<Box> out;
  FileReader fr(path);
  if (!fr.ok()) return out;
  std::set<std::string> want(types.begin(), types.end());
  const size_t chunk = 4 << 20;
  std::vector<uint8_t> buf(chunk + 16);
  for (int64_t pos = 0; pos < fr.size() && (int)out.size() < maxHits; pos += chunk) {
    size_t n = fr.read(pos, buf.data(), chunk + 16);
    if (n < 8) break;
    for (size_t i = 0; i + 8 <= n && i < chunk; ++i) {
      if (!want.count(std::string((const char*)buf.data() + i + 4, 4))) continue;
      Box b;
      if (readHeader(fr, pos + (int64_t)i, fr.size(), b) && (b.size >= 16 || b.type == "mdat" || b.type == "free")) {
        if (b.type == "moov") {
          int budget = 20000;
          parseChildren(fr, b, std::min(fr.size(), b.offset + b.size), 1, budget);
          bool hasMvhd = false;
          for (auto& c : b.children) hasMvhd |= c.type == "mvhd" || c.type == "trak";
          if (!hasMvhd) continue;  // the bytes 'moov' inside media data, not a real box
        }
        out.push_back(b);
        if ((int)out.size() >= maxHits) break;
      }
    }
  }
  return out;
}

Mp4Layout parseMp4(const std::string& path, bool scanIfDamaged) {
  Mp4Layout L;
  FileReader fr(path);
  if (!fr.ok()) {
    L.issues.push_back("The file cannot be opened.");
    return L;
  }
  L.fileSize = fr.size();
  int64_t off = 0;
  Box first;
  if (!readHeader(fr, 0, L.fileSize, first) || !topTypes().count(first.type)) {
    if (!scanIfDamaged) return L;
    // damaged start: look for the first plausible top-level box
    auto hits = findBoxes(path, {"ftyp", "moov", "mdat", "free", "wide", "moof"}, 8);
    if (hits.empty()) return L;
    off = hits.front().offset;
    for (auto& h : hits) off = std::min(off, h.offset);
    L.firstValidBox = off;
    L.issues.push_back("The file does not start with a valid MP4/MOV box; the first valid box is at byte " + std::to_string(off) + " (damaged or overwritten header).");
  }
  int budget = 50000;
  int guard = 0;
  while (off + 8 <= L.fileSize && guard++ < 10000) {
    Box b;
    if (!readHeader(fr, off, L.fileSize, b) || !topTypes().count(b.type)) {
      L.issues.push_back("Unreadable data at byte " + std::to_string(off) + " where the next box was expected (" + std::to_string(L.fileSize - off) + " bytes).");
      break;
    }
    if (containerTypes().count(b.type) || b.type == "meta") parseChildren(fr, b, std::min(L.fileSize, b.offset + b.size), 1, budget);
    if (b.type == "ftyp" && L.ftyp < 0) L.ftyp = b.offset;
    if (b.type == "moov" && L.moov < 0) {
      L.moov = b.offset;
      bool mvhd = false, trak = false;
      for (auto& c : b.children) {
        mvhd |= c.type == "mvhd";
        trak |= c.type == "trak";
      }
      L.moovComplete = mvhd && trak && !b.truncated;
      if (!L.moovComplete) L.issues.push_back(b.truncated ? "The 'moov' index box is cut off (the file ends inside it)." : "The 'moov' index box is incomplete (no movie header or no tracks).");
    }
    if (b.type == "mdat" && L.mdat < 0) {
      L.mdat = b.offset;
      L.mdatData = b.offset + b.headerSize;
      L.mdatEnd = std::min(L.fileSize, b.offset + b.size);
      if (b.truncated) L.issues.push_back("The 'mdat' media box declares " + std::to_string(b.size) + " bytes but only " + std::to_string(L.fileSize - b.offset) + " are present (file truncated).");
    }
    if (b.type == "moof") {
      L.fragmented = true;
      if (L.moof < 0) L.moof = b.offset;
    }
    int64_t next = b.offset + b.size;
    L.top.push_back(std::move(b));
    if (next <= off) break;
    off = next;
  }
  L.isoLike = !L.top.empty();
  if (L.isoLike) {
    if (L.ftyp < 0) L.issues.push_back("No 'ftyp' file-type box (old QuickTime files may omit it; most players accept that).");
    if (L.moov < 0 && !L.fragmented) {
      auto later = findBoxes(path, {"moov"}, 1);
      if (!later.empty()) {
        L.issues.push_back("A 'moov' index exists at byte " + std::to_string(later[0].offset) + " but is not reachable through the box chain.");
      } else {
        L.issues.push_back("No 'moov' index box: the recording was probably not finalised (battery, crash, interrupted transfer).");
      }
    }
    if (L.mdat < 0 && !L.fragmented) L.issues.push_back("No 'mdat' media data box.");
    if (L.moov > L.mdat && L.mdat >= 0 && L.moov >= 0) L.issues.push_back("Note: the index ('moov') is after the media data (normal for many cameras; not an error).");
  }
  return L;
}

Box findOrphanMoov(const std::string& path, const Mp4Layout& L) {
  Box out;
  out.offset = -1;
  FileReader fr(path);
  if (!fr.ok()) return out;
  // search the damaged region (and a little beyond) for a movie header box
  int64_t limit = std::min<int64_t>(fr.size(), (L.firstValidBox > 0 ? L.firstValidBox : 0) + (64 << 20));
  auto buf = fr.bytes(0, (size_t)limit);
  for (size_t i = 4; i + 8 <= buf.size(); ++i) {
    if (std::memcmp(buf.data() + i, "mvhd", 4) != 0 || i < 12) continue;
    int64_t mv = (int64_t)i - 4;  // box start of 'mvhd'
    uint32_t sz = (uint32_t)buf[mv] << 24 | (uint32_t)buf[mv + 1] << 16 | (uint32_t)buf[mv + 2] << 8 | buf[mv + 3];
    if (sz != 108 && sz != 120) continue;  // version 0 / 1 movie header sizes
    int64_t start = mv - 8;
    // the index ends at the next valid top-level box (or the end of the file)
    int64_t end = fr.size();
    for (auto& b : L.top)
      if (b.offset > mv && b.offset < end) end = b.offset;
    Box cand;
    cand.type = "moov";
    cand.offset = start;
    cand.size = end - start;
    cand.headerSize = 8;
    int budget = 20000;
    parseChildren(fr, cand, end, 1, budget);
    bool hasMvhd = false, hasTrak = false;
    int64_t covered = start + 8;
    for (auto& c : cand.children) {
      hasMvhd |= c.type == "mvhd";
      hasTrak |= c.type == "trak";
      covered = c.offset + c.size;
    }
    if (hasMvhd && hasTrak && covered == end) return cand;
  }
  return out;
}

static json boxJson(const Box& b, int depth, int maxDepth, int& count) {
  json j = {{"type", b.type}, {"offset", b.offset}, {"size", b.size}};
  if (b.truncated) j["truncated"] = true;
  if (!b.children.empty() && depth < maxDepth) {
    json c = json::array();
    for (auto& x : b.children) {
      if (++count > 400) break;
      c.push_back(boxJson(x, depth + 1, maxDepth, count));
    }
    j["children"] = c;
  }
  return j;
}

json mp4Report(const Mp4Layout& l, int maxDepth) {
  json j;
  j["isoLike"] = l.isoLike;
  j["fileSize"] = l.fileSize;
  json boxes = json::array();
  int count = 0;
  for (auto& b : l.top) {
    if (++count > 400) break;
    boxes.push_back(boxJson(b, 1, maxDepth, count));
  }
  j["boxes"] = boxes;
  j["issues"] = l.issues;
  j["ftyp"] = l.ftyp;
  j["moov"] = l.moov;
  j["mdat"] = l.mdat;
  j["moovComplete"] = l.moovComplete;
  j["fragmented"] = l.fragmented;
  j["firstValidBox"] = l.firstValidBox;
  return j;
}

}  // namespace jmt
