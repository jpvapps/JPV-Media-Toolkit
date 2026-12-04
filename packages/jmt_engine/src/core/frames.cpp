#include "frames.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "identify.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

namespace jmt {

std::string uniquePath(const std::string& dir, const std::string& stem, const std::string& ext, bool numberFirst) {
  auto make = [&](int n) {
    std::string name = stem;
    if (n > 0) {
      char b[16];
      std::snprintf(b, sizeof b, "_%02d", n);
      name += b;
    }
    std::string p = dir.empty() ? name : dir + "/" + name;
    if (!ext.empty()) p += "." + ext;
    return p;
  };
  for (int n = numberFirst ? 1 : 0; n < 10000; ++n) {
    std::string p = make(n);
    if (!fileExists(p) && !fileExists(p + ".part")) return p;
  }
  return make((int)(nowSec() * 1000) % 1000000);
}

namespace {
struct Dec {
  AVFormatContext* f = nullptr;
  AVCodecContext* d = nullptr;
  int vs = -1;
  int rot = 0;
  ~Dec() {
    avcodec_free_context(&d);
    avformat_close_input(&f);
  }
  bool open(const std::string& path, bool tolerant, std::string& err) {
    if (openInput(path, &f, err, tolerant) < 0) return false;
    vs = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vs < 0) {
      err = "No video stream";
      return false;
    }
    AVStream* st = f->streams[vs];
    const AVCodec* c = avcodec_find_decoder(st->codecpar->codec_id);
    if (!c) {
      err = "No decoder for " + std::string(avcodec_get_name(st->codecpar->codec_id));
      return false;
    }
    d = avcodec_alloc_context3(c);
    avcodec_parameters_to_context(d, st->codecpar);
    d->pkt_timebase = st->time_base;
    d->thread_count = 0;
    if (tolerant) d->err_recognition = 0;
    if (avcodec_open2(d, c, nullptr) < 0) {
      err = "Decoder could not be opened";
      return false;
    }
    const AVPacketSideData* sd = av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (sd && sd->size >= 36) {
      int r = ((int)std::lround(-av_display_rotation_get((const int32_t*)sd->data) / 90.0) * 90) % 360;
      rot = r < 0 ? r + 360 : r;
    }
    return true;
  }
  double tOf(AVFrame* fr) {
    AVStream* st = f->streams[vs];
    double start = st->start_time != AV_NOPTS_VALUE ? st->start_time * av_q2d(st->time_base) : 0;
    return fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp * av_q2d(st->time_base) - start : -1;
  }
};

/// Converts a frame to RGBA fitted into maxW x maxH, with rotation.
void toRGBA(AVFrame* fr, int rot, int maxW, int maxH, std::vector<uint8_t>& out, int& w, int& h) {
  int sw = fr->width, sh = fr->height;
  int dw = rot == 90 || rot == 270 ? sh : sw, dh = rot == 90 || rot == 270 ? sw : sh;
  double s = std::min({1.0, (double)maxW / dw, (double)maxH / dh});
  int ow = std::max(2, (int)(dw * s)), oh = std::max(2, (int)(dh * s));
  int cw = rot == 90 || rot == 270 ? oh : ow, ch = rot == 90 || rot == 270 ? ow : oh;  // before rotation
  SwsContext* sws = sws_getContext(sw, sh, (AVPixelFormat)fr->format, cw, ch, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
  std::vector<uint8_t> tmp((size_t)cw * ch * 4);
  uint8_t* dst[4] = {tmp.data(), nullptr, nullptr, nullptr};
  int ls[4] = {cw * 4, 0, 0, 0};
  if (sws) sws_scale(sws, fr->data, fr->linesize, 0, sh, dst, ls);
  sws_freeContext(sws);
  w = ow;
  h = oh;
  out.assign((size_t)ow * oh * 4, 0);
  for (int y = 0; y < ch; ++y)
    for (int x = 0; x < cw; ++x) {
      int nx = x, ny = y;
      if (rot == 90) nx = ch - 1 - y, ny = x;
      else if (rot == 180) nx = cw - 1 - x, ny = ch - 1 - y;
      else if (rot == 270) nx = y, ny = cw - 1 - x;
      std::memcpy(&out[((size_t)ny * ow + nx) * 4], &tmp[((size_t)y * cw + x) * 4], 4);
    }
}
}  // namespace

int frameRGBA(const std::string& path, double t, int maxW, int maxH, std::vector<uint8_t>& out, int& w, int& h, bool tolerant, double* actual) {
  Dec D;
  std::string err;
  if (!D.open(path, tolerant, err)) return -1;
  if (t > 0) {
    av_seek_frame(D.f, -1, (int64_t)(t * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
  }
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  AVFrame* best = av_frame_alloc();
  bool have = false;
  int guard = 0;
  bool done = false;
  while (!done && guard++ < 5000) {
    int e = av_read_frame(D.f, pk);
    if (e < 0) {
      avcodec_send_packet(D.d, nullptr);
    } else if (pk->stream_index != D.vs) {
      av_packet_unref(pk);
      continue;
    } else {
      avcodec_send_packet(D.d, pk);
      av_packet_unref(pk);
    }
    while (avcodec_receive_frame(D.d, fr) >= 0) {
      double ft = D.tOf(fr);
      av_frame_unref(best);
      av_frame_move_ref(best, fr);
      have = true;
      if (actual) *actual = ft;
      if (ft < 0 || ft + 1e-3 >= t) {
        done = true;
        break;
      }
    }
    if (e < 0) break;
  }
  if (have) toRGBA(best, D.rot, maxW, maxH, out, w, h);
  av_frame_free(&best);
  av_frame_free(&fr);
  av_packet_free(&pk);
  return have ? 0 : -2;
}

json frameStep(const std::string& path, double t, int dir) {
  Dec D;
  std::string err;
  if (!D.open(path, false, err)) return {{"ok", false}, {"error", err}};
  AVStream* st = D.f->streams[D.vs];
  AVRational fr = st->avg_frame_rate.num > 0 ? st->avg_frame_rate : st->r_frame_rate;
  double fd = fr.num > 0 ? av_q2d(av_inv_q(fr)) : 1 / 30.0;
  // previous: seek ~2 s back and collect timestamps up to t; next: first frame after t
  double target = dir < 0 ? std::max(0.0, t - fd * 0.5) : t + fd * 0.5;
  av_seek_frame(D.f, -1, (int64_t)(std::max(0.0, (dir < 0 ? t - 3.0 : t - 1.0)) * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
  AVPacket* pk = av_packet_alloc();
  AVFrame* f = av_frame_alloc();
  double best = -1;
  bool done = false;
  for (int g = 0; g < 4000 && !done; ++g) {
    int e = av_read_frame(D.f, pk);
    if (e < 0) {
      avcodec_send_packet(D.d, nullptr);
    } else if (pk->stream_index != D.vs) {
      av_packet_unref(pk);
      continue;
    } else {
      avcodec_send_packet(D.d, pk);
      av_packet_unref(pk);
    }
    while (avcodec_receive_frame(D.d, f) >= 0) {
      double ft = D.tOf(f);
      av_frame_unref(f);
      if (dir < 0) {
        if (ft < target) best = ft;
        else {
          done = true;
          break;
        }
      } else if (ft >= target) {
        best = ft;
        done = true;
        break;
      }
    }
    if (e < 0) break;
  }
  av_frame_free(&f);
  av_packet_free(&pk);
  return {{"ok", best >= 0}, {"t", best < 0 ? t : best}, {"frameDuration", fd}};
}

static bool writeImage(AVFrame* src, int maxW, const std::string& path, const std::string& fmt, std::string& err) {
  const AVCodec* c = avcodec_find_encoder(fmt == "png" ? AV_CODEC_ID_PNG : AV_CODEC_ID_MJPEG);
  if (!c) {
    err = "No image encoder";
    return false;
  }
  int w = src->width, h = src->height;
  if (maxW > 0 && w > maxW) {
    h = std::max(2, (int)std::lround((double)h * maxW / w) & ~1);
    w = maxW & ~1;
  }
  AVPixelFormat pf = fmt == "png" ? AV_PIX_FMT_RGB24 : AV_PIX_FMT_YUVJ420P;
  AVFrame* f = av_frame_alloc();
  f->format = pf;
  f->width = w;
  f->height = h;
  av_frame_get_buffer(f, 0);
  SwsContext* sws = sws_getContext(src->width, src->height, (AVPixelFormat)src->format, w, h, pf, SWS_BICUBIC, nullptr, nullptr, nullptr);
  sws_scale(sws, src->data, src->linesize, 0, src->height, f->data, f->linesize);
  sws_freeContext(sws);
  AVCodecContext* e = avcodec_alloc_context3(c);
  e->width = w;
  e->height = h;
  e->pix_fmt = pf;
  e->time_base = {1, 25};
  if (fmt != "png") {
    e->flags |= AV_CODEC_FLAG_QSCALE;
    e->global_quality = FF_QP2LAMBDA * 2;
  }
  bool ok = avcodec_open2(e, c, nullptr) >= 0;
  AVPacket* pk = av_packet_alloc();
  if (ok) ok = avcodec_send_frame(e, f) >= 0 && avcodec_receive_packet(e, pk) >= 0;
  if (ok) {
    FILE* fo = openFile(path + ".part", "wb");
    ok = fo && std::fwrite(pk->data, 1, (size_t)pk->size, fo) == (size_t)pk->size;
    if (fo && std::fclose(fo) != 0) ok = false;
    if (ok) ok = renameFile(path + ".part", path);
    else removeFile(path + ".part");
  }
  if (!ok) err = "Could not write " + path;
  av_packet_free(&pk);
  avcodec_free_context(&e);
  av_frame_free(&f);
  return ok;
}

json runExportFrames(Job& job, const json& r) {
  std::string in = r.value("input", std::string()), dir = r.value("outputDir", std::string()), prefix = r.value("prefix", std::string("frame"));
  std::string fmt = r.value("format", std::string("png")) == "jpg" ? "jpg" : "png";
  double interval = std::max(0.0, r.value("interval", 1.0)), from = r.value("from", 0.0), to = r.value("to", 0.0);
  int maxFrames = std::clamp(r.value("maxFrames", 500), 1, 100000), maxW = r.value("maxWidth", 0);
  if (!fileExists(in)) return {{"ok", false}, {"error", "The file does not exist."}};
  if (dir.empty() || !fileExists(dir)) return {{"ok", false}, {"error", "The output folder does not exist."}};
  Dec D;
  std::string err;
  if (!D.open(in, r.value("tolerant", true), err)) return {{"ok", false}, {"error", err}};
  if (from > 0) av_seek_frame(D.f, -1, (int64_t)(from * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
  double dur = D.f->duration > 0 ? D.f->duration / (double)AV_TIME_BASE : 0;
  AVPacket* pk = av_packet_alloc();
  AVFrame* f = av_frame_alloc();
  json files = json::array();
  double next = from;
  int64_t decoded = 0, damaged = 0;
  bool stop = false;
  job.setStage("Exporting frames");
  while (!stop) {
    int e = av_read_frame(D.f, pk);
    if (e < 0) {
      avcodec_send_packet(D.d, nullptr);
    } else if (pk->stream_index != D.vs) {
      av_packet_unref(pk);
      continue;
    } else {
      avcodec_send_packet(D.d, pk);
      av_packet_unref(pk);
    }
    while (avcodec_receive_frame(D.d, f) >= 0) {
      ++decoded;
      double t = D.tOf(f);
      bool bad = (f->flags & AV_FRAME_FLAG_CORRUPT) || f->decode_error_flags;
      if (bad) ++damaged;
      if (to > from && t > to) {
        stop = true;
      } else if (!bad && t + 1e-6 >= next && t >= from) {
        char b[64];
        std::snprintf(b, sizeof b, "%s_%06.2fs", prefix.c_str(), std::max(0.0, t));
        std::string p = uniquePath(dir, b, fmt);
        if (writeImage(f, maxW, p, fmt, err)) files.push_back({{"path", p}, {"t", t}});
        next = interval > 0 ? t + interval : t;
        if ((int)files.size() >= maxFrames) stop = true;
      }
      av_frame_unref(f);
      if (stop) break;
    }
    if (dur > 0) job.setProgress(std::min(1.0, (next - from) / std::max(0.1, (to > from ? to : dur) - from)));
    if (job.cancelled()) {
      av_packet_free(&pk);
      av_frame_free(&f);
      throw Cancelled();
    }
    if (e < 0) break;
  }
  av_packet_free(&pk);
  av_frame_free(&f);
  json res = {{"ok", !files.empty()}, {"files", files}, {"decodedFrames", decoded}, {"damagedFrames", damaged}};
  if (files.empty()) res["error"] = "No frame could be decoded.";
  if (damaged) res["notes"] = json::array({std::to_string(damaged) + " damaged frame(s) were skipped (only cleanly decoded frames are saved)."});
  return res;
}

json exportEmbeddedImages(Job& job, const std::string& in, const std::string& dir, const std::string& prefix) {
  json files = json::array();
  // 1. cover art streams
  AVFormatContext* f = nullptr;
  std::string err;
  if (openInput(in, &f, err, true) >= 0) {
    for (unsigned i = 0; i < f->nb_streams; ++i) {
      AVStream* st = f->streams[i];
      if (!(st->disposition & AV_DISPOSITION_ATTACHED_PIC) || st->attached_pic.size <= 0) continue;
      std::string ext = st->codecpar->codec_id == AV_CODEC_ID_PNG ? "png" : "jpg";
      std::string p = uniquePath(dir, prefix + "_cover", ext);
      FILE* fo = openFile(p, "wb");
      if (fo) {
        std::fwrite(st->attached_pic.data, 1, (size_t)st->attached_pic.size, fo);
        std::fclose(fo);
        files.push_back({{"path", p}, {"source", "cover art stream"}});
      }
    }
    avformat_close_input(&f);
  }
  // 2. JPEG thumbnails inside the first / last 4 MB (cameras store previews there)
  FileReader fr(in);
  for (int64_t base : {(int64_t)0, std::max<int64_t>(0, fr.size() - (4 << 20))}) {
    auto buf = fr.bytes(base, (size_t)std::min<int64_t>(fr.size() - base, 4 << 20));
    for (size_t i = 0; i + 4 < buf.size() && files.size() < 20; ++i) {
      if (!(buf[i] == 0xFF && buf[i + 1] == 0xD8 && buf[i + 2] == 0xFF && (buf[i + 3] == 0xE0 || buf[i + 3] == 0xE1 || buf[i + 3] == 0xDB))) continue;
      size_t e = i + 4;
      while (e + 1 < buf.size() && !(buf[e] == 0xFF && buf[e + 1] == 0xD9)) ++e;
      if (e + 1 >= buf.size() || e - i < 512) continue;
      // decode check: keep only images that decode
      const AVCodec* c = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
      AVCodecContext* d = avcodec_alloc_context3(c);
      bool ok = avcodec_open2(d, c, nullptr) >= 0;
      AVPacket* pk = av_packet_alloc();
      AVFrame* fr2 = av_frame_alloc();
      int iw = 0, ih = 0;
      if (ok && av_new_packet(pk, (int)(e + 2 - i)) >= 0) {
        std::memcpy(pk->data, buf.data() + i, e + 2 - i);
        ok = avcodec_send_packet(d, pk) >= 0 && avcodec_receive_frame(d, fr2) >= 0;
        iw = fr2->width;
        ih = fr2->height;
      }
      av_frame_free(&fr2);
      av_packet_free(&pk);
      avcodec_free_context(&d);
      if (ok && iw >= 16) {
        std::string p = uniquePath(dir, prefix + "_thumbnail", "jpg", true);
        FILE* fo = openFile(p, "wb");
        if (fo) {
          std::fwrite(buf.data() + i, 1, e + 2 - i, fo);
          std::fclose(fo);
          files.push_back({{"path", p}, {"source", "embedded JPEG at byte " + std::to_string(base + (int64_t)i)}, {"width", iw}, {"height", ih}});
        }
      }
      i = e;
    }
    if (fr.size() <= (4 << 20)) break;
  }
  (void)job;
  return {{"ok", true}, {"files", files}};
}

}  // namespace jmt
