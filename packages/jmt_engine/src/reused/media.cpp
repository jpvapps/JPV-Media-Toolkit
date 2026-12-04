#include "media.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace ve {

static std::atomic<bool> gHw{true};

// FFmpeg logs only real errors (no encoder chatter in the app's console)
static const int gLogInit = [] {
  av_log_set_level(AV_LOG_ERROR);
  return 0;
}();
void setHardwareDecoding(bool on) { gHw = on; }
bool hardwareDecodingEnabled() { return gHw; }

static std::string averr(int e) {
  char b[256];
  av_strerror(e, b, sizeof b);
  return b;
}

json MediaInfo::toJson() const {
  json j;
  j["ok"] = ok;
  if (!ok) j["error"] = error;
  j["duration"] = duration;
  j["hasVideo"] = hasVideo;
  j["isImage"] = isImage;
  j["hasAudio"] = hasAudio;
  j["width"] = width;
  j["height"] = height;
  j["rotation"] = rotation;
  j["fps"] = {{"num", fps.num}, {"den", fps.den}};
  j["avgFps"] = {{"num", avgFps.num}, {"den", avgFps.den}};
  j["variableFrameRate"] = variableFrameRate;
  j["videoCodec"] = videoCodec;
  j["audioCodec"] = audioCodec;
  j["container"] = container;
  j["audioStream"] = audioStream;
  j["audioChannels"] = audioChannels;
  j["audioRate"] = audioRate;
  j["bitRate"] = bitRate;
  j["fileSize"] = fileSize;
  return j;
}

static int displayRotation(AVStream* st) {
  const AVPacketSideData* sd =
      av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
  if (!sd || sd->size < 9 * 4) return 0;
  double r = -av_display_rotation_get((const int32_t*)sd->data);  // counter-clockwise -> clockwise
  int rot = (int)std::lround(r / 90.0) * 90;
  rot %= 360;
  if (rot < 0) rot += 360;
  return rot;
}

static bool isImageFormat(AVFormatContext* f, AVStream* st) {
  const char* n = f->iformat ? f->iformat->name : "";
  if (std::strstr(n, "image2") || std::strstr(n, "_pipe")) return true;
  AVCodecID id = st->codecpar->codec_id;
  return (id == AV_CODEC_ID_PNG || id == AV_CODEC_ID_WEBP || id == AV_CODEC_ID_BMP) && st->nb_frames <= 1;
}

static int openInput(const std::string& path, AVFormatContext** fmt, std::string& err) {
  *fmt = nullptr;
  int r = avformat_open_input(fmt, path.c_str(), nullptr, nullptr);
  if (r < 0) {
    err = "Cannot open file: " + averr(r);
    return r;
  }
  r = avformat_find_stream_info(*fmt, nullptr);
  if (r < 0) {
    err = "Unreadable media: " + averr(r);
    avformat_close_input(fmt);
    return r;
  }
  return 0;
}

