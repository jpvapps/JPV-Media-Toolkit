#include "repair.h"

#include "frames.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

#include "capabilities.h"
#include "crypto.h"
#include "health.h"
#include "identify.h"
#include "mp4atoms.h"
#include "reconstruct.h"
#include "transcode.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace jmt {

// ------------------------------------------------------------------ salvage remux
namespace {
/// Pass 1 of a salvage: decodes the video stream once and returns the ordinal
/// numbers of video packets to leave out - every packet whose picture fails to
/// decode, and everything after it up to the next keyframe. (Decoders report
/// errors with a delay because of frame reordering, so this cannot be decided
/// while writing.)
std::set<int64_t> damagedVideoPackets(Job& job, const std::string& in, const std::string& force, const json& opts, int vIn, double progBase, double progSpan) {
  std::set<int64_t> drop;
  AVFormatContext* ic = nullptr;
  AVDictionary* o = nullptr;
  av_dict_set(&o, "fflags", "+genpts", 0);
  av_dict_set(&o, "err_detect", "ignore_err", 0);
  av_dict_set(&o, "protocol_whitelist", kLocalProtocols, 0);  // local files only
  if (opts.contains("frameRate")) av_dict_set(&o, "framerate", opts["frameRate"].get<std::string>().c_str(), 0);
  const AVInputFormat* ifmt = force.empty() ? nullptr : av_find_input_format(force.c_str());
  int r = avformat_open_input(&ic, in.c_str(), ifmt, &o);
  av_dict_free(&o);
  if (r < 0 || avformat_find_stream_info(ic, nullptr) < 0) {
    if (ic) avformat_close_input(&ic);
    return drop;
  }
  const AVCodec* c = avcodec_find_decoder(ic->streams[vIn]->codecpar->codec_id);
  AVCodecContext* d = c ? avcodec_alloc_context3(c) : nullptr;
  if (d) {
    d->thread_count = 1;
    d->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
    d->err_recognition = AV_EF_BITSTREAM | AV_EF_BUFFER | AV_EF_EXPLODE;
  }
  if (!d || avcodec_parameters_to_context(d, ic->streams[vIn]->codecpar) < 0 || avcodec_open2(d, c, nullptr) < 0) {
    if (d) avcodec_free_context(&d);
    avformat_close_input(&ic);
    return drop;
  }
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  std::vector<bool> key;
  std::vector<bool> bad;
  std::vector<bool> seen;
  std::vector<int64_t> pts;
  int64_t n = 0;
  double dur = ic->duration > 0 ? ic->duration / (double)AV_TIME_BASE : 0;
  auto drain = [&] {
    while (avcodec_receive_frame(d, fr) >= 0) {
      int64_t idx = -1;
      if (fr->opaque_ref && fr->opaque_ref->size == sizeof(idx))
        std::memcpy(&idx, fr->opaque_ref->data, sizeof(idx));
      if (idx >= 0 && idx < (int64_t)bad.size()) {
        seen[idx] = true;
        if ((fr->flags & AV_FRAME_FLAG_CORRUPT) || fr->decode_error_flags) bad[idx] = true;
      }
      av_frame_unref(fr);
    }
  };
  int consecutiveErrors = 0;
  while (!job.cancelled()) {
    r = av_read_frame(ic, pk);
    if (r < 0) {
      av_packet_unref(pk);
      if (r == AVERROR_EOF || !ic->pb || avio_feof(ic->pb) || ++consecutiveErrors >= 16) break;
      continue;
    }
    consecutiveErrors = 0;
    if (pk->stream_index != vIn) {
      av_packet_unref(pk);
      continue;
    }
    key.push_back(pk->flags & AV_PKT_FLAG_KEY);
    bad.push_back((pk->flags & AV_PKT_FLAG_CORRUPT) != 0);
    seen.push_back(false);
    pts.push_back(pk->pts);
    double t = pk->dts != AV_NOPTS_VALUE ? pk->dts * av_q2d(ic->streams[vIn]->time_base) : 0;
    av_buffer_unref(&pk->opaque_ref);
    pk->opaque_ref = av_buffer_alloc(sizeof(n));
    if (pk->opaque_ref) std::memcpy(pk->opaque_ref->data, &n, sizeof(n));
    int e = bad[n] || !pk->opaque_ref ? AVERROR_INVALIDDATA : avcodec_send_packet(d, pk);
    if (e < 0) bad[n] = true;
    av_packet_unref(pk);
    drain();
    ++n;
    if ((n & 127) == 0) {
      if (job.cancelled()) break;
      if (dur > 0) job.setProgress(progBase + progSpan * std::min(1.0, t / dur));
    }
  }
  const bool dCodecIsInterframe = d->codec_id == AV_CODEC_ID_H264 || d->codec_id == AV_CODEC_ID_HEVC;
  avcodec_send_packet(d, nullptr);
  drain();
  av_packet_free(&pk);
  av_frame_free(&fr);
  avcodec_free_context(&d);
  avformat_close_input(&ic);
  // the first decodable keyframe starts the output; pictures never returned are unusable
  for (int64_t i = 0; i < n; ++i)
    if (!seen[i] && (key[i] || dCodecIsInterframe)) bad[i] = true;
  // An interrupted decode-order tail can contain a future reference picture
  // before a missing B picture. Keeping that reference alone creates a hole
  // in the display-order prefix. For a physically truncated MP4, drop the
  // incomplete terminal dependency group, not the preceding complete GOP.
  if (dCodecIsInterframe) {
    const auto layout = parseMp4(in, false);
    bool truncatedMdat = false;
    for (const auto& b : layout.top)
      if (b.type == "mdat" && b.truncated) truncatedMdat = true;
    if (truncatedMdat) {
      int64_t lastKey = 0;
      for (int64_t i = 0; i < n; ++i) if (key[i]) lastKey = i;
      for (int64_t i = lastKey; i < n; ++i) {
        if (!bad[i] || pts[i] == AV_NOPTS_VALUE) continue;
        int64_t cut = i;
        for (int64_t j = lastKey; j < i; ++j)
          if (pts[j] != AV_NOPTS_VALUE && pts[j] >= pts[i]) cut = std::min(cut, j);
        for (int64_t j = cut; j < n; ++j) bad[j] = true;
        break;
      }
    }
  }
  for (int64_t i = 0; i < n; ++i) {
    if (!bad[i]) continue;
    int64_t k = i;
    do {
      drop.insert(k);
      ++k;
    } while (k < n && !key[k]);
    i = k - 1;
  }
  return drop;
}
}  // namespace

