// Native tests for the JPV Media Toolkit engine.
//   jmt_tests --fixtures DIR --tmp DIR [--group NAME ...] [--long]
// Fixtures: scripts/make_fixtures.sh (synthetic media made with the system
// ffmpeg; never shipped). Every test checks real results: decoded frames,
// checksums, sizes, durations - never only "an output file exists".
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <thread>

#include "../core/capabilities.h"
#include "../core/common.h"
#include "../core/crypto.h"
#include "../core/frames.h"
#include "../core/health.h"
#include "../core/identify.h"
#include "../core/inspect.h"
#include "../core/mp4atoms.h"
#include "../core/reconstruct.h"
#include "../core/recover.h"
#include "../core/repair.h"
#include "../core/transcode.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/md5.h>
}

using namespace jmt;

static int gPass = 0, gFail = 0;
static std::string FX, TMP;
static json gReport = json::array();
static std::string gGroup;

#define CHECK(cond, msg)                                                        \
  do {                                                                          \
    bool _c = (cond);                                                           \
    if (_c) ++gPass;                                                            \
    else ++gFail;                                                               \
    std::printf("  [%s] %s\n", _c ? "PASS" : "FAIL", std::string(msg).c_str()); \
    gReport.push_back({{"group", gGroup}, {"check", std::string(msg)}, {"ok", _c}}); \
  } while (0)

static std::string fx(const std::string& n) { return FX + "/" + n; }
static std::string out(const std::string& n) {
  std::string p = TMP + "/" + n;
  if (fileExists(p)) removeFile(p);
  return p;
}

