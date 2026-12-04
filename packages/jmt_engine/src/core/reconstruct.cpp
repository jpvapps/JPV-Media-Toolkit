#include "reconstruct.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

#include "mp4atoms.h"
#include "transcode.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

namespace jmt {

namespace {

// ------------------------------------------------------------------ bit reading
std::vector<uint8_t> toRbsp(const uint8_t* p, size_t n, size_t maxOut) {
  std::vector<uint8_t> o;
  o.reserve(std::min(n, maxOut));
  int zeros = 0;
  for (size_t i = 0; i < n && o.size() < maxOut; ++i) {
    if (zeros >= 2 && p[i] == 3) {
      zeros = 0;
      continue;
    }
    zeros = p[i] == 0 ? zeros + 1 : 0;
    o.push_back(p[i]);
  }
  return o;
}

struct Bits {
  const uint8_t* d;
  size_t n, pos = 0;
  bool ok = true;
  Bits(const std::vector<uint8_t>& v) : d(v.data()), n(v.size()) {}
  uint32_t u(int k) {
    uint32_t v = 0;
    for (int i = 0; i < k; ++i) {
      if (pos >= n * 8) {
        ok = false;
        return 0;
      }
      v = v << 1 | ((d[pos >> 3] >> (7 - (pos & 7))) & 1);
      ++pos;
    }
    return v;
  }
  uint32_t ue() {
    int lz = 0;
    while (u(1) == 0) {
      if (!ok || ++lz > 31) {
        ok = false;
        return 0;
      }
    }
    if (lz == 0) return 0;
    return ((1u << lz) - 1) + u(lz);
  }
  int32_t se() {
    uint32_t k = ue();
    return (k & 1) ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2);
  }
};

// ------------------------------------------------------------------ codec configuration
struct PpsInfo {
  bool cabac = false, bottomFieldPicOrder = false, weightedPred = false, redundantPicCnt = false, deblockCtrl = false;
  int weightedBipred = 0, numRefL0 = 1, numRefL1 = 1, initQp = 26;
};
struct VideoCfg {
  bool hevc = false;
  int nalLen = 4;
  std::set<uint32_t> ppsIds;
  std::map<uint32_t, PpsInfo> pps;
  int log2MaxFrameNum = 4;
  bool separateColour = false;
  bool spsOk = false, deepOk = false;
  int pocType = 0, log2MaxPocLsb = 4, chromaArrayType = 1;
  uint32_t picWidthMbs = 0, picHeightMapUnits = 0;
  bool singleSliceReference = false;
  bool frameMbsOnly = true, deltaPicOrderAlwaysZero = false;
  int tid = 1;  // HEVC temporal id (+1) used by the reference
};

void skipScalingList(Bits& b, int size) {
  int last = 8, next = 8;
  for (int j = 0; j < size; ++j) {
    if (next != 0) next = (last + b.se() + 256) % 256;
    last = next == 0 ? last : next;
  }
}

bool parseH264Sps(const uint8_t* nal, size_t n, VideoCfg& c) {
  auto r = toRbsp(nal + 1, n - 1, 256);
  Bits b(r);
  int profile = (int)b.u(8);
  b.u(8);
  b.u(8);
  b.ue();
  if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 || profile == 83 || profile == 86 || profile == 118 ||
      profile == 128 || profile == 138 || profile == 139 || profile == 134 || profile == 135) {
    uint32_t chroma = b.ue();
    if (chroma > 3) return false;
    if (chroma == 3) c.separateColour = b.u(1);
    c.chromaArrayType = c.separateColour ? 0 : (int)chroma;
    b.ue();
    b.ue();
    b.u(1);
    if (b.u(1)) {
      for (int i = 0; i < (chroma != 3 ? 8 : 12); ++i)
        if (b.u(1)) skipScalingList(b, i < 6 ? 16 : 64);
    }
  }
  uint32_t l = b.ue();
  if (!b.ok || l > 12) return false;
  c.log2MaxFrameNum = (int)l + 4;
  c.spsOk = true;
  // the rest of the SPS, for the deep slice-header check
  c.pocType = (int)b.ue();
  if (c.pocType == 0) {
    uint32_t l = b.ue();
    if (!b.ok || l > 12) return true;
    c.log2MaxPocLsb = (int)l + 4;
  } else if (c.pocType == 1) {
    c.deltaPicOrderAlwaysZero = b.u(1);
    b.se();
    b.se();
    uint32_t n = b.ue();
    if (n > 255) return true;
    for (uint32_t i = 0; i < n; ++i) b.se();
  }
  b.ue();    // max_num_ref_frames
  b.u(1);    // gaps_in_frame_num_value_allowed_flag
  uint32_t widthMinus1 = b.ue();
  uint32_t heightMinus1 = b.ue();
  if (!b.ok || widthMinus1 >= 65536 || heightMinus1 >= 65536) return true;
  c.picWidthMbs = widthMinus1 + 1;
  c.picHeightMapUnits = heightMinus1 + 1;
  c.frameMbsOnly = b.u(1);
  c.deepOk = b.ok && c.pocType <= 2;
  return true;
}

bool parseH264Pps(const uint8_t* nal, size_t n, VideoCfg& c) {
  auto r = toRbsp(nal + 1, n - 1, 64);
  Bits b(r);
  PpsInfo p;
  uint32_t id = b.ue();
  b.ue();  // seq_parameter_set_id
  p.cabac = b.u(1);
  p.bottomFieldPicOrder = b.u(1);
  uint32_t groups = b.ue();
  if (!b.ok || groups != 0) return b.ok;  // slice groups (FMO, Baseline only): no deep check
  p.numRefL0 = (int)b.ue() + 1;
  p.numRefL1 = (int)b.ue() + 1;
  p.weightedPred = b.u(1);
  p.weightedBipred = (int)b.u(2);
  p.initQp = 26 + b.se();
  b.se();  // pic_init_qs
  b.se();  // chroma_qp_index_offset
  p.deblockCtrl = b.u(1);
  b.u(1);  // constrained_intra_pred
  p.redundantPicCnt = b.u(1);
  if (b.ok) c.pps[id] = p;
  return b.ok;
}

bool parseAvcC(const uint8_t* d, size_t n, VideoCfg& c) {
  if (n < 7 || d[0] != 1) return false;
  c.hevc = false;
  c.nalLen = (d[4] & 3) + 1;
  size_t p = 5;
  int nsps = d[p++] & 0x1F;
  for (int i = 0; i < nsps && p + 2 <= n; ++i) {
    size_t l = (size_t)d[p] << 8 | d[p + 1];
    p += 2;
    if (p + l > n) return false;
    if (i == 0) parseH264Sps(d + p, l, c);
    p += l;
  }
  if (p >= n) return false;
  int npps = d[p++];
  for (int i = 0; i < npps && p + 2 <= n; ++i) {
    size_t l = (size_t)d[p] << 8 | d[p + 1];
    p += 2;
    if (p + l > n) return false;
    auto r = toRbsp(d + p + 1, l - 1, 16);
    Bits b(r);
    uint32_t id = b.ue();
    if (b.ok) c.ppsIds.insert(id);
    parseH264Pps(d + p, l, c);
    p += l;
  }
  return !c.ppsIds.empty();
}

