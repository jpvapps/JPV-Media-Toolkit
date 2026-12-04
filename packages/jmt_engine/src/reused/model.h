// Video Editor project model (shared with Dart as JSON) and time mapping.
#pragma once
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../third_party/nlohmann/json.hpp"

namespace ve {
using json = nlohmann::json;

/// Exact rational number (frame rates such as 24000/1001).
struct Rational {
  int64_t num = 30, den = 1;
  double value() const { return den ? (double)num / (double)den : 0.0; }
  /// time of frame i, exact: i * den / num
  double frameTime(int64_t i) const { return (double)i * (double)den / (double)num; }
  int64_t frameAt(double t) const { return (int64_t)std::floor(t * (double)num / (double)den + 1e-9); }
};

enum class Ease { Linear, In, Out, InOut, Hold, Bezier };
Ease easeFromString(const std::string& s);
double applyEase(Ease e, double u);

struct Key {
  double t = 0;  // clip-local timeline seconds
  double v = 0;
  Ease ease = Ease::Linear;
  double bz[4] = {0.25, 0.1, 0.25, 1.0};  // custom cubic-bezier (x1, y1, x2, y2) for Ease::Bezier
};
/// CSS-style cubic-bezier timing function y(x) with (0,0) and (1,1) end points.
double cubicBezierEase(const double bz[4], double u);

/// A keyframed property: constant value when no keys.
struct Prop {
  double base = 0;
  std::vector<Key> keys;
  double at(double t) const;
};

struct Crop {
  Prop l, t, r, b;  // fractions of the source (0..0.95)
};

struct Transform {
  Prop x, y;          // centre offset, fraction of canvas width / height
  Prop scale;         // 1 = fit size
  Prop rotation;      // degrees
  Prop opacity;       // 0..1
  bool flipH = false, flipV = false;
  Crop crop;
  int fit = 0;        // 0 fit, 1 fill, 2 stretch
};

/// Smart Track reframing (1.1): a window of the source with the canvas aspect
/// ratio, centred at (cx, cy) (fractions of the source frame), `zoom` = 1 is
/// the largest such window that fits in the source (> 1 closer, < 1 wider:
/// the area outside the source shows the background). The window fills the
/// canvas; the clip's own transform (position, scale, rotation, crop as
/// fractions of the window) applies on top. Non-destructive: disabling it
/// restores the normal framing.
struct Reframe {
  bool enabled = false;
  Prop cx, cy, zoom;
};

struct ColorAdjust {
  double brightness = 0, contrast = 0, saturation = 0, exposure = 0, highlights = 0, shadows = 0,
         temperature = 0, tint = 0, sharpness = 0, vibrance = 0;  // -1..1 (exposure in EV)
  double gamma = 1;  // 0.2 .. 5 (1 = unchanged; > 1 brightens mid-tones)
  bool isNeutral() const {
    return brightness == 0 && contrast == 0 && saturation == 0 && exposure == 0 && highlights == 0 && shadows == 0 &&
           temperature == 0 && tint == 0 && sharpness == 0 && vibrance == 0 && gamma == 1;
  }
};

/// Per-clip video effect, applied after colour correction (same code for preview and export).
enum class EffectType { Blur, Sharpen, Vignette, Grayscale, Sepia, Grain, Pixelate, Tint, Glow, Mirror, Denoise };
struct Effect {
  EffectType type = EffectType::Blur;
  double amount = 0.5;          // 0..1
  uint32_t color = 0xFFFF8800;  // tint colour (ARGB)
  bool enabled = true;
};
bool effectFromString(const std::string& s, EffectType& out);

enum class TransitionType {
  None, CrossDissolve, FadeBlack, FadeWhite, SlideLeft, SlideRight, SlideUp, SlideDown, Zoom,
  DipColor, PushLeft, PushRight, PushUp, PushDown, WipeLeft, WipeRight, WipeUp, WipeDown, Blur
};
TransitionType transitionFromString(const std::string& s);

struct SpeedKey {
  double s;      // source time (seconds)
  double speed;  // 0.01 .. 10
  Ease ease = Ease::Linear;
};

/// Maps clip-local output time <-> source time for constant speed, reverse
/// and speed ramps (speed keyframes over source time).
struct TimeMap {
  double in = 0, out = 0;  // source range
  double speed = 1;        // constant speed when no ramp
  bool reverse = false;
  std::vector<SpeedKey> ramp;
  // ramp tables (output time for each source sample point)
  std::vector<double> tabS, tabT;
  void build();
  double duration() const;           // timeline duration of the clip
  double sourceAt(double tau) const; // source time for local output time
  double speedAt(double tau) const;  // instantaneous speed at local output time
  double outputAt(double s) const;   // inverse: local output time for a source time
};

enum class ClipType { Video, Image, Text, Audio };

struct Clip {
  std::string id;
  ClipType type = ClipType::Video;
  std::string media;     // video / audio / image path, or rasterised text PNG
  double start = 0;      // timeline position (seconds)
  TimeMap map;
  double freezeAt = -1;  // >= 0: freeze frame at this source time
  double stillDuration = 5;  // image / text / freeze clips
  double mediaDuration = 1e9;  // length of the source file (transition handles)
  // audio
  double volume = 1;         // linear
  Prop volumeKeys;           // multiplies volume (base 1)
  double fadeIn = 0, fadeOut = 0;          // audio fades (s)
  double videoFadeIn = 0, videoFadeOut = 0; // opacity fades (s)
  bool audioMuted = false;   // video clip: original audio removed / detached
  bool preservePitch = true;
  double pitchSemitones = 0, pitchCents = 0;
  double eqLow = 0, eqMid = 0, eqHigh = 0;  // dB
  double denoise = 0;        // 0..1
  double gainDb = 0;         // normalisation gain
  int audioStream = -1;
  // visual
  Transform tf;
  Reframe reframe;
  ColorAdjust color;
  std::vector<Effect> effects;
  TransitionType transition = TransitionType::None;  // transition INTO this clip from the previous one
  double transitionDur = 0;
  uint32_t transitionColor = 0xFF000000;  // dip to colour
  // audio dynamics
  double compressor = 0;  // 0..1 amount
  bool mono = false;      // fold to mono
  double duration() const;
  double end() const { return start + duration(); }
};

enum class TrackKind { Video, Image, Text, Audio };

struct Track {
  std::string id, name;
  TrackKind kind = TrackKind::Video;
  bool hidden = false, locked = false, muted = false, solo = false;
  double volume = 1;
  std::vector<Clip> clips;  // sorted by start
};

struct Project {
  int width = 1920, height = 1080;
  Rational fps;
  int sampleRate = 48000;
  int bgType = 0;  // 0 colour, 1 blurred, 2 transparent
  uint32_t bgColor = 0xFF000000;
  double masterVolume = 1;
  bool limiter = true;
  std::vector<Track> tracks;  // bottom (V1) to top (text); audio tracks anywhere
  double duration() const;
};

/// Parses the JSON project written by the Dart side. Throws on malformed input.
std::shared_ptr<Project> parseProject(const json& j);

/// Effective transition length between consecutive clips a -> b on a track,
/// limited by the footage available beyond a's out point and before b's in point.
double transitionLength(const Clip& a, const Clip& b);

}  // namespace ve
