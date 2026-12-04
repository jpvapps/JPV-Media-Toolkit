#include "jmt_api.h"

extern "C" {
#include <libavcodec/version.h>
#include <libavformat/avformat.h>
#include <libavformat/version.h>
#include <libavutil/version.h>
}

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#if defined(__ANDROID__)
#include <jni.h>
extern "C" {
#include <libavcodec/jni.h>
}
#endif

#include "core/capabilities.h"
#include "core/common.h"
#include "core/crypto.h"
#include "core/frames.h"
#include "core/health.h"
#include "core/identify.h"
#include "core/inspect.h"
#include "core/mp4atoms.h"
#include "core/reconstruct.h"
#include "core/recover.h"
#include "core/repair.h"
#include "core/transcode.h"
#include "reused/media.h"
#ifdef JMT_WITH_PLAYER
#include "reused/player.h"
#endif

using jmt::json;

#if defined(__ANDROID__)
// Loaded through System.loadLibrary by the plugin's Kotlin class (as in JPV
// Video Editor): gives FFmpeg the Java VM so MediaCodec can be used.
extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
  av_jni_set_java_vm(vm, nullptr);
  return JNI_VERSION_1_6;
}
#endif

static char* dup(const std::string& s) {
  char* p = (char*)std::malloc(s.size() + 1);
  std::memcpy(p, s.c_str(), s.size() + 1);
  return p;
}
static char* dupJson(const json& j) { return dup(j.dump(-1, ' ', false, json::error_handler_t::replace)); }
static std::string str(const char* s) { return s ? s : ""; }
static json parse(const char* s) {
  try {
    return json::parse(str(s));
  } catch (...) {
    return json::object();
  }
}

template <typename F>
static char* guarded(F f) {
  try {
    return dupJson(f());
  } catch (const std::exception& e) {
    return dupJson({{"ok", false}, {"error", std::string("Internal error: ") + e.what()}});
  }
}

