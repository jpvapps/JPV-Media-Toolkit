// Robustness test: feeds mutated (hostile / malformed) files to every
// analysis and repair entry point. Built with AddressSanitizer +
// UndefinedBehaviorSanitizer in CI.
//
// Each input runs in its own child process, so a crash, a sanitizer report,
// a hang (120 s timeout) or a memory leak is attributed to exactly that
// input. When an input leaks, the same file is decoded again by a minimal
// FFmpeg-only routine (no project code) in a second child: if that leaks too,
// the leak is inside FFmpeg (reported as "upstream", input kept as a
// reproducer); otherwise it is an engine leak and the run fails.
//   jmt_fuzz --fixtures DIR --tmp DIR [--iterations N] [--seed S]
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/lsan_interface.h>
#define JMT_LSAN 1
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include "../core/common.h"
#include "../core/crypto.h"
#include "../core/frames.h"
#include "../core/health.h"
#include "../core/identify.h"
#include "../core/inspect.h"
#include "../core/mp4atoms.h"
#include "../core/reconstruct.h"
#include "../core/repair.h"
#include "../core/transcode.h"

using namespace jmt;

static std::vector<uint8_t> readAll(const std::string& p, size_t cap) {
  FileReader f(p);
  return f.bytes(0, (size_t)std::min<int64_t>(f.size(), (int64_t)cap));
}

static void writeAll(const std::string& p, const std::vector<uint8_t>& d) {
  FILE* f = openFile(p, "wb");
  std::fwrite(d.data(), 1, d.size(), f);
  std::fclose(f);
}

static void be32put(std::vector<uint8_t>& d, size_t o, uint32_t v) {
  if (o + 4 > d.size()) return;
  d[o] = (uint8_t)(v >> 24);
  d[o + 1] = (uint8_t)(v >> 16);
  d[o + 2] = (uint8_t)(v >> 8);
  d[o + 3] = (uint8_t)v;
}

static std::vector<uint8_t> mutate(std::vector<uint8_t> d, std::mt19937& g, std::string& what) {
  if (d.empty()) return d;
  std::uniform_int_distribution<int> kind(0, 9);
  auto pos = [&] { return std::uniform_int_distribution<size_t>(0, d.size() - 1)(g); };
  switch (kind(g)) {
    case 0: {
      int n = 1 + (int)(g() % 64);
      for (int i = 0; i < n; ++i) d[pos()] ^= (uint8_t)(1u << (g() % 8));
      what = "bit flips";
      break;
    }
    case 1: {
      size_t p = pos(), n = std::min<size_t>(d.size() - p, 1 + g() % 4096);
      for (size_t i = 0; i < n; ++i) d[p + i] = (uint8_t)g();
      what = "random block";
      break;
    }
    case 2:
      d.resize(1 + g() % d.size());
      what = "truncation";
      break;
    case 3: {
      // huge / zero / tiny sizes in every box or chunk header we can find
      static const char* tags[] = {"moov", "mdat", "trak", "stsz", "stco", "co64", "stsc", "stts", "ctts", "avcC", "hvcC", "esds", "tkhd", "mvhd",
                                   "RIFF", "data", "fmt ", "LIST", "movi", "idx1", "ftyp", "free"};
      static const uint32_t vals[] = {0, 1, 7, 8, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, 0x10000};
      for (size_t i = 4; i + 4 <= d.size(); ++i)
        for (const char* t : tags)
          if (std::memcmp(d.data() + i, t, 4) == 0 && g() % 3 == 0) {
            if (t[0] == 'R' || t[0] == 'd' || t[0] == 'f' || t[0] == 'L' || t[0] == 'm' || t[0] == 'i') be32put(d, i + 4, vals[g() % 8]);
            be32put(d, i - 4, vals[g() % 8]);
            // entry counts inside full boxes
            if (i + 12 <= d.size()) be32put(d, i + 8, vals[g() % 8]);
          }
      what = "box / chunk sizes";
      break;
    }
    case 4: {
      // extreme dimensions in sample descriptions / headers
      for (size_t i = 0; i + 40 <= d.size(); ++i)
        if (std::memcmp(d.data() + i, "avc1", 4) == 0 || std::memcmp(d.data() + i, "hvc1", 4) == 0 || std::memcmp(d.data() + i, "tkhd", 4) == 0) {
          be32put(d, i + 28, 0xFFFF0000u | (uint32_t)(g() & 0xFFFF));
          be32put(d, i + 32, 0xFFFF);
        }
      what = "huge dimensions";
      break;
    }
    case 5: {
      size_t p = pos();
      std::vector<uint8_t> ins(1 + g() % 2048);
      for (auto& b : ins) b = (uint8_t)g();
      d.insert(d.begin() + (long)p, ins.begin(), ins.end());
      what = "insertion";
      break;
    }
    case 6: {
      size_t a = pos(), b = pos();
      if (a > b) std::swap(a, b);
      d.erase(d.begin() + (long)a, d.begin() + (long)std::min(b, a + 65536));
      what = "deletion";
      break;
    }
    case 7: {
      // EBML / Matroska size fields: 0x01 FF FF FF FF FF FF FF (unknown / huge)
      for (size_t i = 0; i + 12 <= d.size(); ++i)
        if (d[i] == 0x1A && d[i + 1] == 0x45 && d[i + 2] == 0xDF && d[i + 3] == 0xA3) {
          d[i + 4] = 0x01;
          std::memset(d.data() + i + 5, 0xFF, 7);
        } else if (d[i] == 0x1F && d[i + 1] == 0x43 && d[i + 2] == 0xB6 && d[i + 3] == 0x75 && g() % 2) {
          d[i + 4] = (uint8_t)(g() | 0x01);
        }
      what = "EBML sizes";
      break;
    }
    case 8: {
      // NAL length fields inside media data
      for (int k = 0; k < 64; ++k) be32put(d, pos(), (uint32_t)g());
      what = "length fields";
      break;
    }
    default: {
      for (auto& b : d) b = 0;
      what = "all zero";
      break;
    }
  }
  return d;
}

