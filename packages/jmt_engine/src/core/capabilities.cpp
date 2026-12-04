#include "capabilities.h"

#include <algorithm>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace jmt {

bool isHardwareEncoder(const std::string& n) {
  for (const char* s : {"_nvenc", "_qsv", "_amf", "_mf", "_mediacodec", "_videotoolbox", "_vaapi", "_vulkan", "_d3d12va"})
    if (n.find(s) != std::string::npos) return true;
  return false;
}

std::string encoderFamily(const std::string& e) {
  if (e.find("265") != std::string::npos || e.find("hevc") != std::string::npos || e == "libkvazaar") return "hevc";
  if (e.find("vp9") != std::string::npos) return "vp9";
  if (e.find("vp8") != std::string::npos) return "vp8";
  if (e.find("av1") != std::string::npos || e == "librav1e") return "av1";
  if (e.find("264") != std::string::npos) return "h264";
  if (e == "mpeg4" || e == "libxvid") return "mpeg4";
  if (e.find("mpeg2") != std::string::npos) return "mpeg2";
  if (e.find("mjpeg") != std::string::npos) return "mjpeg";
  return e;
}

// Candidate lists follow JPV Video Editor 1.1.0 (exporter.cpp, candidates())
// extended with the further codecs the toolkit offers.
std::vector<std::string> encoderCandidates(const std::string& codec, const std::string& hwMode) {
  const bool hw = hwMode != "software", swFirst = hwMode == "auto" ? false : hwMode == "software";
  std::vector<std::string> h, s;
  if (codec == "hevc") {
    h = {"hevc_nvenc", "hevc_qsv", "hevc_amf", "hevc_mf", "hevc_mediacodec", "hevc_videotoolbox"};
    s = {"libx265", "libkvazaar"};
  } else if (codec == "vp9") {
    h = {"vp9_qsv"};
    s = {"libvpx-vp9"};
  } else if (codec == "vp8") {
    s = {"libvpx"};
  } else if (codec == "av1") {
    h = {"av1_nvenc", "av1_qsv", "av1_amf", "av1_mediacodec"};
    s = {"libsvtav1", "libaom-av1", "librav1e"};
  } else if (codec == "mpeg4") {
    h = {"mpeg4_mediacodec"};
    s = {"mpeg4"};
  } else if (codec == "mpeg2") {
    h = {"mpeg2_qsv"};
    s = {"mpeg2video"};
  } else if (codec == "mjpeg") {
    h = {"mjpeg_qsv"};
    s = {"mjpeg"};
  } else if (codec == "h264") {
    h = {"h264_nvenc", "h264_qsv", "h264_amf", "h264_mf", "h264_mediacodec", "h264_videotoolbox"};
    s = {"libopenh264", "libx264"};
  } else if (codec == "aac") {
    s = {"aac", "aac_mf"};
  } else if (codec == "mp3") {
    s = {"libmp3lame", "mp3_mf"};
  } else if (codec == "opus") {
    s = {"libopus", "opus"};
  } else if (codec == "vorbis") {
    s = {"libvorbis", "vorbis"};
  } else if (codec == "flac" || codec == "alac" || codec == "ac3" || codec == "eac3" || codec == "wmav2" || codec == "mp2") {
    s = {codec};
  } else if (codec == "amr_nb" || codec == "amrnb") {
    s = {"libopencore_amrnb"};
  } else if (codec == "amr_wb" || codec == "amrwb") {
    s = {"libvo_amrwbenc"};
  } else if (codec.rfind("pcm_", 0) == 0) {
    s = {codec};
  } else {
    s = {codec};
  }
  // software: software encoders only. auto / hardware (preferred): hardware
  // encoders first, the software encoders stay as the fallback.
  std::vector<std::string> out;
  if (hw && !swFirst) out = h;
  out.insert(out.end(), s.begin(), s.end());
  return out;
}