extern "C" {

JMT_API const char* jmt_version(void) {
  static const std::string v = std::string("jmt_engine 1.0.0 (libavcodec ") + AV_STRINGIFY(LIBAVCODEC_VERSION) +
                              ", libavformat " + AV_STRINGIFY(LIBAVFORMAT_VERSION) + ", libavutil " + AV_STRINGIFY(LIBAVUTIL_VERSION) + ")";
  return v.c_str();
}
JMT_API int jmt_api_version(void) { return JMT_API_VERSION; }
JMT_API void jmt_free_string(char* s) { std::free(s); }
JMT_API void jmt_set_hw_decoding(int on) { ve::setHardwareDecoding(on != 0); }

JMT_API char* jmt_capabilities(int probe) { return guarded([&] { return jmt::capabilities(probe != 0); }); }
JMT_API char* jmt_inspect(const char* path) { return guarded([&] { return jmt::inspectMedia(str(path), true); }); }
JMT_API char* jmt_identify(const char* path) { return guarded([&] { return jmt::identifyFile(str(path), nullptr); }); }
JMT_API char* jmt_mp4_structure(const char* path) {
  return guarded([&] { return jmt::mp4Report(jmt::parseMp4(str(path), true), 8); });
}
JMT_API char* jmt_plan(const char* req) { return guarded([&] { return jmt::planConversion(parse(req)); }); }
JMT_API char* jmt_analyze_video(const char* path, int samples) { return guarded([&] { return jmt::analyzeVideo(str(path), samples, nullptr); }); }
JMT_API char* jmt_recommend_repair(const char* path) { return guarded([&] { return jmt::recommendStrategy(str(path)); }); }
JMT_API char* jmt_compare_reference(const char* d, const char* r) { return guarded([&] { return jmt::compareReference(str(d), str(r)); }); }
JMT_API char* jmt_known_pair(const char* o, const char* e) { return guarded([&] { return jmt::analyzeKnownPair(str(o), str(e)); }); }
JMT_API char* jmt_strings(const char* path, int64_t off, int64_t len, int minLen, int maxCount) {
  return guarded([&] { return json{{"strings", jmt::readableStrings(str(path), off, len, minLen, maxCount)}}; });
}
JMT_API char* jmt_xor_check(const char* path) { return guarded([&] { return jmt::detectXorObfuscation(str(path)); }); }

JMT_API int jmt_frame(const char* path, double t, int maxW, int maxH, int tolerant, uint8_t* out, int cap, int* w, int* h, double* actualT) {
  try {
    std::vector<uint8_t> buf;
    int W = 0, H = 0;
    double at = -1;
    int r = jmt::frameRGBA(str(path), t, maxW, maxH, buf, W, H, tolerant != 0, &at);
    if (r != 0) return r;
    if ((int)buf.size() > cap) return -3;
    std::memcpy(out, buf.data(), buf.size());
    *w = W;
    *h = H;
    if (actualT) *actualT = at;
    return 0;
  } catch (...) {
    return -4;
  }
}

JMT_API char* jmt_frame_step(const char* path, double t, int dir) { return guarded([&] { return jmt::frameStep(str(path), t, dir); }); }

// ---------------------------------------------------------------- jobs
JMT_API void* jmt_job_start(const char* kindC, const char* reqC) {
  std::string kind = str(kindC);
  json req = parse(reqC);
  jmt::Job::Fn fn;
  if (kind == "convert") fn = [req](jmt::Job& j) { return jmt::runTranscode(j, req); };
  else if (kind == "health") fn = [req](jmt::Job& j) { return jmt::runHealthCheck(j, req); };
  else if (kind == "repair") fn = [req](jmt::Job& j) { return jmt::runRepair(j, req); };
  else if (kind == "reconstruct") fn = [req](jmt::Job& j) { return jmt::runReconstruct(j, req); };
  else if (kind == "recover") fn = [req](jmt::Job& j) { return jmt::runRecover(j, req); };
  else if (kind == "decoder") fn = [req](jmt::Job& j) { return jmt::runDecoderReport(j, req); };
  else if (kind == "frames") fn = [req](jmt::Job& j) { return jmt::runExportFrames(j, req); };
  else if (kind == "investigate") fn = [req](jmt::Job& j) { return jmt::runInvestigation(j, req); };
  else if (kind == "decrypt") {
    // the request (with the key / password) is moved into the job and wiped there
    auto holder = std::make_shared<json>(std::move(req));
    fn = [holder](jmt::Job& j) {
      json r = std::move(*holder);
      return jmt::runDecrypt(j, std::move(r));
    };
  } else if (kind == "hash") {
    fn = [req](jmt::Job& j) {
      j.setStage("Calculating SHA-256");
      std::string p = req.value("input", std::string());
      std::atomic<bool> c{false};
      std::string h = jmt::sha256File(p, nullptr);
      if (h.empty()) return json{{"ok", false}, {"error", "Cannot read the file."}};
      return json{{"ok", true}, {"sha256", h}, {"bytes", jmt::fileSize(p)}};
    };
  } else if (kind == "validate") {
    fn = [req](jmt::Job& j) {
      json v = jmt::validateOutput(req.value("input", std::string()), req.value("expect", json::object()), &j, 0, 1);
      v["ok"] = v.value("ok", false);
      return v;
    };
  } else {
    return nullptr;
  }
  auto* job = new jmt::Job(kind, fn);
  job->start();
  return job;
}

JMT_API void jmt_job_progress(void* j, double* out4) {
  if (j) ((jmt::Job*)j)->progress(out4);
}
JMT_API char* jmt_job_status(void* j) { return j ? dupJson(((jmt::Job*)j)->status()) : nullptr; }
JMT_API char* jmt_job_result(void* j) {
  if (!j) return nullptr;
  json r = ((jmt::Job*)j)->result();
  return r.is_null() ? nullptr : dupJson(r);
}
JMT_API void jmt_job_cancel(void* j) {
  if (j) ((jmt::Job*)j)->cancel();
}
JMT_API void jmt_job_free(void* j) { delete (jmt::Job*)j; }

// ---------------------------------------------------------------- player
#ifdef JMT_WITH_PLAYER
JMT_API void* jmt_player_create(void) { return new ve::Player(); }
JMT_API void jmt_player_destroy(void* p) { delete (ve::Player*)p; }
JMT_API char* jmt_player_open(void* p, const char* mediaJson) {
  try {
    json m = parse(mediaJson);
    std::string path = m.value("path", std::string());
    // the reused Video Editor player opens files without a protocol
    // restriction: check here that this is a local media file and not a
    // playlist / list that could reference network or other inputs
    {
      AVFormatContext* f = nullptr;
      std::string err;
      if (jmt::openInput(path, &f, err) < 0) return dupJson({{"ok", false}, {"error", err}});
      bool list = jmt::isListDemuxer(f);
      avformat_close_input(&f);
      if (list) return dupJson({{"ok", false}, {"error", "Playlists and file lists are not played; open the media files themselves."}});
    }
    double dur = std::max(0.04, m.value("duration", 0.0));
    bool video = m.value("hasVideo", true);
    json clip = {{"type", video ? "video" : "audio"}, {"media", path}, {"start", 0.0}, {"in", 0.0}, {"out", dur}, {"mediaDuration", dur}};
    if (m.contains("audioStream")) clip["audioStream"] = m["audioStream"];
    json proj = {{"width", std::max(16, m.value("width", 1280))}, {"height", std::max(16, m.value("height", 720))},
                 {"fps", {{"num", 30}, {"den", 1}}}, {"limiter", false},
                 {"tracks", json::array({{{"id", "t1"}, {"kind", video ? "video" : "audio"}, {"clips", json::array({clip})}}})}};
    ((ve::Player*)p)->setProject(ve::parseProject(proj));
    return nullptr;
  } catch (const std::exception& e) {
    return dupJson({{"ok", false}, {"error", e.what()}});
  }
}
JMT_API void jmt_player_set_preview_size(void* p, int w, int h) { ((ve::Player*)p)->setPreviewSize(w, h); }
JMT_API void jmt_player_play(void* p) { ((ve::Player*)p)->play(); }
JMT_API void jmt_player_pause(void* p) { ((ve::Player*)p)->pause(); }
JMT_API void jmt_player_seek(void* p, double t) { ((ve::Player*)p)->seek(t); }
JMT_API void jmt_player_set_volume(void* p, double v) { ((ve::Player*)p)->setVolume(v); }
JMT_API void jmt_player_state(void* p, double* out9) { ((ve::Player*)p)->state(out9); }
JMT_API int64_t jmt_player_frame(void* p, uint8_t* out, int cap, int* w, int* h) { return ((ve::Player*)p)->frame(out, cap, w, h); }
#else
JMT_API void* jmt_player_create(void) { return nullptr; }
JMT_API void jmt_player_destroy(void*) {}
JMT_API char* jmt_player_open(void*, const char*) { return dupJson({{"ok", false}, {"error", "Preview player not built"}}); }
JMT_API void jmt_player_set_preview_size(void*, int, int) {}
JMT_API void jmt_player_play(void*) {}
JMT_API void jmt_player_pause(void*) {}
JMT_API void jmt_player_seek(void*, double) {}
JMT_API void jmt_player_set_volume(void*, double) {}
JMT_API void jmt_player_state(void*, double* o) {
  for (int i = 0; i < 9; ++i) o[i] = 0;
}
JMT_API int64_t jmt_player_frame(void*, uint8_t*, int, int*, int*) { return -1; }
#endif

}  // extern "C"
