// FFmpeg-based media access: probing, video frames at a time, images, audio.
#pragma once
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "model.h"

struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;
struct SwrContext;
struct AVBufferRef;

namespace ve {

/// 8-bit RGBA image, straight (non-premultiplied) alpha.
struct Image {
  int w = 0, h = 0;
  std::vector<uint8_t> px;
  Image() = default;
  Image(int W, int H) : w(W), h(H), px((size_t)W * H * 4, 0) {}
  uint8_t* row(int y) { return px.data() + (size_t)y * w * 4; }
  const uint8_t* row(int y) const { return px.data() + (size_t)y * w * 4; }
};
using ImagePtr = std::shared_ptr<const Image>;

/// Result of probing a media file (also returned to Dart as JSON).
struct MediaInfo {
  bool ok = false;
  std::string error;
  double duration = 0;
  bool hasVideo = false, isImage = false, hasAudio = false;
  int width = 0, height = 0, rotation = 0;  // rotation: display rotation in degrees (0/90/180/270)
  Rational fps{0, 1}, avgFps{0, 1};
  bool variableFrameRate = false;
  std::string videoCodec, audioCodec, container;
  int audioStream = -1, audioChannels = 0, audioRate = 0;
  int64_t bitRate = 0, fileSize = 0;
  int videoKeyframeInterval = 0;  // frames between keyframes, if known (0 = unknown)
  json toJson() const;
};

MediaInfo probeMedia(const std::string& path);

/// Global switch for hardware decoding (D3D11VA / DXVA2 on Windows,
/// MediaCodec on Android, VAAPI on Linux). Falls back to software silently.
void setHardwareDecoding(bool on);
bool hardwareDecodingEnabled();

/// Decodes video (or a still image) and returns frames scaled to fit inside
/// maxW x maxH (aspect preserved, display rotation applied). Not thread-safe:
/// one reader per thread / pipeline.
class VideoReader {
 public:
  VideoReader() = default;
  ~VideoReader();
  bool open(const std::string& path, int maxW, int maxH, std::string& err);
  /// Frame shown at source time t (seconds). Returns nullptr at hard errors.
  ImagePtr frameAt(double t);
  const MediaInfo& info() const { return info_; }
  bool usingHardware() const { return hw_; }
  int outW() const { return ow_; }
  int outH() const { return oh_; }

 private:
  bool decodeNext();  // decodes one frame into cur_; false at EOF/error
  void seekTo(double t);
  ImagePtr convert(AVFrame* f);
  void close();

  MediaInfo info_;
  AVFormatContext* fmt_ = nullptr;
  AVCodecContext* dec_ = nullptr;
  AVBufferRef* hwDevice_ = nullptr;
  SwsContext* sws_ = nullptr;
  AVFrame* frame_ = nullptr;
  AVFrame* swFrame_ = nullptr;
  AVPacket* pkt_ = nullptr;
  int stream_ = -1;
  bool hw_ = false;
  int ow_ = 0, oh_ = 0, maxW_ = 0, maxH_ = 0;
  double tb_ = 0;  // stream time base
  double startTime_ = 0;
  bool eof_ = false;
  // current decoded frame and its presentation interval
  ImagePtr cur_;
  double curPts_ = -1e9, nextPts_ = -1e9;
  ImagePtr pending_;
  double pendingPts_ = -1e9;
  bool hasPending_ = false;
  ImagePtr still_;  // images: decoded once
};

/// Streaming audio decoder: float interleaved stereo at a fixed sample rate.
class AudioReader {
 public:
  ~AudioReader();
  bool open(const std::string& path, int streamIndex, int sampleRate, std::string& err);
  /// Positions at source time t (seconds, may be negative: silence first).
  void seek(double t);
  /// Reads `frames` stereo frames; returns frames written (zero-padded at EOF).
  int read(float* out, int frames);
  double position() const { return pos_; }
  const MediaInfo& info() const { return info_; }

 private:
  bool decodeMore();
  void close();
  MediaInfo info_;
  AVFormatContext* fmt_ = nullptr;
  AVCodecContext* dec_ = nullptr;
  SwrContext* swr_ = nullptr;
  AVFrame* frame_ = nullptr;
  AVPacket* pkt_ = nullptr;
  int stream_ = -1, rate_ = 48000;
  double tb_ = 0, startTime_ = 0;
  std::vector<float> fifo_;   // decoded, not yet consumed samples (stereo)
  size_t fifoPos_ = 0;
  double fifoTime_ = 0;       // source time of fifo_[fifoPos_]
  double pos_ = 0;
  double silence_ = 0;        // pending leading silence (negative seek)
  bool eof_ = false;
};

/// Decodes a whole audio stream to mono float at `rate` (analysis, sync,
/// waveforms). Streams through the file; maxSeconds limits memory.
bool decodeMono(const std::string& path, int streamIndex, int rate, double maxSeconds, std::vector<float>& out,
                std::string& err);

/// Waveform peaks: for each bucket (1/peaksPerSecond s) a min / max pair as
/// int8. Written to `outFile` (raw), returns JSON {buckets, peaksPerSecond, duration}.
json computeWaveform(const std::string& path, int streamIndex, int peaksPerSecond, const std::string& outFile);

/// A small pool of readers keyed by path (one per pipeline thread).
class ReaderPool {
 public:
  explicit ReaderPool(int maxW, int maxH, size_t capacity = 8) : maxW_(maxW), maxH_(maxH), cap_(capacity) {}
  VideoReader* video(const std::string& path);
  void setSize(int maxW, int maxH);
  void clear() { readers_.clear(); }

 private:
  struct Entry {
    std::string path;
    std::unique_ptr<VideoReader> r;
  };
  std::list<Entry> readers_;  // most recent first
  int maxW_, maxH_;
  size_t cap_;
};

}  // namespace ve