// The first VCL NAL identifies a picture. Subsequent slices in the same
// access unit must describe that same picture (H.264 7.4.1.2.4). In particular,
// an apparent continuation in interleaved AAC must not become part of it.
struct PictureId {
  int frameNum = -1, nalType = 0, refIdc = 0;
  uint32_t pps = 0, idrPicId = 0, pocLsb = 0;
  int32_t deltaBottom = 0, delta0 = 0, delta1 = 0;
  bool field = false, bottom = false, valid = false;
};
PictureId pictureId(Bits b, const VideoCfg& c, const PpsInfo& p,
                    int frameNum, uint32_t pps, int nalType, int refIdc) {
  PictureId id;
  id.frameNum = frameNum;
  id.pps = pps;
  id.nalType = nalType;
  id.refIdc = refIdc;
  if (!c.frameMbsOnly) {
    id.field = b.u(1);
    if (id.field) id.bottom = b.u(1);
  }
  if (nalType == 5) id.idrPicId = b.ue();
  if (c.pocType == 0) {
    id.pocLsb = b.u(c.log2MaxPocLsb);
    if (p.bottomFieldPicOrder && !id.field) id.deltaBottom = b.se();
  } else if (c.pocType == 1 && !c.deltaPicOrderAlwaysZero) {
    id.delta0 = b.se();
    if (p.bottomFieldPicOrder && !id.field) id.delta1 = b.se();
  }
  id.valid = b.ok;
  return id;
}
bool samePicture(const PictureId& a, const PictureId& b) {
  return a.valid && b.valid && a.frameNum == b.frameNum && a.pps == b.pps &&
         a.field == b.field && a.bottom == b.bottom &&
         (a.refIdc == 0) == (b.refIdc == 0) && a.nalType == b.nalType &&
         a.idrPicId == b.idrPicId && a.pocLsb == b.pocLsb &&
         a.deltaBottom == b.deltaBottom && a.delta0 == b.delta0 && a.delta1 == b.delta1;
}

/// Deep H.264 slice-header check (ITU-T H.264 7.3.3): parses everything up
/// to the slice QP. Random bytes that happen to look like a NAL header fail
/// it almost always (invalid list modifications, marking operations, QP).
bool deepSliceOk(Bits& b, const VideoCfg& c, const PpsInfo& p, int nalType, int refIdc, uint32_t sliceType) {
  int st = (int)(sliceType % 5);  // 0 P, 1 B, 2 I, 3 SP, 4 SI
  bool field = !c.frameMbsOnly && b.u(1);
  if (field) b.u(1);  // bottom_field_flag
  if (nalType == 5) {
    if (b.ue() > 65535) return false;  // idr_pic_id
  }
  if (c.pocType == 0) {
    b.u(c.log2MaxPocLsb);
    if (p.bottomFieldPicOrder && !field) b.se();
  } else if (c.pocType == 1 && !c.deltaPicOrderAlwaysZero) {
    b.se();
    if (p.bottomFieldPicOrder && !field) b.se();
  }
  if (p.redundantPicCnt && b.ue() > 127) return false;
  if (st == 1) b.u(1);  // direct_spatial_mv_pred_flag
  int nL0 = p.numRefL0, nL1 = p.numRefL1;
  if (st == 0 || st == 3 || st == 1) {
    if (b.u(1)) {
      nL0 = (int)b.ue() + 1;
      if (st == 1) nL1 = (int)b.ue() + 1;
    }
    if (nL0 > 32 || nL1 > 32) return false;
  }
  // ref_pic_list_modification
  auto mods = [&]() {
    if (!b.u(1)) return true;
    for (int k = 0; k < 66; ++k) {
      uint32_t idc = b.ue();
      if (!b.ok || idc > 5) return false;
      if (idc == 3) return true;
      b.ue();
    }
    return false;
  };
  if (st != 2 && st != 4 && !mods()) return false;
  if (st == 1 && !mods()) return false;
  // pred_weight_table
  if ((p.weightedPred && (st == 0 || st == 3)) || (p.weightedBipred == 1 && st == 1)) {
    uint32_t lw = b.ue();
    if (lw > 7) return false;
    uint32_t cw = c.chromaArrayType != 0 ? b.ue() : 0;
    if (cw > 7) return false;
    auto table = [&](int n) {
      for (int i = 0; i < n; ++i) {
        if (b.u(1)) b.se(), b.se();
        if (c.chromaArrayType != 0 && b.u(1))
          for (int j = 0; j < 2; ++j) b.se(), b.se();
      }
    };
    table(nL0);
    if (st == 1) table(nL1);
  }
  // dec_ref_pic_marking
  if (refIdc != 0) {
    if (nalType == 5) {
      b.u(1);
      b.u(1);
    } else if (b.u(1)) {
      for (int k = 0; k < 66; ++k) {
        uint32_t op = b.ue();
        if (!b.ok || op > 6) return false;
        if (op == 0) break;
        if (op == 1 || op == 3) b.ue();
        if (op == 2) b.ue();
        if (op == 3 || op == 6) b.ue();
        if (op == 4) b.ue();
      }
    }
  }
  if (p.cabac && st != 2 && st != 4 && b.ue() > 2) return false;  // cabac_init_idc
  int qp = p.initQp + b.se();
  return b.ok && qp >= 0 && qp <= 51;
}

bool parseHvcC(const uint8_t* d, size_t n, VideoCfg& c) {
  if (n < 23) return false;
  c.hevc = true;
  c.nalLen = (d[21] & 3) + 1;
  size_t p = 23;
  int arrays = d[22];
  for (int a = 0; a < arrays && p + 3 <= n; ++a) {
    int type = d[p] & 0x3F;
    int cnt = d[p + 1] << 8 | d[p + 2];
    p += 3;
    for (int i = 0; i < cnt && p + 2 <= n; ++i) {
      size_t l = (size_t)d[p] << 8 | d[p + 1];
      p += 2;
      if (p + l > n) return false;
      if (type == 34 && l > 2) {
        auto r = toRbsp(d + p + 2, l - 2, 16);
        Bits b(r);
        uint32_t id = b.ue();
        if (b.ok) c.ppsIds.insert(id);
      }
      p += l;
    }
  }
  return !c.ppsIds.empty();
}

// ------------------------------------------------------------------ reference
struct RefInfo {
  AVCodecParameters* v = nullptr;
  AVCodecParameters* a = nullptr;
  AVRational vtb{1, 90000};
  AVRational fps{30, 1};
  bool hasB = false;
  int64_t maxSample = 0;
  int64_t medianAudioChunk = 0;
  double audioPerVideoBytes = 0;
  std::string vcodec, acodec;
  std::set<int> startTypes;  // NAL types that start samples in the reference
  ~RefInfo() {
    avcodec_parameters_free(&v);
    avcodec_parameters_free(&a);
  }
};