MediaInfo probeMedia(const std::string& path) {
  MediaInfo m;
  AVFormatContext* f = nullptr;
  if (openInput(path, &f, m.error) < 0) return m;
  m.container = f->iformat ? f->iformat->name : "";
  if (f->pb) m.fileSize = avio_size(f->pb);
  m.bitRate = f->bit_rate;
  if (f->duration > 0) m.duration = f->duration / (double)AV_TIME_BASE;
  int vs = -1;
  for (unsigned i = 0; i < f->nb_streams; ++i) {
    AVStream* st = f->streams[i];
    if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(st->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
      vs = (int)i;
      break;
    }
  }
  if (vs >= 0) {
    AVStream* st = f->streams[vs];
    m.hasVideo = true;
    m.isImage = isImageFormat(f, st);
    m.width = st->codecpar->width;
    m.height = st->codecpar->height;
    m.rotation = displayRotation(st);
    m.videoCodec = avcodec_get_name(st->codecpar->codec_id);
    AVRational r = st->r_frame_rate, a = st->avg_frame_rate;
    if (r.num > 0 && r.den > 0) m.fps = {r.num, r.den};
    if (a.num > 0 && a.den > 0) m.avgFps = {a.num, a.den};
    if (m.fps.num == 0) m.fps = m.avgFps;
    if (m.fps.num > 0 && m.avgFps.num > 0) m.variableFrameRate = std::fabs(m.fps.value() / m.avgFps.value() - 1) > 0.01;
    if (m.duration <= 0 && st->duration > 0) m.duration = st->duration * av_q2d(st->time_base);
  }
  if (vs >= 0 && !m.isImage) {
    // variable frame rate: look at the real spacing of the first packets
    AVPacket* pk = av_packet_alloc();
    std::vector<int64_t> ts;
    for (int i = 0; i < 2000 && ts.size() < 240 && av_read_frame(f, pk) >= 0; ++i) {
      if (pk->stream_index == vs && pk->pts != AV_NOPTS_VALUE) ts.push_back(pk->pts);
      av_packet_unref(pk);
    }
    av_packet_free(&pk);
    std::sort(ts.begin(), ts.end());
    std::vector<int64_t> d;
    for (size_t i = 1; i < ts.size(); ++i)
      if (ts[i] > ts[i - 1]) d.push_back(ts[i] - ts[i - 1]);
    if (d.size() > 10) {
      std::sort(d.begin(), d.end());
      double lo = (double)d[d.size() / 10], hi = (double)d[d.size() * 9 / 10];
      if (lo > 0 && hi / lo > 1.3) m.variableFrameRate = true;
    }
  }
  int as = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  if (as >= 0) {
    AVStream* st = f->streams[as];
    m.hasAudio = true;
    m.audioStream = as;
    m.audioCodec = avcodec_get_name(st->codecpar->codec_id);
    m.audioChannels = st->codecpar->ch_layout.nb_channels;
    m.audioRate = st->codecpar->sample_rate;
    if (m.duration <= 0 && st->duration > 0) m.duration = st->duration * av_q2d(st->time_base);
  }
  if (m.isImage) m.duration = 0;
  m.ok = m.hasVideo || m.hasAudio;
  if (!m.ok) m.error = "No audio or video stream found";
  avformat_close_input(&f);
  return m;
}

// ------------------------------------------------------------------ video
static enum AVPixelFormat gHwPixFmt = AV_PIX_FMT_NONE;
static enum AVPixelFormat pickHwFormat(AVCodecContext* ctx, const enum AVPixelFormat* fmts) {
  auto want = (enum AVPixelFormat)(intptr_t)ctx->opaque;
  for (const enum AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p)
    if (*p == want) return *p;
  return fmts[0];  // software fallback
}

VideoReader::~VideoReader() { close(); }

void VideoReader::close() {
  if (sws_) sws_freeContext(sws_);
  sws_ = nullptr;
  if (dec_) avcodec_free_context(&dec_);
  if (fmt_) avformat_close_input(&fmt_);
  if (hwDevice_) av_buffer_unref(&hwDevice_);
  if (frame_) av_frame_free(&frame_);
  if (swFrame_) av_frame_free(&swFrame_);
  if (pkt_) av_packet_free(&pkt_);
  (void)gHwPixFmt;
}