std::string muxerForContainer(const std::string& c0) {
  std::string c = c0;
  for (auto& ch : c) ch = (char)std::tolower((unsigned char)ch);
  if (c == "mp4" || c == "m4v") return "mp4";
  if (c == "m4a") return "ipod";
  if (c == "mov") return "mov";
  if (c == "mkv" || c == "matroska") return "matroska";
  if (c == "mka") return "matroska";
  if (c == "webm") return "webm";
  if (c == "avi") return "avi";
  if (c == "ts" || c == "mts" || c == "m2ts") return "mpegts";
  if (c == "mpg" || c == "mpeg" || c == "vob") return "vob";
  if (c == "3gp") return "3gp";
  if (c == "flv") return "flv";
  if (c == "wmv" || c == "asf" || c == "wma") return "asf";
  if (c == "mp3") return "mp3";
  if (c == "wav") return "wav";
  if (c == "aac") return "adts";
  if (c == "flac") return "flac";
  if (c == "ogg" || c == "oga") return "ogg";
  if (c == "opus") return "opus";
  if (c == "aiff" || c == "aif") return "aiff";
  if (c == "ac3") return "ac3";
  if (c == "eac3") return "eac3";
  if (c == "amr") return "amr";
  if (c == "h264" || c == "264") return "h264";
  if (c == "h265" || c == "hevc" || c == "265") return "hevc";
  return c;
}

bool containerSupports(const std::string& muxer, const std::string& codec) {
  const AVOutputFormat* of = av_guess_format(muxer.c_str(), nullptr, nullptr);
  const AVCodecDescriptor* d = avcodec_descriptor_get_by_name(codec.c_str());
  if (!of || !d) return false;
  int r = avformat_query_codec(of, d->id, FF_COMPLIANCE_NORMAL);
  if (r == 1) return true;
  if (r == 0) return false;
  // unknown to the muxer's tag table: be conservative for the strict ones
  return muxer == "matroska" || muxer == "nut";
}

static json codecEntry(const char* label, const char* codecName, const std::vector<std::string>& encoders, bool probeHw) {
  json e;
  e["label"] = label;
  e["codec"] = codecName;
  const AVCodecDescriptor* d = avcodec_descriptor_get_by_name(codecName);
  bool dec = false;
  json decoders = json::array();
  if (d) {
    void* it = nullptr;
    const AVCodec* c;
    while ((c = av_codec_iterate(&it)))
      if (c->id == d->id && av_codec_is_decoder(c)) {
        dec = true;
        decoders.push_back(c->name);
      }
  }
  e["decode"] = dec;
  e["decoders"] = decoders;
  json encs = json::array();
  bool anyEnc = false;
  for (auto& n : encoders) {
    const AVCodec* c = avcodec_find_encoder_by_name(n.c_str());
    if (!c) continue;
    bool hw = isHardwareEncoder(n);
    // a hardware encoder counts as available only after it really opened on
    // this device (never report an untested encoder as available)
    bool works = !(hw && c->type == AVMEDIA_TYPE_VIDEO && !probeHw);
    std::string why;
    if (hw && probeHw && c->type == AVMEDIA_TYPE_VIDEO) {
      AVCodecContext* ctx = avcodec_alloc_context3(c);
      ctx->width = 1280;
      ctx->height = 720;
      ctx->time_base = {1, 30};
      ctx->framerate = {30, 1};
      ctx->pix_fmt = AV_PIX_FMT_NV12;
      const void* fmts = nullptr;
      int nf = 0;
      if (avcodec_get_supported_config(nullptr, c, AV_CODEC_CONFIG_PIX_FORMAT, 0, &fmts, &nf) >= 0 && fmts && nf > 0)
        ctx->pix_fmt = ((const AVPixelFormat*)fmts)[0];
      ctx->bit_rate = 4000000;
      int r = avcodec_open2(ctx, c, nullptr);
      works = r >= 0;
      if (!works) why = averr(r);
      avcodec_free_context(&ctx);
    }
    json en = {{"name", n}, {"hardware", hw}, {"available", works}, {"tested", hw ? probeHw : false}};
    if (!why.empty()) en["error"] = why;
    if (hw && !probeHw) en["note"] = "present in the build; not tested on this device yet (run the hardware test)";
    encs.push_back(en);
    if (works) anyEnc = true;
  }
  e["encode"] = anyEnc;
  e["encoders"] = encs;
  return e;
}