bool analyseReference(const std::string& path, RefInfo& R, VideoCfg& cfg, std::string& err) {
  AVFormatContext* f = nullptr;
  if (openInput(path, &f, err) < 0) {
    err = "The reference video cannot be read: " + err;
    return false;
  }
  int vs = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  int as = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  if (vs < 0) {
    avformat_close_input(&f);
    err = "The reference has no video stream.";
    return false;
  }
  AVStream* v = f->streams[vs];
  R.vcodec = avcodec_get_name(v->codecpar->codec_id);
  if (v->codecpar->codec_id != AV_CODEC_ID_H264 && v->codecpar->codec_id != AV_CODEC_ID_HEVC) {
    avformat_close_input(&f);
    err = "Reconstruction supports H.264 and H.265 recordings; the reference uses " + R.vcodec + ".";
    return false;
  }
  R.v = avcodec_parameters_alloc();
  avcodec_parameters_copy(R.v, v->codecpar);
  bool okCfg = v->codecpar->codec_id == AV_CODEC_ID_H264 ? parseAvcC(v->codecpar->extradata, v->codecpar->extradata_size, cfg)
                                                         : parseHvcC(v->codecpar->extradata, v->codecpar->extradata_size, cfg);
  if (!okCfg) {
    avformat_close_input(&f);
    err = "The reference video has no usable codec configuration (avcC / hvcC).";
    return false;
  }
  R.fps = v->avg_frame_rate.num > 0 ? v->avg_frame_rate : v->r_frame_rate;
  if (R.fps.num <= 0) R.fps = {30, 1};
  R.hasB = v->codecpar->video_delay > 0;
  if (as >= 0) {
    R.a = avcodec_parameters_alloc();
    avcodec_parameters_copy(R.a, f->streams[as]->codecpar);
    R.acodec = avcodec_get_name(f->streams[as]->codecpar->codec_id);
  }
  // sample layout from the reference index
  int nv = avformat_index_get_entries_count(v);
  std::vector<int64_t> sizes;
  for (int i = 0; i < nv; ++i) {
    const AVIndexEntry* e = avformat_index_get_entry(v, i);
    if (e) {
      sizes.push_back(e->size);
      R.maxSample = std::max<int64_t>(R.maxSample, e->size);
    }
  }
  int64_t vBytes = 0, aBytes = 0;
  for (auto s : sizes) vBytes += s;
  if (as >= 0) {
    AVStream* a = f->streams[as];
    int na = avformat_index_get_entries_count(a);
    std::vector<std::pair<int64_t, int>> ent;
    for (int i = 0; i < na; ++i) {
      const AVIndexEntry* e = avformat_index_get_entry(a, i);
      if (e) {
        ent.push_back({e->pos, e->size});
        aBytes += e->size;
      }
    }
    std::vector<int64_t> chunks;
    int64_t cur = 0, end = -1;
    for (auto& e : ent) {
      if (end >= 0 && e.first == end) cur += e.second;
      else {
        if (cur) chunks.push_back(cur);
        cur = e.second;
      }
      end = e.first + e.second;
    }
    if (cur) chunks.push_back(cur);
    if (!chunks.empty()) {
      std::sort(chunks.begin(), chunks.end());
      R.medianAudioChunk = chunks[chunks.size() / 2];
    }
  }
  R.audioPerVideoBytes = vBytes > 0 ? (double)aBytes / vBytes : 0;
  // which NAL types start samples (read the first 60 samples)
  AVPacket* pk = av_packet_alloc();
  int seen = 0;
  bool allSingleSlice = !cfg.hevc;
  while (seen < 60 && av_read_frame(f, pk) >= 0) {
    if (pk->stream_index == vs && pk->size > cfg.nalLen) {
      uint8_t h = pk->data[cfg.nalLen];
      R.startTypes.insert(cfg.hevc ? (h >> 1) & 0x3F : h & 0x1F);
      if (cfg.hevc && pk->size > cfg.nalLen + 1) cfg.tid = pk->data[cfg.nalLen + 1] & 7;
      if (allSingleSlice) {
        size_t pos = 0, count = 0;
        const size_t size = (size_t)pk->size;
        while (pos + (size_t)cfg.nalLen < size) {
          uint32_t len = 0;
          for (int k = 0; k < cfg.nalLen; ++k) len = (len << 8) | pk->data[pos + k];
          pos += cfg.nalLen;
          if (len == 0 || len > size - pos) break;
          int type = pk->data[pos] & 31;
          if (type == 1 || type == 5) ++count;
          pos += len;
        }
        if (pos != size || count != 1) allSingleSlice = false;
      }
      ++seen;
    }
    av_packet_unref(pk);
  }
  cfg.singleSliceReference = allSingleSlice && seen >= 30;
  av_packet_free(&pk);
  avformat_close_input(&f);
  return true;
}

// ------------------------------------------------------------------ scanner
struct Sample {
  int64_t off = 0, size = 0;
  bool key = false;
  bool viaSearch = false;  // found by searching after non-video bytes (not by following the previous frame)
  bool reference = false;  // H.264 nal_ref_idc of the first VCL NAL
};
struct Chunk {
  int64_t off = 0, size = 0;
};

class Scanner {
 public:
  Scanner(FileReader& fr, const VideoCfg& c, int64_t maxNal) : fr_(fr), c_(c), maxNal_(maxNal) {}

  struct AU {
    int64_t end = -1;
    bool key = false;
    int frameNum = -1;
    bool ref = false;
  };

  /// Parses one access unit at p. strict: frame_num must continue from the previous AU (H.264).
  AU parseAU(int64_t p, int64_t limit, bool strict) {
    AU au;
    bool vcl = false;
    PictureId firstPicture;
    uint32_t lastMb = 0;
    int nals = 0;
    int64_t q = p;
    while (q + c_.nalLen + 2 <= limit && nals < 600) {
      uint8_t h[40];
      size_t got = fr_.read(q, h, sizeof h);
      if (got < (size_t)c_.nalLen + 2) break;
      int64_t len = 0;
      for (int i = 0; i < c_.nalLen; ++i) len = len << 8 | h[i];
      if (len < 2 || len > maxNal_ || q + c_.nalLen + len > limit) break;
      const uint8_t* nh = h + c_.nalLen;
      int type;
      bool isVcl, isStartType;
      if (c_.hevc) {
        if (nh[0] & 0x80) break;
        type = (nh[0] >> 1) & 0x3F;
        int layer = ((nh[0] & 1) << 5) | (nh[1] >> 3), tid = nh[1] & 7;
        if (layer != 0 || tid == 0 || tid > 7) break;
        if (!(type <= 21 || (type >= 32 && type <= 40))) break;
        if ((type >= 10 && type <= 15)) break;  // reserved VCL types
        isVcl = type <= 21;
        isStartType = type == 35 || type == 32 || type == 33 || type == 34 || type == 39;
      } else {
        if (nh[0] & 0x80) break;
        type = nh[0] & 0x1F;
        int ref = (nh[0] >> 5) & 3;
        if (type == 0 || type > 21 || (type >= 13 && type <= 18) || type == 2 || type == 3 || type == 4) break;
        if ((type == 5 || type == 7 || type == 8) && ref == 0) break;
        if ((type == 6 || type == 9 || type == 10 || type == 11 || type == 12) && ref != 0) break;
        isVcl = type == 1 || type == 5;
        isStartType = type == 6 || type == 7 || type == 8 || type == 9;
      }
      // slice header check for VCL NALs
      bool firstSlice = false;
      int frameNum = -1;
      uint32_t firstMb = 0;
      PictureId pic;
      if (isVcl) {
        uint8_t deep[96];
        size_t dn = fr_.read(q + c_.nalLen, deep, std::min<int64_t>((int64_t)sizeof deep, len));
        const uint8_t* src = c_.hevc ? nh + 2 : deep + 1;
        size_t srcN = c_.hevc ? got - c_.nalLen - 2 : dn - 1;
        auto r = toRbsp(src, srcN, c_.hevc ? 24 : 90);
        Bits b(r);
        if (c_.hevc) {
          firstSlice = b.u(1);
          if (type >= 16 && type <= 23) b.u(1);
          uint32_t pps = b.ue();
          if (!b.ok || !c_.ppsIds.count(pps)) break;
        } else {
          firstMb = b.ue();
          uint32_t st = b.ue();
          uint32_t pps = b.ue();
          if (!b.ok || st > 9 || !c_.ppsIds.count(pps)) break;
          firstSlice = firstMb == 0;
          if (c_.separateColour) b.u(2);
          if (c_.spsOk) frameNum = (int)b.u(c_.log2MaxFrameNum);
          if (!b.ok) break;
          auto pit = c_.pps.find(pps);
          if (c_.deepOk && pit != c_.pps.end()) {
            pic = pictureId(b, c_, pit->second, frameNum, pps, type, (nh[0] >> 5) & 3);
            if (!pic.valid || !deepSliceOk(b, c_, pit->second, type, (nh[0] >> 5) & 3, st)) break;
            const uint64_t maxMbs = (uint64_t)c_.picWidthMbs * c_.picHeightMapUnits *
                                   (c_.frameMbsOnly || pic.field ? 1 : 2);
            if (maxMbs && firstMb >= maxMbs) break;
          }
        }
      }
      if (!payloadClean(q + c_.nalLen + 1, len - 1)) break;
      // access unit boundaries
      if (nals == 0) {
        if (isVcl && !firstSlice) break;  // an AU cannot start in the middle of a picture
        if (!isVcl && !isStartType) break;
      } else if (vcl && ((isVcl && firstSlice) || isStartType ||
                          (!c_.hevc && c_.singleSliceReference && !isVcl))) {
        break;  // the next AU starts here
      }
      if (!c_.hevc && isVcl && vcl) {
        // A real continuation has the same picture identity and increasing
        // macroblock addresses (the deep PPS parser excludes slice groups).
        if (firstPicture.valid && (!samePicture(firstPicture, pic) || firstMb <= lastMb)) break;
        // A single-slice reference is additional evidence, not a reason to
        // discard a structurally matching continuation from another recording.
        if (c_.singleSliceReference && !firstPicture.valid) break;
      }
      if (isVcl && !vcl) {
        firstPicture = pic;
        vcl = true;
        bool idr = c_.hevc ? (type >= 16 && type <= 23) : type == 5;
        au.key = idr;
        au.frameNum = frameNum;
        au.ref = c_.hevc ? true : ((nh[0] >> 5) & 3) != 0;
        if (!c_.hevc && strict && c_.spsOk && havePrev_) {
          int maxFn = 1 << c_.log2MaxFrameNum;
          int expect = prevRef_ ? (prevFrameNum_ + 1) % maxFn : prevFrameNum_;
          if (!(idr && frameNum == 0) && frameNum != expect) return AU{};
        }
      }
      if (!c_.hevc && isVcl) lastMb = firstMb;
      ++nals;
      q += c_.nalLen + len;
    }
    if (!vcl || nals == 0) return AU{};
    au.end = q;
    return au;
  }

