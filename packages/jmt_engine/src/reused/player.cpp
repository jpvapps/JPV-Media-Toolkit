#include "player.h"

#include <chrono>
#include <cstdio>
#include <cstring>

#include "../third_party/miniaudio.h"

namespace ve {

static double wall() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static void playCb(ma_device* d, void* out, const void*, ma_uint32 n) {
  static_cast<Player*>(d->pUserData)->audioCallback((float*)out, (int)n);
}

Player::Player() : mixer_(48000) {
  dev_ = new ma_device();
  ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
  cfg.playback.format = ma_format_f32;
  cfg.playback.channels = 2;
  cfg.sampleRate = 48000;
  cfg.dataCallback = playCb;
  cfg.pUserData = this;
  audioOk_ = ma_device_init(nullptr, &cfg, dev_) == MA_SUCCESS && ma_device_start(dev_) == MA_SUCCESS;
  if (!audioOk_) {
    delete dev_;
    dev_ = nullptr;
  }
  th_ = std::thread([this] { renderLoop(); });
}

Player::~Player() {
  quit_ = true;
  cv_.notify_all();
  if (th_.joinable()) th_.join();
  if (dev_) {
    ma_device_uninit(dev_);
    delete dev_;
  }
}

void Player::setProject(std::shared_ptr<Project> p) {
  {
    std::lock_guard<std::mutex> l(projM_);
    proj_ = p;
  }
  {
    std::lock_guard<std::mutex> l(mixM_);
    mixer_.setProject(p);
    mixer_.seek(pos_.load());
  }
  dirty_ = true;
  cv_.notify_all();
}

void Player::setPreviewSize(int w, int h) {
  pw_ = std::max(64, w & ~1);
  ph_ = std::max(36, h & ~1);
  dirty_ = true;
  cv_.notify_all();
}

void Player::play() {
  double dur;
  {
    std::lock_guard<std::mutex> l(projM_);
    dur = proj_ ? proj_->duration() : 0;
  }
  if (pos_ >= dur - 0.01) seek(0);
  posStart_ = pos_;
  wallStart_ = wall();
  playing_ = true;
  cv_.notify_all();
}

void Player::pause() {
  playing_ = false;
  pos_ = clock();
  dirty_ = true;
  cv_.notify_all();
}

void Player::seek(double t) {
  t = std::max(0.0, t);
  {
    std::lock_guard<std::mutex> l(mixM_);
    mixer_.seek(t);
  }
  pos_ = t;
  posStart_ = t;
  wallStart_ = wall();
  dirty_ = true;
  cv_.notify_all();
}

double Player::clock() {
  if (!playing_) return pos_;
  if (audioOk_) return pos_;  // advanced by the audio callback
  return posStart_ + (wall() - wallStart_);
}

void Player::audioCallback(float* out, int frames) {
  if (!playing_) {
    std::memset(out, 0, sizeof(float) * frames * 2);
    return;
  }
  {
    std::lock_guard<std::mutex> l(mixM_);
    mixer_.render(out, frames);
    pos_ = mixer_.position();
    peakL_ = mixer_.peakL();
    peakR_ = mixer_.peakR();
    limDb_ = mixer_.limiterDb();
  }
  float v = volume_;
  if (v != 1.f)
    for (int i = 0; i < frames * 2; ++i) out[i] *= v;
}

void Player::renderLoop() {
  Compositor comp(1.0);
  Image buf;
  while (!quit_) {
    {
      std::unique_lock<std::mutex> l(frameM_);
      cv_.wait_for(l, std::chrono::milliseconds(playing_ ? 5 : 200), [&] { return quit_ || dirty_ || playing_; });
    }
    if (quit_) break;
    if (!playing_ && !dirty_) continue;
    dirty_ = false;
    std::shared_ptr<Project> p;
    {
      std::lock_guard<std::mutex> l(projM_);
      p = proj_;
    }
    if (!p) continue;
    double t = clock();
    if (playing_ && t >= p->duration()) {
      playing_ = false;
      pos_ = p->duration();
      t = pos_;
    }
    double t0 = wall();
    // snap to the project frame grid so the preview shows the frames export will show
    double ft = p->fps.frameTime(p->fps.frameAt(t + 1e-6));
    comp.render(*p, ft, pw_, ph_, buf, true);
    renderMs_ = (wall() - t0) * 1000;
    {
      std::lock_guard<std::mutex> l(frameM_);
      std::swap(front_, buf);
    }
    ++seq_;
    if (playing_) {
      // wait for the next frame time
      double next = p->fps.frameTime(p->fps.frameAt(t) + 1) - clock();
      if (next > 0.002) std::this_thread::sleep_for(std::chrono::duration<double>(std::min(next, 0.05)));
    }
  }
}

void Player::state(double out[9]) {
  std::shared_ptr<Project> p;
  {
    std::lock_guard<std::mutex> l(projM_);
    p = proj_;
  }
  out[0] = clock();
  out[1] = p ? p->duration() : 0;
  out[2] = playing_ ? 1 : 0;
  out[3] = peakL_;
  out[4] = peakR_;
  out[5] = limDb_;
  out[6] = (double)seq_.load();
  out[7] = renderMs_;
  out[8] = audioOk_ ? 1 : 0;
}

int64_t Player::frame(uint8_t* out, int cap, int* w, int* h) {
  std::lock_guard<std::mutex> l(frameM_);
  *w = front_.w;
  *h = front_.h;
  size_t n = front_.px.size();
  if (out && (size_t)cap >= n) std::memcpy(out, front_.px.data(), n);
  return seq_;
}

// ------------------------------------------------------------------ voice-over
static void recCb(ma_device* d, void*, const void* in, ma_uint32 n) {
  static_cast<VoiceRecorder*>(d->pUserData)->onInput((const float*)in, (int)n);
}

static void writeWavHeader(FILE* f, int64_t frames) {
  uint32_t data = (uint32_t)(frames * 2), sr = 48000;
  std::fseek(f, 0, SEEK_SET);
  std::fwrite("RIFF", 1, 4, f);
  uint32_t v = 36 + data;
  std::fwrite(&v, 4, 1, f);
  std::fwrite("WAVEfmt ", 1, 8, f);
  v = 16; std::fwrite(&v, 4, 1, f);
  uint16_t s = 1; std::fwrite(&s, 2, 1, f);  // PCM
  s = 1; std::fwrite(&s, 2, 1, f);           // mono
  std::fwrite(&sr, 4, 1, f);
  v = sr * 2; std::fwrite(&v, 4, 1, f);
  s = 2; std::fwrite(&s, 2, 1, f);
  s = 16; std::fwrite(&s, 2, 1, f);
  std::fwrite("data", 1, 4, f);
  std::fwrite(&data, 4, 1, f);
}

VoiceRecorder::~VoiceRecorder() { stop(); }

bool VoiceRecorder::start(const std::string& path, std::string& err) {
  stop();
  f_ = std::fopen(path.c_str(), "wb");
  if (!f_) {
    err = "Cannot create the recording file";
    return false;
  }
  writeWavHeader(f_, 0);
  frames_ = 0;
  dev_ = new ma_device();
  ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
  cfg.capture.format = ma_format_f32;
  cfg.capture.channels = 1;
  cfg.sampleRate = 48000;
  cfg.dataCallback = recCb;
  cfg.pUserData = this;
  if (ma_device_init(nullptr, &cfg, dev_) != MA_SUCCESS || ma_device_start(dev_) != MA_SUCCESS) {
    delete dev_;
    dev_ = nullptr;
    std::fclose(f_);
    f_ = nullptr;
    err = "The microphone could not be opened (permission?)";
    return false;
  }
  return true;
}

void VoiceRecorder::onInput(const float* in, int frames) {
  std::lock_guard<std::mutex> l(m_);
  if (!f_) return;
  std::vector<int16_t> s((size_t)frames);
  float pk = 0;
  for (int i = 0; i < frames; ++i) {
    float v = std::max(-1.f, std::min(1.f, in[i]));
    pk = std::max(pk, std::fabs(v));
    s[(size_t)i] = (int16_t)std::lround(v * 32767);
  }
  std::fwrite(s.data(), 2, (size_t)frames, f_);
  frames_ += frames;
  level_ = pk;
}

double VoiceRecorder::stop() {
  if (dev_) {
    ma_device_uninit(dev_);
    delete dev_;
    dev_ = nullptr;
  }
  std::lock_guard<std::mutex> l(m_);
  if (!f_) return 0;
  writeWavHeader(f_, frames_);
  std::fclose(f_);
  f_ = nullptr;
  return frames_ / 48000.0;
}

}  // namespace ve
