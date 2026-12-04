#include "compositor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ve {

double sourceForLocal(const Clip& c, double tau) {
  if (c.freezeAt >= 0) return c.freezeAt;
  if (c.type == ClipType::Image || c.type == ClipType::Text) return 0;
  double d = c.map.duration();
  double dir = c.map.reverse ? -1 : 1;
  if (tau < 0) {
    double sp = c.map.ramp.empty() ? c.map.speed : c.map.speedAt(0);
    return c.map.sourceAt(0) + dir * tau * sp;
  }
  if (tau > d) {
    double sp = c.map.ramp.empty() ? c.map.speed : c.map.speedAt(d);
    return c.map.sourceAt(d) + dir * (tau - d) * sp;
  }
  return c.map.sourceAt(tau);
}

LayerGeom evalGeom(const Clip& c, double tau) {
  const Transform& t = c.tf;
  return {t.x.at(tau), t.y.at(tau), std::max(0.001, t.scale.at(tau)), t.rotation.at(tau),
          std::clamp(t.opacity.at(tau), 0.0, 1.0), std::clamp(t.crop.l.at(tau), 0.0, 0.95),
          std::clamp(t.crop.t.at(tau), 0.0, 0.95), std::clamp(t.crop.r.at(tau), 0.0, 0.95),
          std::clamp(t.crop.b.at(tau), 0.0, 0.95)};
}

// ------------------------------------------------------------------ colour
static inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

void applyColor(Image& img, const ColorAdjust& c) {
  if (c.isNeutral()) return;
  const float expo = std::pow(2.f, (float)c.exposure);
  const float bright = (float)c.brightness * 0.3f;
  const float contrast = 1.f + (float)c.contrast;
  const float sat = 1.f + (float)c.saturation;
  const float vib = (float)c.vibrance;
  const float temp = (float)c.temperature * 0.12f, tint = (float)c.tint * 0.10f;
  const float hi = (float)c.highlights * 0.5f, sh = (float)c.shadows * 0.5f;
  uint8_t lut[3][256];  // per-channel tone curve (exposure, brightness, contrast, temperature, tint)
  for (int ch = 0; ch < 3; ++ch)
    for (int i = 0; i < 256; ++i) {
      float v = i / 255.f;
      v *= expo;
      if (ch == 0) v += temp;
      if (ch == 2) v -= temp;
      if (ch == 1) v -= tint;
      else v += tint * 0.5f;
      v += bright;
      // highlights / shadows: soft curves on the upper and lower parts
      float l = clamp01(v);
      v += hi * l * l * (l > 0.5f ? 1.f : 0.f) * 0.8f + sh * (1 - l) * (1 - l) * (l < 0.5f ? 1.f : 0.f) * 0.8f;
      v = (v - 0.5f) * contrast + 0.5f;
      if (c.gamma != 1) v = std::pow(clamp01(v), 1.f / (float)c.gamma);
      lut[ch][i] = (uint8_t)std::lround(clamp01(v) * 255.f);
    }
  const size_t n = (size_t)img.w * img.h;
  uint8_t* p = img.px.data();
  for (size_t i = 0; i < n; ++i, p += 4) {
    float r = lut[0][p[0]], g = lut[1][p[1]], b = lut[2][p[2]];
    if (sat != 1.f || vib != 0.f) {
      float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
      float mx = std::max({r, g, b}), mn = std::min({r, g, b});
      float curSat = mx > 0 ? (mx - mn) / mx : 0;
      float k = sat * (1.f + vib * (1.f - curSat));  // vibrance boosts dull colours more
      r = y + (r - y) * k;
      g = y + (g - y) * k;
      b = y + (b - y) * k;
    }
    p[0] = (uint8_t)std::clamp((int)std::lround(r), 0, 255);
    p[1] = (uint8_t)std::clamp((int)std::lround(g), 0, 255);
    p[2] = (uint8_t)std::clamp((int)std::lround(b), 0, 255);
  }
  if (c.sharpness != 0 && img.w > 2 && img.h > 2) {
    // unsharp mask (3x3 box), negative values soften
    float amt = (float)c.sharpness * 1.5f;
    Image src = img;
    for (int y = 1; y < img.h - 1; ++y)
      for (int x = 1; x < img.w - 1; ++x)
        for (int ch = 0; ch < 3; ++ch) {
          int s = 0;
          for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) s += src.row(y + dy)[(x + dx) * 4 + ch];
          float blur = s / 9.f, v = src.row(y)[x * 4 + ch];
          img.row(y)[x * 4 + ch] = (uint8_t)std::clamp((int)std::lround(v + (v - blur) * amt), 0, 255);
        }
  }
}