/// FFmpeg only (no project code): open, decode every stream, free.
static void ffmpegOnlyDecode(const std::string& path) {
  AVFormatContext* ic = nullptr;
  if (avformat_open_input(&ic, path.c_str(), nullptr, nullptr) < 0) return;
  avformat_find_stream_info(ic, nullptr);
  std::vector<AVCodecContext*> d(ic->nb_streams, nullptr);
  for (unsigned i = 0; i < ic->nb_streams; ++i) {
    const AVCodec* c = avcodec_find_decoder(ic->streams[i]->codecpar->codec_id);
    if (!c) continue;
    d[i] = avcodec_alloc_context3(c);
    avcodec_parameters_to_context(d[i], ic->streams[i]->codecpar);
    if (avcodec_open2(d[i], c, nullptr) < 0) avcodec_free_context(&d[i]);
  }
  AVPacket* p = av_packet_alloc();
  AVFrame* f = av_frame_alloc();
  while (av_read_frame(ic, p) >= 0) {
    if (p->stream_index < (int)d.size() && d[p->stream_index]) {
      avcodec_send_packet(d[p->stream_index], p);
      while (avcodec_receive_frame(d[p->stream_index], f) >= 0) av_frame_unref(f);
    }
    av_packet_unref(p);
  }
  for (auto& c : d)
    if (c) {
      avcodec_send_packet(c, nullptr);
      while (avcodec_receive_frame(c, f) >= 0) av_frame_unref(f);
      avcodec_free_context(&c);
    }
  av_frame_free(&f);
  av_packet_free(&p);
  avformat_close_input(&ic);
}

static void waitJob(Job& j) {
  double pr[4];
  do {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    j.progress(pr);
  } while (pr[3] == 0);
}

/// Every entry point on one (mutated) file.
static void exercise(const std::string& p, const std::string& fx, const std::string& seed, const std::string& tmp, int it) {
  std::fprintf(stderr, "fuzz %d stage: identify\n", it);
  identifyFile(p);
  std::fprintf(stderr, "fuzz %d stage: inspect\n", it);
  inspectMedia(p, true);
  std::fprintf(stderr, "fuzz %d stage: mp4\n", it);
  mp4Report(parseMp4(p, true));
  std::fprintf(stderr, "fuzz %d stage: obfuscation\n", it);
  detectXorObfuscation(p);
  std::fprintf(stderr, "fuzz %d stage: strings\n", it);
  readableStrings(p, 0, 1 << 20, 4, 50);
  std::fprintf(stderr, "fuzz %d stage: recommend\n", it);
  recommendStrategy(p);
  std::fprintf(stderr, "fuzz %d stage: health\n", it);
  healthAnalysis(p, it % 4 != 0, nullptr, 0, 0);
  std::vector<uint8_t> rgba;
  int w = 0, h = 0;
  std::fprintf(stderr, "fuzz %d stage: frame\n", it);
  frameRGBA(p, 0.5, 160, 90, rgba, w, h, true);
  std::fprintf(stderr, "fuzz %d stage: known-pair\n", it);
  analyzeKnownPair(fx + "/" + seed, p);
  // repairs (write into tmp; must fail cleanly or produce a validated file)
  Job j("repair", [&](Job& jb) {
    std::string o = tmp + "/fuzz_out_" + std::to_string(it) + ".mkv";
    json r = runRepair(jb, {{"input", p}, {"output", o}, {"strategy", it % 3 == 0 ? "auto" : "remux"}, {"allowReencode", it % 5 == 0}});
    removeFile(o);
    return r;
  });
  std::fprintf(stderr, "fuzz %d stage: repair\n", it);
  j.start();
  waitJob(j);
  if (seed.find(".mp4") != std::string::npos && it % 4 == 1) {
    Job j2("reconstruct", [&](Job& jb) {
      std::string o = tmp + "/fuzz_rec_" + std::to_string(it) + ".mp4";
      json r = runReconstruct(jb, {{"input", p}, {"reference", fx + "/" + seed}, {"output", o}});
      removeFile(o);
      return r;
    });
  std::fprintf(stderr, "fuzz %d stage: reconstruct\n", it);
    j2.start();
    waitJob(j2);
  }
}