json salvageRemux(Job& job, const std::string& in, const std::string& part, const std::string& muxerIn, const json& opts, double progBase,
                  double progSpan) {
  json st = {{"ok", false}};
  AVFormatContext* ic = nullptr;
  std::string err;
  std::string force = opts.value("inputFormat", std::string());
  AVDictionary* o = nullptr;
  av_dict_set(&o, "fflags", "+genpts", 0);
  av_dict_set(&o, "err_detect", "ignore_err", 0);
  av_dict_set(&o, "protocol_whitelist", kLocalProtocols, 0);  // local files only
  if (opts.contains("frameRate")) av_dict_set(&o, "framerate", opts["frameRate"].get<std::string>().c_str(), 0);
  const AVInputFormat* ifmt = force.empty() ? nullptr : av_find_input_format(force.c_str());
  int r = avformat_open_input(&ic, in.c_str(), ifmt, &o);
  av_dict_free(&o);
  if (r < 0) {
    st["error"] = "The damaged file cannot be opened even with error tolerance (" + averr(r) + ").";
    return st;
  }
  if (avformat_find_stream_info(ic, nullptr) < 0) {
    avformat_close_input(&ic);
    st["error"] = "No readable streams.";
    return st;
  }
  // choose streams: first video + all audio (+ subtitles when the container accepts them)
  std::string muxer = muxerIn;
  std::vector<int> keep;
  int vIn = -1;
  for (unsigned i = 0; i < ic->nb_streams; ++i) {
    auto t = ic->streams[i]->codecpar->codec_type;
    if (t == AVMEDIA_TYPE_VIDEO && !(ic->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC) && vIn < 0) {
      vIn = (int)i;
      keep.push_back((int)i);
    } else if (t == AVMEDIA_TYPE_AUDIO) {
      keep.push_back((int)i);
    }
  }
  if (keep.empty()) {
    avformat_close_input(&ic);
    st["error"] = "No audio or video stream was found.";
    return st;
  }
  json notes = json::array();
  for (int i : keep) {
    std::string c = avcodec_get_name(ic->streams[i]->codecpar->codec_id);
    if (!containerSupports(muxer, c)) {
      notes.push_back(muxer + " cannot hold " + c + "; the repaired file uses Matroska (MKV) instead.");
      muxer = "matroska";
      break;
    }
  }
  st["muxer"] = muxer;
  AVFormatContext* oc = nullptr;
  if (avformat_alloc_output_context2(&oc, nullptr, muxer.c_str(), part.c_str()) < 0 || !oc) {
    avformat_close_input(&ic);
    st["error"] = "Output format not available.";
    return st;
  }
  std::map<int, int> map;
  for (int i : keep) {
    AVStream* os = avformat_new_stream(oc, nullptr);
    avcodec_parameters_copy(os->codecpar, ic->streams[i]->codecpar);
    os->codecpar->codec_tag = 0;
    os->time_base = ic->streams[i]->time_base;
    if (ic->streams[i]->avg_frame_rate.num > 0) os->avg_frame_rate = ic->streams[i]->avg_frame_rate;
    av_dict_copy(&os->metadata, ic->streams[i]->metadata, 0);
    map[i] = os->index;
  }
  av_dict_copy(&oc->metadata, ic->metadata, 0);
  if (avio_open(&oc->pb, part.c_str(), AVIO_FLAG_WRITE) < 0) {
    avformat_free_context(oc);
    avformat_close_input(&ic);
    st["error"] = "Cannot create the output file.";
    return st;
  }
  AVDictionary* mo = nullptr;
  if (muxer == "mp4" || muxer == "mov") av_dict_set(&mo, "movflags", "+faststart", 0);
  r = avformat_write_header(oc, &mo);
  av_dict_free(&mo);
  if (r < 0) {
    avio_closep(&oc->pb);
    avformat_free_context(oc);
    avformat_close_input(&ic);
    removeFile(part);
    st["error"] = "The repaired file could not be started (" + averr(r) + ").";
    return st;
  }
  // optional decode check of the video, to cut out damaged sections cleanly
  const bool dropDamaged = opts.value("dropDamaged", true) && vIn >= 0;
  AVCodecContext* vd = nullptr;
  std::set<int64_t> damaged;
  if (dropDamaged) damaged = damagedVideoPackets(job, in, force, opts, vIn, progBase, progSpan * 0.5);
  int64_t vOrd = -1;
  // audio decoders too: damaged audio packets are dropped (a short gap instead of noise)
  std::map<int, AVCodecContext*> ad;
  if (opts.value("dropDamaged", true))
    for (int i : keep) {
      if (i == vIn) continue;
      const AVCodec* c = avcodec_find_decoder(ic->streams[i]->codecpar->codec_id);
      if (!c) continue;
      AVCodecContext* x = avcodec_alloc_context3(c);
      avcodec_parameters_to_context(x, ic->streams[i]->codecpar);
      x->pkt_timebase = ic->streams[i]->time_base;
      if (avcodec_open2(x, c, nullptr) >= 0) ad[i] = x;
      else avcodec_free_context(&x);
    }
  int64_t droppedAudio = 0;
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  std::map<int, int64_t> lastDts, lastDur;
  int64_t startUs = INT64_MIN;
  int64_t written = 0, droppedCorrupt = 0, droppedBeforeKey = 0, droppedDamaged = 0, fixedTs = 0, writeErr = 0, readErrors = 0;
  bool sawKey = vIn < 0, skipping = false;
  double dur = ic->duration > 0 ? ic->duration / (double)AV_TIME_BASE : 0;
  double lastProg = 0;
  int64_t n = 0;
  int consecutiveErrors = 0;
  while (true) {
    if (job.cancelled()) break;
    r = av_read_frame(ic, pk);
    if (r < 0) {
      av_packet_unref(pk);
      if (r == AVERROR_EOF || !ic->pb || avio_feof(ic->pb)) break;
      ++readErrors;
      if (++consecutiveErrors >= 16) break;
      continue;
    }
    consecutiveErrors = 0;
    if ((++n & 255) == 0) {
      if (job.cancelled()) {
        av_packet_free(&pk);
        av_frame_free(&fr);
        avcodec_free_context(&vd);
        for (auto& kv : ad) avcodec_free_context(&kv.second);
        avio_closep(&oc->pb);
        avformat_free_context(oc);
        avformat_close_input(&ic);
        removeFile(part);
        throw Cancelled();
      }
    }
    auto it = map.find(pk->stream_index);
    if (it == map.end()) {
      av_packet_unref(pk);
      continue;
    }
    AVStream* is = ic->streams[pk->stream_index];
    if (pk->stream_index == vIn) ++vOrd;
    if (pk->flags & AV_PKT_FLAG_CORRUPT) {
      ++droppedCorrupt;
      if (pk->stream_index == vIn) skipping = true;
      av_packet_unref(pk);
      continue;
    }
    if (pk->stream_index == vIn && dropDamaged && damaged.count(vOrd) && !sawKey) {
      ++droppedBeforeKey;
      av_packet_unref(pk);
      continue;
    }
    if (pk->stream_index == vIn) {
      if (!sawKey) {
        if (!(pk->flags & AV_PKT_FLAG_KEY)) {
          ++droppedBeforeKey;
          av_packet_unref(pk);
          continue;
        }
        sawKey = true;
      }
      if (skipping) {
        if (!(pk->flags & AV_PKT_FLAG_KEY)) {
          ++droppedDamaged;
          av_packet_unref(pk);
          continue;
        }
        skipping = false;
        if (vd) avcodec_flush_buffers(vd);
      }
      if (damaged.count(vOrd)) {
        // damaged section: cut until the next keyframe (no corrupted pictures in the output)
        ++droppedDamaged;
        av_packet_unref(pk);
        continue;
      }
    } else if (!sawKey) {
      av_packet_unref(pk);
      continue;
    } else if (ad.count(pk->stream_index)) {
      AVCodecContext* x = ad[pk->stream_index];
      int e = avcodec_send_packet(x, pk);
      bool bad = e < 0 && e != AVERROR(EAGAIN);
      while (true) {
        int rr = avcodec_receive_frame(x, fr);
        if (rr < 0) {
          if (rr != AVERROR(EAGAIN) && rr != AVERROR_EOF) bad = true;
          break;
        }
        if (fr->decode_error_flags || (fr->flags & AV_FRAME_FLAG_CORRUPT)) bad = true;
        av_frame_unref(fr);
      }
      if (bad) {
        ++droppedAudio;
        avcodec_flush_buffers(x);
        av_packet_unref(pk);
        continue;
      }
    }
    // timestamps: fill missing, force monotonic, start at zero
    int s = pk->stream_index;
    if (pk->dts == AV_NOPTS_VALUE) pk->dts = pk->pts;
    if (pk->dts == AV_NOPTS_VALUE) {
      pk->dts = lastDts.count(s) ? lastDts[s] + std::max<int64_t>(1, lastDur[s]) : 0;
      ++fixedTs;
    }
    if (pk->pts == AV_NOPTS_VALUE) pk->pts = pk->dts;
    if (lastDts.count(s) && pk->dts <= lastDts[s]) {
      int64_t nd = lastDts[s] + std::max<int64_t>(1, lastDur[s] > 0 ? 1 : 1);
      pk->pts += nd - pk->dts;
      pk->dts = nd;
      ++fixedTs;
    }
    if (pk->pts < pk->dts) pk->pts = pk->dts;
    if (lastDts.count(s)) lastDur[s] = pk->duration > 0 ? pk->duration : pk->dts - lastDts[s];
    lastDts[s] = pk->dts;
    int64_t us = av_rescale_q(pk->dts, is->time_base, AV_TIME_BASE_Q);
    if (startUs == INT64_MIN) startUs = us;
    int64_t sh = av_rescale_q(startUs, AV_TIME_BASE_Q, is->time_base);
    pk->dts -= sh;
    pk->pts -= sh;
    if (pk->dts < 0 && s != vIn) {  // audio before the first video keyframe
      av_packet_unref(pk);
      continue;
    }
    pk->stream_index = it->second;
    av_packet_rescale_ts(pk, is->time_base, oc->streams[it->second]->time_base);
    pk->pos = -1;
    if (av_interleaved_write_frame(oc, pk) < 0) ++writeErr;
    else ++written;
    if (dur > 0 && (n & 127) == 0) {
      double p = std::min(1.0, (us - startUs) / 1e6 / dur);
      if (p > lastProg + 0.01) {
        job.setProgress(progBase + progSpan * p);
        lastProg = p;
      }
    }
  }
  av_packet_free(&pk);
  av_frame_free(&fr);
  avcodec_free_context(&vd);
  for (auto& kv : ad) avcodec_free_context(&kv.second);
  int tr = av_write_trailer(oc);
  avio_closep(&oc->pb);
  avformat_free_context(oc);
  avformat_close_input(&ic);
  if (job.cancelled()) {
    removeFile(part);
    throw Cancelled();
  }
  if (droppedBeforeKey) notes.push_back(std::to_string(droppedBeforeKey) + " video packet(s) before the first keyframe could not be used.");
  if (droppedCorrupt) notes.push_back(std::to_string(droppedCorrupt) + " packet(s) marked as corrupt were removed.");
  if (droppedDamaged) notes.push_back(std::to_string(droppedDamaged) + " damaged video packet(s) were cut out up to the next keyframe (the picture jumps there; nothing was invented).");
  if (droppedAudio) notes.push_back(std::to_string(droppedAudio) + " damaged audio packet(s) were removed (a short silence instead of noise).");
  if (fixedTs) notes.push_back(std::to_string(fixedTs) + " missing or out-of-order timestamp(s) were corrected.");
  if (readErrors) notes.push_back(std::to_string(readErrors) + " unreadable section(s) were skipped.");
  if (writeErr) notes.push_back(std::to_string(writeErr) + " packet(s) could not be written.");
  st["ok"] = written > 0 && tr >= 0;
  st["packetsWritten"] = written;
  st["notes"] = notes;
  if (!written) st["error"] = "No readable packets were found.";
  return st;
}