// ------------------------------------------------------------------ effects
/// Box blur of a straight-alpha image (premultiplied internally so transparent
/// edges do not bleed dark fringes). Three passes approximate a Gaussian.
void boxBlur(Image& img, int r) {
  if (r < 1 || img.w < 2 || img.h < 2) return;
  const int W = img.w, H = img.h;
  std::vector<float> a((size_t)W * H * 4), b(a.size());
  for (size_t i = 0; i < (size_t)W * H; ++i) {
    const uint8_t* q = &img.px[i * 4];
    float al = q[3] / 255.f;
    a[i * 4] = q[0] * al; a[i * 4 + 1] = q[1] * al; a[i * 4 + 2] = q[2] * al; a[i * 4 + 3] = q[3];
  }
  auto pass = [&](std::vector<float>& src, std::vector<float>& dst, bool horiz) {
    int len = horiz ? W : H, lines = horiz ? H : W;
    for (int l = 0; l < lines; ++l) {
      auto idx = [&](int k) { return horiz ? ((size_t)l * W + k) * 4 : ((size_t)k * W + l) * 4; };
      float acc[4] = {0, 0, 0, 0};
      for (int k = -r; k <= r; ++k) {
        size_t j = idx(std::clamp(k, 0, len - 1));
        for (int c = 0; c < 4; ++c) acc[c] += src[j + c];
      }
      const float inv = 1.f / (2 * r + 1);
      for (int k = 0; k < len; ++k) {
        size_t o = idx(k);
        for (int c = 0; c < 4; ++c) dst[o + c] = acc[c] * inv;
        size_t add = idx(std::min(k + r + 1, len - 1)), sub = idx(std::max(k - r, 0));
        for (int c = 0; c < 4; ++c) acc[c] += src[add + c] - src[sub + c];
      }
    }
  };
  for (int it = 0; it < 3; ++it) {
    pass(a, b, true);
    pass(b, a, false);
  }
  for (size_t i = 0; i < (size_t)W * H; ++i) {
    float al = a[i * 4 + 3];
    uint8_t* q = &img.px[i * 4];
    float k = al > 0.5f ? 255.f / al : 0.f;
    q[0] = (uint8_t)std::clamp((int)std::lround(a[i * 4] * k), 0, 255);
    q[1] = (uint8_t)std::clamp((int)std::lround(a[i * 4 + 1] * k), 0, 255);
    q[2] = (uint8_t)std::clamp((int)std::lround(a[i * 4 + 2] * k), 0, 255);
    q[3] = (uint8_t)std::clamp((int)std::lround(al), 0, 255);
  }
}

static inline uint32_t hash32(uint32_t x) {
  x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
  return x;
}

bool effectsTimeVarying(const std::vector<Effect>& fx) {
  for (auto& e : fx)
    if (e.type == EffectType::Grain) return true;
  return false;
}