/// Runs fn in a child process. 0 = clean, 1 = leak, 2 = crash / sanitizer
/// error, 3 = timeout.
static int inChild(const std::function<void()>& fn, unsigned timeoutS) {
  std::fflush(stdout);
  std::fflush(stderr);
  pid_t pid = fork();
  if (pid == 0) {
    alarm(timeoutS);
    fn();
#ifdef JMT_LSAN
    if (__lsan_do_recoverable_leak_check()) _exit(41);
#endif
    _exit(0);
  }
  int st = 0;
  if (pid < 0 || waitpid(pid, &st, 0) < 0) return 2;
  if (WIFSIGNALED(st)) return WTERMSIG(st) == SIGALRM ? 3 : 2;
  int code = WEXITSTATUS(st);
  return code == 0 ? 0 : code == 41 ? 1 : 2;
}

int main(int argc, char** argv) {
  // line-buffered: logs stay complete even when a long run is interrupted
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::string fx, tmp;
  int iterations = 200;
  uint32_t seed = 12345;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--fixtures" && i + 1 < argc) fx = argv[++i];
    else if (a == "--tmp" && i + 1 < argc) tmp = argv[++i];
    else if (a == "--iterations" && i + 1 < argc) iterations = std::atoi(argv[++i]);
    else if (a == "--seed" && i + 1 < argc) seed = (uint32_t)std::atoll(argv[++i]);
  }
  if (fx.empty() || tmp.empty()) {
    std::fprintf(stderr, "usage: jmt_fuzz --fixtures DIR --tmp DIR [--iterations N] [--seed S]\n");
    return 2;
  }
#ifdef JMT_LSAN
  // leaks are checked per input in the child processes (see inChild)
  __lsan_disable();
#endif
  // small seeds keep the run fast under the sanitizers
  std::vector<std::string> seeds = {"click.mp4", "audio.mp3", "audio.wav", "audio.flac", "audio.m4a", "av.webm", "subs.srt", "cover.jpg", "vfr.mp4"};
  std::vector<std::vector<uint8_t>> data;
  for (auto& s : seeds) data.push_back(readAll(fx + "/" + s, 4 << 20));
  // short MKV / AVI / TS / MOV / HEVC excerpts made from the fixtures by truncation
  for (auto s : {"av.mkv", "av.avi", "av.ts", "av.mov", "phone_hevc_ref.mp4", "phone_nob_ref.mp4"}) {
    seeds.push_back(s);
    data.push_back(readAll(fx + "/" + s, 2 << 20));
  }
  std::mt19937 g(seed);
  int runs = 0, crashes = 0, hangs = 0, engineLeaks = 0, upstreamLeaks = 0;
  for (int it = 0; it < iterations; ++it) {
    size_t k = it % data.size();
    std::string what;
    auto m = mutate(data[k], g, what);
    std::string p = tmp + "/fuzz_input." + extensionOf(seeds[k]);
    writeAll(p, m);
    std::printf("%4d %-22s %-18s %zu bytes\n", it, seeds[k].c_str(), what.c_str(), m.size());
#ifdef JMT_LSAN
    __lsan_enable();
#endif
    int r = inChild([&] { exercise(p, fx, seeds[k], tmp, it); }, 120);
#ifdef JMT_LSAN
    __lsan_disable();
#endif
    std::string keep = tmp + "/case_" + std::to_string(it) + "_" + seeds[k];
    if (r == 2) {
      ++crashes;
      writeAll(keep, m);
      std::printf("CRASH / SANITIZER ERROR on iteration %d (%s, %s) - input kept as %s\n", it, seeds[k].c_str(), what.c_str(), keep.c_str());
    } else if (r == 3) {
      ++hangs;
      writeAll(keep, m);
      std::printf("HANG (more than 120 s) on iteration %d (%s, %s) - input kept as %s\n", it, seeds[k].c_str(), what.c_str(), keep.c_str());
    } else if (r == 1) {
      writeAll(keep, m);
#ifdef JMT_LSAN
      __lsan_enable();
#endif
      int ff = inChild([&] { ffmpegOnlyDecode(p); }, 120);
#ifdef JMT_LSAN
      __lsan_disable();
#endif
      if (ff == 1) {
        ++upstreamLeaks;
        std::printf("UPSTREAM LEAK on iteration %d (%s, %s): FFmpeg alone (no project code) leaks on this input - kept as %s\n", it, seeds[k].c_str(),
                    what.c_str(), keep.c_str());
      } else {
        ++engineLeaks;
        std::printf("ENGINE LEAK on iteration %d (%s, %s) - input kept as %s\n", it, seeds[k].c_str(), what.c_str(), keep.c_str());
      }
    }
    ++runs;
  }
  std::printf("\nrobustness: %d mutated files, %d crash / sanitizer error(s), %d hang(s), %d engine leak(s), %d upstream FFmpeg leak(s)\n", runs,
              crashes, hangs, engineLeaks, upstreamLeaks);
  return crashes || hangs || engineLeaks ? 1 : 0;
}