// ------------------------------------------------------------------ MP4 header rebuild
namespace {

bool copyWithPatches(const std::string& in, const std::string& out, const std::vector<std::pair<int64_t, std::vector<uint8_t>>>& patches, Job& job) {
  FILE* fi = openFile(in, "rb");
  FILE* fo = openFile(out, "wb");
  if (!fi || !fo) {
    if (fi) std::fclose(fi);
    if (fo) std::fclose(fo);
    return false;
  }
  std::vector<uint8_t> buf(4 << 20);
  int64_t off = 0;
  size_t n;
  bool ok = true;
  while ((n = std::fread(buf.data(), 1, buf.size(), fi)) > 0) {
    for (auto& p : patches) {
      int64_t a = std::max(p.first, off), b = std::min(p.first + (int64_t)p.second.size(), off + (int64_t)n);
      for (int64_t i = a; i < b; ++i) buf[(size_t)(i - off)] = p.second[(size_t)(i - p.first)];
    }
    if (std::fwrite(buf.data(), 1, n, fo) != n) {
      ok = false;
      break;
    }
    off += (int64_t)n;
    if (job.cancelled()) {
      ok = false;
      break;
    }
  }
  std::fclose(fi);
  if (std::fclose(fo) != 0) ok = false;
  return ok;
}

std::vector<uint8_t> boxHeader(uint32_t size, const char* type) {
  std::vector<uint8_t> h = {(uint8_t)(size >> 24), (uint8_t)(size >> 16), (uint8_t)(size >> 8), (uint8_t)size, (uint8_t)type[0], (uint8_t)type[1],
                            (uint8_t)type[2], (uint8_t)type[3]};
  return h;
}

/// Replacement bytes for a damaged region [0, X): an 'ftyp' box plus a 'free'
/// box of exactly X bytes, so that every absolute offset in the file stays valid.
std::vector<uint8_t> headerFill(int64_t X, bool wantFtyp) {
  std::vector<uint8_t> out;
  if (X < 8) return out;
  int64_t F = 0;
  if (wantFtyp)
    for (int64_t f = 24; f <= X; f += 4)
      if (X - f == 0 || X - f >= 8) {
        F = f;
        break;
      }
  if (F > 0) {
    out = boxHeader((uint32_t)F, "ftyp");
    const char* major = "isom";
    out.insert(out.end(), major, major + 4);
    out.insert(out.end(), {0, 0, 2, 0});
    static const char* compat[] = {"isom", "iso2", "avc1", "mp41"};
    for (int64_t i = 16, k = 0; i < F; i += 4, ++k) out.insert(out.end(), compat[k % 4], compat[k % 4] + 4);
  }
  if (X - F >= 8) {
    auto fh = boxHeader((uint32_t)(X - F), "free");
    out.insert(out.end(), fh.begin(), fh.end());
    out.resize((size_t)X, 0);
  }
  return out;
}

}  // namespace