void applyEffects(Image& img, const std::vector<Effect>& fx, double t) {
  const int W = img.w, H = img.h;
  if (W < 2 || H < 2) return;
  for (const Effect& e : fx) {
    if (!e.enabled || e.amount <= 0) continue;
    const float k = (float)e.amount;
    uint8_t* p = img.px.data();
    const size_t n = (size_t)W * H;
    switch (e.type) {
      case EffectType::Blur: boxBlur(img, std::max(1, (int)std::lround(k * H * 0.04))); break;
      case EffectType::Sharpen: {
        ColorAdjust c;
        c.sharpness = k;
        applyColor(img, c);
        break;
      }
      case EffectType::Denoise: {
        // edge-preserving 3x3 smoothing: neighbours that differ less than a threshold are averaged
        Image src = img;
        const int thr = 6 + (int)(k * 30);
        for (int y = 1; y < H - 1; ++y)
          for (int x = 1; x < W - 1; ++x)
            for (int ch = 0; ch < 3; ++ch) {
              int c0 = src.row(y)[x * 4 + ch], s = 0, cnt = 0;
              for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                  int v = src.row(y + dy)[(x + dx) * 4 + ch];
                  if (std::abs(v - c0) <= thr) { s += v; ++cnt; }
                }
              img.row(y)[x * 4 + ch] = (uint8_t)((s + cnt / 2) / cnt);
            }
        break;
      }
      case EffectType::Vignette: {
        const float cx = W / 2.f, cy = H / 2.f, rr = std::sqrt(cx * cx + cy * cy);
        for (int y = 0; y < H; ++y)
          for (int x = 0; x < W; ++x) {
            float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / rr;  // 0 centre .. 1 corner
            float f = 1.f - k * std::clamp((d - 0.35f) / 0.65f, 0.f, 1.f) * std::clamp((d - 0.35f) / 0.65f, 0.f, 1.f) * 1.2f;
            f = std::max(0.f, f);
            uint8_t* q = img.row(y) + x * 4;
            for (int ch = 0; ch < 3; ++ch) q[ch] = (uint8_t)(q[ch] * f + 0.5f);
          }
        break;
      }
      case EffectType::Grayscale:
      case EffectType::Sepia:
        for (size_t i = 0; i < n; ++i, p += 4) {
          float r = p[0], g = p[1], b = p[2];
          float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
          float tr = y, tg = y, tb = y;
          if (e.type == EffectType::Sepia) {
            tr = std::min(255.f, 0.393f * r + 0.769f * g + 0.189f * b);
            tg = std::min(255.f, 0.349f * r + 0.686f * g + 0.168f * b);
            tb = std::min(255.f, 0.272f * r + 0.534f * g + 0.131f * b);
          }
          p[0] = (uint8_t)(r + (tr - r) * k + 0.5f);
          p[1] = (uint8_t)(g + (tg - g) * k + 0.5f);
          p[2] = (uint8_t)(b + (tb - b) * k + 0.5f);
        }
        break;
      case EffectType::Grain: {
        // deterministic per frame: preview and export show identical grain
        uint32_t seed = hash32((uint32_t)std::llround(t * 1000.0) + 0x9e3779b9u);
        const float amp = k * 40.f;
        for (size_t i = 0; i < n; ++i, p += 4) {
          float g = ((hash32((uint32_t)i ^ seed) & 0xffff) / 65535.f - 0.5f) * 2.f * amp;
          for (int ch = 0; ch < 3; ++ch) p[ch] = (uint8_t)std::clamp((int)std::lround(p[ch] + g), 0, 255);
        }
        break;
      }
      case EffectType::Pixelate: {
        int bs = std::max(2, (int)std::lround(k * H / 20.0));
        for (int by = 0; by < H; by += bs)
          for (int bx = 0; bx < W; bx += bs) {
            int ex = std::min(W, bx + bs), ey = std::min(H, by + bs);
            long acc[4] = {0, 0, 0, 0};
            for (int y = by; y < ey; ++y)
              for (int x = bx; x < ex; ++x)
                for (int ch = 0; ch < 4; ++ch) acc[ch] += img.row(y)[x * 4 + ch];
            long cnt = (long)(ex - bx) * (ey - by);
            for (int y = by; y < ey; ++y)
              for (int x = bx; x < ex; ++x)
                for (int ch = 0; ch < 4; ++ch) img.row(y)[x * 4 + ch] = (uint8_t)(acc[ch] / cnt);
          }
        break;
      }
      case EffectType::Tint: {
        float tr = (e.color >> 16) & 255, tg = (e.color >> 8) & 255, tb = e.color & 255;
        for (size_t i = 0; i < n; ++i, p += 4) {
          float y = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.f;
          p[0] = (uint8_t)(p[0] + (tr * y - p[0]) * k + 0.5f);
          p[1] = (uint8_t)(p[1] + (tg * y - p[1]) * k + 0.5f);
          p[2] = (uint8_t)(p[2] + (tb * y - p[2]) * k + 0.5f);
        }
        break;
      }
      case EffectType::Glow: {
        // bright areas blurred and added back with a screen blend
        Image bright = img;
        for (size_t i = 0; i < n; ++i) {
          uint8_t* q = &bright.px[i * 4];
          float y = 0.2126f * q[0] + 0.7152f * q[1] + 0.0722f * q[2];
          float m = std::clamp((y - 150.f) / 105.f, 0.f, 1.f);
          for (int ch = 0; ch < 3; ++ch) q[ch] = (uint8_t)(q[ch] * m);
        }
        boxBlur(bright, std::max(2, (int)(H * 0.025)));
        for (size_t i = 0; i < n; ++i, p += 4) {
          const uint8_t* q = &bright.px[i * 4];
          for (int ch = 0; ch < 3; ++ch) {
            float a = p[ch] / 255.f, b = q[ch] / 255.f * k * 1.5f;
            p[ch] = (uint8_t)std::clamp((int)std::lround((1 - (1 - a) * (1 - std::min(1.f, b))) * 255.f), 0, 255);
          }
        }
        break;
      }
      case EffectType::Mirror:
        // left half reflected onto the right half (amount ignored except 0 = off)
        for (int y = 0; y < H; ++y) {
          uint8_t* r = img.row(y);
          for (int x = W / 2; x < W; ++x) std::memcpy(r + x * 4, r + (W - 1 - x) * 4, 4);
        }
        break;
    }
  }
}

