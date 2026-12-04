// Conversion pipeline: demux -> (copy | decode -> filter -> encode) -> mux.
// New for JPV Media Toolkit. Encoder selection and rate-control options are
// reused from JPV Video Editor 1.1.0 (exporter.cpp: configure(), pickPixFmt,
// openVideoEncoder); the strict target-size retry follows the same formula.
#include "transcode.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

#include "capabilities.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}

namespace jmt {

// ------------------------------------------------------------------ settings
namespace {

struct Settings {
  std::string in, out, part, muxer, container;
  // video
  std::string vMode = "auto", vCodec = "h264", encoder = "auto", hw = "auto";
  int width = 0, height = 0;
  std::string fit = "fit", aspect = "original", padColor = "black";
  json cropRect;  // {x,y,w,h} normalised (advanced crop)
  AVRational fps{0, 1};
  std::string pixFmt, quality = "high", rateMode, speed = "medium", profile;
  double crf = -1, gopSec = 2;
  int64_t vBitrate = 0, maxrate = 0;
  bool twoPass = false, denoise = false, autorotate = true;
  int videoStream = -1;
  // audio
  std::string aMode = "auto", aCodec = "aac";
  int aBitrate = 0, sampleRate = 0, channels = 0;
  double aQuality = -1;
  bool vbr = false, allAudio = false, normalize = false, drc = false;
  std::vector<int> audioStreams;
  double offsetMs = 0, tempo = 1;
  // other streams / metadata
  std::string subs = "auto";
  bool coverArt = true, chapters = true, copyMeta = true, removePrivate = false, spherical = true, faststart = true;
  json setMeta = json::object(), removeMeta = json::array(), streamMeta = json::object();
  std::string cover;
  int rotation = -1;  // metadata rotation for copied video (-1 keep)
  // range
  double from = 0, to = 0;
  // size
  double targetMB = 0;
  bool strict = true, autoRes = true, allowFpsReduce = false;
  int maxAttempts = 4;
  std::string priority = "balanced";
  // validation
  bool validate = true, fullDecode = true;
  int testFailEncoderAfterFrames = 0;
  double motion = 0.5;  // measured motion (0..1), for bitrate estimates
  // damaged inputs (repair fallback): tolerant demuxing, forced input format
  bool tolerant = false, allowDecodeErrors = false;
  std::string inputFormat;
};

AVRational parseRate(const json& j) {
  if (j.is_object()) return {j.value("num", 0), std::max(1, j.value("den", 1))};
  if (j.is_number()) {
    double v = j.get<double>();
    if (v <= 0) return {0, 1};
    // accurate rational frame rates for the NTSC family
    if (std::fabs(v - 23.976) < 0.01) return {24000, 1001};
    if (std::fabs(v - 29.97) < 0.01) return {30000, 1001};
    if (std::fabs(v - 59.94) < 0.01) return {60000, 1001};
    if (std::fabs(v - 47.952) < 0.01) return {48000, 1001};
    AVRational r = av_d2q(v, 100000);
    return r;
  }
  return {0, 1};
}

Settings parse(const json& r) {
  Settings s;
  s.in = r.value("input", std::string());
  s.out = r.value("output", std::string());
  s.container = r.value("container", extensionOf(s.out));
  s.muxer = muxerForContainer(s.container);
  json v = r.value("video", json::object());
  s.vMode = v.value("mode", s.vMode);
  s.vCodec = v.value("codec", s.vCodec);
  s.encoder = v.value("encoder", s.encoder);
  s.hw = v.value("hardware", s.hw);
  s.width = v.value("width", 0);
  s.height = v.value("height", 0);
  s.fit = v.value("fit", s.fit);
  s.aspect = v.value("aspect", s.aspect);
  s.padColor = v.value("padColor", s.padColor);
  if (v.contains("crop")) s.cropRect = v["crop"];
  if (v.contains("fps")) s.fps = parseRate(v["fps"]);
  s.pixFmt = v.value("pixelFormat", std::string());
  s.quality = v.value("quality", s.quality);
  s.crf = v.value("crf", -1.0);
  s.vBitrate = (int64_t)(v.value("bitrateKbps", 0.0) * 1000);
  s.maxrate = (int64_t)(v.value("maxrateKbps", 0.0) * 1000);
  s.rateMode = v.value("rateControl", std::string());
  s.twoPass = v.value("twoPass", false);
  s.gopSec = v.value("keyframeSeconds", 2.0);
  s.speed = v.value("speed", s.speed);
  s.profile = v.value("profile", std::string());
  s.denoise = v.value("denoise", false);
  s.autorotate = v.value("autorotate", true);
  s.videoStream = v.value("stream", -1);
  s.rotation = v.value("rotationMetadata", -1);
  json a = r.value("audio", json::object());
  s.aMode = a.value("mode", s.aMode);
  s.aCodec = a.value("codec", s.aCodec);
  s.aBitrate = a.value("bitrateKbps", 0);
  s.sampleRate = a.value("sampleRate", 0);
  s.channels = a.value("channels", 0);
  s.aQuality = a.value("vbrQuality", -1.0);
  s.vbr = a.value("vbr", false);
  s.normalize = a.value("normalize", false);
  s.drc = a.value("dynamicRangeCompression", false);
  if (a.contains("streams")) {
    if (a["streams"].is_string() && a["streams"] == "all") s.allAudio = true;
    else if (a["streams"].is_array())
      for (auto& x : a["streams"]) s.audioStreams.push_back(x.get<int>());
  }
  s.offsetMs = a.value("offsetMs", 0.0);
  s.tempo = a.value("tempo", 1.0);
  s.subs = r.value("subtitles", s.subs);
  s.coverArt = r.value("keepCoverArt", true);
  s.chapters = r.value("keepChapters", true);
  json m = r.value("metadata", json::object());
  s.copyMeta = m.value("copy", true);
  s.setMeta = m.value("set", json::object());
  s.removeMeta = m.value("remove", json::array());
  s.removePrivate = m.value("removePrivate", false);
  s.cover = m.value("coverImage", std::string());
  s.spherical = r.value("preserveSpherical", true);
  s.faststart = r.value("faststart", true);
  json range = r.value("range", json::object());
  s.from = std::max(0.0, range.value("from", 0.0));
  s.to = std::max(0.0, range.value("to", 0.0));
  json t = r.value("target", json::object());
  s.targetMB = t.value("megabytes", 0.0);
  s.strict = t.value("strict", true);
  s.maxAttempts = std::clamp(t.value("maxAttempts", 4), 1, 8);
  s.autoRes = t.value("autoResolution", true);
  s.priority = t.value("priority", s.priority);
  s.allowFpsReduce = t.value("allowFrameRateReduction", false);
  s.validate = r.value("validate", true);
  s.fullDecode = r.value("fullDecode", true);
  s.testFailEncoderAfterFrames = r.value("testFailEncoderAfterFrames", 0);
  s.motion = r.value("motion", 0.5);
  s.tolerant = r.value("tolerantInput", false);
  s.allowDecodeErrors = r.value("allowDecodeErrors", s.tolerant);
  s.inputFormat = r.value("inputFormat", std::string());
  return s;
}

// ------------------------------------------------------------------ encoder helpers
const AVPixelFormat* codecPixFmts(const AVCodec* c) {
  const void* out = nullptr;
  int n = 0;
  if (avcodec_get_supported_config(nullptr, c, AV_CODEC_CONFIG_PIX_FORMAT, 0, &out, &n) < 0) return nullptr;
  return (const AVPixelFormat*)out;
}

AVPixelFormat pickPixFmt(const AVCodec* c, const std::string& want) {
  const AVPixelFormat* f = codecPixFmts(c);
  if (!f) return want.empty() ? AV_PIX_FMT_YUV420P : av_get_pix_fmt(want.c_str());
  if (!want.empty()) {
    AVPixelFormat w = av_get_pix_fmt(want.c_str());
    for (const AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; ++p)
      if (*p == w) return w;
  }
  for (AVPixelFormat w : {AV_PIX_FMT_YUV420P, AV_PIX_FMT_NV12, AV_PIX_FMT_YUVJ420P})
    for (const AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; ++p)
      if (*p == w) return w;
  return f[0];
}

struct RateControl {
  std::string mode = "quality";  // quality | vbr | cbr | abr
  double crf = 20;
  int64_t bitrate = 0, maxrate = 0;
  std::string speed = "medium";
  double gopSec = 2;
  std::string profile;
  int pass = 0;
  std::string stats;
  bool allowSkip = false;  // encoder may drop frames to hold the bitrate (OpenH264)
};

/// Name of the video encoder used by an encodeOnce result.
std::string videoEncoderOf(const json& r) {
  for (auto& x : r.value("streams", json::array()))
    if (x.value("type", std::string()) == "video") return x.value("encoder", std::string());
  return {};
}

/// Encoders whose rate control can skip frames to hold a bitrate.
bool encoderMayDropFrames(const std::string& e) { return e == "libopenh264"; }

bool supportsTwoPass(const std::string& e) { return e == "libx264" || e == "libx265" || e == "libvpx-vp9" || e == "libvpx"; }
bool supportsCrf(const std::string& e) {
  return e == "libx264" || e == "libx265" || e == "libvpx-vp9" || e == "libvpx" || e == "libsvtav1" || e == "libaom-av1" ||
         e.find("nvenc") != std::string::npos || e.find("qsv") != std::string::npos || e.find("amf") != std::string::npos ||
         e.find("_mf") != std::string::npos || e == "mpeg4" || e == "mpeg2video" || e == "mjpeg";
}

// From JPV Video Editor 1.1.0 exporter.cpp configure(), plus the native
// FFmpeg encoders (mpeg4 / mpeg2 / mjpeg) offered by the toolkit.
void configure(AVCodecContext* ctx, const std::string& name, const RateControl& rc, AVDictionary** o) {
  const bool q = rc.mode == "quality" && supportsCrf(name);
  const double crf = rc.crf;
  char b[64];
  auto setInt = [&](const char* k, long v) { std::snprintf(b, sizeof b, "%ld", v); av_dict_set(o, k, b, 0); };
  auto setD = [&](const char* k, double v) { std::snprintf(b, sizeof b, "%.1f", v); av_dict_set(o, k, b, 0); };
  if (q) {
    ctx->bit_rate = 0;
    if (rc.maxrate > 0) {
      ctx->rc_max_rate = rc.maxrate;
      ctx->rc_buffer_size = (int)std::min<int64_t>(INT32_MAX, rc.maxrate * 2);
    }
  } else {
    ctx->bit_rate = rc.bitrate;
    if (rc.mode == "cbr") {
      ctx->rc_max_rate = ctx->rc_min_rate = rc.bitrate;
      ctx->rc_buffer_size = (int)std::min<int64_t>(INT32_MAX, rc.bitrate);
    } else if (rc.mode == "vbr") {
      int64_t mx = rc.maxrate > 0 ? rc.maxrate : rc.bitrate * 2;
      ctx->rc_max_rate = mx;
      ctx->rc_buffer_size = (int)std::min<int64_t>(INT32_MAX, mx * 2);
    }
  }
  if (name == "libx264" || name == "libx265") {
    av_dict_set(o, "preset", rc.speed == "fastest" ? "veryfast" : rc.speed == "fast" ? "faster" : rc.speed == "slow" ? "slow" : rc.speed == "slowest" ? "slower" : "medium", 0);
    if (q) setD("crf", name == "libx265" ? crf + 4 : crf);
    if (!rc.profile.empty()) av_dict_set(o, "profile", rc.profile.c_str(), 0);
  } else if (name == "libvpx-vp9" || name == "libvpx") {
    av_dict_set(o, "deadline", rc.speed == "slowest" ? "best" : rc.speed == "fastest" ? "realtime" : "good", 0);
    setInt("cpu-used", rc.speed == "fastest" ? 8 : rc.speed == "fast" ? 5 : rc.speed == "slow" ? 2 : rc.speed == "slowest" ? 1 : 4);
    if (name == "libvpx-vp9") av_dict_set(o, "row-mt", "1", 0);
    if (q) {
      setInt("crf", std::lround(crf * 1.45 + 3));
      if (name == "libvpx") ctx->bit_rate = std::max<int64_t>(rc.bitrate * 2, 1000000);
    }
    // motion: let the encoder use alternate reference frames (default on), auto-alt-ref helps fast movement
    av_dict_set(o, "auto-alt-ref", "1", 0);
    av_dict_set(o, "lag-in-frames", "25", 0);
    if (rc.pass == 1) ctx->flags |= AV_CODEC_FLAG_PASS1;
    if (rc.pass == 2) {
      ctx->flags |= AV_CODEC_FLAG_PASS2;
      ctx->stats_in = av_strdup(rc.stats.c_str());
    }
  } else if (name == "libsvtav1") {
    setInt("preset", rc.speed == "fastest" ? 12 : rc.speed == "fast" ? 10 : rc.speed == "slow" ? 6 : rc.speed == "slowest" ? 4 : 8);
    if (q) setInt("crf", std::lround(crf + 10));
  } else if (name == "libaom-av1") {
    setInt("cpu-used", rc.speed == "fastest" ? 8 : rc.speed == "fast" ? 6 : rc.speed == "slow" ? 3 : 5);
    av_dict_set(o, "row-mt", "1", 0);
    if (q) setInt("crf", std::lround(crf + 10));
  } else if (name.find("nvenc") != std::string::npos) {
    av_dict_set(o, "preset", rc.speed == "fastest" || rc.speed == "fast" ? "p3" : rc.speed == "medium" ? "p5" : "p7", 0);
    av_dict_set(o, "rc", rc.mode == "cbr" ? "cbr" : "vbr", 0);
    if (q) setInt("cq", std::lround(crf + 3));
    if (rc.mode == "abr" || rc.mode == "vbr") av_dict_set(o, "multipass", "fullres", 0);
  } else if (name.find("qsv") != std::string::npos) {
    if (q) ctx->global_quality = (int)std::lround(crf + 2);
    av_dict_set(o, "preset", rc.speed == "fastest" || rc.speed == "fast" ? "faster" : rc.speed == "medium" ? "medium" : "slower", 0);
  } else if (name.find("amf") != std::string::npos) {
    if (q) {
      av_dict_set(o, "rc", "cqp", 0);
      setInt("qp_i", std::lround(crf));
      setInt("qp_p", std::lround(crf + 2));
      setInt("qp_b", std::lround(crf + 4));
    } else {
      av_dict_set(o, "rc", rc.mode == "cbr" ? "cbr" : "vbr_peak", 0);
    }
    av_dict_set(o, "quality", rc.speed == "fastest" || rc.speed == "fast" ? "speed" : "quality", 0);
  } else if (name.find("_mf") != std::string::npos) {
    if (q) {
      av_dict_set(o, "rate_control", "quality", 0);
      setInt("quality", std::clamp(100 - (long)std::lround(crf * 2.2), 1L, 100L));
    } else {
      av_dict_set(o, "rate_control", rc.mode == "cbr" ? "cbr" : "u_vbr", 0);
    }
    av_dict_set(o, "hw_encoding", "1", 0);
  } else if (name.find("mediacodec") != std::string::npos) {
    ctx->bit_rate = rc.bitrate;
    av_dict_set(o, "bitrate_mode", rc.mode == "cbr" ? "cbr" : "vbr", 0);
  } else if (name == "mpeg4" || name == "mpeg2video" || name == "mjpeg") {
    if (q) {
      // qscale 2 (best) .. 31: map the x264 CRF scale roughly
      ctx->flags |= AV_CODEC_FLAG_QSCALE;
      ctx->global_quality = (int)(FF_QP2LAMBDA * std::clamp((crf - 14) / 2.0, 2.0, 31.0));
    }
    if (name != "mjpeg") ctx->max_b_frames = 0;
  } else {
    ctx->bit_rate = rc.bitrate;
    if (name == "libopenh264") {
      av_dict_set(o, "rc_mode", "bitrate", 0);
      // OpenH264 cannot go below a content-dependent bitrate floor without
      // dropping frames; frame skipping is enabled only as the last step of a
      // strict size target (see runTranscode), never by default.
      av_dict_set(o, "allow_skip_frames", rc.allowSkip ? "1" : "0", 0);
    }
  }
}

void freeEncoder(AVCodecContext*& c) {
  if (!c) return;
  av_freep(&c->stats_in);
  avcodec_free_context(&c);
}

// ------------------------------------------------------------------ pipeline state
struct OStream {
  int in = -1;
  AVMediaType type = AVMEDIA_TYPE_UNKNOWN;
  AVStream* ost = nullptr;
  bool copy = false, cover = false;
  AVCodecContext* dec = nullptr;
  AVCodecContext* enc = nullptr;
  AVFilterGraph* graph = nullptr;
  AVFilterContext* src = nullptr;
  AVFilterContext* sink = nullptr;
  std::string encName;
  bool flushed = false, sawKey = false, pastEnd = false;
  double outTime = 0;
  int64_t frames = 0;
  int64_t copyBase = 0;     // input time base: subtract from copied packets
  int64_t copyShift = 0;    // input time base: audio offset for copy
};

struct Pipeline {
  AVFormatContext* in = nullptr;
  AVFormatContext* out = nullptr;
  std::vector<OStream> os;
  std::map<int, int> byInput;  // input stream -> os index
  AVPacket* pkt = nullptr;
  AVFrame* frame = nullptr;
  AVFrame* filt = nullptr;
  std::string stats;  // two-pass statistics (pass 1)
  ~Pipeline() {
    for (auto& o : os) {
      if (o.dec) avcodec_free_context(&o.dec);
      freeEncoder(o.enc);
      if (o.graph) avfilter_graph_free(&o.graph);
    }
    if (out) {
      if (!(out->oformat->flags & AVFMT_NOFILE) && out->pb) avio_closep(&out->pb);
      avformat_free_context(out);
    }
    if (in) avformat_close_input(&in);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    av_frame_free(&filt);
  }
};

/// Frees the codec / filter resources of an output stream that was being set
/// up when an error was thrown (before it was handed to the Pipeline, whose
/// destructor frees the streams it owns).
struct OStreamGuard {
  OStream& o;
  bool owned = true;
  explicit OStreamGuard(OStream& s) : o(s) {}
  void release() { owned = false; }
  ~OStreamGuard() {
    if (!owned) return;
    if (o.dec) avcodec_free_context(&o.dec);
    freeEncoder(o.enc);
    if (o.graph) avfilter_graph_free(&o.graph);
  }
};

int streamRotation(AVStream* st) {
  const AVPacketSideData* sd = av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
  if (!sd || sd->size < 36) return 0;
  double r = -av_display_rotation_get((const int32_t*)sd->data);
  int rot = ((int)std::lround(r / 90.0) * 90) % 360;
  return rot < 0 ? rot + 360 : rot;
}

bool parseAspect(const std::string& a, double& out) {
  if (a.empty() || a == "original") return false;
  int x = 0, y = 0;
  if (std::sscanf(a.c_str(), "%d:%d", &x, &y) == 2 && x > 0 && y > 0) {
    out = (double)x / y;
    return true;
  }
  return false;
}

int even(double v) { return std::max(2, (int)std::lround(v / 2) * 2); }

/// Encoder delay of a copied audio stream when the demuxer signals it only as
/// "skip samples" on the first packet (MP3 LAME tag, AAC in MP4 edit lists).
/// Copying it into the output keeps gapless start trimming intact.
int firstSkipSamples(const std::string& path, int stream) {
  AVFormatContext* f = nullptr;
  std::string err;
  if (openInput(path, &f, err) < 0) return 0;
  AVPacket* pk = av_packet_alloc();
  int skip = 0;
  for (int i = 0; i < 64 && av_read_frame(f, pk) >= 0; ++i) {
    if (pk->stream_index == stream) {
      size_t sz = 0;
      const uint8_t* sd = av_packet_get_side_data(pk, AV_PKT_DATA_SKIP_SAMPLES, &sz);
      if (sd && sz >= 4) skip = (int)(sd[0] | sd[1] << 8 | sd[2] << 16 | (uint32_t)sd[3] << 24);
      av_packet_unref(pk);
      break;
    }
    av_packet_unref(pk);
  }
  av_packet_free(&pk);
  avformat_close_input(&f);
  return skip > 0 && skip < 1 << 16 ? skip : 0;
}

const std::set<std::string>& privateKeys() {
  static const std::set<std::string> k = {"location", "location-eng", "com.apple.quicktime.location.ISO6709", "com.apple.quicktime.location.accuracy.horizontal",
                                          "com.android.location", "com.apple.quicktime.make", "com.apple.quicktime.model", "com.apple.quicktime.software",
                                          "com.android.manufacturer", "com.android.model", "com.android.version", "make", "model", "artist_device",
                                          "author", "copyright_owner", "gps", "GPSLatitude", "GPSLongitude", "xyz", "©xyz", "serial", "device_serial",
                                          "com.apple.quicktime.author", "com.apple.quicktime.content.identifier"};
  return k;
}

}  // namespace

// ------------------------------------------------------------------ one encode
namespace {

struct Attempt {
  int64_t vBitrate = 0;  // bits/s (0 = quality mode)
  int height = 0;        // 0 = keep / settings
  int aKbps = 0;
  AVRational fps{0, 1};
  int pass = 0;          // 0 single, 1/2 two-pass
  std::string stats;
  int gopSecX10 = 20;
  bool allowSkip = false;  // last resort of strict size targets
};

[[noreturn]] void fail(const std::string& m) { throw std::runtime_error(m); }

/// Builds the video filter chain (rotation, crop, scale/fit, fps, denoise, format).
std::string videoFilters(const Settings& s, AVStream* ist, int srcW, int srcH, int& outW, int& outH, const Attempt& at, AVPixelFormat pf,
                         double base, json& notes) {
  std::vector<std::string> f;
  int rot = s.autorotate ? streamRotation(ist) : 0;
  if (rot == 90) f.push_back("transpose=clock");
  else if (rot == 270) f.push_back("transpose=cclock");
  else if (rot == 180) f.push_back("hflip,vflip");
  if (rot == 90 || rot == 270) std::swap(srcW, srcH);
  if (s.from > 0 || s.to > 0) {
    char b[128];
    if (s.to > s.from) std::snprintf(b, sizeof b, "trim=start=%.6f:end=%.6f", s.from, s.to);
    else std::snprintf(b, sizeof b, "trim=start=%.6f", s.from);
    f.push_back(b);
  }
  {
    char b[64];
    std::snprintf(b, sizeof b, "setpts=PTS-%.6f/TB", base);
    f.push_back(b);
  }
  // advanced crop rectangle (normalised)
  if (s.cropRect.is_object() && s.cropRect.value("w", 1.0) > 0 && s.cropRect.value("w", 1.0) < 1.0001) {
    double x = s.cropRect.value("x", 0.0), y = s.cropRect.value("y", 0.0), w = s.cropRect.value("w", 1.0), h = s.cropRect.value("h", 1.0);
    if (w < 0.999 || h < 0.999) {
      int cw = even(srcW * w), ch = even(srcH * h);
      char b[128];
      std::snprintf(b, sizeof b, "crop=%d:%d:%d:%d", cw, ch, (int)(srcW * x), (int)(srcH * y));
      f.push_back(b);
      srcW = cw;
      srcH = ch;
    }
  }
  // sample aspect ratio -> display size
  AVRational sar = ist->codecpar->sample_aspect_ratio;
  double dispW = srcW * (sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1.0);
  double srcAspect = dispW / srcH;
  double outAspect = srcAspect;
  bool aspectChange = parseAspect(s.aspect, outAspect);
  int H = at.height > 0 ? at.height : s.height > 0 ? s.height : srcH;
  int W = s.width > 0 && at.height == 0 ? s.width : even(H * outAspect);
  if (s.width > 0 && s.height > 0 && at.height == 0) {
    W = s.width;
    H = s.height;
    aspectChange = std::fabs((double)W / H - srcAspect) > 0.01;
    outAspect = (double)W / H;
  }
  W = even(W);
  H = even(H);
  char b[512];
  std::string fit = s.fit;
  if (!aspectChange || fit == "stretch") {
    if (W != srcW || H != srcH || (sar.num > 0 && sar.num != sar.den)) {
      std::snprintf(b, sizeof b, "scale=%d:%d:flags=bicubic,setsar=1", W, H);
      f.push_back(b);
    }
    if (fit == "stretch" && aspectChange) notes.push_back("Stretch changes the picture's proportions (people look wider or thinner).");
  } else if (fit == "fill" || fit == "crop") {
    std::snprintf(b, sizeof b, "scale=%d:%d:force_original_aspect_ratio=increase:flags=bicubic,crop=%d:%d,setsar=1", W, H, W, H);
    f.push_back(b);
  } else if (fit == "blur") {
    int bw = even(W / 8.0), bh = even(H / 8.0);
    std::snprintf(b, sizeof b,
                  "split[a][b];[a]scale=%d:%d:force_original_aspect_ratio=increase,crop=%d:%d,gblur=sigma=6,scale=%d:%d[bg];"
                  "[b]scale=%d:%d:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=bicubic[fg];[bg][fg]overlay=(W-w)/2:(H-h)/2,setsar=1",
                  bw, bh, bw, bh, W, H, W, H);
    f.push_back(b);
  } else {  // fit / pad
    std::snprintf(b, sizeof b, "scale=%d:%d:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=bicubic,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=%s,setsar=1",
                  W, H, W, H, fit == "pad" ? s.padColor.c_str() : "black");
    f.push_back(b);
  }
  if (s.denoise) {
    if (avfilter_get_by_name("atadenoise")) f.push_back("atadenoise");
    else notes.push_back("Denoise is not available in this build (filter missing) - skipped.");
  }
  if (at.fps.num > 0) {
    std::snprintf(b, sizeof b, "fps=%d/%d", at.fps.num, at.fps.den);
    f.push_back(b);
  }
  std::snprintf(b, sizeof b, "format=%s", av_get_pix_fmt_name(pf));
  f.push_back(b);
  outW = W;
  outH = H;
  std::string chain;
  for (auto& x : f) chain += (chain.empty() ? "" : ",") + x;
  return chain;
}

bool configureGraph(OStream& o, const std::string& srcArgs, const char* srcName, const char* sinkName, const std::string& chain, std::string& err) {
  o.graph = avfilter_graph_alloc();
  const AVFilter* bs = avfilter_get_by_name(srcName);
  const AVFilter* bk = avfilter_get_by_name(sinkName);
  if (avfilter_graph_create_filter(&o.src, bs, "in", srcArgs.c_str(), nullptr, o.graph) < 0 ||
      avfilter_graph_create_filter(&o.sink, bk, "out", nullptr, nullptr, o.graph) < 0) {
    err = "filter graph allocation failed";
    return false;
  }
  AVFilterInOut* outputs = avfilter_inout_alloc();
  AVFilterInOut* inputs = avfilter_inout_alloc();
  outputs->name = av_strdup("in");
  outputs->filter_ctx = o.src;
  outputs->pad_idx = 0;
  outputs->next = nullptr;
  inputs->name = av_strdup("out");
  inputs->filter_ctx = o.sink;
  inputs->pad_idx = 0;
  inputs->next = nullptr;
  int r = avfilter_graph_parse_ptr(o.graph, chain.c_str(), &inputs, &outputs, nullptr);
  avfilter_inout_free(&inputs);
  avfilter_inout_free(&outputs);
  if (r >= 0) r = avfilter_graph_config(o.graph, nullptr);
  if (r < 0) {
    err = "filter setup failed (" + averr(r) + "): " + chain;
    return false;
  }
  return true;
}

int pickSampleRate(const AVCodec* c, int want) {
  const void* out = nullptr;
  int n = 0;
  if (avcodec_get_supported_config(nullptr, c, AV_CODEC_CONFIG_SAMPLE_RATE, 0, &out, &n) < 0 || !out || n <= 0) return want;
  const int* r = (const int*)out;
  int best = r[0];
  for (int i = 0; i < n; ++i) {
    if (r[i] == want) return want;
    if (std::abs(r[i] - want) < std::abs(best - want) || (std::abs(r[i] - want) == std::abs(best - want) && r[i] > best)) best = r[i];
  }
  return best;
}

AVSampleFormat pickSampleFmt(const AVCodec* c) {
  const void* out = nullptr;
  int n = 0;
  if (avcodec_get_supported_config(nullptr, c, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &out, &n) < 0 || !out || n <= 0) return AV_SAMPLE_FMT_FLTP;
  const AVSampleFormat* f = (const AVSampleFormat*)out;
  for (AVSampleFormat w : {AV_SAMPLE_FMT_FLTP, AV_SAMPLE_FMT_FLT, AV_SAMPLE_FMT_S16P, AV_SAMPLE_FMT_S16, AV_SAMPLE_FMT_S32})
    for (int i = 0; i < n; ++i)
      if (f[i] == w) return w;
  return f[0];
}

int maxChannels(const AVCodec* c) {
  const void* out = nullptr;
  int n = 0;
  if (avcodec_get_supported_config(nullptr, c, AV_CODEC_CONFIG_CHANNEL_LAYOUT, 0, &out, &n) < 0 || !out || n <= 0) return 8;
  const AVChannelLayout* l = (const AVChannelLayout*)out;
  int m = 0;
  for (int i = 0; i < n; ++i) m = std::max(m, l[i].nb_channels);
  return m;
}

json encodeOnce(Job& job, Settings& s, const Attempt& at, double progBase, double progSpan) {
  Pipeline P;
  json notes = json::array();
  std::string err;
  if (openInput(s.in, &P.in, err, s.tolerant, s.inputFormat.empty() ? nullptr : s.inputFormat.c_str()) < 0) fail(err);
  AVFormatContext* ic = P.in;
  const bool pass1 = at.pass == 1;
  // ---- choose input streams
  int vIn = s.videoStream;
  if (vIn < 0 || vIn >= (int)ic->nb_streams || ic->streams[vIn]->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) {
    vIn = av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vIn >= 0 && (ic->streams[vIn]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
      vIn = -1;
      for (unsigned i = 0; i < ic->nb_streams; ++i)
        if (ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(ic->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
          vIn = (int)i;
          break;
        }
    }
  }
  if (s.vMode == "drop") vIn = -1;
  std::vector<int> aIns;
  if (s.aMode != "drop") {
    if (s.allAudio) {
      for (unsigned i = 0; i < ic->nb_streams; ++i)
        if (ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) aIns.push_back((int)i);
    } else if (!s.audioStreams.empty()) {
      for (int i : s.audioStreams)
        if (i >= 0 && i < (int)ic->nb_streams && ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) aIns.push_back(i);
    } else {
      int a = av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
      if (a >= 0) aIns.push_back(a);
    }
  }
  if (pass1) aIns.clear();
  if (vIn < 0 && aIns.empty()) fail(s.vMode == "drop" ? "The file has no audio stream to keep." : "The file has no audio or video stream.");
  const bool needVideo = vIn >= 0;
  // ---- output
  const std::string target = pass1 ? "" : s.part;
  if (!pass1) {
    if (avformat_alloc_output_context2(&P.out, nullptr, s.muxer.c_str(), target.c_str()) < 0 || !P.out)
      fail("The output format '" + s.container + "' is not available in this build.");
  } else {
    // pass 1 writes nothing; the real muxer is only used for its flags
    avformat_alloc_output_context2(&P.out, nullptr, s.muxer.c_str(), nullptr);
    if (!P.out) fail("The output format '" + s.container + "' is not available in this build.");
  }
  AVFormatContext* oc = P.out;
  if (s.spherical) oc->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;  // allows sv3d / st3d spherical boxes in MP4 / MOV
  const bool globalHeader = oc->oformat->flags & AVFMT_GLOBALHEADER;
  // range base: copied video starts at the keyframe before 'from'
  double base = s.from;
  double startTime = ic->start_time != AV_NOPTS_VALUE ? ic->start_time / (double)AV_TIME_BASE : 0;
  if (s.from <= 0) base = startTime > 0 ? startTime : 0;
  // ---- video
  auto vCopyAllowed = [&](AVStream* ist) {
    std::string codec = avcodec_get_name(ist->codecpar->codec_id);
    return containerSupports(s.muxer, codec);
  };
  int outW = 0, outH = 0;
  if (needVideo) {
    AVStream* ist = ic->streams[vIn];
    std::string srcCodec = avcodec_get_name(ist->codecpar->codec_id);
    bool transform = s.width > 0 || s.height > 0 || at.height > 0 || at.fps.num > 0 || s.denoise || s.cropRect.is_object() ||
                     (s.aspect != "original" && !s.aspect.empty()) || at.vBitrate > 0 || s.targetMB > 0 ||
                     (!s.encoder.empty() && s.encoder != "auto") || s.vBitrate > 0 || s.crf >= 0;
    bool wantCopy = s.vMode == "copy" || (s.vMode == "auto" && !transform && (s.vCodec == "original" || s.vCodec == srcCodec || s.vCodec.empty()));
    if (wantCopy && !vCopyAllowed(ist)) {
      if (s.vMode == "copy")
        fail("The " + s.container + " container cannot hold " + srcCodec + " video, so it must be re-encoded (choose a video codec).");
      notes.push_back("The " + s.container + " container cannot hold " + srcCodec + " video: it is re-encoded.");
      wantCopy = false;
    }
    OStream o;
    OStreamGuard oGuard(o);
    o.in = vIn;
    o.type = AVMEDIA_TYPE_VIDEO;
    o.copy = wantCopy && !pass1;
    if (o.copy) {
      o.ost = avformat_new_stream(oc, nullptr);
      avcodec_parameters_copy(o.ost->codecpar, ist->codecpar);
      o.ost->codecpar->codec_tag = 0;
      o.ost->time_base = ist->time_base;
      o.ost->avg_frame_rate = ist->avg_frame_rate;
      o.ost->r_frame_rate = ist->r_frame_rate;
      if (s.rotation >= 0) {
        // set / replace the display rotation (metadata only, no re-encoding)
        AVPacketSideData* sd = av_packet_side_data_new(&o.ost->codecpar->coded_side_data, &o.ost->codecpar->nb_coded_side_data,
                                                       AV_PKT_DATA_DISPLAYMATRIX, 9 * sizeof(int32_t), 0);
        if (sd) av_display_rotation_set((int32_t*)sd->data, -(double)s.rotation);
      }
      outW = ist->codecpar->width;
      outH = ist->codecpar->height;
      o.encName = "copy";
    } else {
      if (s.vMode == "copy") fail("Video copy is not possible with the requested changes.");
      std::string codec = s.vCodec == "original" ? (std::string)encoderFamily(srcCodec) : s.vCodec;
      const AVCodec* dc = avcodec_find_decoder(ist->codecpar->codec_id);
      if (!dc) fail("This build cannot decode " + srcCodec + " video, so it cannot be converted.");
      o.dec = avcodec_alloc_context3(dc);
      avcodec_parameters_to_context(o.dec, ist->codecpar);
      o.dec->pkt_timebase = ist->time_base;
      o.dec->thread_count = 0;
      if (avcodec_open2(o.dec, dc, nullptr) < 0) fail("The " + srcCodec + " decoder could not be opened.");
      // encoder candidates
      std::vector<std::string> list;
      if (!s.encoder.empty() && s.encoder != "auto") list.push_back(s.encoder);
      for (auto& n : encoderCandidates(codec, s.hw))
        if (std::find(list.begin(), list.end(), n) == list.end()) list.push_back(n);
      RateControl rc;
      rc.speed = s.speed;
      rc.gopSec = at.gopSecX10 / 10.0;
      rc.profile = s.profile;
      rc.pass = at.pass;
      rc.stats = at.stats;
      rc.allowSkip = at.allowSkip;
      if (at.vBitrate > 0) {
        rc.mode = s.rateMode.empty() || s.rateMode == "quality" ? "abr" : s.rateMode;
        rc.bitrate = at.vBitrate;
        rc.maxrate = s.maxrate;
      } else {
        rc.mode = s.rateMode.empty() ? "quality" : s.rateMode;
        rc.crf = s.crf >= 0 ? s.crf : (s.quality == "maximum" || s.quality == "original" ? 17 : s.quality == "balanced" ? 23 : s.quality == "small" ? 27 : s.quality == "maxCompression" ? 30 : 20);
        rc.bitrate = s.vBitrate > 0 ? s.vBitrate : 0;
        rc.maxrate = s.maxrate;
      }
      if (at.pass > 0) {
        std::vector<std::string> tp;
        for (auto& n : list)
          if (supportsTwoPass(n)) tp.push_back(n);
        list = tp;
      }
      std::string tried;
      for (const std::string& name : list) {
        const AVCodec* enc = avcodec_find_encoder_by_name(name.c_str());
        if (!enc) continue;
        if (isHardwareEncoder(name) && s.hw == "software") continue;
        AVPixelFormat pf = pickPixFmt(enc, s.pixFmt);
        // build filters for this encoder's pixel format
        if (o.graph) avfilter_graph_free(&o.graph);
        json fnotes = json::array();
        std::string chain = videoFilters(s, ist, ist->codecpar->width, ist->codecpar->height, outW, outH, at, pf, base, fnotes);
        char args[512];
        AVRational sar = ist->codecpar->sample_aspect_ratio;
        std::snprintf(args, sizeof args, "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d:pixel_aspect=%d/%d", o.dec->width, o.dec->height, o.dec->pix_fmt,
                      ist->time_base.num, ist->time_base.den, sar.num > 0 ? sar.num : 1, sar.den > 0 ? sar.den : 1);
        std::string ferr;
        if (!configureGraph(o, args, "buffer", "buffersink", chain, ferr)) fail(ferr);
        AVCodecContext* ctx = avcodec_alloc_context3(enc);
        ctx->width = av_buffersink_get_w(o.sink);
        ctx->height = av_buffersink_get_h(o.sink);
        ctx->pix_fmt = (AVPixelFormat)av_buffersink_get_format(o.sink);
        ctx->sample_aspect_ratio = av_buffersink_get_sample_aspect_ratio(o.sink);
        AVRational fr = av_buffersink_get_frame_rate(o.sink);
        if (fr.num <= 0) fr = ist->avg_frame_rate.num > 0 ? ist->avg_frame_rate : ist->r_frame_rate;
        if (fr.num <= 0) fr = {30, 1};
        ctx->framerate = fr;
        ctx->time_base = av_buffersink_get_time_base(o.sink);
        ctx->gop_size = std::max(1, (int)std::lround(av_q2d(fr) * rc.gopSec));
        ctx->max_b_frames = name.find("mediacodec") != std::string::npos || name == "libopenh264" || name.find("_mf") != std::string::npos ? 0 : 2;
        ctx->thread_count = 0;
        ctx->color_range = AVCOL_RANGE_MPEG;
        ctx->colorspace = ctx->height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
        ctx->color_primaries = ctx->height >= 720 ? AVCOL_PRI_BT709 : AVCOL_PRI_SMPTE170M;
        ctx->color_trc = ctx->height >= 720 ? AVCOL_TRC_BT709 : AVCOL_TRC_SMPTE170M;
        if (globalHeader) ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        AVDictionary* opts = nullptr;
        RateControl rcUse = rc;
        if (rcUse.mode == "quality" && !supportsCrf(name) && rcUse.bitrate <= 0) {
          // no constant-quality mode (OpenH264, most MediaCodec encoders): use the
          // planner's estimate for this quality level (Video Editor 1.1.0 rule)
          double bpp = s.quality == "maximum" || s.quality == "original" ? 0.20 : s.quality == "balanced" ? 0.07 : s.quality == "small" ? 0.045
                       : s.quality == "maxCompression"                    ? 0.03
                                                                          : 0.11;
          double eff = codec == "hevc" ? 0.65 : codec == "vp9" ? 0.70 : codec == "av1" ? 0.55 : 1.0;
          double motion = std::clamp(s.motion, 0.0, 1.0);
          rcUse.bitrate = (int64_t)(bpp * eff * (0.75 + 0.85 * motion) * ctx->width * ctx->height * av_q2d(fr));
          rcUse.bitrate = std::max<int64_t>(rcUse.bitrate, 150000);
        }
        configure(ctx, name, rcUse, &opts);
        int r = avcodec_open2(ctx, enc, &opts);
        av_dict_free(&opts);
        if (r >= 0) {
          o.enc = ctx;
          o.encName = name;
          for (auto& n : fnotes) notes.push_back(n);
          break;
        }
        tried += name + ": " + averr(r) + "; ";
        freeEncoder(ctx);
      }
      if (!o.enc) {
        if (at.pass > 0) fail("Two-pass encoding needs libvpx (VP8 / VP9) in this build; it is not available for " + codec + ".");
        fail("No working " + codec + " encoder in this build" + (tried.empty() ? "." : " (" + tried + ")."));
      }
      if (!list.empty() && o.encName != list.front() && !s.encoder.empty() && s.encoder != "auto")
        notes.push_back("Encoder '" + s.encoder + "' is not available here; used '" + o.encName + "' instead.");
      if (!pass1) {
        o.ost = avformat_new_stream(oc, nullptr);
        avcodec_parameters_from_context(o.ost->codecpar, o.enc);
        o.ost->time_base = o.enc->time_base;
        o.ost->avg_frame_rate = o.enc->framerate;
      }
    }
    if (!pass1 && o.ost && s.copyMeta) av_dict_copy(&o.ost->metadata, ist->metadata, 0);
    if (o.ost) o.ost->disposition = ist->disposition & ~AV_DISPOSITION_ATTACHED_PIC;
    P.byInput[vIn] = (int)P.os.size();
    oGuard.release();
    P.os.push_back(o);
  }
  // ---- audio
  for (int aIn : aIns) {
    AVStream* ist = ic->streams[aIn];
    std::string srcCodec = avcodec_get_name(ist->codecpar->codec_id);
    bool transform = s.aBitrate > 0 || s.sampleRate > 0 || s.channels > 0 || std::fabs(s.tempo - 1) > 1e-6 || s.normalize || s.drc ||
                     (s.targetMB > 0 && !needVideo) || at.aKbps > 0 || (s.offsetMs < 0 && false);
    bool sameCodec = s.aCodec == "original" || s.aCodec == srcCodec || s.aCodec.empty();
    bool wantCopy = s.aMode == "copy" || (s.aMode == "auto" && !transform && sameCodec);
    if (wantCopy && !containerSupports(s.muxer, srcCodec)) {
      if (s.aMode == "copy") fail("The " + s.container + " container cannot hold " + srcCodec + " audio, so it must be converted.");
      notes.push_back("The " + s.container + " container cannot hold " + srcCodec + " audio: it is converted.");
      wantCopy = false;
    }
    OStream o;
    OStreamGuard oGuard(o);
    o.in = aIn;
    o.type = AVMEDIA_TYPE_AUDIO;
    o.copy = wantCopy;
    if (o.copy) {
      o.ost = avformat_new_stream(oc, nullptr);
      avcodec_parameters_copy(o.ost->codecpar, ist->codecpar);
      o.ost->codecpar->codec_tag = 0;
      o.ost->time_base = ist->time_base;
      o.encName = "copy";
      o.copyShift = av_rescale_q((int64_t)std::llround(s.offsetMs * 1000), {1, 1000000}, ist->time_base);
      if (o.ost->codecpar->initial_padding <= 0 && s.from <= 0) {
        int skip = firstSkipSamples(s.in, aIn);
        if (skip > 0) o.ost->codecpar->initial_padding = skip;
      }
    } else {
      if (s.aMode == "copy") fail("Audio copy is not possible with the requested changes.");
      const AVCodec* dc = avcodec_find_decoder(ist->codecpar->codec_id);
      if (!dc) fail("This build cannot decode " + srcCodec + " audio.");
      o.dec = avcodec_alloc_context3(dc);
      avcodec_parameters_to_context(o.dec, ist->codecpar);
      o.dec->pkt_timebase = ist->time_base;
      if (avcodec_open2(o.dec, dc, nullptr) < 0) fail("The " + srcCodec + " audio decoder could not be opened.");
      std::string codec = s.aCodec == "original" ? srcCodec : s.aCodec;
      const AVCodec* enc = nullptr;
      std::string name;
      for (auto& n : encoderCandidates(codec, "software"))
        if ((enc = avcodec_find_encoder_by_name(n.c_str()))) {
          name = n;
          break;
        }
      if (!enc) fail("No " + codec + " audio encoder in this build.");
      AVCodecContext* ctx = avcodec_alloc_context3(enc);
      int srcRate = ist->codecpar->sample_rate > 0 ? ist->codecpar->sample_rate : 48000;
      int wantRate = s.sampleRate > 0 ? s.sampleRate : srcRate;
      int rate = pickSampleRate(enc, wantRate);
      if (rate != wantRate) notes.push_back(name + " does not support " + std::to_string(wantRate) + " Hz: resampled to " + std::to_string(rate) + " Hz.");
      int srcCh = std::max(1, ist->codecpar->ch_layout.nb_channels);
      int ch = s.channels > 0 ? s.channels : srcCh;
      int mx = maxChannels(enc);
      if (ch > mx) {
        notes.push_back(name + " supports up to " + std::to_string(mx) + " channels: downmixed from " + std::to_string(ch) + ".");
        ch = mx;
      }
      if (name == "libopus" && ch > 2) ch = 2;
      av_channel_layout_default(&ctx->ch_layout, ch);
      ctx->sample_rate = rate;
      ctx->sample_fmt = pickSampleFmt(enc);
      ctx->time_base = {1, rate};
      int kbps = at.aKbps > 0 ? at.aKbps : s.aBitrate;
      bool lossless = name == "flac" || name == "alac" || name.rfind("pcm_", 0) == 0;
      if (!lossless) {
        if (s.vbr && s.aQuality >= 0 && name == "libmp3lame") {
          ctx->flags |= AV_CODEC_FLAG_QSCALE;
          ctx->global_quality = (int)(FF_QP2LAMBDA * s.aQuality);
        } else {
          if (kbps <= 0) kbps = ch >= 2 ? 192 : 96;
          ctx->bit_rate = (int64_t)kbps * 1000;
        }
      }
      if (name == "libopus") ctx->sample_rate = 48000, ctx->time_base = {1, 48000}, rate = 48000;
      if (globalHeader) ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
      if (name == "opus" || name == "vorbis") ctx->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
      int r = avcodec_open2(ctx, enc, nullptr);
      if (r < 0) {
        avcodec_free_context(&ctx);
        fail("The " + name + " encoder could not be opened (" + averr(r) + ").");
      }
      o.enc = ctx;
      o.encName = name;
      // filter chain: trim, offset, tempo, loudness, dynamics, format
      std::vector<std::string> f;
      char b[256];
      if (s.from > 0 || s.to > 0) {
        if (s.to > s.from) std::snprintf(b, sizeof b, "atrim=start=%.6f:end=%.6f", s.from, s.to);
        else std::snprintf(b, sizeof b, "atrim=start=%.6f", s.from);
        f.push_back(b);
      }
      std::snprintf(b, sizeof b, "asetpts=PTS-%.6f/TB", base);
      f.push_back(b);
      f.push_back("aresample=async=1000:first_pts=0");
      if (s.offsetMs > 0.5) {
        std::snprintf(b, sizeof b, "adelay=delays=%.0f:all=1", s.offsetMs);
        f.push_back(b);
      } else if (s.offsetMs < -0.5) {
        std::snprintf(b, sizeof b, "atrim=start=%.6f,asetpts=PTS-STARTPTS", -s.offsetMs / 1000.0);
        f.push_back(b);
      }
      if (std::fabs(s.tempo - 1) > 1e-6) {
        double t = s.tempo;
        while (t > 2.0) {
          f.push_back("atempo=2.0");
          t /= 2.0;
        }
        while (t < 0.5) {
          f.push_back("atempo=0.5");
          t /= 0.5;
        }
        std::snprintf(b, sizeof b, "atempo=%.8f", t);
        f.push_back(b);
      }
      if (s.normalize) f.push_back("loudnorm=I=-16:TP=-1.5:LRA=11");
      if (s.drc) f.push_back("acompressor=threshold=-18dB:ratio=3:attack=20:release=250:makeup=2");
      char lay[64];
      av_channel_layout_describe(&ctx->ch_layout, lay, sizeof lay);
      std::snprintf(b, sizeof b, "aresample=%d,aformat=sample_fmts=%s:sample_rates=%d:channel_layouts=%s", rate, av_get_sample_fmt_name(ctx->sample_fmt), rate, lay);
      f.push_back(b);
      std::string chain;
      for (auto& x : f) chain += (chain.empty() ? "" : ",") + x;
      char inLay[64];
      AVChannelLayout il;
      if (o.dec->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&il, o.dec->ch_layout.nb_channels);
      else av_channel_layout_copy(&il, &o.dec->ch_layout);
      av_channel_layout_describe(&il, inLay, sizeof inLay);
      av_channel_layout_uninit(&il);
      char args[512];
      std::snprintf(args, sizeof args, "time_base=%d/%d:sample_rate=%d:sample_fmt=%s:channel_layout=%s", ist->time_base.num, ist->time_base.den,
                    o.dec->sample_rate, av_get_sample_fmt_name(o.dec->sample_fmt), inLay);
      std::string ferr;
      if (!configureGraph(o, args, "abuffer", "abuffersink", chain, ferr)) fail(ferr);
      if (!(enc->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE) && ctx->frame_size > 0) av_buffersink_set_frame_size(o.sink, ctx->frame_size);
      o.ost = avformat_new_stream(oc, nullptr);
      avcodec_parameters_from_context(o.ost->codecpar, ctx);
      o.ost->time_base = ctx->time_base;
    }
    if (s.copyMeta) av_dict_copy(&o.ost->metadata, ist->metadata, 0);
    o.ost->disposition = ist->disposition;
    P.byInput[aIn] = (int)P.os.size();
    oGuard.release();
    P.os.push_back(o);
  }
  // ---- subtitles, cover art
  if (!pass1) {
    for (unsigned i = 0; i < ic->nb_streams; ++i) {
      AVStream* ist = ic->streams[i];
      auto t = ist->codecpar->codec_type;
      bool cover = t == AVMEDIA_TYPE_VIDEO && (ist->disposition & AV_DISPOSITION_ATTACHED_PIC);
      bool sub = t == AVMEDIA_TYPE_SUBTITLE;
      if (!(cover && s.coverArt && s.cover.empty()) && !(sub && s.subs != "drop")) continue;
      if (sub && (s.from > 0 || s.to > 0)) continue;
      std::string codec = avcodec_get_name(ist->codecpar->codec_id);
      if (!containerSupports(s.muxer, codec) || (cover && !(s.muxer == "mp3" || s.muxer == "ipod" || s.muxer == "mp4" || s.muxer == "mov" || s.muxer == "flac" || s.muxer == "matroska"))) {
        notes.push_back(std::string(cover ? "Cover art" : "Subtitle stream") + " (" + codec + ") cannot be stored in " + s.container + " and was left out.");
        continue;
      }
      OStream o;
      o.in = (int)i;
      o.type = t;
      o.copy = true;
      o.cover = cover;
      o.ost = avformat_new_stream(oc, nullptr);
      avcodec_parameters_copy(o.ost->codecpar, ist->codecpar);
      o.ost->codecpar->codec_tag = 0;
      o.ost->time_base = ist->time_base;
      o.ost->disposition = ist->disposition;
      av_dict_copy(&o.ost->metadata, ist->metadata, 0);
      o.encName = "copy";
      P.byInput[(int)i] = (int)P.os.size();
      P.os.push_back(o);
    }
  }
  // ---- metadata
  if (!pass1) {
    if (s.copyMeta) av_dict_copy(&oc->metadata, ic->metadata, 0);
    if (s.removePrivate) {
      int removed = 0;
      for (const auto& k : privateKeys())
        if (av_dict_get(oc->metadata, k.c_str(), nullptr, 0)) {
          av_dict_set(&oc->metadata, k.c_str(), nullptr, 0);
          ++removed;
        }
      for (auto& o : P.os)
        for (const auto& k : privateKeys())
          if (o.ost && av_dict_get(o.ost->metadata, k.c_str(), nullptr, 0)) {
            av_dict_set(&o.ost->metadata, k.c_str(), nullptr, 0);
            ++removed;
          }
      notes.push_back("Private metadata removed: " + std::to_string(removed) + " field(s) (location, device make / model / software, author). Technical metadata (rotation, colour, timing) is kept.");
    }
    for (auto& k : s.removeMeta)
      if (k.is_string()) av_dict_set(&oc->metadata, k.get<std::string>().c_str(), nullptr, 0);
    for (auto it = s.setMeta.begin(); it != s.setMeta.end(); ++it) {
      std::string v = it.value().is_string() ? it.value().get<std::string>() : it.value().dump();
      av_dict_set(&oc->metadata, it.key().c_str(), v.empty() ? nullptr : v.c_str(), 0);
    }
    // the encoder tag describes this program honestly
    av_dict_set(&oc->metadata, "encoder", nullptr, 0);
    if (s.chapters && s.from <= 0 && s.to <= 0 && ic->nb_chapters > 0 && (s.muxer == "mp4" || s.muxer == "mov" || s.muxer == "matroska" || s.muxer == "ipod")) {
      for (unsigned i = 0; i < ic->nb_chapters; ++i) {
        AVChapter* c = ic->chapters[i];
        AVChapter* n = (AVChapter*)av_mallocz(sizeof(AVChapter));
        if (!n) break;
        n->id = c->id;
        n->time_base = c->time_base;
        n->start = c->start - av_rescale_q((int64_t)(base * AV_TIME_BASE), AV_TIME_BASE_Q, c->time_base);
        n->end = c->end - av_rescale_q((int64_t)(base * AV_TIME_BASE), AV_TIME_BASE_Q, c->time_base);
        av_dict_copy(&n->metadata, c->metadata, 0);
        av_dynarray_add(&oc->chapters, (int*)&oc->nb_chapters, n);
      }
    }
  }
  // ---- new cover image (metadata editor)
  AVPacket* coverPkt = nullptr;
  int coverIdx = -1;
  if (!pass1 && !s.cover.empty()) {
    AVFormatContext* img = nullptr;
    std::string e2;
    if (openInput(s.cover, &img, e2) >= 0 && img->nb_streams > 0 && img->streams[0]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
      AVStream* cs = avformat_new_stream(oc, nullptr);
      avcodec_parameters_copy(cs->codecpar, img->streams[0]->codecpar);
      cs->codecpar->codec_tag = 0;
      cs->disposition = AV_DISPOSITION_ATTACHED_PIC;
      cs->time_base = {1, 90000};
      coverPkt = av_packet_alloc();
      if (av_read_frame(img, coverPkt) >= 0) coverIdx = cs->index;
      else av_packet_free(&coverPkt);
    } else {
      notes.push_back("The cover image could not be read and was not added.");
    }
    if (img) avformat_close_input(&img);
  }
  // ---- open output
  if (!pass1) {
    if (!(oc->oformat->flags & AVFMT_NOFILE)) {
      int r = avio_open(&oc->pb, target.c_str(), AVIO_FLAG_WRITE);
      if (r < 0) fail("Cannot create the output file (" + averr(r) + "). Check the folder and free space.");
    }
    AVDictionary* mo = nullptr;
    if ((s.muxer == "mp4" || s.muxer == "mov" || s.muxer == "ipod") && s.faststart) av_dict_set(&mo, "movflags", "+faststart", 0);
    int r = avformat_write_header(oc, &mo);
    av_dict_free(&mo);
    if (r < 0) fail("The output could not be started (" + averr(r) + ").");
    if (coverPkt && coverIdx >= 0) {
      coverPkt->stream_index = coverIdx;
      coverPkt->pts = coverPkt->dts = 0;
      coverPkt->flags |= AV_PKT_FLAG_KEY;
      av_interleaved_write_frame(oc, coverPkt);
    }
    if (coverPkt) av_packet_free(&coverPkt);
  }
  // ---- seek for range
  if (s.from > 0) {
    av_seek_frame(ic, -1, (int64_t)(s.from * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
  }
  const double total = std::max(0.04, (s.to > s.from ? s.to : (ic->duration > 0 ? ic->duration / (double)AV_TIME_BASE + startTime : s.from + 1)) - s.from);
  P.pkt = av_packet_alloc();
  P.frame = av_frame_alloc();
  P.filt = av_frame_alloc();
  int64_t encodedFrames = 0;
  bool hwFailed = false;
  std::string hwError;
  // copy base: when a copied video stream is cut, everything starts at its keyframe
  bool copyVideo = false;
  for (auto& o : P.os)
    if (o.type == AVMEDIA_TYPE_VIDEO && o.copy && !o.cover) copyVideo = true;
  double copyBaseSec = base;
  bool copyBaseSet = !(copyVideo && s.from > 0);
  // writes encoder output
  auto writeEncoded = [&](OStream& o) -> bool {
    while (true) {
      int r = avcodec_receive_packet(o.enc, P.pkt);
      if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
      if (r < 0) {
        if (isHardwareEncoder(o.encName)) {
          hwFailed = true;
          hwError = averr(r);
          return false;
        }
        fail("Encoding failed (" + o.encName + ": " + averr(r) + ").");
      }
      if (pass1) {
        if (o.enc->stats_out) P.stats += o.enc->stats_out;
        av_packet_unref(P.pkt);
        continue;
      }
      P.pkt->stream_index = o.ost->index;
      av_packet_rescale_ts(P.pkt, o.enc->time_base, o.ost->time_base);
      if (P.pkt->pts != AV_NOPTS_VALUE) o.outTime = std::max(o.outTime, P.pkt->pts * av_q2d(o.ost->time_base));
      int w = av_interleaved_write_frame(oc, P.pkt);
      if (w < 0) fail("Writing the output failed (" + averr(w) + "). The disk may be full.");
    }
  };
  auto pushFrame = [&](OStream& o, AVFrame* in) -> bool {
    if (o.flushed) return true;  // the filter already ended (end of the selected range)
    int r = av_buffersrc_add_frame_flags(o.src, in, AV_BUFFERSRC_FLAG_KEEP_REF);
    if (r == AVERROR_EOF) {
      o.flushed = true;
      r = 0;
    }
    if (r < 0) fail("Filtering failed (" + averr(r) + ").");
    while (true) {
      r = av_buffersink_get_frame(o.sink, P.filt);
      if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
      if (r < 0) fail("Filtering failed (" + averr(r) + ").");
      P.filt->pict_type = AV_PICTURE_TYPE_NONE;
      if (o.type == AVMEDIA_TYPE_VIDEO) {
        ++encodedFrames;
        if (s.testFailEncoderAfterFrames > 0 && encodedFrames > s.testFailEncoderAfterFrames && s.hw != "software") {
          // test hook (native tests only): behave like a hardware encoder failing mid-stream
          hwFailed = true;
          hwError = "simulated hardware encoder failure (test)";
          av_frame_unref(P.filt);
          return false;
        }
      }
      ++o.frames;
      r = avcodec_send_frame(o.enc, P.filt);
      av_frame_unref(P.filt);
      if (r < 0 && r != AVERROR(EAGAIN)) {
        if (isHardwareEncoder(o.encName)) {
          hwFailed = true;
          hwError = averr(r);
          return false;
        }
        fail("Encoding failed (" + o.encName + ": " + averr(r) + ").");
      }
      if (!writeEncoded(o)) return false;
    }
    return true;
  };
  auto decodeAndPush = [&](OStream& o, AVPacket* pk) -> bool {
    int r = avcodec_send_packet(o.dec, pk);
    if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF) {
      // damaged packet: keep going (counted in the notes)
      return true;
    }
    while (true) {
      r = avcodec_receive_frame(o.dec, P.frame);
      if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
      if (r < 0) break;
      P.frame->pts = P.frame->best_effort_timestamp;
      if (!pushFrame(o, P.frame)) {
        av_frame_unref(P.frame);
        return false;
      }
      av_frame_unref(P.frame);
    }
    return true;
  };
  double lastProgress = -1;
  int64_t loops = 0;
  bool reading = true;
  while (reading && !hwFailed) {
    if ((++loops & 63) == 0 && job.cancelled()) throw Cancelled();
    int r = av_read_frame(ic, P.pkt);
    if (r < 0) break;
    auto it = P.byInput.find(P.pkt->stream_index);
    if (it == P.byInput.end()) {
      av_packet_unref(P.pkt);
      continue;
    }
    OStream& o = P.os[it->second];
    AVStream* ist = ic->streams[o.in];
    double pt = P.pkt->pts != AV_NOPTS_VALUE ? P.pkt->pts * av_q2d(ist->time_base) : P.pkt->dts != AV_NOPTS_VALUE ? P.pkt->dts * av_q2d(ist->time_base) : -1;
    if (s.to > s.from && pt > s.to + 2.0) {
      // past the end of the range for this stream; stop once every stream is past it
      o.pastEnd = true;
      bool all = true;
      for (auto& x : P.os)
        if (!x.cover && x.type != AVMEDIA_TYPE_SUBTITLE && !x.flushed && !x.pastEnd) all = false;
      av_packet_unref(P.pkt);
      if (all) reading = false;
      continue;
    }
    if (o.copy) {
      if (o.cover) {
        P.pkt->stream_index = o.ost->index;
        P.pkt->pts = P.pkt->dts = 0;
        av_interleaved_write_frame(oc, P.pkt);
        continue;
      }
      if (o.type == AVMEDIA_TYPE_VIDEO && !o.sawKey) {
        if (!(P.pkt->flags & AV_PKT_FLAG_KEY)) {
          av_packet_unref(P.pkt);
          continue;
        }
        o.sawKey = true;
        if (!copyBaseSet && pt >= 0) {
          copyBaseSec = pt;
          copyBaseSet = true;
          if (s.from > 0 && std::fabs(pt - s.from) > 0.05) {
            char b[200];
            std::snprintf(b, sizeof b, "Without re-encoding, the cut starts at the keyframe at %.2f s (requested %.2f s).", pt, s.from);
            notes.push_back(b);
          }
        }
      }
      if (!copyBaseSet) {
        av_packet_unref(P.pkt);
        continue;
      }
      if (s.to > s.from && pt > s.to) {
        av_packet_unref(P.pkt);
        continue;
      }
      int64_t b0 = av_rescale_q((int64_t)std::llround(copyBaseSec * AV_TIME_BASE), AV_TIME_BASE_Q, ist->time_base);
      if (P.pkt->pts != AV_NOPTS_VALUE) P.pkt->pts = P.pkt->pts - b0 + o.copyShift;
      if (P.pkt->dts != AV_NOPTS_VALUE) P.pkt->dts = P.pkt->dts - b0 + o.copyShift;
      if (o.type == AVMEDIA_TYPE_AUDIO && P.pkt->pts != AV_NOPTS_VALUE && P.pkt->pts < 0 && (s.from > 0 || s.offsetMs < 0)) {
        // audio before the start of a cut, or moved before zero by a negative offset: dropped
        av_packet_unref(P.pkt);
        continue;
      }
      P.pkt->stream_index = o.ost->index;
      av_packet_rescale_ts(P.pkt, ist->time_base, o.ost->time_base);
      P.pkt->pos = -1;
      if (P.pkt->pts != AV_NOPTS_VALUE) o.outTime = std::max(o.outTime, P.pkt->pts * av_q2d(o.ost->time_base));
      int w = av_interleaved_write_frame(oc, P.pkt);
      if (w < 0) fail("Writing the output failed (" + averr(w) + "). The disk may be full.");
    } else {
      if (o.flushed) {
        av_packet_unref(P.pkt);
      } else {
        bool okp = decodeAndPush(o, P.pkt);
        av_packet_unref(P.pkt);
        if (!okp) break;
      }
      if (o.flushed) {
        bool all = true;
        for (auto& x : P.os)
          if (!x.cover && x.type != AVMEDIA_TYPE_SUBTITLE && !x.flushed && !x.pastEnd) all = false;
        if (all) reading = false;
      }
    }
    // progress
    double done = 0;
    for (auto& x : P.os)
      if (!x.cover && x.type != AVMEDIA_TYPE_SUBTITLE) done = std::max(done, x.outTime);
    double p = std::clamp(done / total, 0.0, 1.0);
    if (p > lastProgress + 0.002) {
      job.setProgress(progBase + progSpan * p);
      lastProgress = p;
    }
  }
  // ---- flush
  if (!hwFailed) {
    for (auto& o : P.os) {
      if (o.copy || !o.dec) continue;
      if (!o.flushed && !decodeAndPush(o, nullptr)) break;
      int fe = o.flushed ? 0 : av_buffersrc_add_frame_flags(o.src, nullptr, 0);
      if (fe >= 0 || fe == AVERROR_EOF) {
        while (av_buffersink_get_frame(o.sink, P.filt) >= 0) {
          P.filt->pict_type = AV_PICTURE_TYPE_NONE;
          ++o.frames;
          int r = avcodec_send_frame(o.enc, P.filt);
          av_frame_unref(P.filt);
          if (r < 0) break;
          if (!writeEncoded(o)) break;
        }
      }
      avcodec_send_frame(o.enc, nullptr);
      if (!writeEncoded(o)) break;
    }
  }
  if (hwFailed) {
    json rj = {{"ok", false}, {"hwFailed", true}, {"error", hwError}};
    return rj;
  }
  if (!pass1) {
    int r = av_write_trailer(oc);
    if (r < 0) fail("Finishing the output failed (" + averr(r) + ").");
    if (!(oc->oformat->flags & AVFMT_NOFILE)) avio_closep(&oc->pb);
  }
  json res = {{"ok", true}, {"notes", notes}, {"width", outW}, {"height", outH}};
  json streams = json::array();
  for (auto& o : P.os) {
    if (o.cover) continue;
    json sj = {{"input", o.in}, {"type", o.type == AVMEDIA_TYPE_VIDEO ? "video" : o.type == AVMEDIA_TYPE_AUDIO ? "audio" : "subtitle"},
               {"mode", o.copy ? "copy" : "encode"}, {"encoder", o.encName}, {"hardware", isHardwareEncoder(o.encName)}};
    if (o.enc) sj["codec"] = o.enc->codec->name;
    streams.push_back(sj);
  }
  res["streams"] = streams;
  res["duration"] = total;
  if (pass1) res["stats"] = P.stats;
  return res;
}

}  // namespace

// ------------------------------------------------------------------ job
json runTranscode(Job& job, const json& request) {
  Settings s = parse(request);
  if (s.in.empty()) return {{"ok", false}, {"error", "No input file."}};
  if (!fileExists(s.in)) return {{"ok", false}, {"error", "The input file does not exist."}};
  std::string bad = checkOutputPath(s.in, s.out);
  if (!bad.empty()) return {{"ok", false}, {"error", bad}};
  if (!av_guess_format(s.muxer.c_str(), nullptr, nullptr)) return {{"ok", false}, {"error", "The output format '" + s.container + "' is not available in this build."}};
  s.part = s.out + ".part";
  if (fileExists(s.part)) removeFile(s.part);  // stale temporary file of an earlier interrupted run
  const std::string inSha = request.value("checksums", true) ? sha256File(s.in, nullptr) : "";
  job.setStage("Analysing");
  // ---- probe input
  AVFormatContext* ic = nullptr;
  std::string err;
  if (openInput(s.in, &ic, err, s.tolerant, s.inputFormat.empty() ? nullptr : s.inputFormat.c_str()) < 0) return {{"ok", false}, {"error", err}};
  double dur = ic->duration > 0 ? ic->duration / (double)AV_TIME_BASE : 0;
  int vs = -1;
  for (unsigned i = 0; i < ic->nb_streams; ++i)
    if (ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(ic->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
      vs = (int)i;
      break;
    }
  int srcW = 0, srcH = 0;
  double fps = 30;
  bool hasAudio = av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
  if (vs >= 0) {
    srcW = ic->streams[vs]->codecpar->width;
    srcH = ic->streams[vs]->codecpar->height;
    int rot = streamRotation(ic->streams[vs]);
    if (s.autorotate && (rot == 90 || rot == 270)) std::swap(srcW, srcH);
    AVRational r = ic->streams[vs]->avg_frame_rate.num > 0 ? ic->streams[vs]->avg_frame_rate : ic->streams[vs]->r_frame_rate;
    if (r.num > 0 && r.den > 0) fps = av_q2d(r);
  }
  avformat_close_input(&ic);
  double span = s.to > s.from ? s.to - s.from : std::max(0.04, dur - s.from);
  bool videoOut = vs >= 0 && s.vMode != "drop";
  bool audioOut = hasAudio && s.aMode != "drop";
  // ---- plan
  Attempt at;
  at.fps = s.fps;
  at.gopSecX10 = (int)std::lround(s.gopSec * 10);
  json plan;
  if (s.targetMB > 0) {
    double motion = request.value("motion", -1.0);
    json analysis;
    if (videoOut && motion < 0) {
      job.setStage("Measuring motion");
      analysis = analyzeVideo(s.in, 10, nullptr);
      motion = analysis.value("motion", 0.5);
    }
    json pr = {{"duration", span}, {"srcWidth", std::max(2, srcW)}, {"srcHeight", std::max(2, srcH)}, {"fps", s.fps.num > 0 ? av_q2d(s.fps) : fps},
               {"videoCodec", s.vCodec}, {"motion", motion < 0 ? 0.5 : motion}, {"audio", audioOut}, {"video", videoOut},
               {"autoResolution", s.autoRes}, {"height", s.height}, {"audioBitrate", s.aBitrate > 0 ? s.aBitrate : 128},
               {"targetMB", s.targetMB}, {"priority", s.priority}, {"allowFrameRateReduction", s.allowFpsReduce}};
    plan = planConversion(pr);
    if (!analysis.is_null()) plan["analysis"] = analysis;
    if (!plan.value("feasible", true) && !request.value("forceInfeasible", false)) {
      return {{"ok", false}, {"error", "The requested size is too small for this video."}, {"plan", plan}};
    }
    at.vBitrate = videoOut ? (int64_t)plan["videoKbps"].get<int>() * 1000 : 0;
    at.aKbps = plan["audioKbps"];
    if (videoOut && s.autoRes && s.height == 0) at.height = plan["height"];
    if (plan.contains("fps") && std::fabs(plan["fps"].get<double>() - fps) > 0.01 && s.fps.num == 0) {
      double nf = plan["fps"];
      at.fps = std::fabs(nf - 25) < 0.01 ? AVRational{25, 1} : av_d2q(nf, 100000);
    }
    if (s.priority == "size" && std::fabs(s.gopSec - 2.0) < 1e-6) at.gopSecX10 = 40;
  }
  // free space: estimated size + 20 MB margin
  {
    int64_t est = s.targetMB > 0 ? (int64_t)(s.targetMB * 1e6) : fileSize(s.in);
    int64_t fs = freeSpace(dirOf(s.out));
    if (fs >= 0 && fs < est + 20 * 1000 * 1000)
      return {{"ok", false}, {"error", "Not enough free space in the output folder (about " + std::to_string((est + 20000000) / 1000000) + " MB needed)."}};
  }
  // ---- attempts
  json last;
  json attempts = json::array();
  const int64_t limit = s.targetMB > 0 ? (int64_t)(s.targetMB * 1e6) : 0;
  int maxAttempts = s.targetMB > 0 && s.strict ? s.maxAttempts : 1;
  bool hwFallbackDone = false;
  for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
    double pBase = (double)(attempt - 1) / maxAttempts * 0.0;  // progress restarts per attempt (shown as "attempt n")
    (void)pBase;
    bool two = s.twoPass && at.vBitrate > 0;
    try {
      if (fileExists(s.part)) removeFile(s.part);
      Attempt a = at;
      if (two) {
        job.setStage("Encoding (pass 1 of 2)", {{"attempt", attempt}, {"pass", 1}, {"passes", 2}});
        a.pass = 1;
        json r1 = encodeOnce(job, s, a, 0, 0.45);
        if (!r1.value("ok", false)) {
          last = r1;
        } else {
          a.pass = 2;
          a.stats = r1.value("stats", std::string());
          job.setStage("Encoding (pass 2 of 2)", {{"attempt", attempt}, {"pass", 2}, {"passes", 2}});
          last = encodeOnce(job, s, a, 0.45, 0.45);
        }
      } else {
        job.setStage(attempt > 1 ? "Encoding (attempt " + std::to_string(attempt) + ")" : "Processing", {{"attempt", attempt}, {"pass", 1}, {"passes", 1}});
        last = encodeOnce(job, s, a, 0, s.validate ? 0.85 : 1.0);
      }
    } catch (const Cancelled&) {
      removeFile(s.part);
      throw;
    } catch (const std::exception& e) {
      removeFile(s.part);
      if (s.twoPass && std::string(e.what()).find("Two-pass") != std::string::npos) {
        job.note("Two-pass is not available for this codec in this build: encoded in one bitrate-controlled pass.");
        s.twoPass = false;
        --attempt;
        continue;
      }
      return {{"ok", false}, {"error", e.what()}, {"plan", plan}, {"attempts", attempts}};
    }
    if (last.value("hwFailed", false)) {
      removeFile(s.part);
      if (hwFallbackDone) return {{"ok", false}, {"error", "The encoder failed: " + last.value("error", std::string())}};
      job.note("The hardware encoder failed (" + last.value("error", std::string()) + "); the job was restarted with a software encoder.");
      s.hw = "software";
      s.encoder = "auto";
      s.testFailEncoderAfterFrames = 0;
      hwFallbackDone = true;
      --attempt;
      continue;
    }
    if (!last.value("ok", false)) {
      removeFile(s.part);
      return {{"ok", false}, {"error", last.value("error", std::string("Processing failed"))}, {"plan", plan}};
    }
    int64_t bytes = fileSize(s.part);
    json aj = {{"attempt", attempt}, {"bytes", bytes}, {"videoKbps", at.vBitrate / 1000}, {"height", last.value("height", 0)}};
    attempts.push_back(aj);
    if (limit > 0 && s.strict && bytes > limit && attempt < maxAttempts && videoOut) {
      // reduce the bitrate by the measured overshoot (Video Editor formula)
      double durS = std::max(0.04, span);
      double audioBytes = (double)at.aKbps * 1000 / 8 * durS;
      double overhead = 0.015 * limit + 24.0 * 1024 + durS * 0.8 * 1024;
      double videoBytes = std::max(1.0, (double)bytes - audioBytes - overhead * 0.5);
      double ratio = std::min(0.97, ((double)limit * 0.985 - audioBytes - overhead) / videoBytes);
      int64_t requested = at.vBitrate;
      double actualVideoBps = videoBytes * 8 / durS;
      bool floorHit = actualVideoBps > requested * (attempt == 1 ? 1.25 : 1.08);
      if (floorHit && s.autoRes && last.value("height", 0) > 240) {
        int h = std::max(240, (int)std::lround(last.value("height", 480) * 0.75 / 2) * 2);
        job.note("The encoder could not go below its quality floor at " + std::to_string(last.value("height", 0)) + " p; resolution lowered to " +
                 std::to_string(h) + " p for attempt " + std::to_string(attempt + 1) + ".");
        at.height = h;
      } else if (floorHit && (s.allowFpsReduce || s.priority == "size") && (at.fps.num == 0 ? fps : av_q2d(at.fps)) > 16) {
        // lowest resolution reached: fewer frames per second (uniform, keeps
        // the motion regular) - only when the user allows it or chose
        // "maximum file-size reduction"
        double cur = at.fps.num == 0 ? fps : av_q2d(at.fps);
        at.fps = cur > 26 ? AVRational{15, 1} : AVRational{12, 1};
        job.note("The encoder could not go lower at the smallest resolution; the frame rate was reduced to " + std::to_string(at.fps.num) +
                 " fps for attempt " + std::to_string(attempt + 1) + ".");
      } else if (floorHit && !at.allowSkip && encoderMayDropFrames(videoEncoderOf(last))) {
        // last resort for a strict limit: let the encoder skip frames in the
        // most complex moments (motion becomes less smooth there)
        at.allowSkip = true;
        job.note("The encoder could not reach the size at the smallest resolution; for attempt " + std::to_string(attempt + 1) +
                 " it may skip frames in the most complex moments (motion becomes less smooth there)." +
                 std::string(s.allowFpsReduce || s.priority == "size" ? "" : " Allowing frame-rate reduction gives more even motion."));
      } else if (floorHit && at.allowSkip && attempt >= 2) {
        // nothing left that changes the size: stop instead of repeating
        job.note("No further setting can make this video smaller with this encoder.");
        break;
      } else {
        at.vBitrate = std::max<int64_t>(20000, (int64_t)(at.vBitrate * std::max(0.3, ratio)));
        job.note("Attempt " + std::to_string(attempt) + " produced " + std::to_string(bytes) + " bytes (limit " + std::to_string(limit) +
                 "); bitrate reduced to " + std::to_string(at.vBitrate / 1000) + " kbps.");
      }
      continue;
    }
    break;
  }
  int64_t bytes = fileSize(s.part);
  json result = {{"ok", true}, {"output", s.out}, {"bytes", bytes}, {"attempts", attempts}, {"plan", plan}, {"streams", last["streams"]},
                 {"notes", last["notes"]}};
  if (limit > 0) {
    result["targetBytes"] = limit;
    result["sizeOk"] = bytes <= limit;
    if (bytes > limit && s.strict) {
      removeFile(s.part);
      result["ok"] = false;
      result["error"] = "The size limit could not be met after " + std::to_string(attempts.size()) + " attempt(s) (" + std::to_string(bytes) +
                        " bytes for a limit of " + std::to_string(limit) + "). Choose a larger size, a shorter range or a lower resolution.";
      return result;
    }
  }
  // ---- validation
  if (s.validate) {
    job.setStage("Validating the output");
    json ex = {{"format", s.muxer == "ipod" ? "mov" : s.muxer == "opus" ? "ogg" : s.muxer == "webm" ? "matroska" : s.muxer == "vob" ? "mpeg" : s.muxer == "adts" ? "aac" : s.muxer == "3gp" ? "mov" : s.muxer == "mp4" ? "mov" : s.muxer == "mpegts" ? "mpegts" : s.muxer},
               {"video", videoOut},
               {"audio", audioOut},
               {"duration", s.tolerant ? 0.0 : (s.offsetMs > 0 && audioOut) ? span : span / (videoOut ? 1.0 : std::max(0.01, s.tempo))},
               {"fullDecode", s.fullDecode},
               {"allowDecodeErrors", s.allowDecodeErrors},
               {"durationTolerance", std::max(0.3, (s.from > 0 || s.to > 0) ? 2.5 : 0.3)}};
    if (std::fabs(s.offsetMs) > 0.5 || std::fabs(s.tempo - 1) > 1e-6) {
      ex["avExpectedDifference"] = std::fabs(s.offsetMs) / 1000.0 + span * std::fabs(1 - 1 / std::max(0.01, s.tempo));
      ex["durationTolerance"] = 0.3 + std::fabs(s.offsetMs) / 1000.0 + span * std::fabs(1 - 1 / std::max(0.01, s.tempo));
    }
    if (videoOut && last.value("height", 0) > 0) {
      bool vcopy = false;
      for (auto& x : last["streams"])
        if (x["type"] == "video" && x["mode"] == "copy") vcopy = true;
      if (!vcopy) {
        ex["width"] = last["width"];
        ex["height"] = last["height"];
      }
    }
    if (limit > 0) ex["maxBytes"] = limit;
    json v = validateOutput(s.part, ex, &job, 0.85, 0.15);
    result["validation"] = v;
    if (!v.value("ok", false)) {
      removeFile(s.part);
      result["ok"] = false;
      result["error"] = "The output did not pass validation, so it was not saved (see the validation details).";
      return result;
    }
  }
  if (!renameFile(s.part, s.out)) {
    removeFile(s.part);
    return {{"ok", false}, {"error", "The finished file could not be renamed to its final name."}};
  }
  if (!inSha.empty()) {
    std::string after = sha256File(s.in, nullptr);
    result["originalSha256"] = inSha;
    result["originalUnchanged"] = after == inSha;
    if (after != inSha) {
      result["ok"] = false;
      result["error"] = "SAFETY: the original file changed during processing.";
    }
  }
  result["outputSha256"] = request.value("checksums", true) ? sha256File(s.out, nullptr) : "";
  return result;
}

}  // namespace jmt