static json rebuildMp4Header(Job& job, const std::string& in, const std::string& part) {
  Mp4Layout L = parseMp4(in, true);
  json r = {{"ok", false}};
  if (L.firstValidBox <= 0) {
    r["error"] = "The file start is not damaged (or no valid box was found after it).";
    return r;
  }
  auto moovs = findBoxes(in, {"moov"}, 1);
  Box orphan;
  orphan.offset = -1;
  if (moovs.empty()) orphan = findOrphanMoov(in, L);
  if (moovs.empty() && orphan.offset < 0) {
    r["error"] = "The header is damaged and no index ('moov') exists: a reference video is needed.";
    return r;
  }
  int64_t X = orphan.offset >= 0 ? orphan.offset : L.firstValidBox;
  bool hasFtyp = false;
  for (auto& b : L.top) hasFtyp |= b.type == "ftyp";
  if (X > 0 && X < 8) {
    r["error"] = "The damaged region is too small to be replaced in place.";
    return r;
  }
  std::vector<std::pair<int64_t, std::vector<uint8_t>>> patches;
  if (X > 0) patches.push_back({0, headerFill(X, !hasFtyp)});
  json pre = json::array();
  if (orphan.offset >= 0) {
    patches.push_back({orphan.offset, boxHeader((uint32_t)orphan.size, "moov")});
    pre.push_back("The index box header ('moov') was destroyed; it was rebuilt from the surviving movie header and " +
                  std::to_string(orphan.children.size() - 1) + " track / data box(es) it contains.");
    L.top.insert(L.top.begin(), orphan);
  }
  // gaps in the chain of top-level boxes (garbage between boxes): fill with 'free'
  int64_t off = X;
  json notes = pre;
  if (X > 0)
    notes.push_back("The first " + std::to_string(X) + " bytes were not a valid box; they were replaced by a new " + (hasFtyp ? "'free'" : "'ftyp' + 'free'") +
                    " header of the same length, so the media data offsets stay valid.");
  FileReader fr(in);
  for (int g = 0; g < 32 && off + 8 <= fr.size(); ++g) {
    bool found = false;
    for (auto& b : L.top)
      if (b.offset == off) {
        off = b.offset + b.size;
        found = true;
        break;
      }
    if (found) continue;
    // next valid top-level box after a gap
    int64_t next = -1;
    for (auto& b : L.top)
      if (b.offset > off && (next < 0 || b.offset < next)) next = b.offset;
    for (auto& b : moovs)
      if (b.offset > off && (next < 0 || b.offset < next)) next = b.offset;
    if (next < 0 || next - off < 8) break;
    patches.push_back({off, headerFill(next - off, false)});
    notes.push_back("Unreadable bytes " + std::to_string(off) + "-" + std::to_string(next) + " between boxes were marked as free space.");
    off = next;
  }
  if (!copyWithPatches(in, part, patches, job)) {
    removeFile(part);
    r["error"] = "Writing the repaired copy failed (disk full?).";
    return r;
  }
  r["ok"] = true;
  r["notes"] = notes;
  return r;
}