// ------------------------------------------------------------------ drawing
/// Bilinear sample of straight-alpha RGBA; returns premultiplied floats.
static inline void sample(const Image& s, float fx, float fy, float out[4]) {
  fx -= 0.5f;
  fy -= 0.5f;
  int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
  float ax = fx - x0, ay = fy - y0;
  float acc[4] = {0, 0, 0, 0};
  for (int j = 0; j < 2; ++j)
    for (int i = 0; i < 2; ++i) {
      int x = x0 + i, y = y0 + j;
      float w = (i ? ax : 1 - ax) * (j ? ay : 1 - ay);
      if (x < 0 || y < 0 || x >= s.w || y >= s.h || w <= 0) continue;
      const uint8_t* q = s.row(y) + x * 4;
      float a = q[3] * w;
      acc[0] += q[0] * a;
      acc[1] += q[1] * a;
      acc[2] += q[2] * a;
      acc[3] += a;
    }
  out[0] = acc[0] / 255.f;
  out[1] = acc[1] / 255.f;
  out[2] = acc[2] / 255.f;
  out[3] = acc[3];
}

/// Draws src (straight alpha) into dst (premultiplied) with the affine map
/// dst = M * src_px, using the inverse for sampling. Clip rect in src pixels.
struct DrawMods {
  double tintAmt = 0;            // 0..1 mix towards tint colour (fade to black / white / dip to colour)
  float tr = 0, tg = 0, tb = 0;  // tint colour 0..255
  double mx0 = 0, mx1 = 1, my0 = 0, my1 = 1;  // destination mask (fractions of the canvas) for wipes
};