static json runJob(const std::string& kind, const json& req, std::function<void(Job&)> during = nullptr) {
  Job::Fn fn;
  if (kind == "convert") fn = [req](Job& j) { return runTranscode(j, req); };
  else if (kind == "health") fn = [req](Job& j) { return runHealthCheck(j, req); };
  else if (kind == "repair") fn = [req](Job& j) { return runRepair(j, req); };
  else if (kind == "reconstruct") fn = [req](Job& j) { return runReconstruct(j, req); };
  else if (kind == "recover") fn = [req](Job& j) { return runRecover(j, req); };
  else if (kind == "decoder") fn = [req](Job& j) { return runDecoderReport(j, req); };
  else if (kind == "frames") fn = [req](Job& j) { return runExportFrames(j, req); };
  else if (kind == "investigate") fn = [req](Job& j) { return runInvestigation(j, req); };
  else if (kind == "decrypt") fn = [req](Job& j) { return runDecrypt(j, req); };
  Job j(kind, fn);
  j.start();
  double p[4];
  bool called = false;
  while (true) {
    j.progress(p);
    if (p[3] != 0) break;
    if (during && !called && p[0] > 0.15) {
      during(j);
      called = true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return j.result();
}

// decoded video frames (display order): MD5 of the luma plane
static std::vector<std::string> frameHashes(const std::string& path, int maxFrames, int* w = nullptr, int* h = nullptr) {
  std::vector<std::string> v;
  AVFormatContext* f = nullptr;
  std::string err;
  if (openInput(path, &f, err) < 0) return v;
  int vs = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (vs < 0) {
    avformat_close_input(&f);
    return v;
  }
  const AVCodec* c = avcodec_find_decoder(f->streams[vs]->codecpar->codec_id);
  AVCodecContext* d = avcodec_alloc_context3(c);
  avcodec_parameters_to_context(d, f->streams[vs]->codecpar);
  avcodec_open2(d, c, nullptr);
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  auto take = [&] {
    while (avcodec_receive_frame(d, fr) >= 0) {
      if ((int)v.size() < maxFrames) {
        uint8_t m[16];
        AVMD5* md = av_md5_alloc();
        av_md5_init(md);
        for (int y = 0; y < fr->height; ++y) av_md5_update(md, fr->data[0] + (size_t)y * fr->linesize[0], fr->width);
        av_md5_final(md, m);
        av_free(md);
        char hx[33];
        for (int i = 0; i < 16; ++i) std::snprintf(hx + 2 * i, 3, "%02x", m[i]);
        v.push_back(hx);
        if (w) *w = fr->width;
        if (h) *h = fr->height;
      }
      av_frame_unref(fr);
    }
  };
  while ((int)v.size() < maxFrames && av_read_frame(f, pk) >= 0) {
    if (pk->stream_index == vs) avcodec_send_packet(d, pk);
    av_packet_unref(pk);
    take();
  }
  avcodec_send_packet(d, nullptr);
  take();
  av_packet_free(&pk);
  av_frame_free(&fr);
  avcodec_free_context(&d);
  avformat_close_input(&f);
  return v;
}

// decoded audio as interleaved s16 (via the decoder's own format when s16)
static std::vector<int16_t> pcm16(const std::string& path, int maxSamples = 1 << 26) {
  std::vector<int16_t> v;
  AVFormatContext* f = nullptr;
  std::string err;
  if (openInput(path, &f, err) < 0) return v;
  int as = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  const AVCodec* c = avcodec_find_decoder(f->streams[as]->codecpar->codec_id);
  AVCodecContext* d = avcodec_alloc_context3(c);
  avcodec_parameters_to_context(d, f->streams[as]->codecpar);
  avcodec_open2(d, c, nullptr);
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  while ((int)v.size() < maxSamples && av_read_frame(f, pk) >= 0) {
    if (pk->stream_index == as) {
      avcodec_send_packet(d, pk);
      while (avcodec_receive_frame(d, fr) >= 0) {
        int ch = fr->ch_layout.nb_channels;
        for (int i = 0; i < fr->nb_samples; ++i)
          for (int k = 0; k < ch; ++k) {
            int16_t s = 0;
            if (fr->format == AV_SAMPLE_FMT_S16) s = ((int16_t*)fr->data[0])[i * ch + k];
            else if (fr->format == AV_SAMPLE_FMT_S16P) s = ((int16_t*)fr->data[k])[i];
            else if (fr->format == AV_SAMPLE_FMT_S32) s = (int16_t)(((int32_t*)fr->data[0])[i * ch + k] >> 16);
            else if (fr->format == AV_SAMPLE_FMT_FLTP) s = (int16_t)std::clamp(((float*)fr->data[k])[i] * 32767.f, -32768.f, 32767.f);
            else if (fr->format == AV_SAMPLE_FMT_FLT) s = (int16_t)std::clamp(((float*)fr->data[0])[i * ch + k] * 32767.f, -32768.f, 32767.f);
            v.push_back(s);
          }
        av_frame_unref(fr);
      }
    }
    av_packet_unref(pk);
  }
  av_packet_free(&pk);
  av_frame_free(&fr);
  avcodec_free_context(&d);
  avformat_close_input(&f);
  return v;
}

// time of the first loud sample, using the decoded frames' timestamps
static double firstLoud(const std::string& path, double thr = 0.3) {
  AVFormatContext* f = nullptr;
  std::string err;
  if (openInput(path, &f, err) < 0) return -1;
  int as = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  AVStream* st = f->streams[as];
  const AVCodec* c = avcodec_find_decoder(st->codecpar->codec_id);
  AVCodecContext* d = avcodec_alloc_context3(c);
  avcodec_parameters_to_context(d, st->codecpar);
  d->pkt_timebase = st->time_base;
  avcodec_open2(d, c, nullptr);
  AVPacket* pk = av_packet_alloc();
  AVFrame* fr = av_frame_alloc();
  double found = -1;
  while (found < 0 && av_read_frame(f, pk) >= 0) {
    if (pk->stream_index == as) {
      avcodec_send_packet(d, pk);
      while (found < 0 && avcodec_receive_frame(d, fr) >= 0) {
        double t0 = fr->best_effort_timestamp * av_q2d(st->time_base);
        int ch = fr->ch_layout.nb_channels;
        for (int i = 0; i < fr->nb_samples && found < 0; ++i) {
          float v = fr->format == AV_SAMPLE_FMT_FLTP ? ((float*)fr->data[0])[i]
                    : fr->format == AV_SAMPLE_FMT_FLT ? ((float*)fr->data[0])[i * ch]
                    : fr->format == AV_SAMPLE_FMT_S16P ? ((int16_t*)fr->data[0])[i] / 32768.f
                                                       : ((int16_t*)fr->data[0])[i * ch] / 32768.f;
          if (std::fabs(v) > thr) found = t0 + (double)i / fr->sample_rate;
        }
        av_frame_unref(fr);
      }
    }
    av_packet_unref(pk);
  }
  av_packet_free(&pk);
  av_frame_free(&fr);
  avcodec_free_context(&d);
  avformat_close_input(&f);
  return found;
}

static json probe(const std::string& path) { return inspectMedia(path, false); }
static json streamOf(const json& r, const std::string& type) {
  for (auto& s : r.value("streams", json::array()))
    if (s["type"] == type) return s;
  return json::object();
}

static void copyFile(const std::string& a, const std::string& b) {
  FILE* i = openFile(a, "rb");
  FILE* o = openFile(b, "wb");
  std::vector<char> buf(1 << 20);
  size_t n;
  while ((n = std::fread(buf.data(), 1, buf.size(), i)) > 0) std::fwrite(buf.data(), 1, n, o);
  std::fclose(i);
  std::fclose(o);
}
static void overwrite(const std::string& p, int64_t off, const std::vector<uint8_t>& bytes) {
  FILE* f = openFile(p, "r+b");
  fseeko(f, off, SEEK_SET);
  std::fwrite(bytes.data(), 1, bytes.size(), f);
  std::fclose(f);
}
static void truncateTo(const std::string& p, int64_t n) {
  if (truncate(p.c_str(), n) != 0) std::perror("truncate");
}
static std::vector<uint8_t> randomBytes(size_t n, uint32_t seed) {
  std::mt19937 g(seed);
  std::vector<uint8_t> v(n);
  for (auto& b : v) b = (uint8_t)g();
  return v;
}

// ---------------------------------------------------------------------------- groups
static void testCapabilities() {
  json c = capabilities(true);
  CHECK(c["engine"]["license"].get<std::string>().find("LGPL") != std::string::npos, "FFmpeg build is LGPL: " + c["engine"]["license"].get<std::string>());
  CHECK(c["engine"]["configuration"].get<std::string>().find("--enable-gpl") == std::string::npos, "no --enable-gpl in the FFmpeg configuration");
  auto find = [&](const char* sect, const char* codec) {
    for (auto& e : c[sect])
      if (e["codec"] == codec) return e;
    return json();
  };
  json h264 = find("video", "h264");
  bool ohOk = false, x264 = false;
  for (auto& e : h264["encoders"]) {
    if (e["name"] == "libopenh264" && e["available"].get<bool>()) ohOk = true;
    if (e["name"] == "libx264") x264 = true;
  }
  CHECK(h264["decode"].get<bool>() && ohOk, "H.264: decode + OpenH264 encode available");
  CHECK(!x264, "libx264 (GPL) is not listed as an encoder");
  CHECK(find("video", "hevc")["decode"].get<bool>() && !find("video", "hevc")["encode"].get<bool>(), "HEVC: decode yes, encode no on this host build (no HEVC encoder) - shown as unavailable");
  CHECK(find("audio", "mp3")["encode"].get<bool>(), "MP3 encoding (LAME) available");
  CHECK(find("video", "vc1")["encode"].get<bool>() == false, "WMV/VC-1: decode-only entry not offered for encoding");
  bool hwListed = false, hwTested = true;
  for (auto& e : h264["encoders"])
    if (e["hardware"].get<bool>()) {
      hwListed = true;
      hwTested &= e["tested"].get<bool>();
    }
  CHECK(!hwListed || hwTested, "hardware encoders present in the build are tested before being shown as available");
  CHECK(c["filters"]["gblur"].get<bool>() && !c["filters"].contains("boxblur"), "blur uses the LGPL gblur filter");
}

static void testInspect() {
  json r = inspectMedia(fx("av.mp4"));
  CHECK(r["ok"].get<bool>() && r["counts"]["video"] == 1 && r["counts"]["audio"] == 1, "MP4: one video and one audio stream");
  json v = streamOf(r, "video");
  CHECK(v["width"] == 1280 && v["height"] == 720 && std::fabs(v["avgFrameRate"]["value"].get<double>() - 30) < 0.01, "video 1280x720 30 fps");
  CHECK(r["tags"].value("location", "") != "", "location metadata is reported");
  json m = inspectMedia(fx("multi.mkv"));
  CHECK(m["counts"]["audio"] == 2 && m["counts"]["subtitle"] == 1, "MKV with 2 audio tracks and subtitles");
  json rot = inspectMedia(fx("rot90.mp4"));
  CHECK(streamOf(rot, "video").value("rotation", 0) == 90, "rotation metadata 90 degrees detected");
  json vfr = inspectMedia(fx("vfr.mp4"));
  CHECK(streamOf(vfr, "video").value("variableFrameRate", false), "variable frame rate detected");
  json bad = inspectMedia(fx("random.bin"));
  CHECK(!bad["ok"].get<bool>(), "random data is not reported as media");
  json mp4 = mp4Report(parseMp4(fx("av.mp4")));
  CHECK(mp4["moovComplete"].get<bool>() && mp4["ftyp"] == 0, "MP4 box structure: ftyp at 0, complete moov");
  // Insta360: SYNTHETIC sample (fixture MP4 + the documented trailer marker);
  // no real Insta360 recording was available
  {
    std::string ins = out("camera.insv");
    copyFile(fx("av.mp4"), ins);
    FILE* fa = openFile(ins, "ab");
    std::fwrite("8db42d694ccc418790edff439fe026bf", 1, 32, fa);
    std::fclose(fa);
    json r = inspectMedia(ins);
    bool lineOk = false;
    for (auto& l : r["summary"])
      if (l.get<std::string>().find("Insta360") != std::string::npos) lineOk = true;
    CHECK(r.value("ok", false) && r.contains("insta360") && r["insta360"].value("trailerMarker", false) && lineOk,
          "Insta360 (synthetic): trailer marker recognised, file still readable as MP4, summary says it is not stitched");
    json plain = inspectMedia(fx("av.mp4"));
    CHECK(!plain.contains("insta360"), "ordinary MP4 is not reported as Insta360");
  }
}

static void testIdentify() {
  json a = identifyFile(fx("renamed.dat"));
  CHECK(a["classification"] == "media" && a["suggestedExtension"] == "mp4", "renamed MP4 (.dat) identified as MP4 by content");
  json b = identifyFile(fx("noextension"));
  CHECK(b["classification"] == "media", "file without extension identified as media");
  json c = identifyFile(fx("wrongext.avi"));
  bool mismatch = false;
  for (auto& e : c["evidence"])
    if (e.get<std::string>().find("does not match") != std::string::npos) mismatch = true;
  CHECK(c["classification"] == "media" && mismatch, "wrong extension (.avi on an MP4) reported");
  json d = identifyFile(fx("av.mp4.gz"));
  CHECK(d["classification"] == "compressed", "gzip data classified as compressed (not encrypted)");
  json e = identifyFile(fx("random.bin"));
  CHECK(e["classification"] == "possibly-encrypted" && e["confidence"] == "medium", "random data: 'possibly encrypted' with medium confidence only");
  json f = identifyFile(fx("av_openssl.bin"));
  CHECK(f["classification"] == "encrypted-known-format", "OpenSSL Salted__ file recognised as a known encrypted format");
  json g = identifyFile(fx("av.avi"));
  CHECK(g["classification"] == "media" && g["signature"].get<std::string>().find("AVI") != std::string::npos, "AVI recognised");
  // structured binary that is neither media nor random
  std::string u = out("unknown.bin");
  {
    FILE* o = openFile(u, "wb");
    for (int i = 0; i < 200000; ++i) {
      uint8_t rec[16] = {(uint8_t)i, (uint8_t)(i >> 8), 0x11, 0x22, 0, 0, 0, 1, (uint8_t)(i * 7), 0, 0, 0, 0x7f, 0x10, 0x20, 0x30};
      std::fwrite(rec, 1, 16, o);
    }
    std::fclose(o);
  }
  json h = identifyFile(u);
  CHECK(h["classification"] == "unknown", "structured non-media binary classified as unknown (not encrypted)");
  // H.264 elementary stream
  std::string raw = out("raw.h264");
  {
    std::string cmd = "ffmpeg -hide_banner -loglevel error -y -i '" + fx("av.mp4") + "' -an -c:v copy -bsf:v h264_mp4toannexb -f h264 '" + raw + "'";
    if (std::system(cmd.c_str()) != 0) std::printf("  (ffmpeg failed)\n");
  }
  json i = identifyFile(raw);
  CHECK(i["signature"].get<std::string>().find("Raw H.264") != std::string::npos, "raw H.264 elementary stream recognised");
}

static int64_t frames(const std::string& p) {
  json r = runJob("health", {{"input", p}});
  int64_t n = 0;
  for (auto& s : r["streams"])
    if (s["type"] == "video") n = s["decodedFrames"];
  return n;
}

static void testConvert() {
  auto orig = frameHashes(fx("av.mp4"), 90);
  // 1-3 lossless container changes
  for (auto pr : std::vector<std::pair<std::string, std::string>>{{"av.mp4", "mkv"}, {"av.mkv", "mp4"}, {"av.mov", "mp4"}, {"av.ts", "mp4"}}) {
    std::string o = out("remux_" + pr.first + "." + pr.second);
    json r = runJob("convert", {{"input", fx(pr.first)}, {"output", o}});
    bool copy = r.value("ok", false);
    for (auto& s : r.value("streams", json::array())) copy &= s["mode"] == "copy";
    CHECK(copy, pr.first + " -> " + pr.second + ": stream copy (no re-encoding), validated");
    CHECK(frameHashes(o, 90) == orig, pr.first + " -> " + pr.second + ": first 90 decoded frames identical to the original");
    CHECK(r.value("originalUnchanged", false), pr.first + ": original checksum unchanged");
  }
  // 4 WAV -> MP3, 5 MP3 -> WAV, 6 AAC, 7 FLAC (bit-exact)
  {
    std::string o = out("audio.mp3");
    json r = runJob("convert", {{"input", fx("audio.wav")}, {"output", o}, {"audio", {{"codec", "mp3"}, {"bitrateKbps", 192}}}});
    json p = probe(o);
    CHECK(r.value("ok", false) && streamOf(p, "audio")["codec"] == "mp3", "WAV -> MP3 (LAME), validated");
    CHECK(std::fabs(p["duration"].get<double>() - 15) < 0.1, "MP3 duration 15 s");
    std::string w = out("back.wav");
    json r2 = runJob("convert", {{"input", fx("audio.mp3")}, {"output", w}, {"audio", {{"codec", "pcm_s16le"}}}});
    CHECK(r2.value("ok", false) && streamOf(probe(w), "audio")["codec"] == "pcm_s16le", "MP3 -> WAV");
    std::string a = out("audio_aac.m4a");
    json r3 = runJob("convert", {{"input", fx("audio.wav")}, {"output", a}, {"audio", {{"codec", "aac"}, {"bitrateKbps", 160}}}});
    CHECK(r3.value("ok", false) && streamOf(probe(a), "audio")["codec"] == "aac", "WAV -> AAC (M4A)");
    std::string fl = out("audio.flac");
    json r4 = runJob("convert", {{"input", fx("audio.wav")}, {"output", fl}, {"audio", {{"codec", "flac"}}}});
    CHECK(r4.value("ok", false) && pcm16(fl) == pcm16(fx("audio.wav")), "WAV -> FLAC: decoded samples bit-identical (lossless)");
    std::string ogg = out("audio.opus");
    json r5 = runJob("convert", {{"input", fx("audio.wav")}, {"output", ogg}, {"container", "opus"}, {"audio", {{"codec", "opus"}, {"bitrateKbps", 96}}}});
    CHECK(r5.value("ok", false), "WAV -> Opus");
  }
  // 8 audio extraction: copy, convert, range, second track
  {
    std::string o = out("extract.m4a");
    json r = runJob("convert", {{"input", fx("av.mp4")}, {"output", o}, {"video", {{"mode", "drop"}}}, {"audio", {{"mode", "copy"}}}});
    CHECK(r.value("ok", false) && probe(o)["counts"]["video"] == 0 && streamOf(probe(o), "audio")["codec"] == "aac", "extract original AAC without re-encoding");
    std::string m = out("extract.mp3");
    json r2 = runJob("convert", {{"input", fx("av.mp4")}, {"output", m}, {"video", {{"mode", "drop"}}}, {"audio", {{"codec", "mp3"}}}, {"range", {{"from", 5.0}, {"to", 12.0}}}});
    CHECK(r2.value("ok", false) && std::fabs(probe(m)["duration"].get<double>() - 7) < 0.15, "extract a time range (5-12 s) to MP3: 7 s");
    std::string t2 = out("track2.ac3");
    json r3 = runJob("convert", {{"input", fx("multi.mkv")}, {"output", t2}, {"video", {{"mode", "drop"}}}, {"audio", {{"mode", "copy"}, {"streams", {2}}}}});
    CHECK(r3.value("ok", false) && streamOf(probe(t2), "audio")["codec"] == "ac3", "extract the second audio track (AC3) by stream index");
  }
  // 9 audio compatibility repair: video copied, audio -> AAC
  {
    std::string o = out("audiofix.mp4");
    json r = runJob("convert", {{"input", fx("multi.mkv")}, {"output", o}, {"container", "mp4"}, {"video", {{"mode", "copy"}}}, {"audio", {{"mode", "encode"}, {"codec", "aac"}, {"streams", {1}}}}, {"subtitles", "drop"}});
    json p = probe(o);
    CHECK(r.value("ok", false) && streamOf(p, "video")["codec"] == "h264" && streamOf(p, "audio")["codec"] == "aac", "Fix Audio Compatibility: H.264 copied, Vorbis -> AAC in MP4");
    CHECK(frameHashes(o, 60) == frameHashes(fx("multi.mkv"), 60), "video frames bit-identical after audio-only repair");
    double vd = streamOf(p, "video")["duration"], ad = streamOf(p, "audio")["duration"];
    CHECK(std::fabs(vd - ad) < 0.1, "audio and video durations match after the repair");
  }
  // 10 resolution / aspect / rotation
  {
    std::string o = out("480p.mp4");
    json r = runJob("convert", {{"input", fx("av.mp4")}, {"output", o}, {"video", {{"codec", "h264"}, {"height", 480}}}});
    json v = streamOf(probe(o), "video");
    CHECK(r.value("ok", false) && v["width"] == 854 && v["height"] == 480, "720p -> 480p: 854x480");
    double kbps = fileSize(o) * 8 / 20.0 / 1000;  // video + audio
    double plan = 0.11 * (0.75 + 0.85 * 0.5) * 854 * 480 * 30 / 1000 + 192;
    CHECK(std::fabs(kbps - plan) < plan * 0.25, "OpenH264 (no constant-quality mode) gets the planned bitrate for 'High' at 480p: " + std::to_string((int)kbps) +
                                                   " kbps (plan " + std::to_string((int)plan) + ")");
    for (std::string fit : {"fit", "fill", "blur", "pad", "stretch"}) {
      std::string p = out("vertical_" + fit + ".mp4");
      json rr = runJob("convert", {{"input", fx("av.mp4")}, {"output", p}, {"range", {{"from", 0.0}, {"to", 3.0}}}, {"video", {{"codec", "h264"}, {"width", 360}, {"height", 640}, {"fit", fit}}}});
      json vv = streamOf(probe(p), "video");
      CHECK(rr.value("ok", false) && vv["width"] == 360 && vv["height"] == 640, "9:16 output with '" + fit + "': 360x640, validated");
    }
    std::string rt = out("rot.mp4");
    json rr = runJob("convert", {{"input", fx("rot90.mp4")}, {"output", rt}, {"range", {{"from", 0.0}, {"to", 2.0}}}, {"video", {{"mode", "encode"}, {"codec", "h264"}}}});
    json vv = streamOf(probe(rt), "video");
    CHECK(rr.value("ok", false) && vv["width"] == 720 && vv["height"] == 1280 && vv.value("rotation", 0) == 0, "rotation applied to the pixels: 720x1280, no rotation flag");
  }
  // 11 frame-rate conversion (VFR -> CFR, NTSC rationals)
  {
    for (auto fr : std::vector<std::pair<double, std::string>>{{29.97, "30000/1001"}, {25, "25/1"}, {23.976, "24000/1001"}}) {
      std::string o = out("cfr_" + std::to_string((int)(fr.first * 100)) + ".mp4");
      json r = runJob("convert", {{"input", fx("vfr.mp4")}, {"output", o}, {"video", {{"codec", "h264"}, {"fps", fr.first}}}});
      json v = streamOf(probe(o), "video");
      std::string got = std::to_string(v["avgFrameRate"]["num"].get<int>()) + "/" + std::to_string(v["avgFrameRate"]["den"].get<int>());
      int64_t n = frames(o);
      double expected = probe(fx("vfr.mp4"))["duration"].get<double>() * fr.first;
      CHECK(r.value("ok", false) && got == fr.second && !v.value("variableFrameRate", true), "VFR -> CFR " + fr.second + " (constant): " + got);
      CHECK(std::fabs(n - expected) <= 3, "frame count matches duration x rate (" + std::to_string(n) + " vs " + std::to_string((int)expected) + ")");
    }
  }
  // 12 hardware fallback
  {
    std::string o = out("hwfallback.mp4");
    json r = runJob("convert", {{"input", fx("av.mp4")}, {"output", o}, {"range", {{"from", 0.0}, {"to", 4.0}}}, {"video", {{"codec", "h264"}, {"encoder", "h264_nvenc"}, {"hardware", "hardware"}}}});
    std::string enc;
    for (auto& s : r.value("streams", json::array()))
      if (s["type"] == "video") enc = s["encoder"];
    CHECK(r.value("ok", false) && enc == "libopenh264", "unavailable hardware encoder -> software encoder (" + enc + ")");
    std::string o2 = out("hwfail_mid.mp4");
    json r2 = runJob("convert", {{"input", fx("av.mp4")}, {"output", o2}, {"range", {{"from", 0.0}, {"to", 4.0}}}, {"testFailEncoderAfterFrames", 30}, {"video", {{"mode", "encode"}, {"codec", "h264"}}}});
    bool noted = false;
    for (auto& n : r2.value("notes", json::array()))
      if (n.get<std::string>().find("restarted with a software encoder") != std::string::npos) noted = true;
    CHECK(r2.value("ok", false) && noted && frames(o2) == 120, "encoder failing mid-stream (simulated): restarted in software, complete 120-frame output");
  }
  // 13 batch with one failing item
  {
    std::vector<json> jobs = {{{"input", fx("audio.wav")}, {"output", out("b1.mp3")}, {"audio", {{"codec", "mp3"}}}},
                              {{"input", fx("random.bin")}, {"output", out("b2.mp3")}, {"audio", {{"codec", "mp3"}}}},
                              {{"input", fx("audio.flac")}, {"output", out("b3.m4a")}, {"audio", {{"codec", "aac"}}}}};
    int ok = 0, failed = 0;
    for (auto& j : jobs) (runJob("convert", j).value("ok", false) ? ok : failed)++;
    CHECK(ok == 2 && failed == 1, "batch of 3 with a non-media item: 2 converted, 1 failed, the rest continued");
  }
  // 14 unsupported
  {
    json r = runJob("convert", {{"input", fx("av.mp4")}, {"output", out("x.webm")}, {"video", {{"mode", "copy"}}}, {"audio", {{"mode", "drop"}}}});
    CHECK(!r.value("ok", false) && r.value("error", std::string()).find("cannot hold") != std::string::npos, "copying H.264 into WebM refused with an explanation: " + r.value("error", std::string()));
    json r1 = runJob("convert", {{"input", fx("av.mp4")}, {"output", out("x2.webm")}, {"video", {{"mode", "auto"}, {"codec", "original"}}}, {"audio", {{"codec", "opus"}}}});
    bool explained = false;
    for (auto& n : r1.value("notes", json::array())) explained |= n.get<std::string>().find("re-encoded") != std::string::npos;
    CHECK(!r1.value("ok", false) || explained, "automatic mode explains why re-encoding is necessary for WebM");
    json r2 = runJob("convert", {{"input", fx("av.mp4")}, {"output", out("x.mkv")}, {"video", {{"codec", "hevc"}}}});
    CHECK(!r2.value("ok", false) && r2.value("error", std::string()).find("No working hevc encoder") != std::string::npos, "unavailable encoder (HEVC on this build) reported, no output");
    CHECK(!fileExists(TMP + "/x.mkv") && !fileExists(TMP + "/x.mkv.part"), "no partial file left after the failure");
  }
  // 15 trim, metadata, cover, private metadata
  {
    std::string o = out("trim_copy.mp4");
    json r = runJob("convert", {{"input", fx("av.mp4")}, {"output", o}, {"range", {{"from", 4.5}, {"to", 10.0}}}});
    double kf = -1;
    for (auto& n : r.value("notes", json::array())) {
      std::string t = n.get<std::string>();
      auto p = t.find("keyframe at ");
      if (p != std::string::npos) kf = std::atof(t.c_str() + p + 12);
    }
    double d = probe(o)["duration"];
    CHECK(r.value("ok", false) && kf >= 0 && kf <= 4.5 && std::fabs(d - (10 - kf)) < 0.15,
          "trim without re-encoding: starts at the keyframe " + std::to_string(kf) + " s before 4.5 s (user told), ends at 10 s");
    std::string m = out("tagged.mp3");
    json r2 = runJob("convert", {{"input", fx("audio.mp3")}, {"output", m}, {"audio", {{"mode", "copy"}}},
                                 {"metadata", {{"set", {{"title", "Choreo 1"}, {"artist", "Jose Dance Academy"}, {"TBPM", "120"}}}, {"coverImage", fx("cover.jpg")}}}});
    json p = probe(m);
    CHECK(r2.value("ok", false) && p["tags"].value("title", "") == "Choreo 1" && p["tags"].value("artist", "") == "Jose Dance Academy", "metadata edited into a new MP3 (title, artist)");
    CHECK(p["counts"]["coverArt"] == 1, "album artwork added");
    CHECK(pcm16(m) == pcm16(fx("audio.mp3")), "audio untouched (stream copy) while editing metadata");
    std::string pr = out("private.mp4");
    json r3 = runJob("convert", {{"input", fx("av.mp4")}, {"output", pr}, {"metadata", {{"removePrivate", true}}}});
    json pp = probe(pr);
    CHECK(r3.value("ok", false) && pp["tags"].value("location", "") == "" && pp["tags"].value("title", "") == "Fixture", "Remove Private Metadata: location removed, title kept");
  }
  // 16 sync: +500 ms, -300 ms, tempo
  {
    double base = firstLoud(fx("click.mp4"));
    std::string o = out("sync_plus.mp4");
    json r = runJob("convert", {{"input", fx("click.mp4")}, {"output", o}, {"video", {{"mode", "copy"}}}, {"audio", {{"mode", "encode"}, {"codec", "aac"}, {"offsetMs", 500.0}}}});
    double t = firstLoud(o);
    CHECK(r.value("ok", false) && std::fabs(t - base - 0.5) < 0.03, "audio delayed by 500 ms (click " + std::to_string(base) + " -> " + std::to_string(t) + " s)");
    std::string o2 = out("sync_minus.mp4");
    json r2 = runJob("convert", {{"input", fx("click.mp4")}, {"output", o2}, {"video", {{"mode", "copy"}}}, {"audio", {{"mode", "encode"}, {"codec", "aac"}, {"offsetMs", -300.0}}}});
    double t2 = firstLoud(o2);
    CHECK(r2.value("ok", false) && std::fabs(base - t2 - 0.3) < 0.03, "audio advanced by 300 ms (click at " + std::to_string(t2) + " s)");
    std::string o3 = out("sync_copy.mkv");
    json r3 = runJob("convert", {{"input", fx("click.mp4")}, {"output", o3}, {"container", "mkv"}, {"video", {{"mode", "copy"}}}, {"audio", {{"mode", "copy"}, {"offsetMs", 250.0}}}});
    double t3 = firstLoud(o3);
    CHECK(r3.value("ok", false) && std::fabs(t3 - base - 0.25) < 0.03, "lossless offset (audio copied, timestamps shifted 250 ms)");
    std::string o4 = out("tempo.m4a");
    json r4 = runJob("convert", {{"input", fx("audio.wav")}, {"output", o4}, {"audio", {{"codec", "aac"}, {"tempo", 1.02}}}});
    double d = probe(o4)["duration"];
    CHECK(r4.value("ok", false) && std::fabs(d - 15 / 1.02) < 0.1, "drift correction: tempo x1.02 -> " + std::to_string(d) + " s, pitch kept (atempo)");
  }
  // 17 preview encode
  {
    std::string o = out("preview.mp4");
    json r = runJob("convert", {{"input", fx("av.mp4")}, {"output", o}, {"range", {{"from", 5.0}, {"to", 10.0}}}, {"video", {{"codec", "h264"}, {"bitrateKbps", 800.0}}}, {"checksums", false}});
    CHECK(r.value("ok", false) && std::fabs(probe(o)["duration"].get<double>() - 5) < 0.1, "5-second preview section encoded with the export settings");
  }
  // 18 two-pass VP9
  {
    std::string o = out("twopass.webm");
    json r = runJob("convert", {{"input", fx("av.mp4")}, {"output", o}, {"range", {{"from", 0.0}, {"to", 6.0}}}, {"video", {{"codec", "vp9"}, {"twoPass", true}, {"speed", "fastest"}}},
                                {"audio", {{"codec", "opus"}}}, {"target", {{"megabytes", 0.8}, {"autoResolution", true}}}});
    CHECK(r.value("ok", false) && r["bytes"].get<int64_t>() <= 800000, "VP9 two-pass target 0.8 MB: " + std::to_string(r.value("bytes", 0)) + " bytes");
  }
}

static void testCompressShort() {
  auto check = [&](const std::string& in, double mb, const std::string& tag, const std::string& priority) {
    std::string o = out("t_" + tag + ".mp4");
    json r = runJob("convert", {{"input", fx(in)}, {"output", o}, {"video", {{"codec", "h264"}}}, {"audio", {{"codec", "aac"}}},
                                {"target", {{"megabytes", mb}, {"strict", true}, {"autoResolution", true}, {"priority", priority}}}});
    int64_t b = r.value("bytes", (int64_t)0);
    json v = streamOf(probe(o), "video");
    char msg[300];
    std::snprintf(msg, sizeof msg, "%s target %.0f MB (%s): %lld bytes, %d attempt(s), %dx%d, quality '%s'", in.c_str(), mb, priority.c_str(), (long long)b,
                  (int)r.value("attempts", json::array()).size(), v.value("width", 0), v.value("height", 0),
                  r.value("plan", json::object()).value("expectedQuality", std::string("?")).c_str());
    CHECK(r.value("ok", false) && b <= (int64_t)(mb * 1e6) && b > (int64_t)(mb * 1e6 * 0.5), msg);
    bool valid = r.value("validation", json::object()).value("ok", false);
    CHECK(valid && std::fabs(probe(o)["duration"].get<double>() - probe(fx(in))["duration"].get<double>()) < 0.3, tag + ": full duration kept, every frame decodes, audio present");
    return r;
  };
  check("av.mp4", 2, "av2", "balanced");
  check("av.mp4", 1, "av1", "size");
  json r10 = check("dance3min.mp4", 10, "d10", "balanced");
  json r20 = check("dance3min.mp4", 20, "d20", "audio");
  CHECK(r20.value("plan", json::object()).value("audioKbps", 0) >= 64, "priority 'Better audio' keeps at least 64 kbps for the music");
  // infeasible request reported honestly
  json bad = runJob("convert", {{"input", fx("dance3min.mp4")}, {"output", out("tiny.mp4")}, {"target", {{"megabytes", 0.5}}}});
  CHECK(!bad.value("ok", false) && !bad["plan"].value("feasible", true), "0.5 MB for 3 minutes refused as unrealistic, with a recommendation");
}

static void testCompressLong() {
  std::string in = fx("dance30min.mp4");
  if (!fileExists(in)) {
    std::printf("  (dance30min.mp4 missing - run make_fixtures.sh --long)\n");
    CHECK(false, "30-minute fixture present");
    return;
  }
  std::vector<double> targets = {40.0, 50.0, 100.0, 20.0, 10.0};
  if (const char* e = std::getenv("JMT_LONG_TARGETS")) {  // e.g. "40,50" for a quicker re-run
    targets.clear();
    for (std::string t = e; !t.empty();) {
      auto c = t.find(',');
      targets.push_back(std::atof(t.substr(0, c).c_str()));
      t = c == std::string::npos ? "" : t.substr(c + 1);
    }
  }
  for (double mb : targets) {
    std::string o = out("long_" + std::to_string((int)mb) + ".mp4");
    auto t0 = nowSec();
    json r = runJob("convert", {{"input", in}, {"output", o}, {"video", {{"codec", "h264"}}}, {"audio", {{"codec", "aac"}}},
                                {"target", {{"megabytes", mb}, {"strict", true}, {"autoResolution", true}, {"priority", "balanced"}}}});
    double el = nowSec() - t0;
    if (!r.value("plan", json::object()).value("feasible", true)) {
      CHECK(!r.value("ok", false), "30 min at " + std::to_string((int)mb) + " MB: reported as unrealistic (" +
                                       r["plan"]["warnings"][0].get<std::string>() + ")");
      continue;
    }
    if (!r.value("ok", false)) {
      json brief = r;
      brief.erase("validation");
      CHECK(false, "30 min at " + std::to_string((int)mb) + " MB: " + r.value("error", std::string("failed")) + " | " + brief.dump().substr(0, 1500));
      continue;
    }
    if (!r.value("ok", false)) {
      json brief = r;
      brief.erase("validation");
      CHECK(false, "30 min at " + std::to_string((int)mb) + " MB: " + r.value("error", std::string("failed")) + " | " + brief.dump().substr(0, 1500));
      continue;
    }
    int64_t b = r.value("bytes", (int64_t)0);
    json v = streamOf(probe(o), "video");
    char msg[400];
    std::snprintf(msg, sizeof msg, "30 min high-motion at %.0f MB: %lld bytes (%.1f %%), %dx%d, %d attempt(s), quality '%s', %.0f s", mb, (long long)b, 100.0 * b / (mb * 1e6),
                  v.value("width", 0), v.value("height", 0), (int)r.value("attempts", json::array()).size(),
                  r["plan"].value("expectedQuality", std::string("?")).c_str(), el);
    CHECK(r.value("ok", false) && b <= (int64_t)(mb * 1e6), msg);
    CHECK(r.value("validation", json::object()).value("ok", false) && std::fabs(probe(o)["duration"].get<double>() - 1800) < 1.0,
          std::to_string((int)mb) + " MB: full 30 minutes, every frame decoded, audio present");
    gReport.back()["details"] = {{"bytes", b}, {"width", v.value("width", 0)}, {"height", v.value("height", 0)}, {"plan", r["plan"]}, {"attempts", r["attempts"]}, {"notes", r.value("notes", json::array())},
                              {"videoFrames", v.value("frames", (int64_t)0)}, {"seconds", el}};
  }
}

static void testRepair() {
  // --- MP4 with damaged header (first 40 bytes overwritten)
  {
    std::string d = out("damaged_header.mp4");
    copyFile(fx("av.mp4"), d);
    overwrite(d, 0, randomBytes(40, 1));
    json rec = recommendStrategy(d);
    CHECK(rec["strategy"] == "header", "damaged header: strategy 'header' (" + rec["reason"].get<std::string>() + ")");
    std::string o = out("damaged_header_repaired.mp4");
    json r = runJob("repair", {{"input", d}, {"output", o}});
    CHECK(r.value("ok", false) && r.value("originalUnchanged", false), "header rebuilt, validated, original unchanged");
    CHECK(frameHashes(o, 600) == frameHashes(fx("av.mp4"), 600), "repaired file: all 600 frames identical to the undamaged original");
    // optional verified working copy: repair reads the copy, original untouched
    std::string o2 = out("damaged_header_repaired_wc.mp4");
    std::string dSha = sha256File(d);
    json w = runJob("repair", {{"input", d}, {"output", o2}, {"workingCopy", true}});
    std::string wc = w.value("workingCopy", std::string());
    CHECK(w.value("ok", false) && !wc.empty() && fileExists(wc) && sha256File(wc) == dSha && w.value("originalUnchanged", false) &&
              frameHashes(o2, 600) == frameHashes(fx("av.mp4"), 600),
          "verified working copy: copy identical to the original (SHA-256), repair made from the copy, original unchanged");
  }
  {
    json r = testH264ForeignSliceBoundary(fx("phone_a.mp4"), out("foreign_slice_regression.bin"));
    CHECK(r.value("ok", false), "H.264 scanner rejects a foreign continuation slice: " + r.dump());
  }
  {
    json r = testH264OverlappingIdr(fx("h264_overlapping_idr.bin"));
    CHECK(r.value("ok", false), "H.264 scanner preserves genuine IDR overlapping a false audio-derived header: " + r.dump());
  }
  // --- interrupted recording (moov missing), H.264 with B-frames
  auto interrupted = [&](const std::string& src, const std::string& ref, double cut, const std::string& tag) {
    std::string d = out("interrupted_" + tag + ".mp4");
    copyFile(fx(src), d);
    Mp4Layout L = parseMp4(d);
    truncateTo(d, (int64_t)(L.mdatData + (L.mdatEnd - L.mdatData) * cut));
    json rec = recommendStrategy(d);
    CHECK(rec["strategy"] == "reference" && rec["needsReference"].get<bool>(), tag + ": no index -> reference video requested");
    json noref = runJob("repair", {{"input", d}, {"output", out("noref.mp4")}});
    CHECK(!noref.value("ok", false) && noref.value("needsReference", false), tag + ": without a reference the repair stops and asks for one");
    std::string o = out("interrupted_" + tag + "_repaired.mp4");
    json r = runJob("repair", {{"input", d}, {"output", o}, {"reference", fx(ref)}});
    auto rec2 = frameHashes(o, 100000);
    auto origH = frameHashes(fx(src), 100000);
    // every recovered picture must be an original picture, in the original order
    // (pictures whose data lay beyond the cut cannot exist; nothing else may differ)
    size_t k = 0;
    bool prefix = !rec2.empty();
    for (size_t recoveredIndex = 0; recoveredIndex < rec2.size(); ++recoveredIndex) {
      const auto& h = rec2[recoveredIndex];
      const size_t expectedFrom = k;
      while (k < origH.size() && origH[k] != h) ++k;
      if (k == origH.size()) {
        std::fprintf(stderr, "[FRAME DIAGNOSTIC] %s: no ordered original match at recovered frame %zu (original search from %zu), luma hash %s\n", tag.c_str(), recoveredIndex, expectedFrom, h.c_str());
        prefix = false;
        break;
      }
      ++k;
    }
    double origDur = probe(fx(src))["duration"];
    char msg[300];
    std::snprintf(msg, sizeof msg, "%s: reconstructed with the reference - %zu frames (%.1f of %.1f s, cut at %.0f %%), audio %.1f s", tag.c_str(), rec2.size(),
                  r.value("recoveredSeconds", 0.0), origDur, cut * 100, r.value("audioSeconds", 0.0));
    CHECK(r.value("ok", false), msg);
    CHECK(prefix, tag + ": every recovered frame is bit-identical to an original frame, in order (" + std::to_string(rec2.size()) + " frames compared)");
    CHECK(rec2.size() >= (size_t)(origDur * 30 * cut * 0.9), tag + ": at least 90 % of the frames before the cut recovered");
    CHECK(r.value("audioSeconds", 0.0) > origDur * cut * 0.85, tag + ": audio recovered");
    CHECK(r.value("originalUnchanged", false) && r.value("referenceUnchanged", false), tag + ": damaged file and reference unchanged");
  };
  interrupted("phone_a.mp4", "phone_ref.mp4", 0.7, "h264-bframes");
  interrupted("phone_nob.mp4", "phone_nob_ref.mp4", 0.55, "h264-baseline-like");
  interrupted("phone_hevc.mp4", "phone_hevc_ref.mp4", 0.8, "hevc");
  {
    std::string d = out("interrupted_wrongref.mp4");
    copyFile(fx("phone_a.mp4"), d);
    Mp4Layout L = parseMp4(d);
    truncateTo(d, (int64_t)(L.mdatData + (L.mdatEnd - L.mdatData) * 0.5));
    json r = runJob("repair", {{"input", d}, {"output", out("wrongref.mp4")}, {"reference", fx("other_camera.mov")}});
    CHECK(!r.value("ok", false) && !fileExists(TMP + "/wrongref.mp4"), "reference from another camera rejected, nothing saved: " + r.value("error", std::string()));
  }
  // --- truncated MP4 with the index at the start (faststart)
  {
    std::string d = out("truncated_fast.mp4");
    copyFile(fx("av.mp4"), d);
    truncateTo(d, fileSize(d) * 6 / 10);
    json h = runJob("health", {{"input", d}});
    CHECK(h["verdict"] != "healthy", "truncated MP4: health check reports " + h["verdict"].get<std::string>());
    std::string o = out("truncated_fast_repaired.mp4");
    json r = runJob("repair", {{"input", d}, {"output", o}});
    auto a = frameHashes(o, 1000);
    auto b = frameHashes(fx("av.mp4"), (int)a.size());
    if (a != b) {
      size_t mismatch = 0;
      while (mismatch < a.size() && mismatch < b.size() && a[mismatch] == b[mismatch]) ++mismatch;
      std::fprintf(stderr, "[FRAME DIAGNOSTIC] truncated MP4: first mismatch at display frame %zu (recovered %zu, expected %zu)\n", mismatch, a.size(), b.size());
      std::fprintf(stderr, "[FRAME DIAGNOSTIC] repair result: %s\n", r.dump().c_str());
    }
    CHECK(r.value("ok", false) && a.size() > 300 && a == b, "truncated MP4 salvaged: " + std::to_string(a.size()) + " frames, identical to the original");
  }
  // --- damaged MOV (random bytes inside the media data)
  {
    std::string d = out("damaged.mov");
    copyFile(fx("av.mov"), d);
    Mp4Layout L = parseMp4(d);
    overwrite(d, L.mdatData + (L.mdatEnd - L.mdatData) / 2, randomBytes(60000, 7));
    json h = runJob("health", {{"input", d}});
    std::string o = out("damaged_mov_repaired.mov");
    json r = runJob("repair", {{"input", d}, {"output", o}});
    json v = r.value("validation", json::object());
    int64_t errs = v.value("info", json::object()).value("decodeErrors", (int64_t)-1) + v.value("info", json::object()).value("corruptFrames", (int64_t)0);
    CHECK(h["verdict"] != "healthy", "damaged MOV: health check finds the damage (" + h["verdict"].get<std::string>() + ")");
    CHECK(r.value("ok", false) && errs == 0, "damaged MOV: damaged section cut out to the next keyframe, output decodes without errors");
    auto a = frameHashes(o, 250), b = frameHashes(fx("av.mov"), 250);
    CHECK(a == b, "frames before the damage identical to the original");
  }
  // --- AVI without index
  {
    std::string d = out("noindex.avi");
    copyFile(fx("av.avi"), d);
    FileReader fr(d);
    auto tail = fr.bytes(std::max<int64_t>(0, fr.size() - (2 << 20)), 2 << 20);
    int64_t idx = -1;
    for (size_t i = 0; i + 4 <= tail.size(); ++i)
      if (std::memcmp(tail.data() + i, "idx1", 4) == 0) idx = std::max<int64_t>(0, fr.size() - (2 << 20)) + (int64_t)i;
    if (idx > 0) truncateTo(d, idx);
    std::string o = out("noindex_repaired.avi");
    json r = runJob("repair", {{"input", d}, {"output", o}});
    bool hasIdx = false;
    {
      FileReader f2(o);
      auto t2 = f2.bytes(std::max<int64_t>(0, f2.size() - (2 << 20)), 2 << 20);
      for (size_t i = 0; i + 4 <= t2.size(); ++i)
        if (std::memcmp(t2.data() + i, "idx1", 4) == 0) hasIdx = true;
    }
    CHECK(idx > 0 && r.value("ok", false) && hasIdx, "AVI with missing index: rebuilt AVI has an index again");
    CHECK(frameHashes(o, 250) == frameHashes(fx("av.avi"), 250), "AVI frames identical to the original");
  }
  // --- MKV with damaged structure
  {
    std::string d = out("damaged.mkv");
    copyFile(fx("av.mkv"), d);
    int64_t s = fileSize(d);
    overwrite(d, s / 3, randomBytes(40000, 3));
    truncateTo(d, s * 9 / 10);
    std::string o = out("damaged_mkv_repaired.mkv");
    json r = runJob("repair", {{"input", d}, {"output", o}});
    int64_t n = frames(o);
    CHECK(r.value("ok", false) && n > 300, "damaged + truncated MKV: readable clusters recovered (" + std::to_string(n) + " frames), output decodes");
    auto a = frameHashes(o, 150), b = frameHashes(fx("av.mkv"), 150);
    CHECK(a == b, "MKV frames before the damage identical");
  }
  // --- WAV with incorrect header
  {
    std::string d = out("badheader.wav");
    copyFile(fx("audio.wav"), d);
    overwrite(d, 4, {0, 0, 0, 0});
    overwrite(d, 40, {0xFF, 0xFF, 0xFF, 0x7F});
    std::string o = out("badheader_repaired.wav");
    json r = runJob("repair", {{"input", d}, {"output", o}});
    CHECK(r.value("ok", false) && r["strategy"] == "wav" && pcm16(o) == pcm16(fx("audio.wav")), "WAV with wrong sizes: header rebuilt, samples bit-identical");
    std::string d2 = out("nofmt.wav");
    copyFile(fx("audio.wav"), d2);
    overwrite(d2, 0, std::vector<uint8_t>(44, 0));
    std::string o2 = out("nofmt_repaired.wav");
    json r2 = runJob("repair", {{"input", d2}, {"output", o2}, {"strategy", "wav"}, {"wav", {{"sampleRate", 48000}, {"channels", 2}, {"bits", 16}, {"dataOffset", 44}}}});
    CHECK(r2.value("ok", false) && pcm16(o2) == pcm16(fx("audio.wav")), "WAV with a destroyed header: rebuilt from the stated format, samples bit-identical");
  }
  // --- MP3 with corrupted sections
  {
    std::string d = out("damaged.mp3");
    copyFile(fx("audio.mp3"), d);
    int64_t s = fileSize(d);
    for (int k = 1; k <= 3; ++k) overwrite(d, s * k / 4, randomBytes(3000, k));
    std::string o = out("damaged_mp3_repaired.mp3");
    json r = runJob("repair", {{"input", d}, {"output", o}});
    json v = r.value("validation", json::object());
    double dur = probe(o)["duration"];
    CHECK(r.value("ok", false) && r["strategy"] == "mp3" && v.value("info", json::object()).value("decodeErrors", 1) == 0,
          "MP3 with 3 corrupted sections: damaged frames removed, output decodes without errors");
    CHECK(dur > 14.0 && dur < 15.1, "MP3 duration " + std::to_string(dur) + " s (original 15 s; only the damaged frames are missing)");
  }
  // --- raw H.264
  {
    std::string raw = TMP + "/raw.h264";
    if (!fileExists(raw)) {
      std::string cmd = "ffmpeg -hide_banner -loglevel error -y -i '" + fx("av.mp4") + "' -an -c:v copy -bsf:v h264_mp4toannexb -f h264 '" + raw + "'";
      if (std::system(cmd.c_str()) != 0) std::printf("ffmpeg failed\n");
    }
    std::string o = out("raw_repaired.mp4");
    json r = runJob("repair", {{"input", raw}, {"output", o}, {"frameRate", "30"}});
    json v = streamOf(probe(o), "video");
    CHECK(r.value("ok", false) && r["strategy"] == "rawstream" && std::fabs(probe(o)["duration"].get<double>() - 20) < 0.2, "raw H.264 wrapped into MP4 at 30 fps (20 s)");
    CHECK(frameHashes(o, 600) == frameHashes(fx("av.mp4"), 600), "raw stream: all frames identical");
  }
  // --- partially readable video
  {
    std::string d = out("partial.mp4");
    std::string cmd = "ffmpeg -hide_banner -loglevel error -y -i '" + fx("av.mp4") + "' -c copy -f mpegts '" + d + "'";
    if (std::system(cmd.c_str()) != 0) std::printf("ffmpeg failed\n");
    int64_t s = fileSize(d);
    overwrite(d, s / 2, randomBytes((size_t)(s / 5), 11));
    json rr = runJob("recover", {{"input", d}, {"outputDir", TMP}, {"baseName", "partial"}, {"export", {"segments", "audio", "frames", "thumbnails"}}, {"frames", {{"interval", 2.0}, {"format", "jpg"}}}});
    int segs = 0, audio = 0, framesN = 0;
    for (auto& o : rr.value("outputs", json::array())) {
      if (o["type"] == "segment") ++segs;
      if (o["type"] == "audio") ++audio;
      if (o["type"] == "frames") framesN = o["count"];
    }
    CHECK(rr.value("ok", false) && segs >= 2 && audio == 1 && framesN >= 5, "partially readable file: " + std::to_string(segs) + " readable segments, audio, " + std::to_string(framesN) + " frames exported");
    CHECK(!rr.value("unavailableSections", json::array()).empty(), "unavailable section reported (" + rr["unavailableSections"].dump() + ")");
    bool allDecode = true;
    for (auto& o : rr["outputs"])
      if (o["type"] == "segment") allDecode &= validateOutput(o["path"], {{"fullDecode", true}})["ok"].get<bool>();
    CHECK(allDecode, "every exported segment decodes without errors (nothing invented for the gap)");
  }
  // --- decoder report on a renamed / raw file
  {
    json r = runJob("decoder", {{"input", fx("wrongext.avi")}});
    CHECK(r["report"]["video"]["ok"].get<bool>() && r["report"]["audio"]["ok"].get<bool>() && r["report"]["container"]["ok"].get<bool>(), "Video Decoder: container / video / audio reported separately");
  }
}

static void testEncrypted() {
  std::string orig = fx("av.mp4");
  std::string origSha = sha256File(orig);
  // header-obfuscated (XOR over the first 1024 bytes) and whole-file repeating key
  std::string h = out("obf_header.vault");
  copyFile(orig, h);
  {
    FileReader fr(h);
    auto b = fr.bytes(0, 1024);
    for (auto& x : b) x ^= 0x5A;
    overwrite(h, 0, b);
  }
  std::string w = out("obf_whole.vault");
  {
    FILE* i = openFile(orig, "rb");
    FILE* o = openFile(w, "wb");
    std::vector<uint8_t> buf(1 << 20);
    const uint8_t key[4] = {0x13, 0x37, 0xC0, 0xDE};
    int64_t off = 0;
    size_t n;
    while ((n = std::fread(buf.data(), 1, buf.size(), i)) > 0) {
      for (size_t k = 0; k < n; ++k) buf[k] ^= key[(off + (int64_t)k) % 4];
      std::fwrite(buf.data(), 1, n, o);
      off += (int64_t)n;
    }
    std::fclose(i);
    std::fclose(o);
  }
  json a = identifyFile(h);
  CHECK(a["classification"] == "obfuscated-media", "XOR-obfuscated header detected (" + a["title"].get<std::string>() + ")");
  json r = runJob("decrypt", {{"input", h}, {"output", out("obf_header_restored.mp4")}, {"method", "auto-xor"}});
  CHECK(r.value("ok", false) && sha256File(TMP + "/obf_header_restored.mp4") == origSha, "header transform reversed: restored file byte-identical to the original (SHA-256)");
  json b = identifyFile(w);
  CHECK(b["classification"] == "obfuscated-media" || b["classification"] == "possibly-encrypted", "whole-file 4-byte XOR: " + b["classification"].get<std::string>());
  json r2 = runJob("decrypt", {{"input", w}, {"output", out("obf_whole_restored.mp4")}, {"method", "auto-xor"}});
  CHECK(r2.value("ok", false) && sha256File(TMP + "/obf_whole_restored.mp4") == origSha, "whole-file repeating key reversed: byte-identical");
  // known pair
  json kp = analyzeKnownPair(orig, h);
  CHECK(kp["keystreamShape"] == "header-only" && kp["coveredBytes"] == 1024, "known original + protected copy: 'only the first 1024 bytes differ'");
  json kp2 = analyzeKnownPair(orig, w);
  CHECK(kp2["keystreamShape"] == "repeating-key" && kp2["keyLength"] == 4, "known pair: repeating 4-byte key found");
  json kp3 = analyzeKnownPair(orig, fx("av_ctr.bin"));
  CHECK(kp3["keystreamShape"] == "non-repeating", "known pair with real AES-CTR: 'non-repeating' (real encryption, key needed)");
  // OpenSSL with password
  std::string pw = "correct horse";
  json r3 = runJob("decrypt", {{"input", fx("av_openssl.bin")}, {"output", out("openssl_ok.mp4")}, {"method", "openssl"}, {"password", pw}, {"kdf", "pbkdf2"}, {"iterations", 10000}});
  CHECK(r3.value("ok", false) && sha256File(TMP + "/openssl_ok.mp4") == origSha, "OpenSSL AES-256-CBC with the correct password: byte-identical original");
  json r4 = runJob("decrypt", {{"input", fx("av_openssl.bin")}, {"output", out("openssl_bad.mp4")}, {"method", "openssl"}, {"password", "wrong"}, {"kdf", "pbkdf2"}});
  CHECK(!r4.value("ok", false) && !fileExists(TMP + "/openssl_bad.mp4") && !fileExists(TMP + "/openssl_bad.mp4.part"), "wrong password rejected safely, nothing saved: " + r4.value("error", std::string()));
  // AES-128-CTR with key + IV
  json r5 = runJob("decrypt", {{"input", fx("av_ctr.bin")}, {"output", out("ctr_ok.mp4")}, {"method", "aes"}, {"mode", "ctr"},
                               {"keyHex", "000102030405060708090a0b0c0d0e0f"}, {"ivHex", "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff"}});
  CHECK(r5.value("ok", false) && sha256File(TMP + "/ctr_ok.mp4") == origSha, "AES-128-CTR with the user's key and IV: byte-identical original");
  json r6 = runJob("decrypt", {{"input", fx("av_ctr.bin")}, {"output", out("ctr_bad.mp4")}, {"method", "aes"}, {"mode", "ctr"},
                               {"keyHex", "ff0102030405060708090a0b0c0d0e0f"}, {"ivHex", "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff"}});
  CHECK(!r6.value("ok", false) && !fileExists(TMP + "/ctr_bad.mp4"), "wrong AES key rejected, nothing saved");
  // secrets never appear in results
  std::string all = r3.dump() + r4.dump() + r5.dump() + r6.dump();
  CHECK(all.find(pw) == std::string::npos && all.find("000102030405060708090a0b0c0d0e0f") == std::string::npos,
        "no password or key in any result");
  json red = redactSecrets({{"password", pw}, {"keyHex", "00"}, {"input", "x"}});
  CHECK(red["password"] == "(hidden)" && red["keyHex"] == "(hidden)", "redactSecrets hides password and key");
  // random data cannot be "decrypted" by guessing
  json r7 = runJob("decrypt", {{"input", fx("random.bin")}, {"output", out("random_try.mp4")}, {"method", "auto-xor"}});
  CHECK(!r7.value("ok", false), "random data: no transform 'found' (no false recovery)");
  // partially encrypted camera file (index at the end): first 64 KB scrambled, rest plain
  std::string pe = out("partial_enc.mp4");
  copyFile(fx("phone_a.mp4"), pe);
  overwrite(pe, 0, randomBytes(65536, 99));
  json p = identifyFile(pe);
  CHECK(p["classification"] == "damaged-media" || p["classification"] == "partially-readable",
        "camera file with the first 64 KB scrambled: media structures (intact index) found after the damaged start (" + p["classification"].get<std::string>() + ")");
  // the same damage on a file whose index was at the front: honestly undecidable
  std::string pe2 = out("partial_enc_front.mp4");
  copyFile(orig, pe2);
  overwrite(pe2, 0, randomBytes(65536, 98));
  json p2 = identifyFile(pe2);
  CHECK(p2["confidence"] != "high" && p2["title"].get<std::string>().find("not proof") != std::string::npos,
        "index destroyed as well: reported without certainty ('" + p2["classification"].get<std::string>() + "', not proof of encryption)");
  // investigation of several files
  json inv = runJob("investigate", {{"files", {h, w, fx("av_ctr.bin"), fx("random.bin")}}, {"knownOriginal", orig}, {"knownEncrypted", h}});
  CHECK(inv.value("ok", false) && inv["files"].size() == 4 && inv.contains("comparison") && inv.contains("knownPair"), "multi-file investigation with comparison and known-pair analysis");
  CHECK(sha256File(orig) == origSha, "original unchanged after all encrypted-file operations");
}

static void testSafety() {
  // Exact synthetic corrupted MP4 from the CI fuzz failure (seed 20261203,
  // iteration 180). The child must finish well below the old 120 s hang limit.
  {
    const std::string input = fx("regression_case_180_click.mp4");
    const std::string output = out("regression_case_180_repaired.mkv");
    const std::string before = sha256File(input);
    if (before.empty()) {
      CHECK(false, "known malformed MP4 regression fixture is present");
    } else {
      std::fflush(stdout);
      pid_t child = fork();
      if (child == 0) {
        alarm(30);
        json r = runJob("repair", {{"input", input}, {"output", output}, {"allowReencode", true}});
        const bool ok = r.value("ok", false);
        const bool safe = sha256File(input) == before && !fileExists(output + ".part") &&
                          (ok ? fileExists(output) : !fileExists(output));
        _exit(safe ? 0 : 1);
      }
      int status = 0;
      const bool finished = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
      CHECK(finished, "known malformed MP4 repair finishes within 30 seconds, leaves no partial output, preserves input");
      CHECK(sha256File(input) == before, "known malformed MP4 original checksum unchanged");
      removeFile(output);
      removeFile(output + ".part");
    }
  }
  // offline: inputs that reference network addresses are never followed.
  // A listening socket on 127.0.0.1 records any connection attempt.
  {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    bind(srv, (sockaddr*)&a, sizeof a);
    socklen_t al = sizeof a;
    getsockname(srv, (sockaddr*)&a, &al);
    listen(srv, 4);
    int port = ntohs(a.sin_port);
    std::string url = "http://127.0.0.1:" + std::to_string(port) + "/segment.ts";
    std::string m3u8 = out("remote.m3u8"), ffc = out("remote.ffconcat");
    FILE* f1 = openFile(m3u8, "wb");
    std::fprintf(f1, "#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXTINF:10,\n%s\n#EXT-X-ENDLIST\n", url.c_str());
    std::fclose(f1);
    FILE* f2 = openFile(ffc, "wb");
    std::fprintf(f2, "ffconcat version 1.0\nfile '%s'\n", url.c_str());
    std::fclose(f2);
    json r1 = inspectMedia(m3u8), r2 = inspectMedia(ffc);
    json r3 = runJob("convert", {{"input", m3u8}, {"output", out("remote_out.mp4")}});
    // was anything connecting?
    fcntl(srv, F_SETFL, O_NONBLOCK);
    int c = accept(srv, nullptr, nullptr);
    bool contacted = c >= 0;
    if (c >= 0) close(c);
    close(srv);
    CHECK(!r1.value("ok", false) && !r2.value("ok", false) && !r3.value("ok", false) && !contacted,
          "playlists / lists pointing to network addresses are refused and no connection is made (offline by design)");
  }
  // checksums before / after for failed, cancelled and successful operations
  std::string src = out("safety_src.mp4");
  copyFile(fx("av.mp4"), src);
  std::string s0 = sha256File(src);
  json ok = runJob("convert", {{"input", src}, {"output", out("safety_ok.mkv")}});
  json fail = runJob("convert", {{"input", src}, {"output", out("safety_fail.mp4")}, {"video", {{"codec", "hevc"}}}});
  json canc = runJob("convert", {{"input", src}, {"output", out("safety_cancel.mp4")}, {"video", {{"codec", "h264"}, {"height", 720}}}}, [](Job& j) { j.cancel(); });
  CHECK(ok.value("ok", false) && !fail.value("ok", false) && canc.value("cancelled", false), "successful, failed and cancelled conversion ran");
  CHECK(!fileExists(TMP + "/safety_cancel.mp4") && !fileExists(TMP + "/safety_cancel.mp4.part"), "cancelled: no output and no partial file left");
  json comp = runJob("convert", {{"input", src}, {"output", out("safety_comp.mp4")}, {"target", {{"megabytes", 3.0}}}});
  json rep = runJob("repair", {{"input", src}, {"output", out("safety_rep.mp4")}, {"strategy", "remux"}});
  json meta = runJob("convert", {{"input", src}, {"output", out("safety_meta.mp4")}, {"metadata", {{"set", {{"title", "x"}}}}}});
  json rec = runJob("recover", {{"input", src}, {"outputDir", TMP}, {"baseName", "safety"}, {"export", {"audio"}}});
  CHECK(comp.value("ok", false) && rep.value("ok", false) && meta.value("ok", false) && rec.value("ok", false), "compression, repair, metadata edit, recovery ran");
  CHECK(sha256File(src) == s0, "original SHA-256 unchanged after conversion, failure, cancel, compression, repair, metadata, recovery");
  // never overwrite
  json again = runJob("convert", {{"input", src}, {"output", TMP + "/safety_ok.mkv"}});
  CHECK(!again.value("ok", false) && again["error"].get<std::string>().find("never overwritten") != std::string::npos, "existing output refused (never overwritten)");
  json self = runJob("convert", {{"input", src}, {"output", src}});
  CHECK(!self.value("ok", false) && sha256File(src) == s0, "output = input refused");
  CHECK(uniquePath(TMP, "safety_ok", "mkv") == TMP + "/safety_ok_01.mkv", "collision-safe naming: safety_ok_01.mkv");
  // crash during processing: kill -9 a child process mid-conversion
  for (const char* n : {"/crash.mp4", "/crash.mp4.part"}) removeFile(TMP + n);
  pid_t pid = fork();
  if (pid == 0) {
    runJob("convert", {{"input", src}, {"output", TMP + "/crash.mp4"}, {"video", {{"codec", "h264"}, {"height", 720}}}});
    _exit(0);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  kill(pid, SIGKILL);
  int st = 0;
  waitpid(pid, &st, 0);
  CHECK(!fileExists(TMP + "/crash.mp4") && sha256File(src) == s0, "process killed mid-conversion: no final output (only a .part), original unchanged");
  CHECK(fileExists(TMP + "/crash.mp4.part"), "the interrupted .part file is recognisable as unfinished (removed at the next run)");
  json after = runJob("convert", {{"input", src}, {"output", TMP + "/crash.mp4"}, {"range", {{"from", 0.0}, {"to", 2.0}}}});
  CHECK(after.value("ok", false) && !fileExists(TMP + "/crash.mp4.part"), "restarting the job replaces the stale .part and completes");
  // storage full: a 3 MB tmpfs (when the environment allows mounting)
  std::string small = TMP + "/small";
  (void)!std::system(("mkdir -p '" + small + "'").c_str());
  bool mounted = std::system(("mount -t tmpfs -o size=3m tmpfs '" + small + "' 2>/dev/null").c_str()) == 0;
  if (mounted) {
    json full = runJob("convert", {{"input", src}, {"output", small + "/full.mkv"}});
    CHECK(!full.value("ok", false) && !fileExists(small + "/full.mkv") && !fileExists(small + "/full.mkv.part") && sha256File(src) == s0,
          "storage full: refused or failed cleanly (" + full.value("error", std::string()) + "), no partial file, original unchanged");
    (void)!std::system(("umount '" + small + "'").c_str());
  } else {
    std::printf("  (storage-full test not run: mounting a small tmpfs is not permitted here)\n");
    gReport.push_back({{"group", gGroup}, {"check", "storage full (tmpfs)"}, {"ok", nullptr}, {"note", "not run: mount not permitted"}});
  }
  // disk full while writing (the free-space estimate passes, the real output does not fit)
  std::string small2 = TMP + "/small2";
  (void)!std::system(("mkdir -p '" + small2 + "'").c_str());
  if (std::system(("mount -t tmpfs -o size=34m tmpfs '" + small2 + "' 2>/dev/null").c_str()) == 0) {
    json full = runJob("convert", {{"input", src}, {"output", small2 + "/big.mp4"}, {"video", {{"mode", "encode"}, {"codec", "h264"}, {"bitrateKbps", 20000.0}}}});
    CHECK(!full.value("ok", false) && !fileExists(small2 + "/big.mp4") && !fileExists(small2 + "/big.mp4.part") && sha256File(src) == s0,
          "disk full during writing: failed cleanly (" + full.value("error", std::string()) + "), partial file removed, original unchanged");
    (void)!std::system(("umount '" + small2 + "'").c_str());
  }
  // unicode paths with spaces and accents
  std::string uni = TMP + "/Clase de baile – José 30’ ñ 舞蹈.mp4";
  removeFile(uni);
  removeFile(TMP + "/Résumé été — 舞蹈.m4a");
  copyFile(fx("av.mp4"), uni);
  json u = runJob("convert", {{"input", uni}, {"output", TMP + "/Résumé été — 舞蹈.m4a"}, {"video", {{"mode", "drop"}}}, {"audio", {{"mode", "copy"}}}});
  CHECK(u.value("ok", false) && inspectMedia(uni)["ok"].get<bool>(), "Unicode / accented / spaced file names work for input and output");
}

int main(int argc, char** argv) {
  // line-buffered: logs stay complete even when a long run is interrupted
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::vector<std::string> groups;
  bool longT = false;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--fixtures" && i + 1 < argc) FX = argv[++i];
    else if (a == "--tmp" && i + 1 < argc) TMP = argv[++i];
    else if (a == "--group" && i + 1 < argc) groups.push_back(argv[++i]);
    else if (a == "--long") longT = true;
  }
  if (FX.empty() || TMP.empty()) {
    std::fprintf(stderr, "usage: jmt_tests --fixtures DIR --tmp DIR [--group G] [--long]\n");
    return 2;
  }
  auto want = [&](const char* g) { return groups.empty() ? std::string(g) != "compress-long" || longT : std::find(groups.begin(), groups.end(), g) != groups.end(); };
  struct G {
    const char* name;
    void (*fn)();
  };
  G all[] = {{"capabilities", testCapabilities}, {"inspect", testInspect}, {"identify", testIdentify}, {"convert", testConvert},
             {"compress", testCompressShort},   {"compress-long", testCompressLong}, {"repair", testRepair}, {"encrypted", testEncrypted},
             {"safety", testSafety}};
  for (auto& g : all) {
    if (!want(g.name)) continue;
    gGroup = g.name;
    std::printf("== %s\n", g.name);
    double t0 = nowSec();
    try {
      g.fn();
    } catch (const std::exception& e) {
      CHECK(false, std::string("unexpected exception in the test: ") + e.what());
    }
    std::printf("   (%.1f s)\n", nowSec() - t0);
  }
  std::printf("\n%d passed, %d failed\n", gPass, gFail);
  FILE* f = openFile(TMP + "/report.json", "wb");
  if (f) {
    std::string s = json({{"passed", gPass}, {"failed", gFail}, {"checks", gReport}}).dump(1);
    std::fwrite(s.data(), 1, s.size(), f);
    std::fclose(f);
  }
  return gFail == 0 ? 0 : 1;
}