// ------------------------------------------------------------------ WAV header repair
static json repairWav(Job& job, const std::string& in, const std::string& part, const json& opts) {
  json r = {{"ok", false}};
  FileReader fr(in);
  auto head = fr.bytes(0, (size_t)std::min<int64_t>(fr.size(), 1 << 16));
  int fmtAt = -1, dataAt = -1;
  for (size_t i = 0; i + 8 <= head.size(); ++i) {
    if (fmtAt < 0 && std::memcmp(head.data() + i, "fmt ", 4) == 0) fmtAt = (int)i;
    if (dataAt < 0 && std::memcmp(head.data() + i, "data", 4) == 0) dataAt = (int)i;
  }
  json w = opts.value("wav", json::object());
  int tag = 1, ch = w.value("channels", 2), rate = w.value("sampleRate", 48000), bits = w.value("bits", 16);
  json notes = json::array();
  std::vector<uint8_t> fmtChunk;
  if (fmtAt >= 0 && fmtAt + 24 <= (int)head.size()) {
    const uint8_t* f = head.data() + fmtAt + 8;
    uint32_t fsz = head[fmtAt + 4] | head[fmtAt + 5] << 8 | head[fmtAt + 6] << 16 | (uint32_t)head[fmtAt + 7] << 24;
    int t = f[0] | f[1] << 8, c = f[2] | f[3] << 8, b = f[14] | f[15] << 8;
    uint32_t sr = f[4] | f[5] << 8 | f[6] << 16 | (uint32_t)f[7] << 24;
    if (c >= 1 && c <= 32 && sr >= 1000 && sr <= 768000 && b >= 8 && b <= 64 && fsz >= 16 && fsz <= 64 && fmtAt + 8 + (int)fsz <= (int)head.size()) {
      tag = t;
      ch = c;
      rate = (int)sr;
      bits = b;
      fmtChunk.assign(head.begin() + fmtAt, head.begin() + fmtAt + 8 + fsz);
      notes.push_back("Audio format read from the file's own 'fmt ' chunk.");
    } else {
      notes.push_back("The 'fmt ' chunk is damaged; the format was taken from the settings below.");
    }
  } else {
    notes.push_back("No 'fmt ' chunk; the format was taken from the settings (" + std::to_string(rate) + " Hz, " + std::to_string(ch) + " ch, " + std::to_string(bits) + "-bit).");
  }
  int64_t dataOff = dataAt >= 0 ? dataAt + 8 : w.value("dataOffset", (int64_t)44);
  if (dataAt < 0) notes.push_back("No 'data' chunk marker: audio assumed to start at byte " + std::to_string(dataOff) + ".");
  int block = std::max(1, ch * bits / 8);
  int64_t dataLen = fr.size() - dataOff;
  dataLen -= dataLen % block;
  if (dataLen <= 0) {
    r["error"] = "No audio data after the header.";
    return r;
  }
  if (dataLen > 0xFFFFFFF0LL - 64) {
    r["error"] = "More than 4 GB of audio: WAV cannot hold it; convert to FLAC or W64 instead.";
    return r;
  }
  if (fmtChunk.empty()) {
    fmtChunk = {'f', 'm', 't', ' ', 16, 0, 0, 0};
    auto le16 = [&](int v) { fmtChunk.push_back((uint8_t)v); fmtChunk.push_back((uint8_t)(v >> 8)); };
    auto le32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) fmtChunk.push_back((uint8_t)(v >> (8 * i))); };
    le16(bits == 32 && w.value("float", false) ? 3 : 1);
    le16(ch);
    le32((uint32_t)rate);
    le32((uint32_t)(rate * block));
    le16(block);
    le16(bits);
  }
  (void)tag;
  std::vector<uint8_t> h = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
  uint32_t riff = (uint32_t)(4 + fmtChunk.size() + 8 + dataLen);
  for (int i = 0; i < 4; ++i) h[4 + i] = (uint8_t)(riff >> (8 * i));
  h.insert(h.end(), fmtChunk.begin(), fmtChunk.end());
  h.insert(h.end(), {'d', 'a', 't', 'a'});
  for (int i = 0; i < 4; ++i) h.push_back((uint8_t)((uint64_t)dataLen >> (8 * i)));
  FILE* fo = openFile(part, "wb");
  if (!fo) {
    r["error"] = "Cannot create the output file.";
    return r;
  }
  bool ok = std::fwrite(h.data(), 1, h.size(), fo) == h.size();
  std::vector<uint8_t> buf(4 << 20);
  for (int64_t o = 0; o < dataLen && ok; o += (int64_t)buf.size()) {
    size_t n = (size_t)std::min<int64_t>((int64_t)buf.size(), dataLen - o);
    size_t got = fr.read(dataOff + o, buf.data(), n);
    ok = std::fwrite(buf.data(), 1, got, fo) == got && got == n;
    if (job.cancelled()) ok = false;
  }
  if (std::fclose(fo) != 0) ok = false;
  if (!ok) {
    removeFile(part);
    r["error"] = job.cancelled() ? "Cancelled" : "Writing failed (disk full?).";
    return r;
  }
  char b[160];
  std::snprintf(b, sizeof b, "New header: %d Hz, %d channel(s), %d-bit, %.1f s of audio.", rate, ch, bits, (double)dataLen / (rate * block));
  notes.push_back(b);
  r["ok"] = true;
  r["notes"] = notes;
  r["expectedDuration"] = (double)dataLen / (rate * block);
  return r;
}