bool VideoReader::open(const std::string& path, int maxW, int maxH, std::string& err) {
  close();
  info_ = probeMedia(path);
  if (!info_.ok || !info_.hasVideo) {
    err = info_.ok ? "No video stream" : info_.error;
    return false;
  }
  if (openInput(path, &fmt_, err) < 0) return false;
  stream_ = av_find_best_stream(fmt_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (stream_ < 0) {
    err = "No video stream";
    return false;
  }
  for (unsigned i = 0; i < fmt_->nb_streams; ++i)
    if ((int)i != stream_) fmt_->streams[i]->discard = AVDISCARD_ALL;
  AVStream* st = fmt_->streams[stream_];
  tb_ = av_q2d(st->time_base);
  startTime_ = fmt_->start_time != AV_NOPTS_VALUE ? fmt_->start_time / (double)AV_TIME_BASE : 0.0;
  const AVCodec* codec = nullptr;
#if defined(__ANDROID__)
  if (gHw) {
    std::string n = std::string(avcodec_get_name(st->codecpar->codec_id)) + "_mediacodec";
    codec = avcodec_find_decoder_by_name(n.c_str());
    hw_ = codec != nullptr;
  }
#endif
  if (!codec) codec = avcodec_find_decoder(st->codecpar->codec_id);
  if (!codec) {
    err = std::string("No decoder for ") + avcodec_get_name(st->codecpar->codec_id);
    return false;
  }
  dec_ = avcodec_alloc_context3(codec);
  avcodec_parameters_to_context(dec_, st->codecpar);
  dec_->thread_count = 0;
  dec_->pkt_timebase = st->time_base;
#if !defined(__ANDROID__)
  if (gHw && !info_.isImage) {
    const AVHWDeviceType types[] = {AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_DXVA2, AV_HWDEVICE_TYPE_VIDEOTOOLBOX,
                                    AV_HWDEVICE_TYPE_VAAPI};
    for (AVHWDeviceType t : types) {
      for (int i = 0;; ++i) {
        const AVCodecHWConfig* cfg = avcodec_get_hw_config(codec, i);
        if (!cfg) break;
        if (cfg->device_type == t && (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
          if (av_hwdevice_ctx_create(&hwDevice_, t, nullptr, nullptr, 0) == 0) {
            dec_->hw_device_ctx = av_buffer_ref(hwDevice_);
            dec_->opaque = (void*)(intptr_t)cfg->pix_fmt;
            dec_->get_format = pickHwFormat;
            hw_ = true;
          }
          break;
        }
      }
      if (hw_) break;
    }
  }
#endif
  int r = avcodec_open2(dec_, codec, nullptr);
  if (r < 0 && hw_) {
    // hardware path refused: software decoding
    avcodec_free_context(&dec_);
    if (hwDevice_) av_buffer_unref(&hwDevice_);
    hw_ = false;
    codec = avcodec_find_decoder(st->codecpar->codec_id);
    dec_ = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(dec_, st->codecpar);
    dec_->thread_count = 0;
    dec_->pkt_timebase = st->time_base;
    r = avcodec_open2(dec_, codec, nullptr);
  }
  if (r < 0) {
    err = "Decoder failure: " + averr(r);
    return false;
  }
  frame_ = av_frame_alloc();
  swFrame_ = av_frame_alloc();
  pkt_ = av_packet_alloc();
  maxW_ = maxW;
  maxH_ = maxH;
  int sw = info_.width, sh = info_.height;
  if (info_.rotation == 90 || info_.rotation == 270) std::swap(sw, sh);
  double s = std::min({1.0, (double)maxW / std::max(1, sw), (double)maxH / std::max(1, sh)});
  ow_ = std::max(2, (int)std::lround(sw * s) & ~1);
  oh_ = std::max(2, (int)std::lround(sh * s) & ~1);
  return true;
}

bool VideoReader::decodeNext() {
  for (;;) {
    int r = avcodec_receive_frame(dec_, frame_);
    if (r == 0) {
      AVFrame* f = frame_;
      if (hw_ && frame_->hw_frames_ctx) {
        av_frame_unref(swFrame_);
        if (av_hwframe_transfer_data(swFrame_, frame_, 0) < 0) return false;
        swFrame_->best_effort_timestamp = frame_->best_effort_timestamp;
        swFrame_->pts = frame_->pts;
        f = swFrame_;
      }
      int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
      pendingPts_ = ts != AV_NOPTS_VALUE ? ts * tb_ - startTime_ : (curPts_ > -1e8 ? curPts_ + 1.0 / std::max(1.0, info_.fps.value()) : 0);
      pending_ = convert(f);
      av_frame_unref(frame_);
      hasPending_ = true;
      return pending_ != nullptr;
    }
    if (r == AVERROR_EOF) {
      eof_ = true;
      return false;
    }
    if (r != AVERROR(EAGAIN)) return false;
    // need more input
    for (;;) {
      r = av_read_frame(fmt_, pkt_);
      if (r < 0) {
        avcodec_send_packet(dec_, nullptr);  // drain
        break;
      }
      if (pkt_->stream_index == stream_) {
        avcodec_send_packet(dec_, pkt_);
        av_packet_unref(pkt_);
        break;
      }
      av_packet_unref(pkt_);
    }
  }
}

ImagePtr VideoReader::convert(AVFrame* f) {
  sws_ = sws_getCachedContext(sws_, f->width, f->height, (AVPixelFormat)f->format,
                              (info_.rotation == 90 || info_.rotation == 270) ? oh_ : ow_,
                              (info_.rotation == 90 || info_.rotation == 270) ? ow_ : oh_, AV_PIX_FMT_RGBA,
                              (maxW_ >= 1280 ? SWS_BICUBIC : SWS_BILINEAR) | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
  if (!sws_) return nullptr;
  int cw = (info_.rotation == 90 || info_.rotation == 270) ? oh_ : ow_;
  int ch = (info_.rotation == 90 || info_.rotation == 270) ? ow_ : oh_;
  auto img = std::make_shared<Image>(cw, ch);
  uint8_t* dst[4] = {img->px.data(), nullptr, nullptr, nullptr};
  int ls[4] = {cw * 4, 0, 0, 0};
  sws_scale(sws_, f->data, f->linesize, 0, f->height, dst, ls);
  if (info_.rotation == 0) return img;
  auto rot = std::make_shared<Image>(ow_, oh_);
  for (int y = 0; y < ch; ++y)
    for (int x = 0; x < cw; ++x) {
      int nx, ny;
      if (info_.rotation == 90) { nx = ch - 1 - y; ny = x; }
      else if (info_.rotation == 180) { nx = cw - 1 - x; ny = ch - 1 - y; }
      else { nx = y; ny = cw - 1 - x; }
      std::memcpy(rot->row(ny) + nx * 4, img->row(y) + x * 4, 4);
    }
  return rot;
}

void VideoReader::seekTo(double t) {
  int64_t ts = (int64_t)((std::max(0.0, t) + startTime_) / tb_);
  av_seek_frame(fmt_, stream_, ts, AVSEEK_FLAG_BACKWARD);
  avcodec_flush_buffers(dec_);
  cur_.reset();
  curPts_ = -1e9;
  hasPending_ = false;
  pending_.reset();
  eof_ = false;
}

ImagePtr VideoReader::frameAt(double t) {
  if (!dec_) return nullptr;
  if (info_.isImage) {
    if (!still_) {
      if (!decodeNext() && !hasPending_) return nullptr;
      still_ = pending_;
    }
    return still_;
  }
  const double fd = 1.0 / std::max(1.0, info_.avgFps.value() > 0 ? info_.avgFps.value() : 30.0);
  bool haveNext = hasPending_ || eof_;
  if (cur_ && t >= curPts_ - 1e-6 && haveNext && (eof_ || t < pendingPts_ - 1e-6)) return cur_;
  // far jump (or backwards): seek; short forward steps decode sequentially
  if (!cur_ || t < curPts_ - 1e-6 || t > curPts_ + 2.0 + fd) seekTo(t);
  for (int guard = 0; guard < 100000; ++guard) {
    if (!hasPending_) {
      if (eof_ || !decodeNext()) break;
    }
    if (pendingPts_ <= t + 1e-6 || !cur_) {
      cur_ = pending_;
      curPts_ = pendingPts_;
      hasPending_ = false;
      if (pendingPts_ > t + 1e-6) break;  // first frame after the seek point
      continue;
    }
    break;
  }
  return cur_;
}

// ------------------------------------------------------------------ pool
VideoReader* ReaderPool::video(const std::string& path) {
  for (auto it = readers_.begin(); it != readers_.end(); ++it) {
    if (it->path == path) {
      readers_.splice(readers_.begin(), readers_, it);
      return readers_.front().r.get();
    }
  }
  auto r = std::make_unique<VideoReader>();
  std::string err;
  if (!r->open(path, maxW_, maxH_, err)) return nullptr;
  readers_.push_front({path, std::move(r)});
  while (readers_.size() > cap_) readers_.pop_back();
  return readers_.front().r.get();
}

void ReaderPool::setSize(int maxW, int maxH) {
  if (maxW == maxW_ && maxH == maxH_) return;
  maxW_ = maxW;
  maxH_ = maxH;
  readers_.clear();
}

// ------------------------------------------------------------------ audio
AudioReader::~AudioReader() { close(); }

void AudioReader::close() {
  if (swr_) swr_free(&swr_);
  if (dec_) avcodec_free_context(&dec_);
  if (fmt_) avformat_close_input(&fmt_);
  if (frame_) av_frame_free(&frame_);
  if (pkt_) av_packet_free(&pkt_);
}

bool AudioReader::open(const std::string& path, int streamIndex, int sampleRate, std::string& err) {
  close();
  rate_ = sampleRate;
  if (openInput(path, &fmt_, err) < 0) return false;
  stream_ = streamIndex >= 0 && streamIndex < (int)fmt_->nb_streams &&
                    fmt_->streams[streamIndex]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO
                ? streamIndex
                : av_find_best_stream(fmt_, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
  if (stream_ < 0) {
    err = "No audio track in this file";
    return false;
  }
  for (unsigned i = 0; i < fmt_->nb_streams; ++i)
    if ((int)i != stream_) fmt_->streams[i]->discard = AVDISCARD_ALL;
  AVStream* st = fmt_->streams[stream_];
  info_.ok = true;
  info_.hasAudio = true;
  info_.audioStream = stream_;
  info_.duration = fmt_->duration > 0 ? fmt_->duration / (double)AV_TIME_BASE : st->duration * av_q2d(st->time_base);
  tb_ = av_q2d(st->time_base);
  startTime_ = fmt_->start_time != AV_NOPTS_VALUE ? fmt_->start_time / (double)AV_TIME_BASE : 0.0;
  const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
  if (!codec) {
    err = std::string("Unsupported audio format: ") + avcodec_get_name(st->codecpar->codec_id);
    return false;
  }
  dec_ = avcodec_alloc_context3(codec);
  avcodec_parameters_to_context(dec_, st->codecpar);
  dec_->pkt_timebase = st->time_base;
  int r = avcodec_open2(dec_, codec, nullptr);
  if (r < 0) {
    err = "Audio decoder failure: " + averr(r);
    return false;
  }
  AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
  AVChannelLayout in = dec_->ch_layout;
  if (in.nb_channels == 0) av_channel_layout_default(&in, 2);
  if (swr_alloc_set_opts2(&swr_, &stereo, AV_SAMPLE_FMT_FLT, rate_, &in, dec_->sample_fmt, dec_->sample_rate, 0, nullptr) < 0 ||
      swr_init(swr_) < 0) {
    err = "Audio conversion failure";
    return false;
  }
  frame_ = av_frame_alloc();
  pkt_ = av_packet_alloc();
  seek(0);
  return true;
}

void AudioReader::seek(double t) {
  fifo_.clear();
  fifoPos_ = 0;
  eof_ = false;
  pos_ = t;
  silence_ = t < 0 ? -t : 0;
  double target = std::max(0.0, t);
  int64_t ts = (int64_t)((target + startTime_) / tb_);
  av_seek_frame(fmt_, stream_, ts, AVSEEK_FLAG_BACKWARD);
  avcodec_flush_buffers(dec_);
  swr_init(swr_);
  fifoTime_ = -1;
  // decode until the fifo covers the target, then drop the samples before it
  while (!eof_) {
    if (!decodeMore()) break;
    double endT = fifoTime_ + (double)(fifo_.size() / 2) / rate_;
    if (endT > target) break;
    fifo_.clear();
    fifoPos_ = 0;
  }
  if (fifoTime_ > -0.5) {
    if (target > fifoTime_) {
      size_t drop = (size_t)std::llround((target - fifoTime_) * rate_);
      fifoPos_ = std::min(drop, fifo_.size() / 2) * 2;
    } else if (fifoTime_ > target + 1e-4) {
      // stream starts after the target: leading silence
      silence_ += fifoTime_ - target;
    }
  }
}

bool AudioReader::decodeMore() {
  for (;;) {
    int r = avcodec_receive_frame(dec_, frame_);
    if (r == 0) {
      int64_t ts = frame_->best_effort_timestamp != AV_NOPTS_VALUE ? frame_->best_effort_timestamp : frame_->pts;
      double ft = ts != AV_NOPTS_VALUE ? ts * tb_ - startTime_ : (fifoTime_ < 0 ? 0 : fifoTime_);
      int maxOut = swr_get_out_samples(swr_, frame_->nb_samples) + 32;
      std::vector<float> tmp((size_t)maxOut * 2);
      uint8_t* outp[1] = {(uint8_t*)tmp.data()};
      int n = swr_convert(swr_, outp, maxOut, (const uint8_t**)frame_->extended_data, frame_->nb_samples);
      av_frame_unref(frame_);
      if (n <= 0) continue;
      if (fifoPos_ >= fifo_.size()) {
        fifo_.clear();
        fifoPos_ = 0;
        fifoTime_ = ft;
      } else if (fifoTime_ < 0) {
        fifoTime_ = ft;
      }
      fifo_.insert(fifo_.end(), tmp.begin(), tmp.begin() + (size_t)n * 2);
      return true;
    }
    if (r == AVERROR_EOF) {
      eof_ = true;
      return false;
    }
    if (r != AVERROR(EAGAIN)) {
      eof_ = true;
      return false;
    }
    for (;;) {
      r = av_read_frame(fmt_, pkt_);
      if (r < 0) {
        avcodec_send_packet(dec_, nullptr);
        break;
      }
      if (pkt_->stream_index == stream_) {
        int s = avcodec_send_packet(dec_, pkt_);
        av_packet_unref(pkt_);
        if (s < 0 && s != AVERROR(EAGAIN)) continue;  // damaged packet: skip
        break;
      }
      av_packet_unref(pkt_);
    }
  }
}

int AudioReader::read(float* out, int frames) {
  int done = 0;
  while (done < frames && silence_ > 0) {
    int n = std::min(frames - done, (int)std::ceil(silence_ * rate_));
    std::fill(out + done * 2, out + (done + n) * 2, 0.f);
    done += n;
    silence_ -= (double)n / rate_;
    if (silence_ < 0.5 / rate_) silence_ = 0;
  }
  while (done < frames) {
    if (fifoPos_ >= fifo_.size()) {
      fifo_.clear();
      fifoPos_ = 0;
      if (eof_ || !decodeMore()) break;
      continue;
    }
    size_t avail = (fifo_.size() - fifoPos_) / 2;
    size_t n = std::min(avail, (size_t)(frames - done));
    std::memcpy(out + done * 2, fifo_.data() + fifoPos_, n * 2 * sizeof(float));
    fifoPos_ += n * 2;
    done += (int)n;
  }
  if (done < frames) std::fill(out + done * 2, out + frames * 2, 0.f);
  pos_ += (double)frames / rate_;
  return done;
}

bool decodeMono(const std::string& path, int streamIndex, int rate, double maxSeconds, std::vector<float>& out,
                std::string& err) {
  AudioReader r;
  if (!r.open(path, streamIndex, rate, err)) return false;
  out.clear();
  std::vector<float> buf(8192 * 2);
  size_t maxN = (size_t)(maxSeconds * rate);
  for (;;) {
    int n = r.read(buf.data(), 8192);
    for (int i = 0; i < n; ++i) out.push_back(0.5f * (buf[(size_t)i * 2] + buf[(size_t)i * 2 + 1]));
    if (n < 8192 || out.size() >= maxN) break;
  }
  if (out.size() > maxN) out.resize(maxN);
  return true;
}

json computeWaveform(const std::string& path, int streamIndex, int pps, const std::string& outFile) {
  json j;
  pps = std::clamp(pps, 10, 2000);
  int rate = std::max(8000, pps * 8);
  AudioReader r;
  std::string err;
  if (!r.open(path, streamIndex, rate, err)) {
    j["error"] = err;
    return j;
  }
  FILE* f = std::fopen(outFile.c_str(), "wb");
  if (!f) {
    j["error"] = "Cannot write the waveform cache";
    return j;
  }
  const int per = rate / pps;
  std::vector<float> buf((size_t)per * 2);
  int64_t buckets = 0;
  for (;;) {
    int n = r.read(buf.data(), per);
    if (n <= 0) break;
    float mn = 0, mx = 0;
    for (int i = 0; i < n; ++i) {
      float v = 0.5f * (buf[(size_t)i * 2] + buf[(size_t)i * 2 + 1]);
      mn = std::min(mn, v);
      mx = std::max(mx, v);
    }
    int8_t pair[2] = {(int8_t)std::clamp((int)std::lround(mn * 127), -127, 127),
                      (int8_t)std::clamp((int)std::lround(mx * 127), -127, 127)};
    std::fwrite(pair, 1, 2, f);
    ++buckets;
    if (n < per) break;
  }
  std::fclose(f);
  j["buckets"] = buckets;
  j["peaksPerSecond"] = pps;
  j["duration"] = (double)buckets / pps;
  return j;
}

}  // namespace ve