json capabilities(bool probeHw) {
  json out;
  out["engine"] = {{"avcodec", LIBAVCODEC_IDENT},
                   {"avformat", LIBAVFORMAT_IDENT},
                   {"avfilter", LIBAVFILTER_IDENT},
                   {"configuration", avcodec_configuration()},
                   {"license", avcodec_license()}};
#if defined(_WIN32)
  out["platform"] = "windows";
#elif defined(__ANDROID__)
  out["platform"] = "android";
#elif defined(__APPLE__)
  out["platform"] = "macos";
#else
  out["platform"] = "linux";
#endif
  // containers: label, demuxer, muxer
  struct C {
    const char* label;
    const char* demux;
    const char* mux;
  };
  static const C cs[] = {{"MP4", "mov,mp4,m4a,3gp,3g2,mj2", "mp4"},
                         {"MOV", "mov,mp4,m4a,3gp,3g2,mj2", "mov"},
                         {"MKV", "matroska,webm", "matroska"},
                         {"WebM", "matroska,webm", "webm"},
                         {"AVI", "avi", "avi"},
                         {"M4V", "mov,mp4,m4a,3gp,3g2,mj2", "mp4"},
                         {"MPEG / MPG / VOB (program stream)", "mpeg", "vob"},
                         {"TS / MTS / M2TS (transport stream)", "mpegts", "mpegts"},
                         {"3GP", "mov,mp4,m4a,3gp,3g2,mj2", "3gp"},
                         {"FLV", "flv", "flv"},
                         {"WMV / ASF", "asf", "asf"},
                         {"Raw H.264", "h264", "h264"},
                         {"Raw H.265", "hevc", "hevc"},
                         {"MP3", "mp3", "mp3"},
                         {"WAV", "wav", "wav"},
                         {"AAC (ADTS)", "aac", "adts"},
                         {"M4A", "mov,mp4,m4a,3gp,3g2,mj2", "ipod"},
                         {"FLAC", "flac", "flac"},
                         {"OGG", "ogg", "ogg"},
                         {"Opus (Ogg)", "ogg", "opus"},
                         {"AIFF", "aiff", "aiff"},
                         {"AC3", "ac3", "ac3"},
                         {"E-AC3", "eac3", "eac3"},
                         {"AMR", "amr", "amr"},
                         {"WMA (ASF)", "asf", "asf"}};
  json containers = json::array();
  for (auto& c : cs) {
    bool rd = av_find_input_format(std::string(c.demux).substr(0, std::string(c.demux).find(',')).c_str()) != nullptr;
    bool wr = av_guess_format(c.mux, nullptr, nullptr) != nullptr;
    containers.push_back({{"label", c.label}, {"read", rd}, {"write", wr}, {"muxer", c.mux}});
  }
  out["containers"] = containers;
  json video = json::array();
  video.push_back(codecEntry("H.264 / AVC", "h264", encoderCandidates("h264", "hardware"), probeHw));
  video.push_back(codecEntry("H.265 / HEVC", "hevc", encoderCandidates("hevc", "hardware"), probeHw));
  video.push_back(codecEntry("AV1", "av1", encoderCandidates("av1", "hardware"), probeHw));
  video.push_back(codecEntry("VP8", "vp8", encoderCandidates("vp8", "hardware"), probeHw));
  video.push_back(codecEntry("VP9", "vp9", encoderCandidates("vp9", "hardware"), probeHw));
  video.push_back(codecEntry("MPEG-2", "mpeg2video", encoderCandidates("mpeg2", "hardware"), probeHw));
  video.push_back(codecEntry("MPEG-4 Part 2", "mpeg4", encoderCandidates("mpeg4", "hardware"), probeHw));
  video.push_back(codecEntry("Motion JPEG", "mjpeg", encoderCandidates("mjpeg", "hardware"), probeHw));
  video.push_back(codecEntry("WMV (VC-1 / WMV3)", "vc1", {}, probeHw));
  video.push_back(codecEntry("WMV2", "wmv2", {"wmv2"}, probeHw));
  video.push_back(codecEntry("ProRes", "prores", {"prores_ks"}, probeHw));
  out["video"] = video;
  json audio = json::array();
  audio.push_back(codecEntry("MP3", "mp3", encoderCandidates("mp3", "software"), false));
  audio.push_back(codecEntry("AAC / M4A", "aac", encoderCandidates("aac", "software"), false));
  audio.push_back(codecEntry("FLAC", "flac", {"flac"}, false));
  audio.push_back(codecEntry("Vorbis (OGG)", "vorbis", encoderCandidates("vorbis", "software"), false));
  audio.push_back(codecEntry("Opus", "opus", encoderCandidates("opus", "software"), false));
  audio.push_back(codecEntry("ALAC", "alac", {"alac"}, false));
  audio.push_back(codecEntry("WAV (PCM 16-bit)", "pcm_s16le", {"pcm_s16le"}, false));
  audio.push_back(codecEntry("WAV (PCM 24-bit)", "pcm_s24le", {"pcm_s24le"}, false));
  audio.push_back(codecEntry("AIFF (PCM)", "pcm_s16be", {"pcm_s16be"}, false));
  audio.push_back(codecEntry("WMA v2", "wmav2", {"wmav2"}, false));
  audio.push_back(codecEntry("AC3", "ac3", {"ac3"}, false));
  audio.push_back(codecEntry("E-AC3", "eac3", {"eac3"}, false));
  audio.push_back(codecEntry("AMR-NB", "amr_nb", encoderCandidates("amr_nb", "software"), false));
  audio.push_back(codecEntry("AMR-WB", "amr_wb", encoderCandidates("amr_wb", "software"), false));
  audio.push_back(codecEntry("MP2", "mp2", {"mp2"}, false));
  out["audio"] = audio;
  // hardware decoders: device types compiled in, and whether a device opens
  json hwdev = json::array();
  for (AVHWDeviceType t = av_hwdevice_iterate_types(AV_HWDEVICE_TYPE_NONE); t != AV_HWDEVICE_TYPE_NONE;
       t = av_hwdevice_iterate_types(t)) {
    json d = {{"type", av_hwdevice_get_type_name(t)}};
    if (probeHw) {
      AVBufferRef* ref = nullptr;
      int r = av_hwdevice_ctx_create(&ref, t, nullptr, nullptr, 0);
      d["available"] = r >= 0;
      if (r < 0) d["error"] = averr(r);
      if (ref) av_buffer_unref(&ref);
    } else {
      d["available"] = nullptr;
    }
    hwdev.push_back(d);
  }
  out["hardwareDecoding"] = hwdev;
  out["filters"] = {{"scale", avfilter_get_by_name("scale") != nullptr},
                    {"fps", avfilter_get_by_name("fps") != nullptr},
                    {"atempo", avfilter_get_by_name("atempo") != nullptr},
                    {"gblur", avfilter_get_by_name("gblur") != nullptr},
                    {"atadenoise", avfilter_get_by_name("atadenoise") != nullptr},
                    {"loudnorm", avfilter_get_by_name("loudnorm") != nullptr},
                    {"acompressor", avfilter_get_by_name("acompressor") != nullptr}};
  out["probedHardware"] = probeHw;
  return out;
}

}  // namespace jmt