// ------------------------------------------------------------------ MP3 frame resync
static int mp3Len(const uint8_t* h, int* srOut) {
  if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return 0;
  int ver = (h[1] >> 3) & 3, layer = (h[1] >> 1) & 3, br = h[2] >> 4, sr = (h[2] >> 2) & 3, pad = (h[2] >> 1) & 1;
  if (ver == 1 || layer != 1 || br == 0 || br == 15 || sr == 3) return 0;  // layer III only
  static const int brV1[15] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
  static const int brV2[15] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
  static const int srT[4][3] = {{11025, 12000, 8000}, {0, 0, 0}, {22050, 24000, 16000}, {44100, 48000, 32000}};
  int rate = srT[ver][sr];
  int kbps = ver == 3 ? brV1[br] : brV2[br];
  if (srOut) *srOut = rate;
  return (ver == 3 ? 144 : 72) * kbps * 1000 / rate + pad;
}

static json repairMp3(Job& job, const std::string& in, const std::string& part) {
  json r = {{"ok", false}};
  FileReader fr(in);
  int64_t size = fr.size(), pos = 0;
  auto head = fr.bytes(0, 10);
  if (head.size() == 10 && std::memcmp(head.data(), "ID3", 3) == 0) {
    int64_t tag = ((head[6] & 0x7F) << 21 | (head[7] & 0x7F) << 14 | (head[8] & 0x7F) << 7 | (head[9] & 0x7F)) + 10;
    if (tag < size) pos = tag;
  }
  const AVCodec* dc = avcodec_find_decoder(AV_CODEC_ID_MP3);
  AVCodecContext* d = avcodec_alloc_context3(dc);
  avcodec_open2(d, dc, nullptr);
  AVPacket* pk = av_packet_alloc();
  AVFrame* f = av_frame_alloc();
  FILE* fo = openFile(part, "wb");
  if (!fo) {
    r["error"] = "Cannot create the output file.";
    return r;
  }
  int64_t frames = 0, skippedBytes = 0, badFrames = 0, xing = 0;
  int domRate = 0;
  std::vector<uint8_t> buf(4);
  while (pos + 4 <= size) {
    if ((frames & 1023) == 0 && job.cancelled()) break;
    uint8_t h[4];
    fr.read(pos, h, 4);
    int sr = 0, len = mp3Len(h, &sr);
    bool ok = len > 20 && pos + len <= size && (domRate == 0 || sr == domRate);
    if (ok && pos + len + 4 <= size) {
      uint8_t n2[4];
      fr.read(pos + len, n2, 4);
      int sr2 = 0;
      ok = mp3Len(n2, &sr2) > 20 && sr2 == sr;
    }
    if (!ok) {
      ++pos;
      ++skippedBytes;
      continue;
    }
    std::vector<uint8_t> fbytes = fr.bytes(pos, (size_t)len);
    // Xing / Info / VBRI headers describe the original (complete) file: dropped, a new one is written
    std::string body((const char*)fbytes.data(), fbytes.size());
    if (frames == 0 && (body.find("Xing") != std::string::npos || body.find("Info") != std::string::npos || body.find("VBRI") != std::string::npos)) {
      ++xing;
      pos += len;
      continue;
    }
    av_new_packet(pk, len);
    std::memcpy(pk->data, fbytes.data(), (size_t)len);
    int e = avcodec_send_packet(d, pk);
    bool bad = e < 0;
    while (avcodec_receive_frame(d, f) >= 0) {
      if (f->decode_error_flags || (f->flags & AV_FRAME_FLAG_CORRUPT)) bad = true;
      av_frame_unref(f);
    }
    av_packet_unref(pk);
    if (!bad) {
      std::fwrite(fbytes.data(), 1, (size_t)len, fo);
      ++frames;
      if (!domRate) domRate = sr;
    } else {
      ++badFrames;
    }
    pos += len;
  }
  std::fclose(fo);
  av_packet_free(&pk);
  av_frame_free(&f);
  avcodec_free_context(&d);
  if (job.cancelled()) {
    removeFile(part);
    throw Cancelled();
  }
  json notes = json::array();
  notes.push_back(std::to_string(frames) + " valid MP3 frames kept.");
  if (skippedBytes) notes.push_back(std::to_string(skippedBytes) + " bytes of damaged or non-audio data skipped.");
  if (badFrames) notes.push_back(std::to_string(badFrames) + " frame(s) that failed to decode were removed (short gaps instead of noise).");
  if (xing) notes.push_back("The old VBR header (with the wrong length) was removed; a new one is written.");
  r["ok"] = frames > 0;
  if (!frames) r["error"] = "No valid MP3 frames found.";
  r["notes"] = notes;
  return r;
}