static void drawAffine(const Image& src, Image& dst, const double M[6], double opacity, double sx0, double sy0,
                       double sx1, double sy1, const DrawMods& dm = DrawMods()) {
  // inverse of [a b c; d e f]
  double a = M[0], b = M[1], c = M[2], d = M[3], e = M[4], f = M[5];
  double det = a * e - b * d;
  if (std::fabs(det) < 1e-12 || opacity <= 0.001) return;
  double ia = e / det, ib = -b / det, id = -d / det, ie = a / det;
  double ic = -(ia * c + ib * f), iff = -(id * c + ie * f);
  // destination bounding box of the clip rectangle
  double xs[4] = {sx0, sx1, sx0, sx1}, ys[4] = {sy0, sy0, sy1, sy1};
  double minx = 1e18, miny = 1e18, maxx = -1e18, maxy = -1e18;
  for (int k = 0; k < 4; ++k) {
    double X = a * xs[k] + b * ys[k] + c, Y = d * xs[k] + e * ys[k] + f;
    minx = std::min(minx, X);
    maxx = std::max(maxx, X);
    miny = std::min(miny, Y);
    maxy = std::max(maxy, Y);
  }
  int x0 = std::max(0, (int)std::floor(minx)), x1 = std::min(dst.w, (int)std::ceil(maxx) + 1);
  int y0 = std::max(0, (int)std::floor(miny)), y1 = std::min(dst.h, (int)std::ceil(maxy) + 1);
  const double mX0 = dm.mx0 * dst.w, mX1 = dm.mx1 * dst.w, mY0 = dm.my0 * dst.h, mY1 = dm.my1 * dst.h;
  const bool masked = dm.mx0 > 0 || dm.mx1 < 1 || dm.my0 > 0 || dm.my1 < 1;
  x0 = std::max(x0, (int)std::floor(mX0) - 1);
  x1 = std::min(x1, (int)std::ceil(mX1) + 1);
  y0 = std::max(y0, (int)std::floor(mY0) - 1);
  y1 = std::min(y1, (int)std::ceil(mY1) + 1);
  const float op = (float)opacity, tk = (float)dm.tintAmt;
  for (int y = y0; y < y1; ++y) {
    uint8_t* row = dst.row(y);
    double py = y + 0.5;
    for (int x = x0; x < x1; ++x) {
      double px = x + 0.5;
      double u = ia * px + ib * py + ic, v = id * px + ie * py + iff;
      if (u < sx0 - 0.5 || v < sy0 - 0.5 || u > sx1 + 0.5 || v > sy1 + 0.5) continue;
      float s[4];
      sample(src, (float)u, (float)v, s);
      // soft edge at the crop rectangle
      float edge = (float)std::clamp(std::min({u - sx0 + 0.5, sx1 - u + 0.5, v - sy0 + 0.5, sy1 - v + 0.5}), 0.0, 1.0);
      if (masked) edge *= (float)std::clamp(std::min({px - mX0, mX1 - px, py - mY0, mY1 - py}) + 0.5, 0.0, 1.0);
      float al = s[3] * op * edge;  // 0..255
      if (al <= 0.01f) continue;
      float k = op * edge;
      float r = s[0] * k, g = s[1] * k, bb = s[2] * k;  // premultiplied 0..255
      if (tk > 0) {
        float a1 = al / 255.f;
        r += (dm.tr * a1 - r) * tk;
        g += (dm.tg * a1 - g) * tk;
        bb += (dm.tb * a1 - bb) * tk;
      }
      uint8_t* q = row + x * 4;
      float ia2 = 1.f - al / 255.f;
      q[0] = (uint8_t)std::min(255.f, r + q[0] * ia2 + 0.5f);
      q[1] = (uint8_t)std::min(255.f, g + q[1] * ia2 + 0.5f);
      q[2] = (uint8_t)std::min(255.f, bb + q[2] * ia2 + 0.5f);
      q[3] = (uint8_t)std::min(255.f, al + q[3] * ia2 + 0.5f);
    }
  }
}

ImagePtr Compositor::sourceImage(const Clip& c, double tau) {
  VideoReader* r = pool_.video(c.media);
  if (!r) return nullptr;
  bool still = c.type == ClipType::Image || c.type == ClipType::Text || c.freezeAt >= 0;
  ImagePtr img = r->frameAt(still && c.freezeAt < 0 ? 0 : sourceForLocal(c, tau));
  if (!img || (c.color.isNeutral() && c.effects.empty())) return img;
  if (still && !effectsTimeVarying(c.effects)) {
    char key[640];
    int n = std::snprintf(key, sizeof key, "%s|%.4f|%g|%g|%g|%g|%g|%g|%g|%g|%g|%g|%g|%dx%d", c.media.c_str(), c.freezeAt,
                          c.color.brightness, c.color.contrast, c.color.saturation, c.color.exposure, c.color.highlights,
                          c.color.shadows, c.color.temperature, c.color.tint, c.color.sharpness, c.color.vibrance,
                          c.color.gamma, img->w, img->h);
    std::string k(key, (size_t)std::max(0, std::min(n, (int)sizeof key - 1)));
    for (auto& e : c.effects) k += "|" + std::to_string((int)e.type) + ":" + std::to_string(e.amount) + ":" + std::to_string(e.color);
    auto it = colorCache_.find(k);
    if (it != colorCache_.end()) return it->second;
    auto copy = std::make_shared<Image>(*img);
    applyColor(*copy, c.color);
    applyEffects(*copy, c.effects, 0);
    if (colorCache_.size() > 64) colorCache_.clear();
    colorCache_[k] = copy;
    return copy;
  }
  auto copy = std::make_shared<Image>(*img);
  applyColor(*copy, c.color);
  applyEffects(*copy, c.effects, c.start + tau);
  return copy;
}

