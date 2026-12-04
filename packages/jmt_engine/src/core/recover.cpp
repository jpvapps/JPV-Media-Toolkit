#include "recover.h"

#include <algorithm>
#include <cmath>

#include "frames.h"
#include "health.h"
#include "identify.h"
#include "repair.h"
#include "transcode.h"

extern "C" {
#include <libavformat/avformat.h>
}

namespace jmt {

json runRecover(Job& job, const json& r) {
  const std::string in = r.value("input", std::string()), dir = r.value("outputDir", std::string());
  std::string base = r.value("baseName", std::string());
  if (!fileExists(in)) return {{"ok", false}, {"error", "The file does not exist."}};
  if (dir.empty() || !fileExists(dir)) return {{"ok", false}, {"error", "Choose an existing output folder."}};
  if (base.empty()) {
    base = fileNameOf(in);
    auto dot = base.rfind('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
  }
  std::vector<std::string> what;
  for (auto& x : r.value("export", json::array({"video", "audio"})))
    if (x.is_string()) what.push_back(x.get<std::string>());
  auto want = [&](const char* w) { return std::find(what.begin(), what.end(), w) != what.end(); };
  const std::string inSha = sha256File(in);
  job.setStage("Analysing what can be decoded");
  json health = healthAnalysis(in, false, &job, 0, 0.3);
  json segs = health.value("readableSegments", json::array());
  double total = std::max(health.value("declaredDuration", 0.0), health.value("measuredDuration", 0.0));
  json outputs = json::array(), problems = json::array();
  // unavailable sections = complement of the readable segments
  json missing = json::array();
  double cur = 0;
  for (auto& s : segs) {
    double a = s["from"], b = s["to"];
    if (a > cur + 0.5) missing.push_back({{"from", cur}, {"to", a}});
    cur = std::max(cur, b);
  }
  if (total > cur + 0.5 && !segs.empty()) missing.push_back({{"from", cur}, {"to", total}});
  double step = 0.3, span = 0.7 / std::max<size_t>(1, what.size());
  auto runSub = [&](const std::function<json()>& fn) {
    try {
      return fn();
    } catch (const Cancelled&) {
      throw;
    } catch (const std::exception& e) {
      return json{{"ok", false}, {"error", e.what()}};
    }
  };
  if (want("video")) {
    job.setStage("Recovering the readable video");
    std::string out = uniquePath(dir, base + "_recovered", "mp4");
    json res = runSub([&] {
      json rq = {{"input", in}, {"output", out}, {"strategy", "remux"}, {"allowReencode", true}};
      return runRepair(job, rq);
    });
    if (res.value("ok", false)) outputs.push_back({{"type", "video"}, {"path", res["output"]}, {"notes", res.value("notes", json::array())}});
    else problems.push_back("Video: " + res.value("error", std::string("failed")));
    step += span;
  }
  if (want("segments")) {
    job.setStage("Exporting readable segments");
    int n = 0;
    double minSeg = r.value("minSegmentSeconds", 1.0);
    for (auto& s : segs) {
      double a = s["from"], b = s["to"];
      if (b - a < minSeg) continue;
      std::string out = uniquePath(dir, base + "_recovered", "mp4", true);
      json res = runSub([&] {
        json rq = {{"input", in}, {"output", out}, {"tolerantInput", true}, {"allowDecodeErrors", true}, {"range", {{"from", a}, {"to", b}}},
                   {"video", {{"mode", "encode"}, {"codec", "h264"}, {"quality", "high"}}}, {"audio", {{"mode", "encode"}, {"codec", "aac"}, {"bitrateKbps", 192}}}};
        return runTranscode(job, rq);
      });
      if (res.value("ok", false)) outputs.push_back({{"type", "segment"}, {"path", out}, {"from", a}, {"to", b}});
      else problems.push_back("Segment " + std::to_string(++n) + ": " + res.value("error", std::string("failed")));
    }
    if (segs.empty()) problems.push_back("No readable video segment was found.");
    step += span;
  }
  if (want("audio")) {
    job.setStage("Recovering the audio");
    std::string fmt = r.value("audioFormat", std::string("wav"));
    std::string codec = fmt == "wav" ? "pcm_s16le" : fmt == "flac" ? "flac" : fmt == "mp3" ? "mp3" : "aac";
    std::string out = uniquePath(dir, base + "_audio", fmt);
    json res = runSub([&] {
      json rq = {{"input", in}, {"output", out}, {"tolerantInput", true}, {"allowDecodeErrors", true}, {"video", {{"mode", "drop"}}},
                 {"audio", {{"mode", "encode"}, {"codec", codec}, {"bitrateKbps", 192}}}};
      return runTranscode(job, rq);
    });
    if (res.value("ok", false)) outputs.push_back({{"type", "audio"}, {"path", out}});
    else problems.push_back("Audio: " + res.value("error", std::string("failed")));
    step += span;
  }
  if (want("frames")) {
    job.setStage("Exporting frames");
    json fr = r.value("frames", json::object());
    json res = runSub([&] {
      json rq = {{"input", in}, {"outputDir", dir}, {"prefix", base + "_frame"}, {"format", fr.value("format", std::string("jpg"))},
                 {"interval", fr.value("interval", 1.0)}, {"maxFrames", fr.value("maxFrames", 300)}, {"tolerant", true}};
      return runExportFrames(job, rq);
    });
    if (res.value("ok", false)) outputs.push_back({{"type", "frames"}, {"count", res["files"].size()}, {"files", res["files"]}});
    else problems.push_back("Frames: " + res.value("error", std::string("failed")));
  }
  if (want("thumbnails")) {
    json res = exportEmbeddedImages(job, in, dir, base);
    for (auto& f : res["files"]) outputs.push_back({{"type", "image"}, {"path", f["path"]}, {"source", f["source"]}});
  }
  json result = {{"ok", !outputs.empty()}, {"outputs", outputs}, {"problems", problems}, {"readableSegments", segs}, {"unavailableSections", missing},
                 {"health", {{"verdict", health["verdict"]}, {"verdictText", health["verdictText"]}}}};
  result["note"] = "Only content that decodes was exported. Missing sections were not filled in or reconstructed.";
  if (outputs.empty()) result["error"] = "Nothing readable could be recovered.";
  result["originalUnchanged"] = sha256File(in) == inSha;
  return result;
}

json runDecoderReport(Job& job, const json& r) {
  const std::string in = r.value("input", std::string());
  if (!fileExists(in)) return {{"ok", false}, {"error", "The file does not exist."}};
  job.setStage("Identifying");
  json id = identifyFile(in);
  job.setProgress(0.2);
  job.setStage("Decoding");
  json h = healthAnalysis(in, r.value("quick", false), &job, 0.2, 0.75);
  auto status = [](bool ok, const std::string& yes, const std::string& no) { return json{{"ok", ok}, {"text", ok ? yes : no}}; };
  bool container = h.contains("container");
  int64_t vFrames = 0, aFrames = 0, vErr = 0, aErr = 0;
  bool hasV = false, hasA = false, tsOk = true;
  for (auto& s : h.value("streams", json::array())) {
    if (s["type"] == "video") {
      hasV = true;
      vFrames += s["decodedFrames"].get<int64_t>();
      vErr += s["decodeErrors"].get<int64_t>();
    } else {
      hasA = true;
      aFrames += s["decodedFrames"].get<int64_t>();
      aErr += s["decodeErrors"].get<int64_t>();
    }
    if (s["timestampsBackwards"].get<int64_t>() > 0 || !s["gaps"].empty()) tsOk = false;
  }
  json rep;
  rep["container"] = status(container, "Readable (" + h.value("container", std::string()) + ")" + (h.value("tolerantOpen", false) ? " with error tolerance" : ""),
                            "Not readable as a media container");
  rep["video"] = !hasV ? json{{"ok", false}, {"text", "No video stream found"}}
                       : status(vFrames > 0, std::to_string(vFrames) + " frames decoded" + (vErr ? ", " + std::to_string(vErr) + " with errors" : ""),
                                "The video stream cannot be decoded");
  rep["audio"] = !hasA ? json{{"ok", false}, {"text", "No audio stream found"}}
                       : status(aFrames > 0, std::to_string(aFrames) + " audio frames decoded" + (aErr ? ", " + std::to_string(aErr) + " with errors" : ""),
                                "The audio stream cannot be decoded");
  rep["timestamps"] = container ? status(tsOk, "Valid and continuous", "Gaps or backwards timestamps found (a container rebuild usually fixes them)")
                                : json{{"ok", false}, {"text", "Unknown (container unreadable)"}};
  rep["framesRecoverable"] = status(vFrames > 0, "Yes - decoded frames can be previewed and exported", "No decodable frames");
  rep["note"] = "Decoding turns compressed data into pictures and sound. It is not decryption: encrypted data cannot be decoded without its key.";
  job.setProgress(1);
  return {{"ok", true}, {"identification", id}, {"report", rep}, {"health", h}, {"canConvertToMp4", vFrames > 0 || aFrames > 0}};
}

}  // namespace jmt