// ------------------------------------------------------------------ strategy
json recommendStrategy(const std::string& path) {
  json id = identifyFile(path);
  std::string cls = id.value("classification", std::string()), sig = id.value("signature", std::string());
  Mp4Layout L = parseMp4(path, true);
  json r = {{"identification", id}};
  std::string st, why;
  bool needRef = false;
  if (cls == "obfuscated-media") {
    st = "deobfuscate";
    why = "The header is hidden by a simple transform that was identified; a restored copy can be written.";
  } else if (L.isoLike && L.firstValidBox > 0 && findBoxes(path, {"moov"}, 1).empty() && findOrphanMoov(path, L).offset >= 0) {
    st = "header";
    why = "The start of the file, including the header of the index box, is damaged, but the index contents survive: the headers can be rebuilt without touching the media data.";
  } else if (L.isoLike && L.mdat >= 0 && L.moov < 0 && !L.fragmented && findBoxes(path, {"moov"}, 1).empty()) {
    st = "reference";
    needRef = true;
    why = "The recording was not finalised: media data is present but the index ('moov') is missing. A healthy video from the same device is needed.";
  } else if (L.isoLike && L.firstValidBox > 0 && !findBoxes(path, {"moov"}, 1).empty()) {
    st = "header";
    why = "The start of the file is damaged but the index ('moov') is intact: the header can be rebuilt without touching the media data.";
  } else if (sig.find("Raw H.264") != std::string::npos || sig.find("Raw H.265") != std::string::npos) {
    st = "rawstream";
    why = "Raw video stream without a container: it can be wrapped into MP4 (frame rate needed).";
  } else if (sig.find("WAV") != std::string::npos || extensionOf(path) == "wav") {
    st = "wav";
    why = "WAV audio: the header sizes / format can be rebuilt.";
  } else if (sig.find("MP3") != std::string::npos || extensionOf(path) == "mp3") {
    st = "mp3";
    why = "MP3 audio: damaged frames can be removed and the stream re-synchronised.";
  } else if (cls == "media" || cls == "damaged-media" || cls == "partially-readable") {
    st = "remux";
    why = "Rebuild the container from the readable packets (indexes, durations, timestamps), without re-encoding.";
  } else {
    st = "none";
    why = cls == "possibly-encrypted" || cls == "encrypted-known-format" ? "The file looks encrypted: use the Encrypted File Inspector."
                                                                        : "No supported media structure was found.";
  }
  r["strategy"] = st;
  r["reason"] = why;
  r["needsReference"] = needRef;
  return r;
}

/// Copies `src` to a new file next to the output and verifies it by SHA-256.
static std::string makeWorkingCopy(Job& job, const std::string& src, const std::string& outDir, const std::string& srcSha, std::string& err) {
  std::string name = fileNameOf(src);
  auto dot = name.rfind('.');
  std::string stem = dot == std::string::npos ? name : name.substr(0, dot), ext = dot == std::string::npos ? "bin" : name.substr(dot + 1);
  std::string dst = uniquePath(outDir, stem + "_working_copy", ext);
  std::string part = dst + ".part";
  FILE* fi = openFile(src, "rb");
  FILE* fo = fi ? openFile(part, "wb") : nullptr;
  if (!fi || !fo) {
    if (fi) std::fclose(fi);
    err = "The working copy could not be created (check free space and the folder).";
    return {};
  }
  std::vector<char> buf(1 << 20);
  size_t n;
  bool ok = true;
  while ((n = std::fread(buf.data(), 1, buf.size(), fi)) > 0) {
    if (job.cancelled() || std::fwrite(buf.data(), 1, n, fo) != n) {
      ok = false;
      break;
    }
  }
  std::fclose(fi);
  if (std::fclose(fo) != 0) ok = false;
  if (job.cancelled()) {
    removeFile(part);
    throw Cancelled();
  }
  if (!ok || sha256File(part) != srcSha || !renameFile(part, dst)) {
    removeFile(part);
    err = "The working copy could not be verified (it differs from the original); the repair was not started.";
    return {};
  }
  return dst;
}

