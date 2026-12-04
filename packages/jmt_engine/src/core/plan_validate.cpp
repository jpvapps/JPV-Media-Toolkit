// Planner (target size / quality), motion analysis and output validation.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

#include "transcode.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

namespace jmt {

// ------------------------------------------------------------------ planner
// Reused from JPV Video Editor 1.1.0 (exporter.cpp: planExport, qualityCrf,
// qualityBpp, codecEfficiency, motionFactor) - same formulas and constants,
// see COMPRESSION_ENGINE.md of the Video Editor. Added for the toolkit: the
// dance priorities (size / video / audio / balanced), frame-rate reduction
// as an explicit option, and audio-only target sizes.
namespace {
double qualityCrf(const std::string& q) {
  if (q == "maximum" || q == "original") return 17;
  if (q == "high") return 20;
  if (q == "balanced") return 23;
  if (q == "small") return 27;
  if (q == "maxCompression") return 30;
  return 20;
}
double qualityBpp(const std::string& q) {
  if (q == "maximum" || q == "original") return 0.20;
  if (q == "high") return 0.11;
  if (q == "balanced") return 0.07;
  if (q == "small") return 0.045;
  if (q == "maxCompression") return 0.03;
  return 0.11;
}
double codecEfficiency(const std::string& family) {
  if (family == "hevc") return 0.65;
  if (family == "vp9") return 0.70;
  if (family == "av1") return 0.55;
  if (family == "mpeg4") return 1.6;
  if (family == "mpeg2") return 2.0;
  return 1.0;
}
double motionFactor(double motion) { return 0.75 + 0.85 * std::clamp(motion, 0.0, 1.0); }
int evenDim(double v) { return std::max(2, (int)std::lround(v / 2) * 2); }
}  // namespace

json planConversion(const json& r) {
  json out;
  json warnings = json::array(), recs = json::array();
  const double dur = std::max(0.04, r.value("duration", 0.0));
  const int srcW = std::max(2, r.value("srcWidth", 1920)), srcH = std::max(2, r.value("srcHeight", 1080));
  double fps = std::max(1.0, r.value("fps", 30.0));
  const std::string family = r.value("videoCodec", std::string("h264"));
  const std::string quality = r.value("quality", std::string("high"));
  const std::string priority = r.value("priority", std::string("balanced"));
  const double motion = r.value("motion", 0.5);
  const bool audio = r.value("audio", true), video = r.value("video", true);
  const bool autoRes = r.value("autoResolution", false), upscale = r.value("allowUpscale", false);
  const bool fpsReduce = r.value("allowFrameRateReduction", false);
  const double eff = codecEfficiency(family), mf = motionFactor(motion);
  int reqH = r.value("height", 0);
  const double aspect = (double)srcW / srcH;
  int outH = reqH > 0 ? reqH : srcH;
  if (!upscale && outH > srcH) {
    outH = srcH;
    warnings.push_back("Upscaling is off: the output keeps the source height of " + std::to_string(srcH) + " p.");
  }
  int audioKbps = audio ? r.value("audioBitrate", 128) : 0;
  const double targetMB = r.value("targetMB", 0.0);
  out["mode"] = targetMB > 0 ? "targetSize" : "quality";
  out["fps"] = fps;
  if (targetMB > 0) {
    const double bytes = targetMB * 1000.0 * 1000.0;  // 1 MB = 1,000,000 bytes
    const double overhead = 0.015 * bytes + 24.0 * 1024 + dur * 0.8 * 1024;
    double totalKbps = (bytes - overhead) * 8 / 1000.0 / dur;
    if (audio && !video) {
      // audio-only target size: the whole budget goes to audio
      audioKbps = (int)std::clamp(std::floor(totalKbps), 8.0, 320.0);
    } else if (audio && r.value("adaptiveAudio", true)) {
      int a = totalKbps < 160 ? 32 : totalKbps < 300 ? 48 : totalKbps < 600 ? 64 : totalKbps < 1500 ? 96 : 128;
      // dance priorities: music clarity vs picture
      if (priority == "audio") a = totalKbps < 200 ? 64 : totalKbps < 400 ? 96 : 128;
      else if (priority == "video" || priority == "size") a = totalKbps < 300 ? 32 : totalKbps < 900 ? 48 : 64;
      audioKbps = std::min(audioKbps, a);
    }
    double vk = video ? totalKbps - audioKbps : 0;
    out["totalKbps"] = totalKbps;
    const double minV = 60 * eff;
    bool feasible = !video || vk >= minV;
    if (!audio && !video) feasible = false;
    if (!video && audio) feasible = totalKbps >= 8;
    out["feasible"] = feasible;
    if (!feasible) {
      double needKbps = (video ? std::max(minV, 150 * eff) : 0) + (audio ? 48 : 0);
      double needMB = (needKbps * 1000 / 8 * dur) / 1e6 * 1.03 + 0.1;
      warnings.push_back("A " + std::to_string((int)targetMB) + " MB limit for " + std::to_string((int)std::lround(dur / 60)) +
                         " min leaves about " + std::to_string((int)std::max(0.0, vk)) + " kbps for the picture - too little for a watchable video.");
      char b[160];
      std::snprintf(b, sizeof b, "Choose at least %.0f MB, shorten the video, or split it into parts.", std::ceil(needMB));
      recs.push_back(b);
    }
    vk = std::max(vk, video ? minV : 0.0);
    // priority "size" accepts lower picture quality per pixel; "video" asks for more
    double bppScale = priority == "size" ? 0.8 : priority == "video" ? 1.15 : 1.0;
    const double bppMin = 0.05 * eff * mf * bppScale;
    int chosenH = outH;
    if (autoRes && video) {
      static const int heights[] = {2160, 1440, 1080, 720, 540, 480, 360, 240};
      chosenH = 240;
      for (int h : heights) {
        if (h > outH) continue;
        double bpp = vk * 1000 / (evenDim(h * aspect) * (double)h * fps);
        if (bpp >= bppMin) {
          chosenH = h;
          break;
        }
      }
      if (chosenH > srcH) chosenH = srcH;
    }
    outH = chosenH;
    double bpp = video ? vk * 1000 / (evenDim(outH * aspect) * (double)outH * fps) : 0;
    // optional frame-rate reduction when even the smallest size is starved
    if (video && fpsReduce && bpp < bppMin && fps > 25.5) {
      double newFps = fps > 50 ? fps / 2 : 25;
      warnings.push_back("Frame rate reduced from " + std::to_string((int)std::lround(fps)) + " to " + std::to_string((int)std::lround(newFps)) +
                         " fps so each frame gets more bits (movement looks less smooth; timing and music stay in sync).");
      fps = newFps;
      out["fps"] = fps;
      bpp = vk * 1000 / (evenDim(outH * aspect) * (double)outH * fps);
    }
    out["bpp"] = bpp;
    std::string rating = bpp >= 0.09 * eff * mf ? "good" : bpp >= 0.055 * eff * mf ? "acceptable" : bpp >= 0.035 * eff * mf ? "low" : "very low";
    if (!video) rating = audioKbps >= 96 ? "good" : audioKbps >= 48 ? "acceptable" : "low";
    out["expectedQuality"] = rating;
    if (video && (rating == "low" || rating == "very low")) {
      warnings.push_back("Expect visible compression (blocking or blur in fast movement) at " + std::to_string((int)vk) + " kbps.");
      if (family == "h264") recs.push_back("HEVC (H.265) keeps more detail at this size if the receiving device supports it.");
      if (fps > 30) recs.push_back("Exporting at 30 fps instead of " + std::to_string((int)std::lround(fps)) + " fps gives each frame more bits.");
      if (!autoRes) recs.push_back("Turn on automatic resolution so the size limit is spent on fewer pixels.");
    }
    out["videoKbps"] = (int)std::lround(vk);
    out["rateControl"] = "abr";
    out["estimatedBytes"] = (int64_t)std::min(bytes, (vk + audioKbps) * 1000 / 8 * dur + overhead);
  } else {
    double bpp = qualityBpp(quality) * eff * mf;
    int w = evenDim(outH * aspect);
    double vk = video ? bpp * w * outH * fps / 1000 : 0;
    out["videoKbps"] = (int)std::lround(vk);
    out["rateControl"] = "quality";
    out["crf"] = qualityCrf(quality);
    out["feasible"] = true;
    out["expectedQuality"] = quality == "small" || quality == "maxCompression" ? "acceptable" : "good";
    out["estimatedBytes"] = (int64_t)((vk + audioKbps) * 1000 / 8 * dur * 1.01 + 32 * 1024);
    out["estimateRange"] = {(int64_t)(out["estimatedBytes"].get<int64_t>() * 0.6), (int64_t)(out["estimatedBytes"].get<int64_t>() * 1.6)};
    if (quality == "original") recs.push_back("Original Quality keeps the resolution and frame rate; re-encoding is still not mathematically lossless.");
  }
  out["height"] = outH;
  out["width"] = evenDim(outH * aspect);
  out["audioKbps"] = audioKbps;
  out["gopSeconds"] = priority == "size" ? 4.0 : 2.0;
  out["warnings"] = warnings;
  out["recommendations"] = recs;
  out["note"] = "Sizes are estimates; the measured size is shown after processing.";
  return out;
}

// ------------------------------------------------------------------ motion analysis
json analyzeVideo(const std::string& path, int samples, const std::atomic<bool>* cancel) {
  json out = {{"ok", false}};
  AVFormatContext* f = nullptr;
  std::string err;
  if (openInput(path, &f, err) < 0) {
    out["error"] = err;
    return out;
  }
  int vs = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (vs < 0) {
    avformat_close_input(&f);
    out["error"] = "No video stream";
    return out;
  }
  AVStream* st = f->streams[vs];
  const AVCodec* dc = avcodec_find_decoder(st->codecpar->codec_id);
  AVCodecContext* dec = dc ? avcodec_alloc_context3(dc) : nullptr;
  if (!dec || avcodec_parameters_to_context(dec, st->codecpar) < 0 || avcodec_open2(dec, dc, nullptr) < 0) {
    if (dec) avcodec_free_context(&dec);
    avformat_close_input(&f);
    out["error"] = "No decoder for the video stream";
    return out;
  }
  double dur = f->duration > 0 ? f->duration / (double)AV_TIME_BASE : 0;
  samples = std::clamp(samples, 2, 32);
  const int W = 160, H = 90;
  SwsContext* sws = nullptr;
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  std::vector<uint8_t> prev(W * H), cur(W * H);
  double diffSum = 0, lumaSum = 0;
  int pairs = 0, lumaN = 0;
  for (int i = 0; i < samples; ++i) {
    if (cancel && *cancel) break;
    double t = dur > 0 ? dur * (i + 0.5) / samples : 0;
    if (dur > 0) {
      av_seek_frame(f, -1, (int64_t)(t * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
      avcodec_flush_buffers(dec);
    }
    int got = 0;
    bool havePrev = false;
    for (int guard = 0; guard < 600 && got < 2; ++guard) {
      int e = av_read_frame(f, pk);
      if (e < 0) break;
      if (pk->stream_index != vs) {
        av_packet_unref(pk);
        continue;
      }
      avcodec_send_packet(dec, pk);
      av_packet_unref(pk);
      while (got < 2 && avcodec_receive_frame(dec, fr) >= 0) {
        double ft = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp * av_q2d(st->time_base) : t;
        if (dur > 0 && ft < t - 0.05) {
          av_frame_unref(fr);
          continue;
        }
        sws = sws_getCachedContext(sws, fr->width, fr->height, (AVPixelFormat)fr->format, W, H, AV_PIX_FMT_GRAY8, SWS_BILINEAR, nullptr, nullptr, nullptr);
        uint8_t* dst[4] = {got == 0 ? prev.data() : cur.data(), nullptr, nullptr, nullptr};
        int ls[4] = {W, 0, 0, 0};
        if (sws) sws_scale(sws, fr->data, fr->linesize, 0, fr->height, dst, ls);
        av_frame_unref(fr);
        ++got;
        if (got == 1) havePrev = true;
      }
    }
    if (got == 2 && havePrev) {
      double d = 0, l = 0;
      for (int k = 0; k < W * H; ++k) {
        d += std::abs((int)cur[k] - (int)prev[k]);
        l += cur[k];
      }
      diffSum += d / (W * H) / 255.0;
      lumaSum += l / (W * H) / 255.0;
      ++pairs;
      ++lumaN;
    }
  }
  av_frame_free(&fr);
  av_packet_free(&pk);
  sws_freeContext(sws);
  avcodec_free_context(&dec);
  avformat_close_input(&f);
  if (!pairs) {
    out["error"] = "No frames could be decoded for the analysis";
    return out;
  }
  double meanDiff = diffSum / pairs;
  double motion = std::clamp(meanDiff / 0.04, 0.0, 1.0);  // 0.04 mean difference = very busy (Video Editor scale)
  double luma = lumaSum / lumaN;
  out = {{"ok", true}, {"motion", motion}, {"meanDifference", meanDiff}, {"brightness", luma}, {"pairs", pairs},
         {"lowLight", luma < 0.25}, {"motionLabel", motion > 0.66 ? "high" : motion > 0.33 ? "medium" : "low"}};
  return out;
}

// ------------------------------------------------------------------ validation
json validateOutput(const std::string& path, const json& ex, Job* job, double progBase, double progSpan) {
  json checks = json::array();
  bool ok = true;
  auto check = [&](const std::string& name, bool pass, const std::string& detail, bool fatal = true) {
    checks.push_back({{"check", name}, {"ok", pass}, {"detail", detail}, {"fatal", fatal}});
    if (!pass && fatal) ok = false;
  };
  int64_t sz = fileSize(path);
  check("File exists", sz >= 0, sz >= 0 ? "yes" : "missing");
  if (sz < 0) return {{"ok", false}, {"checks", checks}};
  check("File is not empty", sz > 0, std::to_string(sz) + " bytes");
  if (sz <= 0) return {{"ok", false}, {"checks", checks}};
  if (ex.contains("maxBytes") && ex["maxBytes"].get<int64_t>() > 0) {
    int64_t mx = ex["maxBytes"];
    check("Within the size limit", sz <= mx, std::to_string(sz) + " of " + std::to_string(mx) + " bytes", ex.value("strictSize", true));
  }
  AVFormatContext* f = nullptr;
  std::string err;
  std::string fmt = ex.value("format", std::string());
  if (openInput(path, &f, err, false, fmt.empty() ? nullptr : fmt.c_str()) < 0) {
    check("Container is readable", false, err);
    return {{"ok", false}, {"checks", checks}};
  }
  check("Container is readable", true, f->iformat->name);
  int vs = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (vs >= 0 && (f->streams[vs]->disposition & AV_DISPOSITION_ATTACHED_PIC)) vs = -1;
  int as = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  bool wantV = ex.value("video", vs >= 0), wantA = ex.value("audio", as >= 0);
  if (ex.contains("video")) check("Video stream present", !wantV || vs >= 0, vs >= 0 ? "yes" : "no");
  if (ex.contains("audio")) check("Audio stream present", !wantA || as >= 0, as >= 0 ? "yes" : "no");
  if (ex.contains("video") && !wantV && vs >= 0) check("No video stream (as requested)", false, "an unexpected video stream is present");
  json info;
  if (vs >= 0) {
    auto* cp = f->streams[vs]->codecpar;
    info["videoCodec"] = avcodec_get_name(cp->codec_id);
    info["width"] = cp->width;
    info["height"] = cp->height;
    if (ex.contains("width") && ex["width"].get<int>() > 0)
      check("Resolution as requested", cp->width == ex["width"].get<int>() && cp->height == ex["height"].get<int>(),
            std::to_string(cp->width) + "x" + std::to_string(cp->height));
    if (ex.contains("videoCodec") && !ex["videoCodec"].get<std::string>().empty())
      check("Video codec as requested", info["videoCodec"] == ex["videoCodec"], info["videoCodec"].get<std::string>());
  }
  if (as >= 0) {
    auto* cp = f->streams[as]->codecpar;
    info["audioCodec"] = avcodec_get_name(cp->codec_id);
    info["sampleRate"] = cp->sample_rate;
    info["channels"] = cp->ch_layout.nb_channels;
    if (ex.contains("audioCodec") && !ex["audioCodec"].get<std::string>().empty())
      check("Audio codec as requested", info["audioCodec"] == ex["audioCodec"], info["audioCodec"].get<std::string>());
  }
  double fdur = f->duration > 0 ? f->duration / (double)AV_TIME_BASE : 0;
  info["duration"] = fdur;
  // decode every packet of the main video and audio streams
  const bool full = ex.value("fullDecode", true);
  std::map<int, AVCodecContext*> decs;
  for (int s : {vs, as}) {
    if (s < 0) continue;
    const AVCodec* c = avcodec_find_decoder(f->streams[s]->codecpar->codec_id);
    AVCodecContext* d = c ? avcodec_alloc_context3(c) : nullptr;
    if (d && avcodec_parameters_to_context(d, f->streams[s]->codecpar) >= 0) {
      d->thread_count = 0;
      if (avcodec_open2(d, c, nullptr) >= 0) {
        decs[s] = d;
        continue;
      }
    }
    if (d) avcodec_free_context(&d);
    check(s == vs ? "Video can be decoded" : "Audio can be decoded", false, "no decoder in this build");
  }
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  int64_t vFrames = 0, aFrames = 0, decErr = 0, corruptFrames = 0;
  double vEnd = 0, aEnd = 0, aSeconds = 0;
  int64_t packets = 0;
  int64_t limitPackets = full ? INT64_MAX : 400;
  double lastProg = 0;
  auto drain = [&](int s) {
    AVCodecContext* d = decs[s];
    while (true) {
      int r = avcodec_receive_frame(d, fr);
      if (r < 0) {
        if (r != AVERROR(EAGAIN) && r != AVERROR_EOF) ++decErr;
        break;
      }
      if (fr->flags & AV_FRAME_FLAG_CORRUPT) ++corruptFrames;
      if (fr->decode_error_flags) ++corruptFrames;
      double t = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp * av_q2d(f->streams[s]->time_base) : 0;
      if (s == vs) {
        ++vFrames;
        double fd = fr->duration > 0 ? fr->duration * av_q2d(f->streams[s]->time_base) : 0;
        vEnd = std::max(vEnd, t + fd);
      } else {
        ++aFrames;
        double fd = fr->sample_rate > 0 ? (double)fr->nb_samples / fr->sample_rate : 0;
        aSeconds += fd;
        aEnd = std::max(aEnd, t + fd);
      }
      av_frame_unref(fr);
    }
  };
  while (packets < limitPackets && av_read_frame(f, pk) >= 0) {
    ++packets;
    auto it = decs.find(pk->stream_index);
    if (it != decs.end()) {
      int r = avcodec_send_packet(it->second, pk);
      if (r < 0 && r != AVERROR(EAGAIN)) ++decErr;
      drain(pk->stream_index);
    }
    av_packet_unref(pk);
    if (job && (packets & 255) == 0) {
      if (job->cancelled()) break;
      if (fdur > 0) {
        double p = std::min(1.0, std::max(vEnd, aEnd) / fdur);
        if (p > lastProg + 0.005) {
          job->setProgress(progBase + progSpan * p);
          lastProg = p;
        }
      }
    }
  }
  for (auto& kv : decs) {
    avcodec_send_packet(kv.second, nullptr);
    drain(kv.first);
    avcodec_free_context(&kv.second);
  }
  av_frame_free(&fr);
  av_packet_free(&pk);
  avformat_close_input(&f);
  info["videoFrames"] = vFrames;
  info["audioSeconds"] = aSeconds;
  info["videoEnd"] = vEnd;
  info["audioEnd"] = aEnd;
  info["decodeErrors"] = decErr;
  info["corruptFrames"] = corruptFrames;
  info["fullDecode"] = full;
  if (vs >= 0) {
    // repairs of damaged media may legitimately keep a few damaged frames: reported, not fatal
    const bool allowErr = ex.value("allowDecodeErrors", false);
    bool clean = decErr == 0 && corruptFrames == 0;
    check("Video stream is decodable", vFrames > 0 && (clean || allowErr),
          std::to_string(vFrames) + " frames decoded, " + std::to_string(decErr + corruptFrames) + " error(s)" + (full ? "" : " (sample)"), vFrames == 0 || !allowErr);
    if (!clean && allowErr && vFrames > 0) check("No damaged frames", false, std::to_string(decErr + corruptFrames) + " frame(s) still show decoding errors", false);
  }
  if (as >= 0) check("Audio stream is decodable", aFrames > 0, std::to_string((int)std::lround(aSeconds * 10) / 10.0).substr(0, 8) + " s decoded");
  double expDur = ex.value("duration", 0.0);
  double realDur = std::max(vEnd, aEnd);
  if (realDur <= 0) realDur = fdur;
  info["measuredDuration"] = realDur;
  if (expDur > 0 && full) {
    double fps = vFrames > 1 && vEnd > 0 ? vFrames / vEnd : 30;
    double tol = std::max(ex.value("durationTolerance", 0.25), 3.0 / std::max(1.0, fps));
    char b[128];
    std::snprintf(b, sizeof b, "%.2f s (expected %.2f s)", realDur, expDur);
    check("Duration is as expected", std::fabs(realDur - expDur) <= tol, b);
  }
  if (vs >= 0 && as >= 0 && full && vEnd > 0 && aEnd > 0) {
    double tol = ex.value("avTolerance", 0.25);
    char b[128];
    std::snprintf(b, sizeof b, "video ends at %.2f s, audio at %.2f s", vEnd, aEnd);
    check("Audio and video end together", std::fabs(vEnd - aEnd) <= tol + ex.value("avExpectedDifference", 0.0), b, false);
  }
  return {{"ok", ok}, {"checks", checks}, {"info", info}};
}

}  // namespace jmt
