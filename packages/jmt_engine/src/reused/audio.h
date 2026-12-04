// Timeline audio mixer (preview playback and export share it).
#pragma once
#include <map>
#include <memory>

#include "media.h"
#include "model.h"

namespace ve {

struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  double z1[2] = {0, 0}, z2[2] = {0, 0};
  void peaking(double sr, double f, double q, double db);
  void lowShelf(double sr, double f, double db);
  void highShelf(double sr, double f, double db);
  void highpass(double sr, double f);
  inline float process(float x, int ch) {
    double y = b0 * x + z1[ch];
    z1[ch] = b1 * x - a1 * y + z2[ch];
    z2[ch] = b2 * x - a2 * y;
    return (float)y;
  }
};

struct ClipAudioState;

class AudioMixer {
 public:
  explicit AudioMixer(int sampleRate = 48000);
  ~AudioMixer();
  void setProject(std::shared_ptr<const Project> p);
  /// Positions the timeline (seconds). Resets every clip's decoder state.
  void seek(double t);
  /// Mixes `frames` stereo frames from the current position and advances.
  void render(float* out, int frames);
  double position() const { return (double)pos_ / sr_; }
  float peakL() const { return peakL_; }
  float peakR() const { return peakR_; }
  float limiterDb() const { return limDb_; }
  int sampleRate() const { return sr_; }

 private:
  void renderClip(const Clip& c, double trackGain, int64_t t0, int frames, float* acc);
  int sr_;
  int64_t pos_ = 0;
  std::shared_ptr<const Project> p_;
  std::map<std::string, std::unique_ptr<ClipAudioState>> states_;
  // limiter
  std::vector<float> la_;  // look-ahead delay (stereo)
  size_t laPos_ = 0;
  std::vector<float> gainHist_;
  float limGain_ = 1.f;
  float limDb_ = 0, peakL_ = 0, peakR_ = 0;
};

/// Integrated loudness (approximate BS.1770: K-weighting, gating) of a file's audio.
double measureLoudness(const std::string& path, int streamIndex, std::string& err);

}  // namespace ve
