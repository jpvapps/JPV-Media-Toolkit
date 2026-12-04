#include "inspect.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/pixdesc.h>
#include <libavutil/spherical.h>
#include <libavutil/stereo3d.h>
}

namespace jmt {

static json tagsOf(const AVDictionary* d) {
  json t = json::object();
  const AVDictionaryEntry* e = nullptr;
  while ((e = av_dict_iterate(d, e))) t[e->key] = e->value;
  return t;
}

static json rationalJ(AVRational r) {
  json j = {{"num", r.num}, {"den", r.den}};
  j["value"] = r.den ? (double)r.num / r.den : 0.0;
  return j;
}

static const char* typeName(AVMediaType t) {
  switch (t) {
    case AVMEDIA_TYPE_VIDEO: return "video";
    case AVMEDIA_TYPE_AUDIO: return "audio";
    case AVMEDIA_TYPE_SUBTITLE: return "subtitle";
    case AVMEDIA_TYPE_ATTACHMENT: return "attachment";
    case AVMEDIA_TYPE_DATA: return "data";
    default: return "unknown";
  }
}

static json sideData(AVStream* st) {
  json sd = json::object();
  const AVCodecParameters* cp = st->codecpar;
  for (int i = 0; i < cp->nb_coded_side_data; ++i) {
    const AVPacketSideData& s = cp->coded_side_data[i];
    switch (s.type) {
      case AV_PKT_DATA_DISPLAYMATRIX:
        if (s.size >= 36) {
          double r = -av_display_rotation_get((const int32_t*)s.data);
          int rot = ((int)std::lround(r / 90.0) * 90) % 360;
          if (rot < 0) rot += 360;
          sd["rotation"] = rot;
          sd["rotationExact"] = r;
        }
        break;
      case AV_PKT_DATA_SPHERICAL: {
        auto* sp = (const AVSphericalMapping*)s.data;
        sd["spherical"] = {{"projection", av_spherical_projection_name(sp->projection)},
                           {"yaw", sp->yaw / 65536.0},
                           {"pitch", sp->pitch / 65536.0},
                           {"roll", sp->roll / 65536.0}};
        break;
      }
      case AV_PKT_DATA_STEREO3D: {
        auto* s3 = (const AVStereo3D*)s.data;
        sd["stereo3d"] = av_stereo3d_type_name(s3->type);
        break;
      }
      case AV_PKT_DATA_MASTERING_DISPLAY_METADATA: {
        auto* m = (const AVMasteringDisplayMetadata*)s.data;
        json j;
        if (m->has_luminance) j["luminance"] = {av_q2d(m->min_luminance), av_q2d(m->max_luminance)};
        j["hasPrimaries"] = (bool)m->has_primaries;
        sd["masteringDisplay"] = j;
        break;
      }
      case AV_PKT_DATA_CONTENT_LIGHT_LEVEL: {
        auto* c = (const AVContentLightMetadata*)s.data;
        sd["contentLight"] = {{"maxCLL", c->MaxCLL}, {"maxFALL", c->MaxFALL}};
        break;
      }
      case AV_PKT_DATA_DOVI_CONF: sd["dolbyVision"] = true; break;
      default: break;
    }
  }
  return sd;
}

static std::string hdrOf(const AVCodecParameters* cp, const json& sd) {
  if (sd.contains("dolbyVision")) return "Dolby Vision";
  if (cp->color_trc == AVCOL_TRC_SMPTE2084) return "HDR10 (PQ)";
  if (cp->color_trc == AVCOL_TRC_ARIB_STD_B67) return "HLG";
  return "";
}

json inspectMedia(const std::string& path, bool scanPackets) {
  json r;
  r["path"] = path;
  r["fileName"] = fileNameOf(path);
  r["extension"] = extensionOf(path);
  r["fileSize"] = fileSize(path);
  AVFormatContext* f = nullptr;
  std::string err;
  if (openInput(path, &f, err) < 0) {
    r["ok"] = false;
    r["error"] = err;
    return r;
  }
  r["ok"] = true;
  r["container"] = f->iformat->name;
  r["containerLong"] = f->iformat->long_name ? f->iformat->long_name : "";
  r["duration"] = f->duration > 0 ? f->duration / (double)AV_TIME_BASE : 0.0;
  r["startTime"] = f->start_time != AV_NOPTS_VALUE ? f->start_time / (double)AV_TIME_BASE : 0.0;
  r["bitRate"] = f->bit_rate;
  r["tags"] = tagsOf(f->metadata);
  r["streamCount"] = f->nb_streams;
  json streams = json::array();
  int nv = 0, na = 0, ns = 0, nt = 0, nd = 0;
  for (unsigned i = 0; i < f->nb_streams; ++i) {
    AVStream* st = f->streams[i];
    AVCodecParameters* cp = st->codecpar;
    json s;
    s["index"] = i;
    s["type"] = typeName(cp->codec_type);
    s["codec"] = avcodec_get_name(cp->codec_id);
    const AVCodecDescriptor* d = avcodec_descriptor_get(cp->codec_id);
    s["codecLong"] = d && d->long_name ? d->long_name : "";
    char tag[AV_FOURCC_MAX_STRING_SIZE] = {0};
    av_fourcc_make_string(tag, cp->codec_tag);
    s["codecTag"] = tag;
    const char* prof = avcodec_profile_name(cp->codec_id, cp->profile);
    if (prof) s["profile"] = prof;
    if (cp->level > 0) s["level"] = cp->level;
    s["bitRate"] = cp->bit_rate;
    s["timeBase"] = rationalJ(st->time_base);
    s["duration"] = st->duration > 0 ? st->duration * av_q2d(st->time_base) : 0.0;
    s["frames"] = st->nb_frames;
    s["tags"] = tagsOf(st->metadata);
    json disp = json::array();
    if (st->disposition & AV_DISPOSITION_DEFAULT) disp.push_back("default");
    if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) disp.push_back("cover art");
    if (st->disposition & AV_DISPOSITION_FORCED) disp.push_back("forced");
    if (st->disposition & AV_DISPOSITION_COMMENT) disp.push_back("commentary");
    s["disposition"] = disp;
    json sd = sideData(st);
    if (!sd.empty()) s["sideData"] = sd;
    if (cp->codec_type == AVMEDIA_TYPE_VIDEO) {
      if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) ++nt; else ++nv;
      s["width"] = cp->width;
      s["height"] = cp->height;
      s["rotation"] = sd.value("rotation", 0);
      const char* pf = av_get_pix_fmt_name((AVPixelFormat)cp->format);
      s["pixelFormat"] = pf ? pf : "";
      const AVPixFmtDescriptor* pd = av_pix_fmt_desc_get((AVPixelFormat)cp->format);
      if (pd) s["bitDepth"] = pd->comp[0].depth;
      s["frameRate"] = rationalJ(st->r_frame_rate);
      s["avgFrameRate"] = rationalJ(st->avg_frame_rate);
      double rf = av_q2d(st->r_frame_rate), af = av_q2d(st->avg_frame_rate);
      s["variableFrameRate"] = rf > 0 && af > 0 && std::fabs(rf / af - 1) > 0.01;
      AVRational sar = cp->sample_aspect_ratio;
      if (sar.num > 0) s["sampleAspectRatio"] = rationalJ(sar);
      AVRational dar = {0, 1};
      if (cp->width && cp->height) {
        int64_t n = (int64_t)cp->width * (sar.num > 0 ? sar.num : 1), dd = (int64_t)cp->height * (sar.den > 0 ? sar.den : 1);
        av_reduce(&dar.num, &dar.den, n, dd, 1 << 20);
        s["displayAspectRatio"] = rationalJ(dar);
      }
      s["colorSpace"] = av_color_space_name(cp->color_space) ? av_color_space_name(cp->color_space) : "";
      s["colorPrimaries"] = av_color_primaries_name(cp->color_primaries) ? av_color_primaries_name(cp->color_primaries) : "";
      s["colorTransfer"] = av_color_transfer_name(cp->color_trc) ? av_color_transfer_name(cp->color_trc) : "";
      s["colorRange"] = av_color_range_name(cp->color_range) ? av_color_range_name(cp->color_range) : "";
      std::string hdr = hdrOf(cp, sd);
      s["hdr"] = hdr;
      s["fieldOrder"] = cp->field_order == AV_FIELD_PROGRESSIVE ? "progressive"
                        : cp->field_order == AV_FIELD_UNKNOWN   ? "unknown"
                                                                : "interlaced";
      s["hasBFrames"] = cp->video_delay > 0;
      if (!avcodec_find_decoder(cp->codec_id)) s["decoderMissing"] = true;
    } else if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
      ++na;
      s["sampleRate"] = cp->sample_rate;
      s["channels"] = cp->ch_layout.nb_channels;
      char lay[128] = {0};
      av_channel_layout_describe(&cp->ch_layout, lay, sizeof lay);
      s["channelLayout"] = lay;
      const char* sf = av_get_sample_fmt_name((AVSampleFormat)cp->format);
      s["sampleFormat"] = sf ? sf : "";
      if (cp->bits_per_raw_sample) s["bitsPerSample"] = cp->bits_per_raw_sample;
      s["lossless"] = d && (d->props & AV_CODEC_PROP_LOSSLESS) && !(d->props & AV_CODEC_PROP_LOSSY);
      if (!avcodec_find_decoder(cp->codec_id)) s["decoderMissing"] = true;
    } else if (cp->codec_type == AVMEDIA_TYPE_SUBTITLE) {
      ++ns;
    } else if (cp->codec_type == AVMEDIA_TYPE_ATTACHMENT) {
      ++nd;
      s["fileName"] = tagsOf(st->metadata).value("filename", "");
    }
    streams.push_back(s);
  }
  r["streams"] = streams;
  r["counts"] = {{"video", nv}, {"audio", na}, {"subtitle", ns}, {"coverArt", nt}, {"attachment", nd}};
  json ch = json::array();
  for (unsigned i = 0; i < f->nb_chapters; ++i) {
    AVChapter* c = f->chapters[i];
    ch.push_back({{"start", c->start * av_q2d(c->time_base)}, {"end", c->end * av_q2d(c->time_base)}, {"tags", tagsOf(c->metadata)}});
  }
  r["chapters"] = ch;
  // encoder / creation metadata gathered from format and stream tags
  auto findTag = [&](const char* key) -> std::string {
    if (r["tags"].contains(key)) return r["tags"][key];
    for (auto& s : streams)
      if (s["tags"].contains(key)) return s["tags"][key];
    return "";
  };
  r["encoder"] = findTag("encoder");
  r["creationTime"] = findTag("creation_time");
  std::string make = findTag("com.android.manufacturer"), model = findTag("com.android.model");
  if (make.empty()) make = findTag("com.apple.quicktime.make");
  if (model.empty()) model = findTag("com.apple.quicktime.model");
  r["device"] = (make + " " + model).find_first_not_of(' ') == std::string::npos ? "" : make + " " + model;

  // structural problems (quick packet scan)
  json problems = json::array();
  if (scanPackets) {
    AVPacket* pk = av_packet_alloc();
    std::map<int, int64_t> lastDts;
    int nonMono = 0, corrupt = 0, packets = 0, readErr = 0;
    std::string lastErr;
    for (int i = 0; i < 4000; ++i) {
      int e = av_read_frame(f, pk);
      if (e < 0) {
        if (e != AVERROR_EOF) {
          ++readErr;
          lastErr = averr(e);
        }
        break;
      }
      ++packets;
      if (pk->flags & AV_PKT_FLAG_CORRUPT) ++corrupt;
      if (pk->dts != AV_NOPTS_VALUE) {
        auto it = lastDts.find(pk->stream_index);
        if (it != lastDts.end() && pk->dts < it->second) ++nonMono;
        lastDts[pk->stream_index] = pk->dts;
      }
      av_packet_unref(pk);
    }
    av_packet_free(&pk);
    r["packetsScanned"] = packets;
    if (packets == 0) problems.push_back("No media packets could be read.");
    if (nonMono) problems.push_back(std::to_string(nonMono) + " packet(s) with timestamps going backwards in the first part of the file.");
    if (corrupt) problems.push_back(std::to_string(corrupt) + " packet(s) marked corrupt by the demuxer.");
    if (readErr) problems.push_back("Reading stopped with an error: " + lastErr);
  }
  int64_t fsz = r["fileSize"].get<int64_t>();
  double dur = r["duration"].get<double>();
  if (dur <= 0 && (nv || na)) problems.push_back("The file does not declare its duration.");
  if (f->bit_rate > 0 && dur > 0 && fsz > 0) {
    double declared = f->bit_rate / 8.0 * dur;
    if (declared > fsz * 1.5) problems.push_back("The declared duration and bitrate need more data than the file contains (possibly truncated).");
  }
  for (auto& s : streams)
    if (s.value("decoderMissing", false))
      problems.push_back("No decoder in this build for stream " + std::to_string(s["index"].get<int>()) + " (" + s["codec"].get<std::string>() + ").");
  r["problems"] = problems;
  avformat_close_input(&f);
  // Insta360 camera files (.insv / .lrv): MP4 with an Insta360 trailer that
  // ends with a fixed 32-character marker; dual-lens recordings carry one
  // video stream per lens. Reported for inspection only - stitching and
  // 360-degree repair are not performed.
  {
    static const char kInstaMagic[] = "8db42d694ccc418790edff439fe026bf";
    FileReader fr(path);
    bool marker = false;
    if (fr.ok() && fr.size() >= 32) {
      auto tail = fr.bytes(fr.size() - 32, 32);
      marker = tail.size() == 32 && std::memcmp(tail.data(), kInstaMagic, 32) == 0;
    }
    std::string ext = r.value("extension", std::string());
    if (marker || ext == "insv" || ext == "lrv") {
      json ins = {{"trailerMarker", marker}, {"videoStreams", nv}, {"lowResolutionPreview", ext == "lrv"}};
      ins["note"] = std::string(marker ? "Insta360 trailer marker found at the end of the file. " : "Insta360 file extension, but no Insta360 trailer marker. ") +
                    (nv >= 2 ? "Two video streams: one per lens (unstitched dual-fisheye). " : "") +
                    "The toolkit can inspect, convert and repair the streams as ordinary video; it does not stitch or re-project 360-degree footage.";
      r["insta360"] = ins;
    }
  }
  r["summary"] = summarize(r);
  return r;
}

