// Preview player: audio device as master clock + render thread for frames.
#pragma once
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "audio.h"
#include "compositor.h"

struct ma_device;

namespace ve {

class Player {
 public:
  Player();
  ~Player();
  /// Replaces the project (after every edit). Keeps the play position.
  void setProject(std::shared_ptr<Project> p);
  void setPreviewSize(int w, int h);
  void play();
  void pause();
  void seek(double t);
  void setVolume(double v) { volume_ = (float)v; }
  /// position, duration, playing, peakL, peakR, limiterDb, frameSeq, renderMs, audioOk
  void state(double out[9]);
  /// Copies the latest frame (RGBA, premultiplied). Returns the frame sequence number.
  int64_t frame(uint8_t* out, int cap, int* w, int* h);
  void audioCallback(float* out, int frames);

 private:
  void renderLoop();
  double clock();
  std::mutex projM_;
  std::shared_ptr<Project> proj_;
  AudioMixer mixer_;
  std::mutex mixM_;
  ma_device* dev_ = nullptr;
  bool audioOk_ = false;
  std::atomic<bool> playing_{false}, quit_{false}, dirty_{true};
  std::atomic<double> pos_{0};       // timeline position (s)
  double wallStart_ = 0, posStart_ = 0;  // clock when audio is unavailable
  std::atomic<float> volume_{1.f};
  std::atomic<int> pw_{640}, ph_{360};
  std::thread th_;
  std::mutex frameM_;
  std::condition_variable cv_;
  Image front_;
  std::atomic<int64_t> seq_{0};
  std::atomic<double> renderMs_{0};
  std::atomic<float> peakL_{0}, peakR_{0}, limDb_{0};
};

/// Microphone recording for voice-over (WAV, 48 kHz). Only opened on request.
class VoiceRecorder {
 public:
  ~VoiceRecorder();
  bool start(const std::string& wavPath, std::string& err);
  /// Stops and finalises the WAV. Returns the duration in seconds.
  double stop();
  float level() const { return level_; }
  void onInput(const float* in, int frames);

 private:
  ma_device* dev_ = nullptr;
  FILE* f_ = nullptr;
  int64_t frames_ = 0;
  std::atomic<float> level_{0};
  std::mutex m_;
};

}  // namespace ve
