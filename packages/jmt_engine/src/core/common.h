// JPV Media Toolkit native engine - shared helpers.
// New code for JPV Media Toolkit 1.0.0 (namespace jmt). Reused Video Editor
// code lives in ../reused (namespace ve) and is listed in docs/REUSE.md.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../third_party/nlohmann/json.hpp"

struct AVFormatContext;

namespace jmt {

using json = nlohmann::json;

std::string averr(int e);
double nowSec();

// ---------------------------------------------------------------- files
// All paths are UTF-8 (Windows: converted to wide characters internally).
FILE* openFile(const std::string& path, const char* mode);
bool fileExists(const std::string& path);
int64_t fileSize(const std::string& path);
bool removeFile(const std::string& path);
bool renameFile(const std::string& from, const std::string& to);
/// Same file? (compares canonical paths; false when one does not exist)
bool sameFile(const std::string& a, const std::string& b);
std::string extensionOf(const std::string& path);  // lower case, without dot
std::string fileNameOf(const std::string& path);
std::string dirOf(const std::string& path);
int64_t freeSpace(const std::string& dir);  // bytes, -1 unknown

/// Random-access read-only view of a file, bounded reads only (never loads
/// whole files; safe for multi-gigabyte inputs).
class FileReader {
 public:
  explicit FileReader(const std::string& path);
  ~FileReader();
  bool ok() const { return f_ != nullptr; }
  int64_t size() const { return size_; }
  /// Reads up to n bytes at offset; returns bytes read.
  size_t read(int64_t off, void* dst, size_t n);
  std::vector<uint8_t> bytes(int64_t off, size_t n);
  uint32_t be32(int64_t off);
  uint64_t be64(int64_t off);

 private:
  FILE* f_ = nullptr;
  int64_t size_ = 0;
  int64_t pos_ = -1;
};

/// SHA-256 of a whole file (streamed). Empty string on error.
std::string sha256File(const std::string& path, const std::atomic<bool>* cancel = nullptr);
std::string sha256Hex(const uint8_t* d, size_t n);

/// Output protection: refuses when `out` is the input, exists already, or
/// sits next to nothing writable. Returns an error message or "".
std::string checkOutputPath(const std::string& in, const std::string& out);

// ---------------------------------------------------------------- jobs
/// Background job with progress / cancel / status / result, used by every
/// long operation (conversion, health check, repair, recovery, decryption).
class Job {
 public:
  using Fn = std::function<json(Job&)>;
  Job(std::string kind, Fn fn);
  ~Job();
  void start();
  void cancel() { cancel_ = true; }
  bool cancelled() const { return cancel_; }
  /// progress 0..1, elapsed s, eta s (-1 unknown), state (0 running, 1 done, 2 failed, 3 cancelled)
  void progress(double out[4]);
  json status();
  json result();
  // called from the worker
  void setProgress(double p) { prog_ = p < 0 ? 0 : p > 1 ? 1 : p; }
  void setStage(const std::string& s, const json& extra = json::object());
  void note(const std::string& s);
  const std::string& kind() const { return kind_; }

 private:
  void run();
  std::string kind_;
  Fn fn_;
  std::thread th_;
  std::atomic<bool> cancel_{false};
  std::atomic<double> prog_{0};
  std::atomic<int> state_{0};
  double started_ = 0;
  std::mutex m_;
  json result_;
  json status_ = {{"stage", "Preparing"}};
  json notes_ = json::array();
};

/// Thrown inside a job when the user cancels.
struct Cancelled {};

// ---------------------------------------------------------------- FFmpeg
/// Opens an input with error-tolerant options when `tolerant` (damaged files).
/// FFmpeg protocols allowed for inputs: local files only (no network, ever).
extern const char* const kLocalProtocols;
/// Playlist / list formats that reference other inputs (HLS, concat, DASH...).
bool isListDemuxer(const AVFormatContext* f);

int openInput(const std::string& path, AVFormatContext** fmt, std::string& err, bool tolerant = false,
              const char* forceFormat = nullptr, int64_t probeSize = 0);

}  // namespace jmt