  void accept(const AU& au) {
    havePrev_ = true;
    prevFrameNum_ = au.frameNum;
    prevRef_ = au.ref;
  }

  /// Finds the next AU start after p (byte-by-byte search in a bounded window).
  int64_t findNext(int64_t p, int64_t limit, bool strict, int64_t window) {
    const size_t B = 1 << 20;
    std::vector<uint8_t> buf(B + 8);
    int64_t stop = std::min(limit, p + window);
    for (int64_t base = p; base < stop; base += B) {
      size_t n = fr_.read(base, buf.data(), B + 8);
      if (n < (size_t)c_.nalLen + 2) break;
      for (size_t i = 0; i + c_.nalLen + 2 <= n && i < B && base + (int64_t)i < stop; ++i) {
        // cheap pre-checks before the full parse
        const uint8_t* x = buf.data() + i;
        if (c_.nalLen == 4 && (x[0] != 0 || (maxNal_ < (1 << 24) && x[1] != 0 && ((int64_t)x[1] << 16) > maxNal_))) continue;
        uint8_t nh = x[c_.nalLen];
        if (nh & 0x80) continue;
        if (!c_.hevc) {
          int t = nh & 0x1F;
          if (!(t == 1 || t == 5 || t == 6 || t == 7 || t == 8 || t == 9)) continue;
        }
        AU au = parseAU(base + (int64_t)i, limit, strict);
        if (au.end > 0) {
          const int64_t candidate = base + (int64_t)i;
          // Audio bytes can form a plausible non-IDR length/header immediately
          // before a genuine IDR. Prefer the overlapping, fully parsed IDR
          // over that candidate, or its declared length can swallow the IDR.
          // Limit this to overlapping length prefixes, not a distant keyframe.
          if (!c_.hevc && !au.key) {
            for (int shift = 1; shift < c_.nalLen; ++shift) {
              const int64_t next = candidate + shift;
              if (next >= stop || next >= au.end) break;
              const AU key = parseAU(next, limit, strict);
              if (key.end > au.end && key.key && key.frameNum == 0) return next;
            }
          }
          return candidate;
        }
      }
    }
    return -1;
  }

  bool havePrev_ = false;
  int prevFrameNum_ = 0;
  bool prevRef_ = true;

  /// H.264 / HEVC emulation prevention: inside a NAL unit the byte sequences
  /// 00 00 00, 00 00 01 and 00 00 02 cannot occur. A "NAL" that spans the
  /// length fields of real ones (or other data) breaks this rule.
  bool payloadClean(int64_t off, int64_t len) {
    int zeros = 0;
    for (int64_t o = 0; o < len; o += (int64_t)buf_.size()) {
      size_t n = fr_.read(off + o, buf_.data(), (size_t)std::min<int64_t>((int64_t)buf_.size(), len - o));
      if (n == 0) return false;
      for (size_t i = 0; i < n; ++i) {
        uint8_t b = buf_[i];
        if (zeros >= 2 && b <= 2) return false;
        zeros = b == 0 ? zeros + 1 : 0;
      }
    }
    return true;
  }

 private:
  std::vector<uint8_t> buf_ = std::vector<uint8_t>(1 << 16);
  FileReader& fr_;
  VideoCfg c_;
  int64_t maxNal_;
};

// ------------------------------------------------------------------ audio re-encoding
struct AudioOut {
  AVCodecContext* enc = nullptr;
  SwrContext* swr = nullptr;
  AVAudioFifo* fifo = nullptr;
  std::vector<AVPacket*> packets;
  int64_t samplesIn = 0, nextPts = 0;
  ~AudioOut() {
    for (auto* p : packets) av_packet_free(&p);
    avcodec_free_context(&enc);
    swr_free(&swr);
    if (fifo) av_audio_fifo_free(fifo);
  }
};

}  // namespace

