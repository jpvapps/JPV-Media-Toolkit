// Multilayer compositor: the same code renders preview frames and export frames.
#pragma once
#include <map>

#include "media.h"
#include "model.h"

namespace ve {

/// Source time for a clip at local output time tau, extrapolated beyond the
/// clip edges (transition handles).
double sourceForLocal(const Clip& c, double tau);

/// Evaluated transform of a clip at a local time (exposed for tests / UI).
struct LayerGeom {
  double x, y, scale, rotation, opacity, cropL, cropT, cropR, cropB;
};
LayerGeom evalGeom(const Clip& c, double tau);

/// Smart Track window in source pixels (may exceed the source when zoom < 1).
struct ReframeWindow {
  double x0 = 0, y0 = 0, w = 0, h = 0;
};
ReframeWindow reframeWindow(const Clip& c, double tau, int iw, int ih, int W, int H);

class Compositor {
 public:
  /// decodeScale: frames are decoded up to decodeScale x the canvas size.
  explicit Compositor(double decodeScale = 1.5) : decodeScale_(decodeScale), pool_(1920, 1080) {}
  /// Renders the project at timeline time t into a W x H premultiplied RGBA image.
  void render(const Project& p, double t, int W, int H, Image& out, bool transparentOk = false);
  void clearCache() {
    pool_.clear();
    colorCache_.clear();
  }

  /// Per-layer modifiers used by transitions.
  struct LayerMods {
    double opacity = 1, dx = 0, dy = 0, zoom = 1;
    double tint = 0;                 // mix towards tintColor (fade / dip)
    uint32_t tintColor = 0xFF000000;
    double mx0 = 0, mx1 = 1, my0 = 0, my1 = 1;  // wipe mask
    double blur = 0;                 // 0..1
  };

 private:
  void drawClip(const Project& p, const Clip& c, double tau, int W, int H, Image& out, const LayerMods& m);
  ImagePtr sourceImage(const Clip& c, double tau);
  void drawBackground(const Project& p, double t, int W, int H, Image& out, bool transparentOk);

  double decodeScale_;
  ReaderPool pool_;
  int poolW_ = 0, poolH_ = 0;
  // colour-adjusted stills (images / text / freeze frames)
  std::map<std::string, ImagePtr> colorCache_;
};

/// Colour adjustments applied to a straight-alpha RGBA image (in place).
void applyColor(Image& img, const ColorAdjust& c);
/// Effect stack applied to a straight-alpha RGBA image; t = timeline time (grain seed).
void applyEffects(Image& img, const std::vector<Effect>& fx, double t);
bool effectsTimeVarying(const std::vector<Effect>& fx);
/// 3-pass box blur (approximately Gaussian), alpha-aware.
void boxBlur(Image& img, int radius);

}  // namespace ve