ReframeWindow reframeWindow(const Clip& c, double tau, int iw, int ih, int W, int H) {
  const double A = (double)W / std::max(1, H);
  double mw, mh;  // largest canvas-aspect window inside the source
  if ((double)iw / std::max(1, ih) > A) {
    mh = ih;
    mw = ih * A;
  } else {
    mw = iw;
    mh = iw / A;
  }
  // reframe keys are in SOURCE seconds: the framing stays attached to the
  // footage through splits, trims and speed changes
  // (images: clip time, so a still can be panned; freeze frames: the frozen source time)
  const double s = c.type == ClipType::Image ? tau : (c.freezeAt >= 0 ? c.freezeAt : sourceForLocal(c, tau));
  const double z = std::clamp(c.reframe.zoom.at(s), 0.2, 20.0);
  ReframeWindow w;
  w.w = mw / z;
  w.h = mh / z;
  double cx = std::clamp(c.reframe.cx.at(s), -1.0, 2.0) * iw, cy = std::clamp(c.reframe.cy.at(s), -1.0, 2.0) * ih;
  // keep the window inside the source when it fits (no black borders)
  cx = w.w <= iw ? std::clamp(cx, w.w / 2, iw - w.w / 2) : iw / 2.0;
  cy = w.h <= ih ? std::clamp(cy, w.h / 2, ih - w.h / 2) : ih / 2.0;
  w.x0 = cx - w.w / 2;
  w.y0 = cy - w.h / 2;
  return w;
}

void Compositor::drawClip(const Project& p, const Clip& c, double tau, int W, int H, Image& out, const LayerMods& m) {
  ImagePtr img = sourceImage(c, tau);
  if (!img || img->w == 0) return;
  if (m.blur > 0) {  // blur transition
    auto copy = std::make_shared<Image>(*img);
    boxBlur(*copy, std::max(1, (int)std::lround(m.blur * copy->h * 0.04)));
    img = copy;
  }
  LayerGeom g = evalGeom(c, tau);
  double op = g.opacity * m.opacity;
  double dur = c.duration();
  // fades apply inside the clip only (not in transition handles)
  if (c.videoFadeIn > 0 && tau >= 0 && tau < c.videoFadeIn) op *= tau / c.videoFadeIn;
  if (c.videoFadeOut > 0 && tau <= dur && tau > dur - c.videoFadeOut) op *= (dur - tau) / c.videoFadeOut;
  if (op <= 0.001) return;
  double sx0 = g.cropL * img->w, sx1 = img->w * (1 - g.cropR), sy0 = g.cropT * img->h, sy1 = img->h * (1 - g.cropB);
  double mx = (sx0 + sx1) / 2, my = (sy0 + sy1) / 2;
  double kx, ky;
  const bool reframed = c.reframe.enabled && c.type != ClipType::Text;
  if (reframed) {
    // Smart Track window: canvas aspect, centred on the subject
    const ReframeWindow w = reframeWindow(c, tau, img->w, img->h, W, H);
    // the clip crop applies as fractions of the window
    double wx0 = w.x0 + g.cropL * w.w, wx1 = w.x0 + w.w * (1 - g.cropR);
    double wy0 = w.y0 + g.cropT * w.h, wy1 = w.y0 + w.h * (1 - g.cropB);
    mx = (wx0 + wx1) / 2;
    my = (wy0 + wy1) / 2;
    kx = ky = W / w.w;
    // only source pixels are sampled (window parts outside the source show the background)
    sx0 = std::max(0.0, wx0);
    sx1 = std::min((double)img->w, wx1);
    sy0 = std::max(0.0, wy0);
    sy1 = std::min((double)img->h, wy1);
    if (sx1 - sx0 < 1 || sy1 - sy0 < 1) return;
  }
  if (sx1 - sx0 < 1 || sy1 - sy0 < 1) return;
  double cw = sx1 - sx0, ch = sy1 - sy0;
  if (reframed) {
    // kx / ky already set from the window
  } else if (c.type == ClipType::Text) {
    // text bitmaps are rasterised for a 1080-pixel-high canvas: keep that size ratio
    kx = ky = H / 1080.0;
  } else if (c.tf.fit == 2) {
    kx = W / cw;
    ky = H / ch;
  } else {
    double k = c.tf.fit == 1 ? std::max(W / cw, H / ch) : std::min(W / cw, H / ch);
    kx = ky = k;
  }
  kx *= g.scale * m.zoom * (c.tf.flipH ? -1 : 1);
  ky *= g.scale * m.zoom * (c.tf.flipV ? -1 : 1);
  double rad = g.rotation * M_PI / 180.0;
  double cs = std::cos(rad), sn = std::sin(rad);
  double cx = W / 2.0 + (g.x + m.dx) * W, cy = H / 2.0 + (g.y + m.dy) * H;
  // dst = T(cx,cy) * R * S * T(-mx,-my) * src
  double M[6] = {cs * kx, -sn * ky, 0, sn * kx, cs * ky, 0};
  M[2] = cx - (M[0] * mx + M[1] * my);
  M[5] = cy - (M[3] * mx + M[4] * my);
  DrawMods dm;
  dm.tintAmt = m.tint;
  dm.tr = (float)((m.tintColor >> 16) & 255);
  dm.tg = (float)((m.tintColor >> 8) & 255);
  dm.tb = (float)(m.tintColor & 255);
  dm.mx0 = m.mx0; dm.mx1 = m.mx1; dm.my0 = m.my0; dm.my1 = m.my1;
  drawAffine(*img, out, M, op, sx0, sy0, sx1, sy1, dm);
  (void)p;
}

