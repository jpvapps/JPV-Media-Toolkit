#include "audio.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../third_party/signalsmith-stretch.h"

namespace ve {

static constexpr double kPi = 3.14159265358979323846;

void Biquad::peaking(double sr, double f, double q, double db) {
  double A = std::pow(10, db / 40), w = 2 * kPi * f / sr, al = std::sin(w) / (2 * q), cw = std::cos(w);
  double a0 = 1 + al / A;
  b0 = (1 + al * A) / a0; b1 = -2 * cw / a0; b2 = (1 - al * A) / a0; a1 = -2 * cw / a0; a2 = (1 - al / A) / a0;
}
void Biquad::lowShelf(double sr, double f, double db) {
  double A = std::pow(10, db / 40), w = 2 * kPi * f / sr, cw = std::cos(w), al = std::sin(w) / 2 * std::sqrt(2.0);
  double sq = 2 * std::sqrt(A) * al;
  double a0 = (A + 1) + (A - 1) * cw + sq;
  b0 = A * ((A + 1) - (A - 1) * cw + sq) / a0; b1 = 2 * A * ((A - 1) - (A + 1) * cw) / a0;
  b2 = A * ((A + 1) - (A - 1) * cw - sq) / a0; a1 = -2 * ((A - 1) + (A + 1) * cw) / a0; a2 = ((A + 1) + (A - 1) * cw - sq) / a0;
}
void Biquad::highShelf(double sr, double f, double db) {
  double A = std::pow(10, db / 40), w = 2 * kPi * f / sr, cw = std::cos(w), al = std::sin(w) / 2 * std::sqrt(2.0);
  double sq = 2 * std::sqrt(A) * al;
  double a0 = (A + 1) - (A - 1) * cw + sq;
  b0 = A * ((A + 1) + (A - 1) * cw + sq) / a0; b1 = -2 * A * ((A - 1) + (A + 1) * cw) / a0;
  b2 = A * ((A + 1) + (A - 1) * cw - sq) / a0; a1 = 2 * ((A - 1) - (A + 1) * cw) / a0; a2 = ((A + 1) - (A - 1) * cw - sq) / a0;
}
void Biquad::highpass(double sr, double f) {
  double w = 2 * kPi * f / sr, cw = std::cos(w), al = std::sin(w) / (2 * 0.7071);
  double a0 = 1 + al;
  b0 = (1 + cw) / 2 / a0; b1 = -(1 + cw) / a0; b2 = (1 + cw) / 2 / a0; a1 = -2 * cw / a0; a2 = (1 - al) / a0;
}

using Stretch = signalsmith::stretch::SignalsmithStretch<float>;

/// Per-clip decoding / stretching state, created when a clip becomes audible.
struct ClipAudioState {
  AudioReader reader;
  bool ok = false;
  std::unique_ptr<Stretch> st;
  bool stretched = false;
  int64_t nextT = INT64_MIN;  // timeline sample this state continues from
  double frac = 0;            // fractional input-sample accumulator
  std::vector<float> in, out, inL, inR, outL, outR;
  Biquad eq[3], hp;
  bool eqOn = false;
  float env = 0;              // noise-gate envelope
  float compEnv = 0;          // compressor level detector
  float compGain = -1;        // smoothed compressor gain (-1 = not started)
  float lastGain = -1;
};

AudioMixer::AudioMixer(int sampleRate) : sr_(sampleRate) {
  la_.assign((size_t)(0.005 * sr_) * 2, 0.f);
  gainHist_.assign(la_.size() / 2, 1.f);
}
AudioMixer::~AudioMixer() = default;

void AudioMixer::setProject(std::shared_ptr<const Project> p) {
  p_ = std::move(p);
  // drop states of clips that changed or disappeared (the next render re-creates them)
  states_.clear();
}

void AudioMixer::seek(double t) {
  pos_ = (int64_t)std::llround(t * sr_);
  states_.clear();
  std::fill(la_.begin(), la_.end(), 0.f);
  std::fill(gainHist_.begin(), gainHist_.end(), 1.f);
}

static bool clipNeedsStretch(const Clip& c) {
  return std::fabs(c.map.speed - 1) > 1e-9 || !c.map.ramp.empty() || c.pitchSemitones != 0 || c.pitchCents != 0;
}

void AudioMixer::renderClip(const Clip& c, double trackGain, int64_t t0, int frames, float* acc) {
  const int64_t cs = (int64_t)std::llround(c.start * sr_), ce = (int64_t)std::llround(c.end() * sr_);
  int64_t a = std::max(t0, cs), b = std::min(t0 + frames, ce);
  if (a >= b) return;
  auto& sp = states_[c.id];
  if (!sp) {
    sp = std::make_unique<ClipAudioState>();
    std::string err;
    sp->ok = sp->reader.open(c.media, c.audioStream, sr_, err);
    sp->stretched = clipNeedsStretch(c);
    if (c.eqLow != 0 || c.eqMid != 0 || c.eqHigh != 0) {
      sp->eqOn = true;
      sp->eq[0].lowShelf(sr_, 200, c.eqLow);
      sp->eq[1].peaking(sr_, 1000, 0.8, c.eqMid);
      sp->eq[2].highShelf(sr_, 5000, c.eqHigh);
    }
    if (c.denoise > 0) sp->hp.highpass(sr_, 80 + 70 * c.denoise);
  }
  ClipAudioState& s = *sp;
  if (!s.ok) return;
  int n = (int)(b - a);
  s.out.resize((size_t)n * 2);
  const double tau0 = (double)(a - cs) / sr_;
  const double pitch = std::pow(2.0, (c.pitchSemitones + c.pitchCents / 100.0) / 12.0);
  if (s.nextT != a) {
    // (re)position: source time at this point; stretched clips are primed so the
    // output is aligned with no latency offset
    double src = c.map.sourceAt(std::clamp(tau0, 0.0, c.map.duration()));
    bool primed = false;
    if (s.stretched) {
      double rate = c.map.speedAt(tau0);
      s.st = std::make_unique<Stretch>();
      s.st->presetDefault(2, (float)sr_);
      if (!c.map.reverse) {
        // outputSeek takes the input starting AT the position (look-ahead); reading
        // then continues after it, and the first output sample is aligned with src
        int L = s.st->outputSeekLength((float)rate);
        std::vector<float> pre((size_t)L * 2);
        s.reader.seek(src);
        s.reader.read(pre.data(), L);
        std::vector<float> pl(L), pr(L);
        for (int i = 0; i < L; ++i) { pl[i] = pre[(size_t)i * 2]; pr[i] = pre[(size_t)i * 2 + 1]; }
        float* pin[2] = {pl.data(), pr.data()};
        s.st->outputSeek(pin, L);
        primed = true;
      }
    }
    if (!primed) s.reader.seek(src);
    s.frac = 0;
  }
  if (!s.stretched && !c.map.reverse) {
    s.reader.read(s.out.data(), n);
  } else {
    // chunked: input frames per chunk follow the (possibly ramped) speed
    const int chunk = c.map.reverse ? 4096 : 256;  // reverse reads seek per block
    int done = 0;
    while (done < n) {
      int on = std::min(chunk, n - done);
      double tau = tau0 + (double)done / sr_;
      double rate = c.map.speedAt(tau);
      s.frac += on * rate;
      int inN = (int)std::floor(s.frac);
      s.frac -= inN;
      s.in.resize((size_t)std::max(inN, 1) * 2);
      if (c.map.reverse) {
        // read the block that precedes the current position, backwards
        double cur = s.reader.position();
        s.reader.seek(cur - (double)inN / sr_);
        s.reader.read(s.in.data(), inN);
        std::reverse(s.in.begin(), s.in.begin() + inN * 2);
        for (int i = 0; i < inN; ++i) std::swap(s.in[(size_t)i * 2], s.in[(size_t)i * 2 + 1]);
        s.reader.seek(cur - (double)inN / sr_);
      } else {
        s.reader.read(s.in.data(), inN);
      }
      if (!s.stretched) {
        std::memcpy(s.out.data() + done * 2, s.in.data(), (size_t)std::min(inN, on) * 2 * sizeof(float));
      } else {
        s.inL.resize((size_t)std::max(inN, 1)); s.inR.resize(s.inL.size());
        s.outL.resize((size_t)on); s.outR.resize((size_t)on);
        for (int i = 0; i < inN; ++i) { s.inL[i] = s.in[(size_t)i * 2]; s.inR[i] = s.in[(size_t)i * 2 + 1]; }
        s.st->setTransposeFactor((float)(pitch * (c.preservePitch ? 1.0 : rate)));
        float* pin[2] = {s.inL.data(), s.inR.data()};
        float* pout[2] = {s.outL.data(), s.outR.data()};
        s.st->process(pin, inN, pout, on);
        for (int i = 0; i < on; ++i) {
          s.out[(size_t)(done + i) * 2] = s.outL[i];
          s.out[(size_t)(done + i) * 2 + 1] = s.outR[i];
        }
      }
      done += on;
    }
  }
  s.nextT = b;
  // processing + gain envelope, then accumulate
  const double dur = c.duration();
  const double baseGain = c.volume * std::pow(10.0, c.gainDb / 20.0) * trackGain;
  const float thr = (float)(0.03 * c.denoise);  // expander threshold (~ -30 dBFS at full strength)
  for (int i = 0; i < n; ++i) {
    double tau = tau0 + (double)i / sr_;
    double g = baseGain * c.volumeKeys.at(tau);
    if (c.fadeIn > 0 && tau < c.fadeIn) g *= tau / c.fadeIn;
    if (c.fadeOut > 0 && tau > dur - c.fadeOut) g *= std::max(0.0, (dur - tau) / c.fadeOut);
    float l = s.out[(size_t)i * 2], r = s.out[(size_t)i * 2 + 1];
    if (s.eqOn) {
      for (auto& q : s.eq) { l = q.process(l, 0); r = q.process(r, 1); }
    }
    if (c.denoise > 0) {
      l = s.hp.process(l, 0);
      r = s.hp.process(r, 1);
      float lev = std::max(std::fabs(l), std::fabs(r));
      s.env = lev > s.env ? s.env + (lev - s.env) * 0.01f : s.env + (lev - s.env) * 0.0005f;
      if (s.env < thr) {
        float k = s.env / thr;
        float gr = k * k;  // downward expansion of the noise floor
        l *= gr;
        r *= gr;
      }
    }
    if (c.mono) {
      float m = 0.5f * (l + r);
      l = r = m;
    }
    if (c.compressor > 0) {
      // peak compressor: instant-attack detector with 150 ms release, gain smoothed
      // (0.5 ms down, 150 ms up) so it neither overshoots nor distorts;
      // threshold -12..-30 dBFS, ratio 2..6, moderate automatic make-up gain
      const float thrDb = -12.f - 18.f * (float)c.compressor, ratio = 2.f + 4.f * (float)c.compressor;
      const float rel = 1.f - std::exp(-1.f / (0.150f * sr_)), down = 1.f - std::exp(-1.f / (0.0005f * sr_));
      float lev = std::max(std::fabs(l), std::fabs(r));
      s.compEnv = lev > s.compEnv ? lev : s.compEnv + (lev - s.compEnv) * rel;
      float envDb = 20.f * std::log10(std::max(1e-6f, s.compEnv));
      float grDb = envDb > thrDb ? (thrDb - envDb) * (1.f - 1.f / ratio) : 0.f;
      float makeup = -thrDb * (1.f - 1.f / ratio) * 0.35f;
      float target = std::pow(10.f, (grDb + makeup) / 20.f);
      if (s.compGain < 0) s.compGain = target;
      s.compGain += (target - s.compGain) * (target < s.compGain ? down : rel);
      // the smoothed gain can still be late by a fraction of a millisecond: never exceed the target on peaks
      float k = std::min(s.compGain, target);
      l *= k;
      r *= k;
    }
    size_t o = (size_t)(a - t0 + i) * 2;
    acc[o] += (float)(l * g);
    acc[o + 1] += (float)(r * g);
  }
}

void AudioMixer::render(float* out, int frames) {
  std::fill(out, out + (size_t)frames * 2, 0.f);
  if (p_) {
    bool anySolo = false;
    for (auto& tr : p_->tracks) anySolo |= tr.solo;
    for (auto& tr : p_->tracks) {
      if (tr.muted || (anySolo && !tr.solo)) continue;
      if (tr.kind != TrackKind::Video && tr.kind != TrackKind::Audio) continue;
      for (auto& c : tr.clips) {
        if (c.type == ClipType::Video && (c.audioMuted || c.freezeAt >= 0)) continue;
        if (c.type != ClipType::Video && c.type != ClipType::Audio) continue;
        renderClip(c, tr.volume, pos_, frames, out);
      }
    }
  }
  // master volume + look-ahead limiter (-1 dBFS)
  const float ceil = 0.891f;
  const size_t L = la_.size() / 2;
  const float rel = std::exp(-1.f / (0.08f * sr_));
  float pk[2] = {0, 0};
  double mv = p_ ? p_->masterVolume : 1.0;
  bool lim = p_ ? p_->limiter : true;
  for (int i = 0; i < frames; ++i) {
    float l = (float)(out[(size_t)i * 2] * mv), r = (float)(out[(size_t)i * 2 + 1] * mv);
    float need = 1.f;
    float peak = std::max(std::fabs(l), std::fabs(r));
    if (lim && peak > ceil) need = ceil / peak;
    gainHist_[laPos_] = need;
    float minG = 1.f;
    for (size_t k = 0; k < L; ++k) minG = std::min(minG, gainHist_[k]);
    limGain_ = minG < limGain_ ? minG : minG + (limGain_ - minG) * rel;
    float dl = la_[laPos_ * 2], dr = la_[laPos_ * 2 + 1];
    la_[laPos_ * 2] = l;
    la_[laPos_ * 2 + 1] = r;
    laPos_ = (laPos_ + 1) % L;
    float g = lim ? limGain_ : 1.f;
    dl *= g;
    dr *= g;
    if (lim) {
      dl = std::clamp(dl, -ceil, ceil);
      dr = std::clamp(dr, -ceil, ceil);
    }
    out[(size_t)i * 2] = dl;
    out[(size_t)i * 2 + 1] = dr;
    pk[0] = std::max(pk[0], std::fabs(dl));
    pk[1] = std::max(pk[1], std::fabs(dr));
  }
  peakL_ = pk[0];
  peakR_ = pk[1];
  limDb_ = 20.f * std::log10(std::max(1e-6f, limGain_));
  pos_ += frames;
}

double measureLoudness(const std::string& path, int streamIndex, std::string& err) {
  AudioReader r;
  const int sr = 48000;
  if (!r.open(path, streamIndex, sr, err)) return -70;
  // K-weighting: high shelf +4 dB @ 1681 Hz, high-pass @ 38 Hz
  Biquad s1, s2;
  s1.highShelf(sr, 1681.97, 4.0);
  s2.highpass(sr, 38.13);
  std::vector<float> buf(4800 * 2);  // 100 ms blocks
  std::vector<double> blocks;
  for (;;) {
    int n = r.read(buf.data(), 4800);
    if (n <= 0) break;
    double e = 0;
    for (int i = 0; i < n; ++i)
      for (int ch = 0; ch < 2; ++ch) {
        float v = s2.process(s1.process(buf[(size_t)i * 2 + ch], ch), ch);
        e += (double)v * v;
      }
    blocks.push_back(e / std::max(1, n));
    if (n < 4800) break;
  }
  if (blocks.size() < 4) return -70;
  std::vector<double> z;
  for (size_t i = 0; i + 4 <= blocks.size(); ++i) z.push_back((blocks[i] + blocks[i + 1] + blocks[i + 2] + blocks[i + 3]) / 4);
  auto L = [](double v) { return -0.691 + 10 * std::log10(std::max(v, 1e-12)); };
  double sum = 0;
  int cnt = 0;
  for (double v : z) if (L(v) > -70) { sum += v; ++cnt; }
  if (!cnt) return -70;
  double rel = L(sum / cnt) - 10;
  sum = 0; cnt = 0;
  for (double v : z) if (L(v) > -70 && L(v) > rel) { sum += v; ++cnt; }
  return cnt ? L(sum / cnt) : -70;
}

}  // namespace ve
