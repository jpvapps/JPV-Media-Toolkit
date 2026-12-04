#include "model.h"

#include <algorithm>

namespace ve {

Ease easeFromString(const std::string& s) {
  if (s == "in") return Ease::In;
  if (s == "out") return Ease::Out;
  if (s == "inout") return Ease::InOut;
  if (s == "hold") return Ease::Hold;
  if (s == "bezier") return Ease::Bezier;
  return Ease::Linear;
}

double cubicBezierEase(const double bz[4], double u) {
  u = std::clamp(u, 0.0, 1.0);
  const double x1 = std::clamp(bz[0], 0.0, 1.0), y1 = bz[1], x2 = std::clamp(bz[2], 0.0, 1.0), y2 = bz[3];
  auto bx = [&](double s) { return 3 * x1 * s * (1 - s) * (1 - s) + 3 * x2 * s * s * (1 - s) + s * s * s; };
  auto by = [&](double s) { return 3 * y1 * s * (1 - s) * (1 - s) + 3 * y2 * s * s * (1 - s) + s * s * s; };
  double lo = 0, hi = 1, s = u;
  for (int i = 0; i < 40; ++i) {  // bisection: x(s) is monotonic for x1, x2 in [0, 1]
    s = 0.5 * (lo + hi);
    if (bx(s) < u) lo = s;
    else hi = s;
  }
  return by(s);
}

double applyEase(Ease e, double u) {
  u = std::clamp(u, 0.0, 1.0);
  switch (e) {
    case Ease::Linear: return u;
    case Ease::In: return u * u;
    case Ease::Out: return 1 - (1 - u) * (1 - u);
    case Ease::InOut: return u * u * (3 - 2 * u);
    case Ease::Hold: return 0;
  }
  return u;
}

double Prop::at(double t) const {
  if (keys.empty()) return base;
  if (t <= keys.front().t) return keys.front().v;
  if (t >= keys.back().t) return keys.back().v;
  // keys are sorted; binary search
  auto it = std::upper_bound(keys.begin(), keys.end(), t, [](double x, const Key& k) { return x < k.t; });
  const Key& b = *it;
  const Key& a = *(it - 1);
  double span = b.t - a.t;
  if (span <= 1e-12) return b.v;
  double u = a.ease == Ease::Bezier ? cubicBezierEase(a.bz, (t - a.t) / span)
                                    : applyEase(a.ease, (t - a.t) / span);  // the ease of the segment's first key
  return a.v + (b.v - a.v) * u;
}

TransitionType transitionFromString(const std::string& s) {
  if (s == "dissolve") return TransitionType::CrossDissolve;
  if (s == "fadeBlack") return TransitionType::FadeBlack;
  if (s == "fadeWhite") return TransitionType::FadeWhite;
  if (s == "slideLeft") return TransitionType::SlideLeft;
  if (s == "slideRight") return TransitionType::SlideRight;
  if (s == "slideUp") return TransitionType::SlideUp;
  if (s == "slideDown") return TransitionType::SlideDown;
  if (s == "zoom") return TransitionType::Zoom;
  if (s == "dipColor") return TransitionType::DipColor;
  if (s == "pushLeft") return TransitionType::PushLeft;
  if (s == "pushRight") return TransitionType::PushRight;
  if (s == "pushUp") return TransitionType::PushUp;
  if (s == "pushDown") return TransitionType::PushDown;
  if (s == "wipeLeft") return TransitionType::WipeLeft;
  if (s == "wipeRight") return TransitionType::WipeRight;
  if (s == "wipeUp") return TransitionType::WipeUp;
  if (s == "wipeDown") return TransitionType::WipeDown;
  if (s == "blur") return TransitionType::Blur;
  return TransitionType::None;
}

bool effectFromString(const std::string& s, EffectType& out) {
  static const std::pair<const char*, EffectType> names[] = {
      {"blur", EffectType::Blur},         {"sharpen", EffectType::Sharpen}, {"vignette", EffectType::Vignette},
      {"grayscale", EffectType::Grayscale}, {"sepia", EffectType::Sepia}, {"grain", EffectType::Grain},
      {"pixelate", EffectType::Pixelate}, {"tint", EffectType::Tint},     {"glow", EffectType::Glow},
      {"mirror", EffectType::Mirror},     {"denoise", EffectType::Denoise}};
  for (auto& n : names)
    if (s == n.first) { out = n.second; return true; }
  return false;
}

// ------------------------------------------------------------------ time map
static double rampSpeedAt(const std::vector<SpeedKey>& r, double s) {
  if (s <= r.front().s) return r.front().speed;
  if (s >= r.back().s) return r.back().speed;
  auto it = std::upper_bound(r.begin(), r.end(), s, [](double x, const SpeedKey& k) { return x < k.s; });
  const SpeedKey& b = *it;
  const SpeedKey& a = *(it - 1);
  double span = b.s - a.s;
  if (span <= 1e-12) return b.speed;
  return a.speed + (b.speed - a.speed) * applyEase(a.ease, (s - a.s) / span);
}

void TimeMap::build() {
  tabS.clear();
  tabT.clear();
  speed = std::clamp(speed, 0.01, 10.0);
  if (ramp.empty() || out <= in) return;
  for (auto& k : ramp) k.speed = std::clamp(k.speed, 0.01, 10.0);
  std::sort(ramp.begin(), ramp.end(), [](const SpeedKey& a, const SpeedKey& b) { return a.s < b.s; });
  // integrate dt = ds / speed(s) with ~2 ms source steps (Simpson per step)
  int n = std::clamp((int)((out - in) / 0.002), 64, 400000);
  double h = (out - in) / n;
  tabS.reserve((size_t)n + 1);
  tabT.reserve((size_t)n + 1);
  double t = 0;
  tabS.push_back(in);
  tabT.push_back(0);
  for (int i = 0; i < n; ++i) {
    double s0 = in + i * h, s1 = s0 + h, sm = s0 + h / 2;
    t += h / 6 * (1 / rampSpeedAt(ramp, s0) + 4 / rampSpeedAt(ramp, sm) + 1 / rampSpeedAt(ramp, s1));
    tabS.push_back(s1);
    tabT.push_back(t);
  }
}

double TimeMap::duration() const {
  if (out <= in) return 0;
  if (!tabT.empty()) return tabT.back();
  return (out - in) / speed;
}

static double interpTable(const std::vector<double>& xs, const std::vector<double>& ys, double x) {
  if (x <= xs.front()) return ys.front();
  if (x >= xs.back()) return ys.back();
  auto it = std::upper_bound(xs.begin(), xs.end(), x);
  size_t i = (size_t)(it - xs.begin());
  double u = (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
  return ys[i - 1] + (ys[i] - ys[i - 1]) * u;
}

double TimeMap::sourceAt(double tau) const {
  double fwd;
  if (!tabT.empty()) fwd = interpTable(tabT, tabS, tau);
  else fwd = in + tau * speed;
  fwd = std::clamp(fwd, in, out);
  return reverse ? in + out - fwd : fwd;
}

double TimeMap::speedAt(double tau) const {
  if (tabT.empty()) return speed;
  double s = interpTable(tabT, tabS, tau);
  return rampSpeedAt(ramp, s);
}

double TimeMap::outputAt(double s) const {
  if (reverse) s = in + out - s;
  if (!tabS.empty()) return interpTable(tabS, tabT, s);
  return (s - in) / speed;
}

double Clip::duration() const {
  if (type == ClipType::Image || type == ClipType::Text || freezeAt >= 0) return stillDuration;
  return map.duration();
}

double Project::duration() const {
  double d = 0;
  for (auto& tr : tracks)
    for (auto& c : tr.clips) d = std::max(d, c.end());
  return d;
}

// ------------------------------------------------------------------ parsing
static Prop parseProp(const json& j, const char* key, double def) {
  Prop p;
  p.base = def;
  if (!j.contains(key)) return p;
  const json& v = j[key];
  if (v.is_number()) {
    p.base = v.get<double>();
  } else if (v.is_object()) {
    p.base = v.value("v", def);
    if (v.contains("keys"))
      for (auto& k : v["keys"]) {
        Key key;
        key.t = k.value("t", 0.0);
        key.v = k.value("v", def);
        key.ease = easeFromString(k.value("e", std::string("linear")));
        if (k.contains("b") && k["b"].is_array() && k["b"].size() == 4)
          for (int i = 0; i < 4; ++i) key.bz[i] = k["b"][(size_t)i].get<double>();
        p.keys.push_back(key);
      }
    std::sort(p.keys.begin(), p.keys.end(), [](const Key& a, const Key& b) { return a.t < b.t; });
  }
  return p;
}

static Clip parseClip(const json& c) {
  Clip k;
  k.id = c.value("id", std::string());
  std::string type = c.value("type", std::string("video"));
  k.type = type == "image" ? ClipType::Image : type == "text" ? ClipType::Text : type == "audio" ? ClipType::Audio : ClipType::Video;
  k.media = c.value("media", std::string());
  k.start = c.value("start", 0.0);
  k.map.in = c.value("in", 0.0);
  k.map.out = c.value("out", k.map.in);
  k.map.speed = c.value("speed", 1.0);
  k.map.reverse = c.value("reverse", false);
  if (c.contains("speedKeys"))
    for (auto& s : c["speedKeys"])
      k.map.ramp.push_back({s.value("s", 0.0), s.value("speed", 1.0), easeFromString(s.value("e", std::string("linear")))});
  k.map.build();
  k.freezeAt = c.value("freezeAt", -1.0);
  k.stillDuration = std::max(0.04, c.value("duration", 5.0));
  k.mediaDuration = c.value("mediaDuration", 1e9);
  k.volume = c.value("volume", 1.0);
  k.volumeKeys = parseProp(c, "volumeKeys", 1.0);
  k.fadeIn = c.value("fadeIn", 0.0);
  k.fadeOut = c.value("fadeOut", 0.0);
  k.videoFadeIn = c.value("videoFadeIn", 0.0);
  k.videoFadeOut = c.value("videoFadeOut", 0.0);
  k.audioMuted = c.value("audioMuted", false);
  k.preservePitch = c.value("preservePitch", true);
  k.pitchSemitones = c.value("pitch", 0.0);
  k.pitchCents = c.value("cents", 0.0);
  k.eqLow = c.value("eqLow", 0.0);
  k.eqMid = c.value("eqMid", 0.0);
  k.eqHigh = c.value("eqHigh", 0.0);
  k.denoise = c.value("denoise", 0.0);
  k.gainDb = c.value("gainDb", 0.0);
  k.audioStream = c.value("audioStream", -1);
  json t = c.value("transform", json::object());
  k.tf.x = parseProp(t, "x", 0);
  k.tf.y = parseProp(t, "y", 0);
  k.tf.scale = parseProp(t, "scale", 1);
  k.tf.rotation = parseProp(t, "rotation", 0);
  k.tf.opacity = parseProp(t, "opacity", 1);
  k.tf.flipH = t.value("flipH", false);
  k.tf.flipV = t.value("flipV", false);
  k.tf.crop.l = parseProp(t, "cropL", 0);
  k.tf.crop.t = parseProp(t, "cropT", 0);
  k.tf.crop.r = parseProp(t, "cropR", 0);
  k.tf.crop.b = parseProp(t, "cropB", 0);
  std::string fit = t.value("fit", std::string("fit"));
  k.tf.fit = fit == "fill" ? 1 : fit == "stretch" ? 2 : 0;
  if (c.contains("reframe") && c["reframe"].is_object()) {
    const json& r = c["reframe"];
    k.reframe.enabled = r.value("enabled", false);
    k.reframe.cx = parseProp(r, "cx", 0.5);
    k.reframe.cy = parseProp(r, "cy", 0.5);
    k.reframe.zoom = parseProp(r, "zoom", 1.0);
  }
  json col = c.value("color", json::object());
  k.color.brightness = col.value("brightness", 0.0);
  k.color.contrast = col.value("contrast", 0.0);
  k.color.saturation = col.value("saturation", 0.0);
  k.color.exposure = col.value("exposure", 0.0);
  k.color.highlights = col.value("highlights", 0.0);
  k.color.shadows = col.value("shadows", 0.0);
  k.color.temperature = col.value("temperature", 0.0);
  k.color.tint = col.value("tint", 0.0);
  k.color.sharpness = col.value("sharpness", 0.0);
  k.color.vibrance = col.value("vibrance", 0.0);
  k.color.gamma = std::clamp(col.value("gamma", 1.0), 0.2, 5.0);
  for (auto& ej : c.value("effects", json::array())) {
    Effect e;
    if (!effectFromString(ej.value("type", std::string()), e.type)) continue;  // unknown: ignored
    e.amount = std::clamp(ej.value("amount", 0.5), 0.0, 1.0);
    e.color = (uint32_t)ej.value("color", (int64_t)0xFFFF8800);
    e.enabled = ej.value("enabled", true);
    if (e.enabled && e.amount > 0) k.effects.push_back(e);
  }
  k.compressor = std::clamp(c.value("compressor", 0.0), 0.0, 1.0);
  k.mono = c.value("mono", false);
  json tr = c.value("transition", json::object());
  k.transition = transitionFromString(tr.value("type", std::string()));
  k.transitionDur = std::max(0.0, tr.value("duration", 0.0));
  k.transitionColor = (uint32_t)tr.value("color", (int64_t)0xFF000000);
  return k;
}

std::shared_ptr<Project> parseProject(const json& j) {
  auto p = std::make_shared<Project>();
  p->width = std::clamp(j.value("width", 1920), 16, 8192) & ~1;
  p->height = std::clamp(j.value("height", 1080), 16, 8192) & ~1;
  json f = j.value("fps", json::object());
  p->fps.num = std::max<int64_t>(1, f.value("num", (int64_t)30));
  p->fps.den = std::max<int64_t>(1, f.value("den", (int64_t)1));
  p->sampleRate = j.value("sampleRate", 48000);
  json bg = j.value("background", json::object());
  std::string bt = bg.value("type", std::string("color"));
  p->bgType = bt == "blur" ? 1 : bt == "transparent" ? 2 : 0;
  p->bgColor = (uint32_t)bg.value("color", (int64_t)0xFF000000);
  p->masterVolume = j.value("masterVolume", 1.0);
  p->limiter = j.value("limiter", true);
  for (auto& tj : j.value("tracks", json::array())) {
    Track t;
    t.id = tj.value("id", std::string());
    t.name = tj.value("name", std::string());
    std::string kind = tj.value("kind", std::string("video"));
    t.kind = kind == "image" ? TrackKind::Image : kind == "text" ? TrackKind::Text : kind == "audio" ? TrackKind::Audio : TrackKind::Video;
    t.hidden = tj.value("hidden", false);
    t.locked = tj.value("locked", false);
    t.muted = tj.value("muted", false);
    t.solo = tj.value("solo", false);
    t.volume = tj.value("volume", 1.0);
    for (auto& cj : tj.value("clips", json::array())) {
      Clip c = parseClip(cj);
      c.map.out = std::max(c.map.out, c.map.in);
      t.clips.push_back(std::move(c));
    }
    std::sort(t.clips.begin(), t.clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
    p->tracks.push_back(std::move(t));
  }
  return p;
}

double transitionLength(const Clip& a, const Clip& b) {
  if (b.transition == TransitionType::None || b.transitionDur <= 0) return 0;
  double d = b.transitionDur;
  d = std::min(d, std::min(a.duration(), b.duration()));  // never longer than a clip
  bool needsHandles = !(b.transition == TransitionType::FadeBlack || b.transition == TransitionType::FadeWhite ||
                        b.transition == TransitionType::DipColor);
  if (!needsHandles) return d;
  // footage available after a's out point and before b's in point (timeline seconds)
  auto handleAfter = [](const Clip& c) {
    if (c.type == ClipType::Image || c.type == ClipType::Text || c.freezeAt >= 0) return 1e9;
    double mediaDur = c.mediaDuration;
    return c.map.reverse ? c.map.in / c.map.speed : std::max(0.0, mediaDur - c.map.out) / c.map.speed;
  };
  auto handleBefore = [](const Clip& c) {
    if (c.type == ClipType::Image || c.type == ClipType::Text || c.freezeAt >= 0) return 1e9;
    double mediaDur = c.mediaDuration;
    return c.map.reverse ? std::max(0.0, mediaDur - c.map.out) / c.map.speed : c.map.in / c.map.speed;
  };
  double h = std::min(handleAfter(a), handleBefore(b));
  return std::min(d, 2 * h);
}

}  // namespace ve
