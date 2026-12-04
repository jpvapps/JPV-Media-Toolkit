#include "health.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "identify.h"
#include "mp4atoms.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace jmt {

namespace {
struct StreamStat {
  int index = -1;
  AVMediaType type = AVMEDIA_TYPE_UNKNOWN;
  std::string codec;
  AVCodecContext* dec = nullptr;
  int64_t packets = 0, frames = 0, sendErrors = 0, recvErrors = 0, corrupt = 0, nonMonotonic = 0, corruptPackets = 0;
  double first = -1, last = -1, lastEnd = -1, frameDur = 0;
  int64_t lastDts = INT64_MIN;
  std::vector<std::pair<double, double>> gaps;
  // readable segments (video): contiguous decodable intervals
  std::vector<std::pair<double, double>> segments;
  double segStart = -1, segEnd = -1;
  bool decoderMissing = false;
};

void closeSeg(StreamStat& s) {
  if (s.segStart >= 0 && s.segEnd > s.segStart) s.segments.push_back({s.segStart, s.segEnd});
  s.segStart = s.segEnd = -1;
}
}  // namespace

json healthAnalysis(const std::string& path, bool quick, Job* job, double progBase, double progSpan) {
  json r;
  r["path"] = path;
  r["fileSize"] = fileSize(path);
  json checks = json::array();
  auto add = [&](const std::string& name, const std::string& status, const std::string& detail) {
    checks.push_back({{"check", name}, {"status", status}, {"detail", detail}});
  };
  if (r["fileSize"].get<int64_t>() <= 0) {
    add("File size", "problem", r["fileSize"].get<int64_t>() == 0 ? "The file is empty." : "The file cannot be read.");
    r["verdict"] = "insufficient-data";
    r["verdictText"] = "The file is empty or cannot be read: there is nothing to recover.";
    r["checks"] = checks;
    return r;
  }
  // ---- identification and container structure
  json id = identifyFile(path, job ? nullptr : nullptr);
  r["identification"] = {{"classification", id["classification"]}, {"title", id["title"]}, {"confidence", id["confidence"]}};
  Mp4Layout L = parseMp4(path, true);
  bool iso = L.isoLike;
  if (iso) {
    r["mp4"] = mp4Report(L, 3);
    for (auto& i : L.issues) add("MP4 / MOV structure", std::string(i).rfind("Note:", 0) == 0 ? "ok" : "problem", i);
    if (L.issues.empty()) add("MP4 / MOV structure", "ok", "All top-level boxes are complete; index ('moov') present.");
  }
  // ---- open with FFmpeg (normal, then tolerant)
  AVFormatContext* f = nullptr;
  std::string err;
  bool opened = openInput(path, &f, err, false) >= 0;
  bool tolerant = false;
  if (!opened) {
    std::string e2;
    if (openInput(path, &f, e2, true) >= 0) {
      opened = true;
      tolerant = true;
      add("Container", "warning", "Readable only with error tolerance: " + err);
    }
  }
  if (!opened) {
    add("Container", "problem", err);
    r["checks"] = checks;
    std::string cls = id.value("classification", std::string());
    if (cls == "possibly-encrypted" || cls == "encrypted-known-format") {
      r["verdict"] = "possibly-encrypted";
      r["verdictText"] = "No media structure could be read; the data looks encrypted. Use the Encrypted File Inspector.";
    } else if (cls == "obfuscated-media") {
      r["verdict"] = "repair-possible";
      r["verdictText"] = "The header is hidden by a simple transform; the Encrypted File Inspector can restore a readable copy.";
      r["recommendation"] = {{"strategy", "deobfuscate"}, {"text", "Restore the header with the detected transform."}};
    } else if (iso && L.mdat >= 0 && L.moov < 0) {
      r["verdict"] = "repair-possible";
      r["verdictText"] = "Media data is present but the index is missing (unfinished recording). Repair needs a healthy reference video from the same camera / phone.";
      r["recommendation"] = {{"strategy", "reference"}, {"needsReference", true},
                             {"text", "Choose a healthy video recorded with the same device, camera app and settings (resolution, frame rate)."}};
    } else if (iso && L.firstValidBox > 0 && L.moov >= 0) {
      r["verdict"] = "repair-possible";
      r["verdictText"] = "The header is damaged but the index ('moov') was found: the header can be rebuilt.";
      r["recommendation"] = {{"strategy", "header"}, {"text", "Rebuild the damaged header."}};
    } else if (cls == "damaged-media" || cls == "partially-readable") {
      r["verdict"] = "partial-recovery-possible";
      r["verdictText"] = "The container cannot be read, but media structures were found. Partial recovery may be possible.";
      r["recommendation"] = {{"strategy", "salvage"}, {"text", "Try Media Repair (salvage readable packets)."}};
    } else if (cls == "non-media" || cls == "compressed") {
      r["verdict"] = "unsupported-format";
      r["verdictText"] = "This is not a media file (" + id.value("title", std::string()) + ").";
    } else {
      r["verdict"] = "insufficient-data";
      r["verdictText"] = "No readable media structures were found.";
    }
    return r;
  }
  r["container"] = f->iformat->name;
  double declared = f->duration > 0 ? f->duration / (double)AV_TIME_BASE : 0;
  double start = f->start_time != AV_NOPTS_VALUE ? f->start_time / (double)AV_TIME_BASE : 0;
  r["declaredDuration"] = declared;
  std::map<int, StreamStat> st;
  int nv = 0, na = 0;
  for (unsigned i = 0; i < f->nb_streams; ++i) {
    AVStream* s = f->streams[i];
    auto t = s->codecpar->codec_type;
    if (t != AVMEDIA_TYPE_VIDEO && t != AVMEDIA_TYPE_AUDIO) continue;
    if (s->disposition & AV_DISPOSITION_ATTACHED_PIC) continue;
    StreamStat ss;
    ss.index = (int)i;
    ss.type = t;
    ss.codec = avcodec_get_name(s->codecpar->codec_id);
    if (t == AVMEDIA_TYPE_VIDEO) {
      ++nv;
      AVRational fr = s->avg_frame_rate.num > 0 ? s->avg_frame_rate : s->r_frame_rate;
      ss.frameDur = fr.num > 0 ? av_q2d(av_inv_q(fr)) : 1 / 30.0;
    } else {
      ++na;
    }
    const AVCodec* c = avcodec_find_decoder(s->codecpar->codec_id);
    if (!c) {
      ss.decoderMissing = true;
    } else {
      ss.dec = avcodec_alloc_context3(c);
      avcodec_parameters_to_context(ss.dec, s->codecpar);
      ss.dec->pkt_timebase = s->time_base;
      ss.dec->thread_count = 0;
      if (avcodec_open2(ss.dec, c, nullptr) < 0) {
        avcodec_free_context(&ss.dec);
        ss.decoderMissing = true;
      }
    }
    st[(int)i] = ss;
  }
  if (nv == 0) add("Video stream", na ? "ok" : "problem", na ? "No video stream (audio file)." : "No video stream.");
  if (na == 0) add("Audio stream", nv ? "warning" : "problem", nv ? "No audio stream: the video is silent." : "No audio stream.");
  // ---- read and decode
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  int64_t packets = 0;
  std::string endErr;
  bool unexpectedEnd = false;
  const int64_t maxPackets = quick ? 3000 : INT64_MAX;
  double lastProg = 0;
  auto drain = [&](StreamStat& s) {
    while (true) {
      int e = avcodec_receive_frame(s.dec, fr);
      if (e == AVERROR(EAGAIN) || e == AVERROR_EOF) break;
      if (e < 0) {
        ++s.recvErrors;
        closeSeg(s);
        break;
      }
      AVStream* as = f->streams[s.index];
      double t = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp * av_q2d(as->time_base) - start : -1;
      bool bad = (fr->flags & AV_FRAME_FLAG_CORRUPT) || fr->decode_error_flags;
      if (bad) {
        ++s.corrupt;
        closeSeg(s);
      }
      ++s.frames;
      if (t >= 0) {
        double d = s.type == AVMEDIA_TYPE_AUDIO && fr->sample_rate > 0 ? (double)fr->nb_samples / fr->sample_rate
                   : fr->duration > 0 ? fr->duration * av_q2d(as->time_base) : s.frameDur;
        if (s.first < 0) s.first = t;
        // gap detection
        double gapLimit = s.type == AVMEDIA_TYPE_VIDEO ? std::max(1.0, s.frameDur * 12) : 0.5;
        if (s.lastEnd >= 0 && t - s.lastEnd > gapLimit) {
          if (s.gaps.size() < 50) s.gaps.push_back({s.lastEnd, t});
          closeSeg(s);
        }
        if (!bad) {
          if (s.segStart < 0) s.segStart = t;
          s.segEnd = std::max(s.segEnd, t + d);
        }
        s.last = std::max(s.last, t);
        s.lastEnd = std::max(s.lastEnd, t + d);
      }
      av_frame_unref(fr);
    }
  };
  while (packets < maxPackets) {
    int e = av_read_frame(f, pk);
    if (e < 0) {
      if (e != AVERROR_EOF) {
        unexpectedEnd = true;
        endErr = averr(e);
      }
      break;
    }
    ++packets;
    auto it = st.find(pk->stream_index);
    if (it != st.end()) {
      StreamStat& s = it->second;
      ++s.packets;
      if (pk->flags & AV_PKT_FLAG_CORRUPT) ++s.corruptPackets;
      if (pk->dts != AV_NOPTS_VALUE) {
        if (s.lastDts != INT64_MIN && pk->dts <= s.lastDts) ++s.nonMonotonic;
        s.lastDts = pk->dts;
      }
      if (s.dec) {
        int se = avcodec_send_packet(s.dec, pk);
        if (se < 0 && se != AVERROR(EAGAIN)) {
          ++s.sendErrors;
          closeSeg(s);
        }
        drain(s);
      }
    }
    av_packet_unref(pk);
    if (job && (packets & 255) == 0) {
      if (job->cancelled()) {
        av_packet_free(&pk);
        av_frame_free(&fr);
        for (auto& kv : st)
          if (kv.second.dec) avcodec_free_context(&kv.second.dec);
        avformat_close_input(&f);
        throw Cancelled();
      }
      if (declared > 0) {
        double cur = 0;
        for (auto& kv : st) cur = std::max(cur, kv.second.lastEnd);
        double p = std::min(1.0, cur / declared);
        if (p > lastProg + 0.005) {
          job->setProgress(progBase + progSpan * p);
          lastProg = p;
        }
      }
    }
  }
  for (auto& kv : st) {
    if (kv.second.dec) {
      avcodec_send_packet(kv.second.dec, nullptr);
      drain(kv.second);
      avcodec_free_context(&kv.second.dec);
    }
    closeSeg(kv.second);
  }
  av_packet_free(&pk);
  av_frame_free(&fr);
  int64_t ioPos = f->pb ? avio_tell(f->pb) : 0;
  avformat_close_input(&f);
  // ---- evaluate
  json streams = json::array();
  double vEnd = -1, aEnd = -1, vStart = -1, aStart = -1;
  int64_t totalErr = 0, totalFrames = 0;
  bool unsupported = false;
  json segments = json::array();
  for (auto& kv : st) {
    StreamStat& s = kv.second;
    int64_t errs = s.sendErrors + s.recvErrors + s.corrupt;
    totalErr += errs;
    totalFrames += s.frames;
    json gj = json::array();
    for (auto& g : s.gaps) gj.push_back({{"from", g.first}, {"to", g.second}});
    json sj = {{"index", s.index}, {"type", s.type == AVMEDIA_TYPE_VIDEO ? "video" : "audio"}, {"codec", s.codec}, {"packets", s.packets},
               {"decodedFrames", s.frames}, {"decodeErrors", errs}, {"corruptPackets", s.corruptPackets}, {"timestampsBackwards", s.nonMonotonic},
               {"start", s.first}, {"end", s.lastEnd}, {"gaps", gj}, {"decoderMissing", s.decoderMissing}};
    if (s.type == AVMEDIA_TYPE_VIDEO) {
      json sg = json::array();
      for (auto& g : s.segments) sg.push_back({{"from", g.first}, {"to", g.second}});
      sj["readableSegments"] = sg;
      if (segments.empty()) segments = sg;
      if (vEnd < 0) {
        vEnd = s.lastEnd;
        vStart = s.first;
      }
    } else if (aEnd < 0) {
      aEnd = s.lastEnd;
      aStart = s.first;
    }
    streams.push_back(sj);
    std::string label = std::string(s.type == AVMEDIA_TYPE_VIDEO ? "Video" : "Audio") + " (" + s.codec + ")";
    if (s.decoderMissing) {
      unsupported = true;
      add(label + " decoding", "problem", "This build has no decoder for " + s.codec + ".");
    } else if (s.frames == 0) {
      add(label + " decoding", "problem", "No frame could be decoded from " + std::to_string(s.packets) + " packet(s).");
    } else if (errs > 0) {
      add(label + " decoding", "warning", std::to_string(errs) + " decoding error(s) in " + std::to_string(s.frames) + " frame(s)" + (quick ? " (quick check)" : "") + ".");
    } else {
      add(label + " decoding", "ok", std::to_string(s.frames) + " frames decoded without errors" + (quick ? " (quick check: beginning only)" : "") + ".");
    }
    if (s.nonMonotonic) add(label + " timestamps", "warning", std::to_string(s.nonMonotonic) + " packet(s) with timestamps going backwards or repeating.");
    if (!s.gaps.empty()) {
      char b[160];
      std::snprintf(b, sizeof b, "%zu gap(s) in the timeline, the first from %.2f s to %.2f s.", s.gaps.size(), s.gaps[0].first, s.gaps[0].second);
      add(label + " continuity", "warning", b);
    }
  }
  r["streams"] = streams;
  r["readableSegments"] = segments;
  r["packets"] = packets;
  if (unexpectedEnd) add("End of file", "problem", "Reading stopped with an error before the end: " + endErr + ".");
  double measured = std::max(vEnd, aEnd);
  r["measuredDuration"] = measured;
  if (!quick && declared > 0 && measured > 0) {
    char b[200];
    if (measured < declared * 0.97 - 0.5) {
      std::snprintf(b, sizeof b, "The file declares %.1f s but only %.1f s could be read (truncated or incomplete).", declared, measured);
      add("Duration", "problem", b);
    } else if (measured > declared * 1.03 + 0.5) {
      std::snprintf(b, sizeof b, "The file declares %.1f s but contains %.1f s (incorrect duration information).", declared, measured);
      add("Duration", "warning", b);
    } else {
      std::snprintf(b, sizeof b, "%.1f s, as declared.", measured);
      add("Duration", "ok", b);
    }
  } else if (declared <= 0 && measured > 0) {
    add("Duration", "warning", "The file does not declare its duration (" + std::to_string((int)measured) + " s measured).");
  }
  if (vEnd > 0 && aEnd > 0 && !quick) {
    char b[200];
    double ds = std::fabs(vStart - aStart), de = std::fabs(vEnd - aEnd);
    std::snprintf(b, sizeof b, "Video %.2f-%.2f s, audio %.2f-%.2f s.", vStart, vEnd, aStart, aEnd);
    add("Audio / video alignment", ds > 0.2 || de > 1.0 ? "warning" : "ok", b);
  }
  int64_t fsz = r["fileSize"];
  if (iso && L.mdatEnd > 0 && L.top.size() && L.top.back().truncated) add("Truncation", "problem", "The last box is cut off: the file ends early.");
  (void)ioPos;
  // ---- verdict
  int problems = 0, warnings = 0;
  for (auto& c : checks) {
    if (c["status"] == "problem") ++problems;
    if (c["status"] == "warning") ++warnings;
  }
  std::string v, vt;
  json rec;
  if (unsupported && totalFrames == 0) {
    v = "unsupported-format";
    vt = "The media format is recognised, but this build cannot decode it.";
  } else if (totalFrames == 0) {
    v = iso && L.mdat >= 0 ? "repair-possible" : "insufficient-data";
    vt = v == "repair-possible" ? "Nothing can be decoded as it is; a repair (possibly with a reference video) may help."
                                : "No audio or video could be decoded.";
    rec = {{"strategy", iso ? "reference" : "salvage"}, {"needsReference", iso}};
  } else if (problems == 0 && warnings == 0 && !tolerant) {
    v = "healthy";
    vt = quick ? "No problems found in a quick check of the beginning of the file." : "No problems found: the file is healthy.";
  } else if (problems == 0) {
    v = "playable-with-warnings";
    vt = "The file plays, with minor issues (see the warnings).";
    rec = {{"strategy", "remux"}, {"text", "Rebuilding the container usually fixes timestamp and index warnings without re-encoding."}};
  } else if (totalErr > totalFrames / 4 || unexpectedEnd || (segments.size() > 1)) {
    v = "partial-recovery-possible";
    vt = "Parts of the file are readable; the damaged parts cannot be played.";
    rec = {{"strategy", "salvage"}, {"text", "Media Repair can save the readable parts; Partial Recovery can export segments, frames or audio."}};
  } else {
    v = "repair-possible";
    vt = "Problems were found that a container rebuild may fix.";
    rec = {{"strategy", "remux"}, {"text", "Rebuild the container (no re-encoding)."}};
  }
  r["verdict"] = v;
  r["verdictText"] = vt;
  if (!rec.is_null()) r["recommendation"] = rec;
  r["checks"] = checks;
  r["quick"] = quick;
  r["tolerantOpen"] = tolerant;
  (void)fsz;
  return r;
}

json runHealthCheck(Job& job, const json& request) {
  std::string path = request.value("input", std::string());
  if (!fileExists(path)) return {{"ok", false}, {"error", "The file does not exist."}};
  job.setStage("Checking");
  json r = healthAnalysis(path, request.value("quick", false), &job, 0, 1);
  r["ok"] = true;
  return r;
}

}  // namespace jmt
