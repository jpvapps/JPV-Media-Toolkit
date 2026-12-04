#include "common.h"

#include <chrono>
#include <cstring>
#include <filesystem>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/log.h>
#include <libavutil/sha.h>
}

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace jmt {

// FFmpeg logs only real errors (no encoder chatter in the application console)
static const int gLogInit = [] {
  av_log_set_level(AV_LOG_ERROR);
  return 0;
}();

std::string averr(int e) {
  char b[256];
  av_strerror(e, b, sizeof b);
  return b;
}

double nowSec() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static fs::path u8path(const std::string& s) {
#if defined(__cpp_char8_t)
  return fs::path(std::u8string(s.begin(), s.end()));
#else
  return fs::u8path(s);
#endif
}

static std::string u8str(const fs::path& p) {
#if defined(__cpp_char8_t)
  auto u = p.u8string();
  return std::string(u.begin(), u.end());
#else
  return p.u8string();
#endif
}

FILE* openFile(const std::string& path, const char* mode) {
#ifdef _WIN32
  int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
  std::wstring w(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
  int m = MultiByteToWideChar(CP_UTF8, 0, mode, -1, nullptr, 0);
  std::wstring wm(m, 0);
  MultiByteToWideChar(CP_UTF8, 0, mode, -1, wm.data(), m);
  return _wfopen(w.c_str(), wm.c_str());
#else
  return std::fopen(path.c_str(), mode);
#endif
}

bool fileExists(const std::string& path) {
  std::error_code ec;
  return fs::exists(u8path(path), ec);
}

int64_t fileSize(const std::string& path) {
  std::error_code ec;
  auto s = fs::file_size(u8path(path), ec);
  return ec ? -1 : (int64_t)s;
}

bool removeFile(const std::string& path) {
  std::error_code ec;
  return fs::remove(u8path(path), ec);
}

bool renameFile(const std::string& from, const std::string& to) {
  std::error_code ec;
  fs::rename(u8path(from), u8path(to), ec);
  return !ec;
}

bool sameFile(const std::string& a, const std::string& b) {
  std::error_code ec;
  if (!fs::exists(u8path(a), ec) || !fs::exists(u8path(b), ec)) return false;
  return fs::equivalent(u8path(a), u8path(b), ec);
}

std::string extensionOf(const std::string& path) {
  std::string e = u8str(u8path(path).extension());
  if (!e.empty() && e[0] == '.') e.erase(0, 1);
  for (auto& c : e) c = (char)std::tolower((unsigned char)c);
  return e;
}

std::string fileNameOf(const std::string& path) { return u8str(u8path(path).filename()); }
std::string dirOf(const std::string& path) { return u8str(u8path(path).parent_path()); }

int64_t freeSpace(const std::string& dir) {
  std::error_code ec;
  auto s = fs::space(u8path(dir.empty() ? "." : dir), ec);
  return ec ? -1 : (int64_t)s.available;
}

// ---------------------------------------------------------------- FileReader
FileReader::FileReader(const std::string& path) {
  f_ = openFile(path, "rb");
  if (!f_) return;
#ifdef _WIN32
  _fseeki64(f_, 0, SEEK_END);
  size_ = _ftelli64(f_);
#else
  fseeko(f_, 0, SEEK_END);
  size_ = ftello(f_);
#endif
  pos_ = -1;
}

FileReader::~FileReader() {
  if (f_) std::fclose(f_);
}

size_t FileReader::read(int64_t off, void* dst, size_t n) {
  if (!f_ || off < 0 || off >= size_) return 0;
  if ((int64_t)n > size_ - off) n = (size_t)(size_ - off);
  if (pos_ != off) {
#ifdef _WIN32
    if (_fseeki64(f_, off, SEEK_SET) != 0) return 0;
#else
    if (fseeko(f_, off, SEEK_SET) != 0) return 0;
#endif
  }
  size_t r = std::fread(dst, 1, n, f_);
  pos_ = off + (int64_t)r;
  return r;
}

std::vector<uint8_t> FileReader::bytes(int64_t off, size_t n) {
  std::vector<uint8_t> v(n);
  v.resize(read(off, v.data(), n));
  return v;
}

uint32_t FileReader::be32(int64_t off) {
  uint8_t b[4] = {0, 0, 0, 0};
  if (read(off, b, 4) != 4) return 0;
  return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

uint64_t FileReader::be64(int64_t off) { return (uint64_t)be32(off) << 32 | be32(off + 4); }

// ---------------------------------------------------------------- hashing
std::string sha256Hex(const uint8_t* d, size_t n) {
  struct AVSHA* s = av_sha_alloc();
  av_sha_init(s, 256);
  av_sha_update(s, d, (unsigned)n);
  uint8_t out[32];
  av_sha_final(s, out);
  av_free(s);
  char hex[65];
  for (int i = 0; i < 32; ++i) std::snprintf(hex + 2 * i, 3, "%02x", out[i]);
  return hex;
}

std::string sha256File(const std::string& path, const std::atomic<bool>* cancel) {
  FILE* f = openFile(path, "rb");
  if (!f) return "";
  struct AVSHA* s = av_sha_alloc();
  av_sha_init(s, 256);
  std::vector<uint8_t> buf(1 << 20);
  size_t n;
  while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) {
    av_sha_update(s, buf.data(), (unsigned)n);
    if (cancel && *cancel) {
      std::fclose(f);
      av_free(s);
      return "";
    }
  }
  std::fclose(f);
  uint8_t out[32];
  av_sha_final(s, out);
  av_free(s);
  char hex[65];
  for (int i = 0; i < 32; ++i) std::snprintf(hex + 2 * i, 3, "%02x", out[i]);
  return hex;
}

std::string checkOutputPath(const std::string& in, const std::string& out) {
  if (out.empty()) return "No output file name.";
  if (!in.empty() && (in == out || sameFile(in, out))) return "The output would overwrite the original file - refused.";
  if (fileExists(out)) return "The output file already exists - it is never overwritten. Choose another name.";
  std::string d = dirOf(out);
  if (!d.empty() && !fileExists(d)) return "The output folder does not exist: " + d;
  return "";
}

// ---------------------------------------------------------------- Job
Job::Job(std::string kind, Fn fn) : kind_(std::move(kind)), fn_(std::move(fn)) {}

Job::~Job() {
  cancel_ = true;
  if (th_.joinable()) th_.join();
}

void Job::start() {
  started_ = nowSec();
  th_ = std::thread([this] { run(); });
}

void Job::run() {
  json r;
  try {
    r = fn_(*this);
  } catch (const Cancelled&) {
    r = {{"ok", false}, {"cancelled", true}, {"error", "Cancelled"}};
  } catch (const std::exception& e) {
    r = {{"ok", false}, {"error", std::string("Internal error: ") + e.what()}};
  }
  {
    std::lock_guard<std::mutex> g(m_);
    if (!r.contains("notes") && !notes_.empty()) r["notes"] = notes_;
    else if (r.contains("notes") && r["notes"].is_array())
      for (auto& n : notes_) r["notes"].push_back(n);
    r["elapsed"] = nowSec() - started_;
    result_ = r;
  }
  prog_ = 1;
  bool cancelled = r.value("cancelled", false) || cancel_;
  state_ = cancelled ? 3 : r.value("ok", false) ? 1 : 2;
}

void Job::progress(double out[4]) {
  double p = prog_, el = started_ > 0 ? nowSec() - started_ : 0;
  out[0] = p;
  out[1] = el;
  out[2] = p > 0.02 && state_ == 0 ? el / p - el : -1;
  out[3] = state_;
}

json Job::status() {
  std::lock_guard<std::mutex> g(m_);
  return status_;
}

json Job::result() {
  std::lock_guard<std::mutex> g(m_);
  return state_ == 0 ? json() : result_;
}

void Job::setStage(const std::string& s, const json& extra) {
  std::lock_guard<std::mutex> g(m_);
  status_ = extra.is_object() ? extra : json::object();
  status_["stage"] = s;
}

void Job::note(const std::string& s) {
  std::lock_guard<std::mutex> g(m_);
  notes_.push_back(s);
}

// ---------------------------------------------------------------- FFmpeg input
const char* const kLocalProtocols = "file";

bool isListDemuxer(const AVFormatContext* f) {
  if (!f || !f->iformat || !f->iformat->name) return false;
  static const char* lists[] = {"hls", "concat", "dash", "ffconcat", "tee", "mpl2", "imf", "smil"};
  for (const char* n : lists)
    if (std::strcmp(f->iformat->name, n) == 0) return true;
  return false;
}

int openInput(const std::string& path, AVFormatContext** fmt, std::string& err, bool tolerant, const char* forceFormat,
              int64_t probeSize) {
  *fmt = nullptr;
  AVDictionary* o = nullptr;
  const AVInputFormat* ifmt = forceFormat ? av_find_input_format(forceFormat) : nullptr;
  if (tolerant) {
    av_dict_set(&o, "fflags", "+genpts+igndts+discardcorrupt", 0);
    av_dict_set(&o, "err_detect", "ignore_err", 0);
  }
  // offline by design: only local files, also for playlists / lists that
  // reference other inputs (HLS, concat...). The Windows FFmpeg build has
  // network protocols compiled in; this keeps the engine from using them.
  av_dict_set(&o, "protocol_whitelist", kLocalProtocols, 0);
  if (probeSize > 0) {
    av_dict_set_int(&o, "probesize", probeSize, 0);
    av_dict_set_int(&o, "analyzeduration", probeSize * 4, 0);
  }
  int r = avformat_open_input(fmt, path.c_str(), ifmt, &o);
  av_dict_free(&o);
  if (r < 0) {
    err = "The file cannot be opened as media (" + averr(r) + ").";
    return r;
  }
  r = avformat_find_stream_info(*fmt, nullptr);
  if (r < 0) {
    err = "The media streams cannot be read (" + averr(r) + ").";
    avformat_close_input(fmt);
    return r;
  }
  return 0;
}

}  // namespace jmt