json runRepair(Job& job, const json& req) {
  const std::string original = req.value("input", std::string()), out = req.value("output", std::string());
  if (!fileExists(original)) return {{"ok", false}, {"error", "The file does not exist."}};
  std::string bad = checkOutputPath(original, out);
  if (!bad.empty()) return {{"ok", false}, {"error", bad}};
  const std::string inSha = sha256File(original);
  // optional verified working copy (Settings > Repair): the repair then reads
  // the copy; the original is still checked before and after
  std::string in = original, workingCopy;
  if (req.value("workingCopy", false)) {
    job.setStage("Making a verified working copy");
    std::string err;
    workingCopy = makeWorkingCopy(job, original, dirOf(out), inSha, err);
    if (workingCopy.empty()) return {{"ok", false}, {"error", err}};
    in = workingCopy;
  }
  job.setStage("Analysing");
  std::string strategy = req.value("strategy", std::string("auto"));
  json rec;
  if (strategy == "auto") {
    rec = recommendStrategy(in);
    strategy = rec["strategy"];
  }
  json steps = json::array();
  auto finish = [&](json r) {
    r["strategy"] = strategy;
    r["steps"] = steps;
    if (!rec.is_null()) r["analysis"] = {{"strategy", rec["strategy"]}, {"reason", rec["reason"]}};
    r["originalSha256"] = inSha;
    if (!workingCopy.empty()) r["workingCopy"] = workingCopy;
    bool same = sha256File(original) == inSha;
    r["originalUnchanged"] = same;
    if (!same) {
      r["ok"] = false;
      r["error"] = "SAFETY: the original file changed during processing.";
    }
    return r;
  };
  if (strategy == "none") return finish({{"ok", false}, {"error", rec.value("reason", std::string("Nothing to repair."))}});
  if (strategy == "reference") {
    if (!req.contains("reference") || req["reference"].get<std::string>().empty())
      return finish({{"ok", false}, {"needsReference", true}, {"error", rec.is_null() ? "A reference video is required." : rec["reason"].get<std::string>()}});
    steps.push_back("Reference-assisted reconstruction");
    json r = runReconstruct(job, req);
    return finish(r);
  }
  if (strategy == "deobfuscate") {
    steps.push_back("Restore the obfuscated header");
    json r = runDecrypt(job, {{"input", in}, {"output", out}, {"method", "auto-xor"}});
    return finish(r);
  }
  if (strategy == "reencode") {
    steps.push_back("Re-encode the readable frames");
    json t = {{"input", in}, {"output", out}, {"tolerantInput", true}, {"allowDecodeErrors", true},
              {"video", {{"mode", "encode"}, {"codec", "h264"}, {"quality", "high"}}}, {"audio", {{"mode", "encode"}, {"codec", "aac"}, {"bitrateKbps", 192}}}};
    json r = runTranscode(job, t);
    return finish(r);
  }
  std::string container = req.value("container", std::string());
  std::string ext = extensionOf(out);
  std::string muxer = muxerForContainer(container.empty() ? ext : container);
  const std::string part = out + ".part";
  if (fileExists(part)) removeFile(part);
  json r;
  json expect = {{"fullDecode", true}, {"allowDecodeErrors", true}};
  if (strategy == "header") {
    job.setStage("Rebuilding the header");
    steps.push_back("Replace the damaged header in place (offsets preserved)");
    r = rebuildMp4Header(job, in, part);
  } else if (strategy == "wav") {
    job.setStage("Rebuilding the WAV header");
    steps.push_back("Rebuild the WAV header and sizes");
    r = repairWav(job, in, part, req);
    if (r.value("ok", false)) expect["duration"] = r["expectedDuration"];
    expect["format"] = "wav";
  } else if (strategy == "mp3") {
    job.setStage("Re-synchronising MP3 frames");
    steps.push_back("Keep valid MP3 frames, remove damaged ones");
    std::string tmp = out + ".frames.part";
    r = repairMp3(job, in, tmp);
    if (r.value("ok", false)) {
      steps.push_back("Write a new MP3 container (correct length header, tags)");
      json s2 = salvageRemux(job, tmp, part, "mp3", {{"inputFormat", "mp3"}, {"dropDamaged", false}}, 0.5, 0.3);
      removeFile(tmp);
      if (!s2.value("ok", false)) r = s2;
      else for (auto& n : s2["notes"]) r["notes"].push_back(n);
    } else {
      removeFile(tmp);
    }
  } else if (strategy == "rawstream") {
    job.setStage("Wrapping the raw stream");
    std::string fps = req.value("frameRate", std::string("30"));
    std::string sig = identifyFile(in).value("signature", std::string());
    steps.push_back("Wrap the raw video stream into " + muxer + " at " + fps + " fps");
    r = salvageRemux(job, in, part, muxer == "h264" || muxer == "hevc" ? "mp4" : muxer,
                     {{"inputFormat", sig.find("265") != std::string::npos ? "hevc" : "h264"}, {"frameRate", fps}, {"dropDamaged", req.value("dropDamaged", true)}}, 0, 0.8);
    if (r.value("ok", false)) r["notes"].push_back("Raw streams have no timing information: the frame rate " + fps + " fps was applied.");
  } else {  // remux / salvage
    job.setStage("Rebuilding the container");
    steps.push_back("Copy readable packets into a new container (no re-encoding), fix timestamps");
    r = salvageRemux(job, in, part, muxer, {{"dropDamaged", req.value("dropDamaged", true)}}, 0, 0.8);
  }
  if (!r.value("ok", false)) {
    removeFile(part);
    if ((strategy == "remux" || strategy == "header") && req.value("allowReencode", true)) {
      steps.push_back("Container rebuild failed - re-encode the readable frames instead");
      json t = {{"input", in}, {"output", out}, {"tolerantInput", true}, {"allowDecodeErrors", true},
                {"video", {{"mode", "encode"}, {"codec", "h264"}, {"quality", "high"}}}, {"audio", {{"mode", "encode"}, {"codec", "aac"}, {"bitrateKbps", 192}}}};
      json r2 = runTranscode(job, t);
      if (r2.value("ok", false)) r2["notes"].push_back("The picture and sound were re-encoded (small quality loss) because copying the damaged streams failed.");
      return finish(r2);
    }
    return finish(r);
  }
  job.setStage("Validating the repaired file");
  json v = validateOutput(part, expect, &job, 0.8, 0.2);
  r["validation"] = v;
  if (!v.value("ok", false)) {
    removeFile(part);
    if (strategy != "reencode" && req.value("allowReencode", true) && strategy != "wav" && strategy != "mp3") {
      steps.push_back("The rebuilt file did not decode - re-encode the readable frames instead");
      json t = {{"input", in}, {"output", out}, {"tolerantInput", true}, {"allowDecodeErrors", true},
                {"video", {{"mode", "encode"}, {"codec", "h264"}, {"quality", "high"}}}, {"audio", {{"mode", "encode"}, {"codec", "aac"}, {"bitrateKbps", 192}}}};
      json r2 = runTranscode(job, t);
      return finish(r2);
    }
    r["ok"] = false;
    r["error"] = "The repaired file did not pass validation, so it was not saved.";
    return finish(r);
  }
  if (!renameFile(part, out)) {
    removeFile(part);
    return finish({{"ok", false}, {"error", "Could not rename the finished file."}});
  }
  r["ok"] = true;
  r["output"] = out;
  r["bytes"] = fileSize(out);
  return finish(r);
}

}  // namespace jmt