#ifdef JMT_TEST_INTERNALS
// Exact synthetic CI failure: avcC followed by three audio bytes and an IDR.
json testH264OverlappingIdr(const std::string& fixture) {
  FileReader reader(fixture);
  constexpr int64_t configSize = 45;
  auto config = reader.bytes(0, configSize);
  VideoCfg cfg;
  if (config.size() != configSize || !parseAvcC(config.data(), config.size(), cfg))
    return {{"ok", false}, {"error", "Invalid overlapping IDR fixture"}};
  cfg.singleSliceReference = true;
  Scanner scanner(reader, cfg, 4 << 20);
  scanner.havePrev_ = true;
  scanner.prevFrameNum_ = 11;
  scanner.prevRef_ = true;
  const auto pos = scanner.findNext(configSize, reader.size(), true, 1 << 20);
  const auto au = pos >= 0 ? scanner.parseAU(pos, reader.size(), true) : Scanner::AU{};
  return {{"ok", pos == configSize + 3 && au.key && au.end == reader.size()},
          {"expectedStart", configSize + 3}, {"actualStart", pos}, {"actualEnd", au.end}};
}
// Regression: append a structurally valid continuation slice from a different
// picture to a genuine access unit. It must not enlarge the first picture.
// This models an accidental slice-like sequence in bytes between MP4 samples.
json testH264ForeignSliceBoundary(const std::string& source, const std::string& scratch) {
  RefInfo R;
  VideoCfg cfg;
  std::string err;
  if (!analyseReference(source, R, cfg, err) || cfg.hevc)
    return {{"ok", false}, {"error", "H.264 fixture unavailable: " + err}};
  AVFormatContext* f = nullptr;
  if (openInput(source, &f, err) < 0) return {{"ok", false}, {"error", err}};
  const int vs = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  AVPacket* pkt = av_packet_alloc();
  std::vector<uint8_t> first, foreign;
  if (vs >= 0 && pkt) {
    while (av_read_frame(f, pkt) >= 0) {
      if (pkt->stream_index == vs && pkt->size > 0) {
        if (first.empty()) {
          first.assign(pkt->data, pkt->data + pkt->size);
        } else {
          // Take a non-IDR slice from the next picture, keeping its picture
          // identity but replacing first_mb_in_slice = ue(0) with ue(1).
          size_t off = 0, size = (size_t)pkt->size;
          while (off + (size_t)cfg.nalLen < size) {
            uint32_t len = 0;
            for (int j = 0; j < cfg.nalLen; ++j) len = (len << 8) | pkt->data[off + j];
            off += cfg.nalLen;
            if (len < 2 || len > size - off) break;
            const uint8_t* nal = pkt->data + off;
            if ((nal[0] & 31) == 1) {
              auto rbsp = toRbsp(nal + 1, len - 1, len - 1);
              if (!rbsp.empty() && (rbsp[0] & 0x80)) {
                // Bit sequence 010 is ue(1); copy the remaining RBSP bits.
                std::vector<uint8_t> shifted(rbsp.size() + 1, 0);
                shifted[0] = 0x40;
                size_t dst = 3;
                for (size_t bit = 1; bit < rbsp.size() * 8; ++bit, ++dst) {
                  if ((rbsp[bit >> 3] >> (7 - (bit & 7))) & 1)
                    shifted[dst >> 3] |= (uint8_t)(1u << (7 - (dst & 7)));
                }
                foreign.push_back(nal[0]);
                int zeros = 0;
                for (uint8_t b : shifted) {
                  if (zeros >= 2 && b <= 3) { foreign.push_back(3); zeros = 0; }
                  foreign.push_back(b);
                  zeros = b == 0 ? zeros + 1 : 0;
                }
              }
              break;
            }
            off += len;
          }
          av_packet_unref(pkt);
          break;
        }
      }
      av_packet_unref(pkt);
    }
  }
  av_packet_free(&pkt);
  avformat_close_input(&f);
  if (first.empty() || foreign.empty() || foreign.size() > 0xffffffffu)
    return {{"ok", false}, {"error", "Could not construct the foreign continuation fixture"}};
  const int64_t expected = (int64_t)first.size();
  for (int j = cfg.nalLen - 1; j >= 0; --j)
    first.push_back((uint8_t)(foreign.size() >> (8 * j)));
  first.insert(first.end(), foreign.begin(), foreign.end());
  FILE* fp = openFile(scratch, "wb");
  if (!fp) return {{"ok", false}, {"error", "Cannot write the synthetic fixture"}};
  const bool written = std::fwrite(first.data(), 1, first.size(), fp) == first.size();
  std::fclose(fp);
  if (!written) return {{"ok", false}, {"error", "Cannot write the complete synthetic fixture"}};
  FileReader reader(scratch);
  Scanner scanner(reader, cfg, std::max<int64_t>(R.maxSample * 4, 4 << 20));
  auto au = scanner.parseAU(0, reader.size(), false);
  auto continuation = scanner.parseAU(expected, reader.size(), false);
  return {{"ok", au.end == expected && continuation.end < 0},
          {"expectedEnd", expected}, {"actualEnd", au.end},
          {"foreignSliceBytes", foreign.size()}};
}
#endif

// ------------------------------------------------------------------ reference comparison
json compareReference(const std::string& damaged, const std::string& reference) {
  json r;
  RefInfo R;
  VideoCfg cfg;
  std::string err;
  if (!analyseReference(reference, R, cfg, err)) return {{"ok", false}, {"error", err}};
  r["ok"] = true;
  r["videoCodec"] = R.vcodec;
  r["audioCodec"] = R.acodec;
  r["width"] = R.v->width;
  r["height"] = R.v->height;
  r["frameRate"] = av_q2d(R.fps);
  r["bFrames"] = R.hasB;
  r["nalLengthSize"] = cfg.nalLen;
  Mp4Layout L = parseMp4(damaged, true);
  json notes = json::array();
  if (L.moov >= 0 && L.moovComplete) notes.push_back("The damaged file still has its own index; a reference is not needed (use the normal repair).");
  if (L.mdat < 0) notes.push_back("No 'mdat' media box was found in the damaged file; the scan starts at its first byte.");
  // first-bytes check: does the damaged mdat start like the reference's samples?
  FileReader fr(damaged);
  int64_t start = L.mdatData > 0 ? L.mdatData : 0;
  Scanner sc(fr, cfg, std::max<int64_t>(R.maxSample * 4, 4 << 20));
  int64_t first = sc.findNext(start, fr.size(), false, 64 << 20);
  r["firstVideoSampleAt"] = first;
  if (first < 0) notes.push_back("No video data in the format of the reference was found in the first 64 MB: the reference probably does not match (different camera, app or settings).");
  else notes.push_back("Video data matching the reference's codec configuration was found " + std::to_string(first - start) + " bytes into the media data.");
  r["notes"] = notes;
  r["compatible"] = first >= 0;
  return r;
}