void Compositor::drawBackground(const Project& p, double t, int W, int H, Image& out, bool transparentOk) {
  if (p.bgType == 2 && transparentOk) {
    std::fill(out.px.begin(), out.px.end(), 0);
    return;
  }
  uint32_t c = p.bgColor;
  uint8_t r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
  for (size_t i = 0; i < out.px.size(); i += 4) {
    out.px[i] = r;
    out.px[i + 1] = g;
    out.px[i + 2] = b;
    out.px[i + 3] = 255;
  }
  if (p.bgType != 1) return;
  // blurred background from the first visible video clip at t
  for (const Track& tr : p.tracks) {
    if (tr.kind != TrackKind::Video || tr.hidden) continue;
    for (const Clip& cl : tr.clips) {
      if (t < cl.start || t >= cl.end()) continue;
      ImagePtr img = sourceImage(cl, t - cl.start);
      if (!img) return;
      int sw = std::max(8, W / 16), sh = std::max(8, H / 16);
      Image small(sw, sh);
      double k = std::max((double)sw / img->w, (double)sh / img->h);
      for (int y = 0; y < sh; ++y)
        for (int x = 0; x < sw; ++x) {
          double u = (x + 0.5 - sw / 2.0) / k + img->w / 2.0, v = (y + 0.5 - sh / 2.0) / k + img->h / 2.0;
          int iu = std::clamp((int)u, 0, img->w - 1), iv = std::clamp((int)v, 0, img->h - 1);
          std::memcpy(small.row(y) + x * 4, img->row(iv) + iu * 4, 4);
        }
      for (int pass = 0; pass < 3; ++pass) {  // box blur
        Image tmp = small;
        for (int y = 0; y < sh; ++y)
          for (int x = 0; x < sw; ++x)
            for (int ch = 0; ch < 3; ++ch) {
              int s = 0, n = 0;
              for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                  int xx = x + dx, yy = y + dy;
                  if (xx < 0 || yy < 0 || xx >= sw || yy >= sh) continue;
                  s += tmp.row(yy)[xx * 4 + ch];
                  ++n;
                }
              small.row(y)[x * 4 + ch] = (uint8_t)(s / n * 0.7);  // darker so the subject stands out
            }
      }
      for (int y = 0; y < sh; ++y)
        for (int x = 0; x < sw; ++x) small.row(y)[x * 4 + 3] = 255;
      double M[6] = {(double)W / sw, 0, 0, 0, (double)H / sh, 0};
      drawAffine(small, out, M, 1.0, 0, 0, sw, sh);
      return;
    }
  }
}