json summarize(const json& rep) {
  json lines = json::array();
  if (!rep.value("ok", false)) {
    lines.push_back("This file could not be read as audio or video.");
    return lines;
  }
  auto human = [](double s) {
    int t = (int)std::lround(s);
    char b[32];
    if (t >= 3600) std::snprintf(b, sizeof b, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
    else std::snprintf(b, sizeof b, "%d:%02d", t / 60, t % 60);
    return std::string(b);
  };
  std::string ext = rep.value("extension", ""), cont = rep.value("container", "");
  lines.push_back("Format: " + rep.value("containerLong", cont) + ".");
  for (auto& s : rep["streams"]) {
    std::string t = s["type"];
    if (t == "video" && !s.contains("disposition")) continue;
    if (t == "video") {
      bool cover = false;
      for (auto& d : s["disposition"])
        if (d == "cover art") cover = true;
      if (cover) {
        lines.push_back("Contains cover art.");
        continue;
      }
      char b[256];
      double fps = s["avgFrameRate"]["value"].get<double>();
      if (fps <= 0) fps = s["frameRate"]["value"].get<double>();
      std::snprintf(b, sizeof b, "Video: %s, %dx%d, %.3g fps%s%s.", s["codecLong"].get<std::string>().c_str(), s["width"].get<int>(),
                    s["height"].get<int>(), fps, s.value("variableFrameRate", false) ? " (variable)" : "",
                    s.value("hdr", std::string()).empty() ? "" : (", " + s["hdr"].get<std::string>()).c_str());
      lines.push_back(b);
      if (s.value("rotation", 0)) lines.push_back("Shown rotated by " + std::to_string(s["rotation"].get<int>()) + " degrees.");
      if (s.contains("sideData") && s["sideData"].contains("spherical")) lines.push_back("360-degree (spherical) video metadata present.");
    } else if (t == "audio") {
      char b[256];
      std::snprintf(b, sizeof b, "Audio: %s, %d Hz, %d channel(s)%s.", s["codecLong"].get<std::string>().c_str(), s["sampleRate"].get<int>(),
                    s["channels"].get<int>(), s.value("lossless", false) ? ", lossless" : "");
      lines.push_back(b);
    } else if (t == "subtitle") {
      lines.push_back("Subtitles: " + s["codec"].get<std::string>() + ".");
    }
  }
  double d = rep.value("duration", 0.0);
  if (d > 0) lines.push_back("Length: " + human(d) + ".");
  // extension check
  static const std::map<std::string, std::vector<std::string>> extOk = {
      {"mp4", {"mov,mp4,m4a,3gp,3g2,mj2"}}, {"m4v", {"mov,mp4,m4a,3gp,3g2,mj2"}}, {"mov", {"mov,mp4,m4a,3gp,3g2,mj2"}},
      {"m4a", {"mov,mp4,m4a,3gp,3g2,mj2"}}, {"3gp", {"mov,mp4,m4a,3gp,3g2,mj2"}}, {"mkv", {"matroska,webm"}},
      {"webm", {"matroska,webm"}},          {"avi", {"avi"}},                     {"mp3", {"mp3"}},
      {"wav", {"wav"}},                     {"flac", {"flac"}},                   {"ogg", {"ogg"}},
      {"opus", {"ogg"}},                    {"ts", {"mpegts"}},                   {"mts", {"mpegts"}},
      {"m2ts", {"mpegts"}},                 {"flv", {"flv"}},                     {"wmv", {"asf"}},
      {"wma", {"asf"}},                     {"asf", {"asf"}},                     {"mpg", {"mpeg", "mpegvideo"}},
      {"mpeg", {"mpeg", "mpegvideo"}},      {"vob", {"mpeg"}},                    {"aac", {"aac"}},
      {"aiff", {"aiff"}},                   {"aif", {"aiff"}},                    {"ac3", {"ac3"}},
      {"amr", {"amr"}}};
  auto it = extOk.find(ext);
  if (ext.empty()) {
    lines.push_back("The file has no extension; its contents were identified as " + cont + ".");
  } else if (it != extOk.end()) {
    bool match = std::find(it->second.begin(), it->second.end(), cont) != it->second.end();
    if (!match) lines.push_back("The extension ." + ext + " does not match the actual contents (" + cont + ").");
  }
  if (rep.contains("insta360")) {
    const json& ins = rep["insta360"];
    lines.push_back(std::string("Insta360 camera file") + (ins.value("lowResolutionPreview", false) ? " (low-resolution preview, .lrv)" : "") +
                    (ins.value("videoStreams", 0) >= 2 ? " with one video stream per lens (not stitched)." : ".") +
                    (ins.value("trailerMarker", false) ? " Insta360 metadata trailer present." : ""));
  }
  if (!rep["problems"].empty()) lines.push_back("Problems found: " + std::to_string(rep["problems"].size()) + " (see the technical report).");
  else lines.push_back("No structural problems found in a quick check.");
  return lines;
}

}  // namespace jmt