// ------------------------------------------------------------------ job
json runReconstruct(Job& job, const json& req) {
  const std::string in = req.value("input", std::string()), ref = req.value("reference", std::string()), out = req.value("output", std::string());
  if (!fileExists(in)) return {{"ok", false}, {"error", "The damaged file does not exist."}};
  if (!fileExists(ref)) return {{"ok", false}, {"error", "A healthy reference video from the same device is required."}};
  if (sameFile(in, ref)) return {{"ok", false}, {"error", "The reference must be a different, healthy file."}};
  std::string bad = checkOutputPath(in, out);
  if (bad.empty() && sameFile(ref, out)) bad = "The output would overwrite the reference.";
  if (!bad.empty()) return {{"ok", false}, {"error", bad}};
  const std::string container = req.value("container", extensionOf(out).empty() ? std::string("mp4") : extensionOf(out));
  const std::string inSha = sha256File(in), refSha = sha256File(ref);
  job.setStage("Analysing the reference");
  RefInfo R;
  VideoCfg cfg;
  std::string err;
  if (!analyseReference(ref, R, cfg, err)) return {{"ok", false}, {"error", err}};
  json notes = json::array();
  Mp4Layout L = parseMp4(in, true);
  if (L.moov >= 0 && L.moovComplete) notes.push_back("Note: the damaged file has its own index ('moov'); it is ignored here.");
  FileReader fr(in);
  int64_t dataStart = L.mdatData > 0 ? L.mdatData : 0;
  int64_t dataEnd = fr.size();
  job.setStage("Scanning the media data");
  const int64_t maxNal = std::max<int64_t>(R.maxSample * 4, 4 << 20);
  Scanner sc(fr, cfg, maxNal);
  std::vector<Sample> samples;
  std::vector<Chunk> chunks;
  int64_t pos = dataStart;
  int resyncs = 0;
  int64_t junk = 0;
  int64_t first = sc.findNext(pos, dataEnd, false, 64 << 20);
  if (first < 0) {
    return {{"ok", false},
            {"error", "No video data in the format of the reference was found. The reference probably comes from a different camera, app or settings, or the media data is not H.264 / H.265."}};
  }
  if (first > pos) chunks.push_back({pos, first - pos});
  pos = first;
  bool searched = true;
  double lastProg = 0;
  const bool dbg = std::getenv("JMT_DEBUG_RECON") != nullptr;
  while (pos < dataEnd) {
    if (job.cancelled()) throw Cancelled();
    auto au = sc.parseAU(pos, dataEnd, sc.havePrev_);
    if (dbg) std::fprintf(stderr, "at %lld: %s fn=%d key=%d len=%lld\n", (long long)pos, au.end > 0 ? "AU" : "--", au.frameNum, au.key, (long long)(au.end - pos));
    if (au.end > 0) {
      samples.push_back({pos, au.end - pos, au.key, searched, au.ref});
      searched = false;
      sc.accept(au);
      pos = au.end;
    } else {
      int64_t q = sc.findNext(pos + 1, dataEnd, true, 32 << 20);
      if (q < 0) {
        // the frame-number sequence is broken (lost data): accept the next
        // structurally valid access unit, including one at this position
        int64_t q2 = sc.findNext(pos, dataEnd, false, 32 << 20);
        if (q2 >= 0) ++resyncs;
        q = q2;
        if (q == pos) {
          auto au2 = sc.parseAU(pos, dataEnd, false);
          samples.push_back({pos, au2.end - pos, au2.key, true, au2.ref});
          sc.accept(au2);
          pos = au2.end;
          continue;
        }
      }
      searched = true;
      int64_t e = q < 0 ? dataEnd : q;
      if (R.a) chunks.push_back({pos, e - pos});
      else junk += e - pos;
      pos = e;
    }
    double p = (double)(pos - dataStart) / std::max<int64_t>(1, dataEnd - dataStart);
    if (p > lastProg + 0.01) {
      job.setProgress(p * 0.35);
      lastProg = p;
    }
  }
  // drop samples before the first keyframe (they cannot be decoded)
  size_t firstKey = 0;
  while (firstKey < samples.size() && !samples[firstKey].key) ++firstKey;
  if (firstKey == samples.size()) return {{"ok", false}, {"error", "Video data was found, but no keyframe: nothing can be decoded."}};
  if (firstKey > 0) {
    notes.push_back(std::to_string(firstKey) + " video frame(s) before the first keyframe cannot be decoded and were left out.");
    samples.erase(samples.begin(), samples.begin() + (long)firstKey);
  }
  if (resyncs) notes.push_back(std::to_string(resyncs) + " place(s) where the frame sequence had to be re-synchronised (possible damaged or missing data).");
  if (junk > 0) notes.push_back(std::to_string(junk) + " bytes between video frames could not be identified (the reference has no audio track).");
  int64_t keys = 0;
  for (auto& s : samples) keys += s.key;
  // ---- verification decode: display order (B-frames) and damaged frames.
  // Every sample is decoded with its index as timestamp; the decoder returns
  // pictures in display order. Pass A finds samples that fail to decode; they
  // are removed and the rest is decoded again (pass B). A sample that failed
  // on its own and does not hurt its neighbours was not video at all (audio
  // bytes that looked like a frame header): its bytes go back to the audio.
  // Pictures that still fail in pass B are real damage: they are dropped with
  // every picture that depends on them, up to the next keyframe.
  auto verify = [&](const std::vector<size_t>& idx, std::vector<bool>& badOut, std::vector<int64_t>& orderOut, double p0, double p1) {
    const AVCodec* dc = avcodec_find_decoder(R.v->codec_id);
    AVCodecContext* d = avcodec_alloc_context3(dc);
    avcodec_parameters_to_context(d, R.v);
    d->thread_count = 1;  // errors must map to the sample that caused them
    d->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
    d->err_recognition = AV_EF_BITSTREAM | AV_EF_BUFFER | AV_EF_EXPLODE;
    avcodec_open2(d, dc, nullptr);
    AVPacket* pk = av_packet_alloc();
    AVFrame* fr2 = av_frame_alloc();
    badOut.assign(idx.size(), false);
    orderOut.clear();
    std::vector<bool> seen(idx.size(), false);
    for (size_t i = 0; i <= idx.size(); ++i) {
      if (job.cancelled()) {
        av_packet_free(&pk);
        av_frame_free(&fr2);
        avcodec_free_context(&d);
        throw Cancelled();
      }
      if (i < idx.size()) {
        const Sample& sm = samples[idx[i]];
        av_new_packet(pk, (int)sm.size);
        fr.read(sm.off, pk->data, (size_t)sm.size);
        const int64_t ordinal = (int64_t)i;
        pk->opaque_ref = av_buffer_alloc(sizeof(ordinal));
        if (pk->opaque_ref) std::memcpy(pk->opaque_ref->data, &ordinal, sizeof(ordinal));
        if (sm.key) pk->flags |= AV_PKT_FLAG_KEY;
        int e = pk->opaque_ref ? avcodec_send_packet(d, pk) : AVERROR(ENOMEM);
        if (e < 0) {
          badOut[i] = true;
          if (dbg) std::fprintf(stderr, "[RECON] send error sample=%zu off=%lld size=%lld error=%d\n", idx[i], (long long)sm.off, (long long)sm.size, e);
        }
        av_packet_unref(pk);
      } else {
        avcodec_send_packet(d, nullptr);
      }
      int receiveStatus;
      while ((receiveStatus = avcodec_receive_frame(d, fr2)) >= 0) {
        int64_t k = -1;
        if (fr2->opaque_ref && fr2->opaque_ref->size == sizeof(k))
          std::memcpy(&k, fr2->opaque_ref->data, sizeof(k));
        if (k >= 0 && k < (int64_t)idx.size()) {
          if ((fr2->flags & AV_FRAME_FLAG_CORRUPT) || fr2->decode_error_flags) {
            badOut[k] = true;
            if (dbg) std::fprintf(stderr, "[RECON] corrupt decoded picture sample=%zu flags=%d\n", idx[(size_t)k], fr2->decode_error_flags);
          }
          if (!seen[k]) orderOut.push_back(k);
          seen[k] = true;
        }
        av_frame_unref(fr2);
      }
      if (dbg && receiveStatus != AVERROR(EAGAIN) && receiveStatus != AVERROR_EOF)
        std::fprintf(stderr, "[RECON] receive error after sample=%zu error=%d\n", i < idx.size() ? idx[i] : idx.size(), receiveStatus);
      if ((i & 63) == 0) job.setProgress(p0 + (p1 - p0) * i / std::max<size_t>(1, idx.size()));
    }
    for (size_t i = 0; i < idx.size(); ++i)
      if (!seen[i]) {
        badOut[i] = true;
        if (dbg) std::fprintf(stderr, "[RECON] missing decoded picture sample=%zu off=%lld size=%lld\n", idx[i], (long long)samples[idx[i]].off, (long long)samples[idx[i]].size);
      }
    av_packet_free(&pk);
    av_frame_free(&fr2);
    avcodec_free_context(&d);
  };
  job.setStage("Verifying the recovered frames");
  std::vector<size_t> all(samples.size());
  for (size_t i = 0; i < samples.size(); ++i) all[i] = i;
  std::vector<bool> badA;
  std::vector<int64_t> orderA;
  verify(all, badA, orderA, 0.35, 0.47);
  std::vector<size_t> passB;
  std::vector<bool> isBogus(samples.size(), false);
  for (size_t i = 0; i < samples.size(); ++i) {
    // only a sample found by searching after non-video bytes can be "not video";
    // one that directly follows the previous frame is real (possibly damaged)
    if (badA[i] && samples[i].viaSearch) isBogus[i] = true;  // provisional: decided by pass B
    else passB.push_back(i);
  }
  std::vector<bool> badB;
  std::vector<int64_t> orderB;
  verify(passB, badB, orderB, 0.47, 0.6);
  // real damage in pass B: drop with dependants until the next keyframe
  std::vector<bool> keep(samples.size(), false);
  for (size_t i : passB) keep[i] = true;
  int64_t dropped = 0, bogus = 0;
  for (size_t j = 0; j < passB.size(); ++j) {
    if (!badB[j]) continue;
    size_t k = j;
    do {
      if (keep[passB[k]]) ++dropped;
      keep[passB[k]] = false;
      ++k;
    } while (k < passB.size() && !samples[passB[k]].key);
    j = k - 1;
  }
  // a pass-A failure is "not video" when the following picture decoded fine
  // in pass B; otherwise it was a real (damaged) frame
  for (size_t i = 0; i < samples.size(); ++i) {
    if (!isBogus[i]) continue;
    size_t nxt = i + 1;
    while (nxt < samples.size() && isBogus[nxt]) ++nxt;
    bool realDamage = nxt < samples.size() && !keep[nxt] && !samples[nxt].key;
    if (realDamage) {
      isBogus[i] = false;
      ++dropped;
    } else {
      ++bogus;
    }
  }
  // A failed sample in the final H.264 B-frame GOP cannot be proven to
  // be harmless audio merely because no later sample reports an error.
  // A future reference may have been decoded before the missing B picture;
  // roll back its incomplete dependency group conservatively.
  if (!cfg.hevc && (R.hasB || !std::is_sorted(orderB.begin(), orderB.end())) && !samples.empty()) {
    size_t lastKey = 0;
    for (size_t i = 0; i < samples.size(); ++i) if (samples[i].key) lastKey = i;
    for (size_t i = lastKey; i < samples.size(); ++i) {
      if (!badA[i] && keep[i]) continue;
      size_t cut = i;
      while (cut > lastKey && !samples[cut - 1].reference) --cut;
      if (cut > lastKey) --cut;
      for (size_t j = cut; j < samples.size(); ++j) {
        if (keep[j]) { keep[j] = false; ++dropped; }
      }
      notes.push_back("Incomplete terminal B-frame dependency group left out rather than risk concealed pictures.");
      break;
    }
  }
  if (dropped) notes.push_back(std::to_string(dropped) + " frame(s) that did not decode cleanly (damaged or cut off) were left out, up to the next keyframe.");
  if (bogus) notes.push_back(std::to_string(bogus) + " short section(s) that only looked like video were given back to the audio.");
  // display order of the kept samples (from pass B)
  std::vector<Sample> kept;
  std::vector<int64_t> newIndex(samples.size(), -1);
  for (size_t i = 0; i < samples.size(); ++i)
    if (keep[i]) {
      newIndex[i] = (int64_t)kept.size();
      kept.push_back(samples[i]);
    }
  std::vector<int64_t> rank(kept.size(), 0);
  {
    int64_t k = 0;
    for (int64_t j : orderB) {
      int64_t ni = newIndex[passB[(size_t)j]];
      if (ni >= 0) rank[ni] = k++;
    }
  }
  // audio = every byte that is not a video sample (kept or really damaged)
  if (R.a) {
    std::vector<std::pair<int64_t, int64_t>> vid;
    for (size_t i = 0; i < samples.size(); ++i)
      if (!isBogus[i]) vid.push_back({samples[i].off, samples[i].off + samples[i].size});
    std::sort(vid.begin(), vid.end());
    chunks.clear();
    int64_t cur = dataStart;
    for (auto& v2 : vid) {
      if (v2.first > cur) chunks.push_back({cur, v2.first - cur});
      cur = std::max(cur, v2.second);
    }
    if (dataEnd > cur) chunks.push_back({cur, dataEnd - cur});
  }
  samples.swap(kept);
  if (samples.empty()) return {{"ok", false}, {"error", "None of the recovered video frames decoded correctly: the reference probably does not match this recording."}};
  keys = 0;
  for (auto& sm : samples) keys += sm.key;
  // ---- audio: decode every chunk, re-encode
  AudioOut A;
  double audioSeconds = 0;
  int64_t audioErrors = 0;
  if (R.a && !chunks.empty()) {
    job.setStage("Recovering audio");
    const AVCodec* dc = avcodec_find_decoder(R.a->codec_id);
    AVCodecContext* d = dc ? avcodec_alloc_context3(dc) : nullptr;
    if (d) {
      avcodec_parameters_to_context(d, R.a);
      if (avcodec_open2(d, dc, nullptr) < 0) avcodec_free_context(&d);
    }
    std::string aName = req.value("audioCodec", std::string("aac"));
    const AVCodec* ec = avcodec_find_encoder_by_name(aName == "aac" ? "aac" : aName.c_str());
    if (!d || !ec) {
      notes.push_back("The audio (" + R.acodec + ") could not be decoded or re-encoded in this build; the video is recovered without sound.");
      if (d) avcodec_free_context(&d);
    } else {
      A.enc = avcodec_alloc_context3(ec);
      A.enc->sample_rate = R.a->sample_rate > 0 ? R.a->sample_rate : 48000;
      av_channel_layout_default(&A.enc->ch_layout, std::min(2, std::max(1, R.a->ch_layout.nb_channels)));
      A.enc->sample_fmt = AV_SAMPLE_FMT_FLTP;
      A.enc->bit_rate = std::max<int64_t>(R.a->bit_rate, 160000);
      A.enc->time_base = {1, A.enc->sample_rate};
      A.enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
      if (avcodec_open2(A.enc, ec, nullptr) < 0) {
        avcodec_free_context(&A.enc);
        avcodec_free_context(&d);
        notes.push_back("The audio encoder could not be opened; the video is recovered without sound.");
      } else {
        A.fifo = av_audio_fifo_alloc(AV_SAMPLE_FMT_FLTP, A.enc->ch_layout.nb_channels, 4096);
        AVPacket* pk = av_packet_alloc();
        AVFrame* df = av_frame_alloc();
        AVFrame* ef = av_frame_alloc();
        auto encodeFrames = [&](bool flush) {
          const int fsz = A.enc->frame_size > 0 ? A.enc->frame_size : 1024;
          while (av_audio_fifo_size(A.fifo) >= fsz || (flush && av_audio_fifo_size(A.fifo) > 0)) {
            int n = std::min(fsz, av_audio_fifo_size(A.fifo));
            ef->nb_samples = n;
            ef->format = A.enc->sample_fmt;
            ef->sample_rate = A.enc->sample_rate;
            av_channel_layout_copy(&ef->ch_layout, &A.enc->ch_layout);
            av_frame_get_buffer(ef, 0);
            av_audio_fifo_read(A.fifo, (void**)ef->data, n);
            ef->pts = A.nextPts;
            A.nextPts += n;
            avcodec_send_frame(A.enc, ef);
            av_frame_unref(ef);
            AVPacket* op = av_packet_alloc();
            while (avcodec_receive_packet(A.enc, op) >= 0) {
              A.packets.push_back(op);
              op = av_packet_alloc();
            }
            av_packet_free(&op);
          }
          if (flush) {
            avcodec_send_frame(A.enc, nullptr);
            AVPacket* op = av_packet_alloc();
            while (avcodec_receive_packet(A.enc, op) >= 0) {
              A.packets.push_back(op);
              op = av_packet_alloc();
            }
            av_packet_free(&op);
          }
        };
        for (size_t ci = 0; ci < chunks.size(); ++ci) {
          if (job.cancelled()) {
            av_packet_free(&pk);
            av_frame_free(&df);
            av_frame_free(&ef);
            avcodec_free_context(&d);
            throw Cancelled();
          }
          const Chunk& c = chunks[ci];
          // one chunk = consecutive audio frames: the decoder consumes them one after another
          for (int64_t o = 0; o < c.size; o += 8 << 20) {
            int n = (int)std::min<int64_t>(8 << 20, c.size - o);
            if (av_new_packet(pk, n) < 0) break;
            fr.read(c.off + o, pk->data, (size_t)n);
            int s = avcodec_send_packet(d, pk);
            av_packet_unref(pk);
            if (s < 0) ++audioErrors;
            while (true) {
              int rr = avcodec_receive_frame(d, df);
              if (rr < 0) {
                if (rr != AVERROR(EAGAIN) && rr != AVERROR_EOF) ++audioErrors;
                break;
              }
              if (!A.swr) {
                swr_alloc_set_opts2(&A.swr, &A.enc->ch_layout, A.enc->sample_fmt, A.enc->sample_rate, &df->ch_layout, (AVSampleFormat)df->format,
                                    df->sample_rate, 0, nullptr);
                swr_init(A.swr);
              }
              int outN = swr_get_out_samples(A.swr, df->nb_samples);
              uint8_t** buf = nullptr;
              av_samples_alloc_array_and_samples(&buf, nullptr, A.enc->ch_layout.nb_channels, outN, A.enc->sample_fmt, 0);
              int conv = swr_convert(A.swr, buf, outN, (const uint8_t**)df->extended_data, df->nb_samples);
              if (conv > 0) av_audio_fifo_write(A.fifo, (void**)buf, conv);
              av_freep(&buf[0]);
              av_freep(&buf);
              A.samplesIn += df->nb_samples;
              audioSeconds += (double)df->nb_samples / std::max(1, df->sample_rate);
              av_frame_unref(df);
              encodeFrames(false);
            }
          }
          if ((ci & 15) == 0) job.setProgress(0.6 + 0.1 * ci / chunks.size());
        }
        encodeFrames(true);
        av_packet_free(&pk);
        av_frame_free(&df);
        av_frame_free(&ef);
        avcodec_free_context(&d);
      }
    }
  }
  // ---- timing
  double frameDur = av_q2d(av_inv_q(R.fps));
  double videoSeconds = samples.size() * frameDur;
  std::string timing = "Frame timing from the reference (" + std::to_string(av_q2d(R.fps)).substr(0, 6) + " fps).";
  if (audioSeconds > 1 && std::fabs(audioSeconds - videoSeconds) / audioSeconds > 0.01) {
    frameDur = audioSeconds / samples.size();
    timing = "The recovered audio lasts " + std::to_string((int)audioSeconds) + " s; frame timing was derived from it (" +
             std::to_string(1 / frameDur).substr(0, 6) + " fps) because the camera's real frame rate differed from the reference's nominal rate.";
  }
  notes.push_back(timing);
  if (A.enc) notes.push_back("Audio was decoded from the recovered data and re-encoded (" + std::string(A.enc->codec->name) + "): its frame boundaries are only stored in the missing index.");
  // ---- write
  job.setStage("Writing the recovered file");
  const std::string part = out + ".part";
  if (fileExists(part)) removeFile(part);
  AVFormatContext* oc = nullptr;
  std::string muxer = container == "mkv" ? "matroska" : container == "mov" ? "mov" : "mp4";
  avformat_alloc_output_context2(&oc, nullptr, muxer.c_str(), part.c_str());
  if (!oc) return {{"ok", false}, {"error", "Output format not available."}};
  AVStream* vs = avformat_new_stream(oc, nullptr);
  avcodec_parameters_copy(vs->codecpar, R.v);
  vs->codecpar->codec_tag = 0;
  vs->time_base = {1, 90000};
  vs->avg_frame_rate = av_d2q(1 / frameDur, 100000);
  AVStream* as = nullptr;
  if (A.enc) {
    as = avformat_new_stream(oc, nullptr);
    avcodec_parameters_from_context(as->codecpar, A.enc);
    as->time_base = A.enc->time_base;
  }
  auto cleanup = [&]() {
    if (oc) {
      if (oc->pb) avio_closep(&oc->pb);
      avformat_free_context(oc);
      oc = nullptr;
    }
  };
  if (avio_open(&oc->pb, part.c_str(), AVIO_FLAG_WRITE) < 0) {
    cleanup();
    return {{"ok", false}, {"error", "Cannot create the output file."}};
  }
  AVDictionary* mo = nullptr;
  if (muxer != "matroska") av_dict_set(&mo, "movflags", "+faststart", 0);
  if (avformat_write_header(oc, &mo) < 0) {
    av_dict_free(&mo);
    cleanup();
    removeFile(part);
    return {{"ok", false}, {"error", "The output could not be started."}};
  }
  av_dict_free(&mo);
  int64_t delay = 0;
  for (size_t i = 0; i < samples.size(); ++i) delay = std::max<int64_t>(delay, (int64_t)i - rank[i]);
  AVPacket* pk = av_packet_alloc();
  size_t ai = 0;
  auto writeAudioUpTo = [&](double t) {
    while (as && ai < A.packets.size()) {
      AVPacket* ap = A.packets[ai];
      double at = ap->pts * av_q2d(A.enc->time_base);
      if (at > t) break;
      ap->stream_index = as->index;
      av_packet_rescale_ts(ap, A.enc->time_base, as->time_base);
      av_interleaved_write_frame(oc, ap);
      ++ai;
    }
  };
  for (size_t i = 0; i < samples.size(); ++i) {
    if (job.cancelled()) {
      av_packet_free(&pk);
      cleanup();
      removeFile(part);
      throw Cancelled();
    }
    av_new_packet(pk, (int)samples[i].size);
    fr.read(samples[i].off, pk->data, (size_t)samples[i].size);
    pk->stream_index = vs->index;
    pk->dts = (int64_t)std::llround(i * frameDur * 90000);
    pk->pts = (int64_t)std::llround((rank[i] + delay) * frameDur * 90000);
    pk->duration = (int64_t)std::llround(frameDur * 90000);
    if (samples[i].key) pk->flags |= AV_PKT_FLAG_KEY;
    av_packet_rescale_ts(pk, AVRational{1, 90000}, vs->time_base);
    double t = i * frameDur;
    writeAudioUpTo(t);
    if (av_interleaved_write_frame(oc, pk) < 0) {
      av_packet_free(&pk);
      cleanup();
      removeFile(part);
      return {{"ok", false}, {"error", "Writing failed (disk full?)."}};
    }
    if ((i & 127) == 0) job.setProgress(0.7 + 0.1 * i / std::max<size_t>(1, samples.size()));
  }
  writeAudioUpTo(1e18);
  av_packet_free(&pk);
  av_write_trailer(oc);
  cleanup();
  // ---- validate (complete decode)
  job.setStage("Validating the recovered file");
  double expected = samples.size() * frameDur;
  json v = validateOutput(part, {{"video", true}, {"audio", A.enc != nullptr}, {"duration", expected}, {"durationTolerance", 0.5 + expected * 0.01},
                                 {"fullDecode", true}, {"avTolerance", 0.5 + expected * 0.01}},
                          &job, 0.8, 0.2);
  json result = {{"ok", false},
                 {"strategy", "reference-reconstruction"},
                 {"videoFrames", samples.size()},
                 {"keyframes", keys},
                 {"audioChunks", chunks.size()},
                 {"audioSeconds", audioSeconds},
                 {"audioDecodeErrors", audioErrors},
                 {"recoveredSeconds", expected},
                 {"bytesScanned", dataEnd - dataStart},
                 {"notes", notes},
                 {"validation", v},
                 {"reference", {{"videoCodec", R.vcodec}, {"audioCodec", R.acodec}, {"fps", av_q2d(R.fps)}, {"bFrames", R.hasB}}}};
  if (!v.value("ok", false)) {
    removeFile(part);
    result["error"] = "The reconstructed file did not decode correctly, so it was not saved. The reference may not match the damaged recording.";
    return result;
  }
  if (!renameFile(part, out)) {
    removeFile(part);
    result["error"] = "The finished file could not be renamed.";
    return result;
  }
  result["ok"] = true;
  result["output"] = out;
  result["bytes"] = fileSize(out);
  result["originalSha256"] = inSha;
  result["originalUnchanged"] = sha256File(in) == inSha;
  result["referenceUnchanged"] = sha256File(ref) == refSha;
  if (!result["originalUnchanged"].get<bool>() || !result["referenceUnchanged"].get<bool>()) {
    result["ok"] = false;
    result["error"] = "SAFETY: a source file changed during processing.";
  }
  return result;
}

}  // namespace jmt