/// Layer modifiers for one side of a transition at progress pr (0..1).
/// Returns false when the layer is not drawn at all at this moment.
static bool transitionMods(TransitionType t, uint32_t color, double pr, bool incoming, Compositor::LayerMods& m) {
  auto dip = [&](uint32_t c) {
    m.tintColor = c;
    if (incoming) {
      if (pr < 0.5) return false;
      m.tint = 1 - (pr - 0.5) * 2;
    } else {
      if (pr >= 0.5) return false;
      m.tint = pr * 2;
    }
    return true;
  };
  switch (t) {
    case TransitionType::CrossDissolve:
      if (incoming) m.opacity = pr;  // B over A with rising opacity
      return true;
    case TransitionType::FadeBlack: return dip(0xFF000000);
    case TransitionType::FadeWhite: return dip(0xFFFFFFFF);
    case TransitionType::DipColor: return dip(color);
    // slide: B moves in over a still A
    case TransitionType::SlideLeft: if (incoming) m.dx = 1 - pr; return true;
    case TransitionType::SlideRight: if (incoming) m.dx = -(1 - pr); return true;
    case TransitionType::SlideUp: if (incoming) m.dy = 1 - pr; return true;
    case TransitionType::SlideDown: if (incoming) m.dy = -(1 - pr); return true;
    // push: B pushes A out of the frame
    case TransitionType::PushLeft: m.dx = incoming ? 1 - pr : -pr; return true;
    case TransitionType::PushRight: m.dx = incoming ? -(1 - pr) : pr; return true;
    case TransitionType::PushUp: m.dy = incoming ? 1 - pr : -pr; return true;
    case TransitionType::PushDown: m.dy = incoming ? -(1 - pr) : pr; return true;
    // wipe: B revealed behind a moving edge
    case TransitionType::WipeLeft: if (incoming) m.mx0 = 1 - pr; return true;
    case TransitionType::WipeRight: if (incoming) m.mx1 = pr; return true;
    case TransitionType::WipeUp: if (incoming) m.my0 = 1 - pr; return true;
    case TransitionType::WipeDown: if (incoming) m.my1 = pr; return true;
    case TransitionType::Zoom:
      if (incoming) { m.zoom = 0.6 + 0.4 * pr; m.opacity = pr; }
      else { m.zoom = 1 + 0.5 * pr; m.opacity = 1 - pr; }
      return true;
    case TransitionType::Blur:
      m.blur = 1 - std::fabs(pr - 0.5) * 2;  // strongest at the cut
      if (incoming) m.opacity = pr;
      return true;
    default: return true;
  }
}

void Compositor::render(const Project& p, double t, int W, int H, Image& out, bool transparentOk) {
  if (out.w != W || out.h != H) out = Image(W, H);
  int pw = (int)std::lround(W * decodeScale_), ph = (int)std::lround(H * decodeScale_);
  if (pw != poolW_ || ph != poolH_) {
    pool_.setSize(pw, ph);
    poolW_ = pw;
    poolH_ = ph;
  }
  drawBackground(p, t, W, H, out, transparentOk);
  for (const Track& tr : p.tracks) {
    if (tr.kind == TrackKind::Audio || tr.hidden) continue;
    const auto& cl = tr.clips;
    for (size_t i = 0; i < cl.size(); ++i) {
      const Clip& c = cl[i];
      // transition with the next clip on this track
      double dNext = (i + 1 < cl.size()) ? transitionLength(c, cl[i + 1]) : 0;
      double dPrev = i > 0 ? transitionLength(cl[i - 1], c) : 0;
      double from = c.start - dPrev / 2, to = c.end() + dNext / 2;
      if (t < from || t >= to) continue;
      double tau = t - c.start;
      LayerMods m;
      // incoming side of a transition (this clip = B)
      if (dPrev > 0 && t < c.start + dPrev / 2) {
        double pr = (t - (c.start - dPrev / 2)) / dPrev;  // 0..1 across the transition
        if (!transitionMods(c.transition, c.transitionColor, pr, true, m)) continue;
      }
      // outgoing side (this clip = A)
      if (dNext > 0 && t >= c.end() - dNext / 2) {
        const Clip& b = cl[i + 1];
        double pr = (t - (b.start - dNext / 2)) / dNext;
        if (!transitionMods(b.transition, b.transitionColor, pr, false, m)) continue;
      }
      drawClip(p, c, tau, W, H, out, m);
    }
  }
}

}  // namespace ve
