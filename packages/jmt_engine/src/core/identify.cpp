#include "identify.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

extern "C" {
#include <libavformat/avformat.h>
}

namespace jmt {

// ---------------------------------------------------------------- entropy
EntropyStat entropyOf(const uint8_t* d, size_t n) {
  EntropyStat s;
  if (!n) return s;
  size_t hist[256] = {0};
  size_t zeros = 0, printable = 0;
  for (size_t i = 0; i < n; ++i) {
    ++hist[d[i]];
    if (d[i] == 0) ++zeros;
    if ((d[i] >= 32 && d[i] < 127) || d[i] == 9 || d[i] == 10 || d[i] == 13) ++printable;
  }
  double e = 0, chi = 0, exp = n / 256.0;
  for (int i = 0; i < 256; ++i) {
    if (hist[i]) {
      double p = (double)hist[i] / n;
      e -= p * std::log2(p);
    }
    double dlt = hist[i] - exp;
    chi += dlt * dlt / exp;
  }
  s.entropy = e;
  s.chi2 = chi;
  s.zeroFraction = (double)zeros / n;
  s.printableFraction = (double)printable / n;
  return s;
}

// ---------------------------------------------------------------- signatures
struct Sig {
  int offset;
  const char* bytes;
  int len;
  const char* name;
  const char* format;  // media | image | archive | document | executable | encryption | database | text
  const char* ext;
};

#define S(o, b, n, f, e) {o, b, (int)(sizeof(b) - 1), n, f, e}
static const Sig kSigs[] = {
    S(0, "\x1A\x45\xDF\xA3", "Matroska / WebM (EBML)", "media", "mkv"),
    S(0, "OggS", "Ogg container", "media", "ogg"),
    S(0, "fLaC", "FLAC audio", "media", "flac"),
    S(0, "ID3", "MP3 audio with ID3 tag", "media", "mp3"),
    S(0, "FLV\x01", "Flash Video (FLV)", "media", "flv"),
    S(0, "\x30\x26\xB2\x75\x8E\x66\xCF\x11", "ASF / WMV / WMA", "media", "wmv"),
    S(0, "\x00\x00\x01\xBA", "MPEG program stream (MPG / VOB)", "media", "mpg"),
    S(0, "\x00\x00\x01\xB3", "MPEG-1/2 video stream", "media", "m2v"),
    S(0, "#!AMR-WB\n", "AMR-WB audio", "media", "awb"),
    S(0, "#!AMR\n", "AMR audio", "media", "amr"),
    S(0, "caff", "Core Audio Format", "media", "caf"),
    S(0, ".snd", "Sun / NeXT audio (AU)", "media", "au"),
    S(0, "MThd", "MIDI", "media", "mid"),
    S(0, "\xFF\xD8\xFF", "JPEG image", "image", "jpg"),
    S(0, "\x89PNG\r\n\x1A\n", "PNG image", "image", "png"),
    S(0, "GIF87a", "GIF image", "image", "gif"),
    S(0, "GIF89a", "GIF image", "image", "gif"),
    S(0, "II*\x00", "TIFF image (or camera RAW)", "image", "tif"),
    S(0, "MM\x00*", "TIFF image (or camera RAW)", "image", "tif"),
    S(0, "PK\x03\x04", "ZIP archive (also DOCX / XLSX / APK / JAR)", "archive", "zip"),
    S(0, "PK\x05\x06", "ZIP archive (empty)", "archive", "zip"),
    S(0, "\x1F\x8B", "GZIP compressed data", "archive", "gz"),
    S(0, "7z\xBC\xAF\x27\x1C", "7-Zip archive", "archive", "7z"),
    S(0, "Rar!\x1A\x07", "RAR archive", "archive", "rar"),
    S(0, "\xFD" "7zXZ\x00", "XZ compressed data", "archive", "xz"),
    S(0, "\x28\xB5\x2F\xFD", "Zstandard compressed data", "archive", "zst"),
    S(0, "BZh", "BZIP2 compressed data", "archive", "bz2"),
    S(0, "\x04\x22\x4D\x18", "LZ4 compressed data", "archive", "lz4"),
    S(0, "%PDF-", "PDF document", "document", "pdf"),
    S(0, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", "Microsoft Office (legacy) document", "document", "doc"),
    S(0, "SQLite format 3\x00", "SQLite database", "database", "sqlite"),
    S(0, "MZ", "Windows executable", "executable", "exe"),
    S(0, "\x7F" "ELF", "ELF executable / library", "executable", "so"),
    S(0, "dex\n", "Android DEX bytecode", "executable", "dex"),
    S(0, "Salted__", "OpenSSL 'enc' encrypted data (password based)", "encryption", "enc"),
    S(0, "-----BEGIN PGP MESSAGE", "OpenPGP armoured encrypted message", "encryption", "asc"),
    S(0, "age-encryption.org/", "age encrypted file", "encryption", "age"),
    S(0, "LUKS\xBA\xBE", "LUKS encrypted volume", "encryption", "luks"),
    S(0, "AES\x02", "AES Crypt encrypted file", "encryption", "aes"),
    S(0, "AES\x01", "AES Crypt encrypted file", "encryption", "aes"),
    S(0, "ANDROID BACKUP\n", "Android backup (adb backup)", "archive", "ab"),
    S(0, "\xEF\xBB\xBF", "UTF-8 text (with BOM)", "text", "txt"),
};
#undef S

static bool isPrintable4(const uint8_t* p) {
  for (int i = 0; i < 4; ++i)
    if (!((p[i] >= 'a' && p[i] <= 'z') || (p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= '0' && p[i] <= '9') || p[i] == ' ')) return false;
  return true;
}

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static const std::set<std::string>& topAtoms() {
  static const std::set<std::string> s = {"ftyp", "moov", "mdat", "moof", "mfra", "free", "skip", "wide", "uuid", "meta", "pnot", "PICT", "sidx", "styp", "pdin", "prfl", "junk"};
  return s;
}

static std::string mp4Flavour(const uint8_t* d, size_t n) {
  if (n < 12) return "MP4 / QuickTime";
  std::string brand((const char*)d + 8, 4);
  if (brand == "qt  ") return "QuickTime movie (MOV)";
  if (brand == "M4A " || brand == "M4B ") return "MPEG-4 audio (M4A)";
  if (brand.rfind("3g", 0) == 0) return "3GPP video (3GP)";
  if (brand == "heic" || brand == "heix" || brand == "mif1" || brand == "msf1") return "HEIF / HEIC image";
  if (brand == "avif") return "AVIF image";
  if (brand == "crx ") return "Canon CR3 RAW image";
  return "MP4 video (brand '" + brand + "')";
}

std::string signatureAt(const uint8_t* d, size_t n, std::string* format, std::string* ext) {
  auto set = [&](const char* f, const char* e) {
    if (format) *format = f;
    if (ext) *ext = e;
  };
  if (n >= 12 && std::memcmp(d + 4, "ftyp", 4) == 0) {
    std::string fl = mp4Flavour(d, n);
    bool img = fl.find("image") != std::string::npos;
    set(img ? "image" : "media", fl.find("MOV") != std::string::npos ? "mov" : fl.find("M4A") != std::string::npos ? "m4a" : fl.find("3GP") != std::string::npos ? "3gp" : img ? "heic" : "mp4");
    return fl;
  }
  if (n >= 8 && topAtoms().count(std::string((const char*)d + 4, 4)) && (be32(d) >= 8 || be32(d) <= 1)) {
    set("media", "mov");
    return "QuickTime / MP4 structure without 'ftyp' (atom '" + std::string((const char*)d + 4, 4) + "')";
  }
  if (n >= 12 && std::memcmp(d, "RIFF", 4) == 0) {
    std::string t((const char*)d + 8, 4);
    if (t == "AVI ") { set("media", "avi"); return "AVI video (RIFF)"; }
    if (t == "WAVE") { set("media", "wav"); return "WAV audio (RIFF)"; }
    if (t == "WEBP") { set("image", "webp"); return "WebP image"; }
    set("media", "riff");
    return "RIFF container ('" + t + "')";
  }
  if (n >= 12 && std::memcmp(d, "FORM", 4) == 0 && (std::memcmp(d + 8, "AIFF", 4) == 0 || std::memcmp(d + 8, "AIFC", 4) == 0)) {
    set("media", "aiff");
    return "AIFF audio";
  }
  if (n >= 189 * 3 && d[0] == 0x47 && d[188] == 0x47 && d[376] == 0x47) { set("media", "ts"); return "MPEG transport stream (TS)"; }
  if (n >= 200 * 3 && d[4] == 0x47 && d[196] == 0x47 && d[388] == 0x47) { set("media", "m2ts"); return "MPEG transport stream with timecodes (M2TS / MTS)"; }
  // Annex-B elementary streams
  if (n >= 6 && ((d[0] == 0 && d[1] == 0 && d[2] == 0 && d[3] == 1) || (d[0] == 0 && d[1] == 0 && d[2] == 1))) {
    int o = d[2] == 1 ? 3 : 4;
    int h264 = d[o] & 0x1F, hevc = (d[o] >> 1) & 0x3F;
    if (!(d[o] & 0x80)) {
      if (h264 == 7 || h264 == 9 || h264 == 6) { set("media", "h264"); return "Raw H.264 video stream"; }
      if (hevc == 32 || hevc == 33 || hevc == 35 || hevc == 39) { set("media", "h265"); return "Raw H.265 / HEVC video stream"; }
    }
  }
  for (const Sig& s : kSigs)
    if ((size_t)(s.offset + s.len) <= n && std::memcmp(d + s.offset, s.bytes, s.len) == 0) {
      set(s.format, s.ext);
      if (std::string(s.ext) == "mkv" && n > 40) {
        std::string head((const char*)d, std::min<size_t>(n, 64));
        if (head.find("webm") != std::string::npos) {
          set("media", "webm");
          return "WebM video (EBML)";
        }
      }
      return s.name;
    }
  // MPEG audio frame sync / ADTS
  if (n >= 4 && d[0] == 0xFF && (d[1] & 0xE0) == 0xE0) {
    if ((d[1] & 0x06) == 0) { set("media", "aac"); return "AAC audio (ADTS)"; }
    set("media", "mp3");
    return "MPEG audio (MP3)";
  }
  return "";
}

// ---------------------------------------------------------------- structure scan
static int mp3FrameLen(const uint8_t* h) {
  if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return 0;
  int ver = (h[1] >> 3) & 3, layer = (h[1] >> 1) & 3, br = h[2] >> 4, sr = (h[2] >> 2) & 3, pad = (h[2] >> 1) & 1;
  if (ver == 1 || layer == 0 || br == 0 || br == 15 || sr == 3) return 0;
  static const int brT[2][3][15] = {
      {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
       {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
       {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}},
      {{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
       {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
       {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}}};
  static const int srT[4][3] = {{11025, 12000, 8000}, {0, 0, 0}, {22050, 24000, 16000}, {44100, 48000, 32000}};
  int lsf = ver != 3 ? 1 : 0, L = 4 - layer;  // L: 1..3
  int kbps = brT[lsf][L - 1][br], rate = srT[ver][sr];
  if (!rate || !kbps) return 0;
  if (L == 1) return (12 * kbps * 1000 / rate + pad) * 4;
  if (L == 3 && lsf) return 72 * kbps * 1000 / rate + pad;
  return 144 * kbps * 1000 / rate + pad;
}

static int adtsLen(const uint8_t* h) {
  if (h[0] != 0xFF || (h[1] & 0xF6) != 0xF0) return 0;
  if (((h[2] >> 2) & 0xF) > 12) return 0;
  return ((h[3] & 3) << 11) | (h[4] << 3) | (h[5] >> 5);
}

static bool validH264Nal(uint8_t b) {
  if (b & 0x80) return false;
  int t = b & 0x1F, ref = (b >> 5) & 3;
  if (t == 0 || (t >= 22 && t <= 23) || t > 23) return false;
  if ((t == 5 || t == 7 || t == 8) && ref == 0) return false;
  if ((t == 6 || t == 9 || t == 10 || t == 11 || t == 12) && ref != 0) return false;
  return true;
}

static bool validHevcNal(const uint8_t* p) {
  if (p[0] & 0x80) return false;
  int t = (p[0] >> 1) & 0x3F, layer = ((p[0] & 1) << 5) | (p[1] >> 3), tid = p[1] & 7;
  if (tid == 0 || layer != 0) return false;
  return t <= 21 || (t >= 32 && t <= 40);
}

std::vector<Finding> scanStructures(const uint8_t* d, size_t n, int64_t base, int maxFindings) {
  std::vector<Finding> out;
  std::map<std::string, Finding> agg;  // aggregated repetitive structures
  auto add = [&](Finding f) {
    if ((int)out.size() < maxFindings) out.push_back(std::move(f));
  };
  auto bump = [&](const std::string& key, int64_t off, const char* kind, const char* name, const char* fmt) {
    auto it = agg.find(key);
    if (it == agg.end()) agg[key] = Finding{off, kind, name, fmt, 1};
    else ++it->second.count;
  };
  size_t i = 0;
  int annexH264 = 0, annexHevc = 0;
  while (i + 8 <= n) {
    const uint8_t* p = d + i;
    // ISO-BMFF atoms
    if (isPrintable4(p + 4)) {
      std::string t((const char*)p + 4, 4);
      uint32_t sz = be32(p);
      if (topAtoms().count(t) && (sz == 0 || sz == 1 || sz >= 8) && t != "uuid") {
        add(Finding{base + (int64_t)i, "mp4-atom", "MP4/MOV '" + t + "' box (" + std::to_string(sz) + " bytes)", "media", 1});
      } else if ((t == "mvhd" || t == "trak" || t == "stbl" || t == "stco" || t == "co64" || t == "stsz" || t == "avcC" || t == "hvcC" || t == "esds") && sz >= 8 && sz < (1u << 28)) {
        bump("mp4-sub-" + t, base + (int64_t)i, "mp4-atom", ("MP4/MOV index box '" + t + "'").c_str(), "media");
      }
    }
    if (p[0] == 0x1A && p[1] == 0x45 && p[2] == 0xDF && p[3] == 0xA3) add(Finding{base + (int64_t)i, "ebml", "Matroska / WebM header", "media", 1});
    if (p[0] == 0x1F && p[1] == 0x43 && p[2] == 0xB6 && p[3] == 0x75) bump("mkv-cluster", base + (int64_t)i, "ebml", "Matroska cluster", "media");
    if (p[0] == 0x18 && p[1] == 0x53 && p[2] == 0x80 && p[3] == 0x67) add(Finding{base + (int64_t)i, "ebml", "Matroska segment", "media", 1});
    if (std::memcmp(p, "RIFF", 4) == 0 && i + 12 <= n && (std::memcmp(p + 8, "AVI ", 4) == 0 || std::memcmp(p + 8, "WAVE", 4) == 0))
      add(Finding{base + (int64_t)i, "riff", std::string("RIFF ") + std::string((const char*)p + 8, 4) + " header", "media", 1});
    if (std::memcmp(p, "movi", 4) == 0) bump("avi-movi", base + (int64_t)i, "riff", "AVI 'movi' data list", "media");
    if (std::memcmp(p, "idx1", 4) == 0) bump("avi-idx1", base + (int64_t)i, "riff", "AVI index 'idx1'", "media");
    if (std::memcmp(p, "OggS", 4) == 0 && p[4] == 0) bump("ogg", base + (int64_t)i, "ogg", "Ogg page", "media");
    if (p[0] == 0x47 && i + 188 * 4 < n && p[188] == 0x47 && p[376] == 0x47 && p[564] == 0x47) {
      bump("ts", base + (int64_t)i, "ts-sync", "MPEG-TS packets (188-byte sync)", "media");
      i += 188;
      continue;
    }
    if (p[0] == 0 && p[1] == 0 && p[2] == 1 && i + 8 <= n) {
      uint8_t c = p[3];
      if (c == 0xBA) {
        // pack header: MPEG-2 ('01' marker bits) or MPEG-1 ('0010' + marker)
        if ((p[4] & 0xC4) == 0x44 || (p[4] & 0xF1) == 0x21) bump("ps-pack", base + (int64_t)i, "mpeg-ps", "MPEG-PS pack header", "media");
      } else if (c == 0xB3) {
        int w = p[4] << 4 | p[5] >> 4, h = (p[5] & 0x0F) << 8 | p[6], ar = p[7] >> 4, fr = p[7] & 0x0F;
        if (w >= 16 && h >= 16 && ar >= 1 && ar <= 4 && fr >= 1 && fr <= 8) bump("mpeg-seq", base + (int64_t)i, "mpeg-es", "MPEG-1/2 sequence header", "media");
      } else if (validH264Nal(c)) {
        int t = c & 0x1F;
        if (t == 7) {
          // SPS: known profile and a plausible level
          static const std::set<int> prof = {66, 77, 88, 100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135};
          if (prof.count(p[4]) && p[6] >= 9 && p[6] <= 62) {
            bump("annexb-h264-7", base + (int64_t)i, "annexb-nal", "H.264 SPS (start code)", "media");
            ++annexH264;
          }
        } else if (annexH264 > 0 && (t == 8 || t == 5)) {
          bump("annexb-h264-" + std::to_string(t), base + (int64_t)i, "annexb-nal", t == 8 ? "H.264 PPS (start code)" : "H.264 IDR slice (start code)", "media");
        }
      }
      if (validHevcNal(p + 3) && p[4] == 0x01) {
        int t = (p[3] >> 1) & 0x3F;
        if (t == 32) ++annexHevc;
        if (t >= 32 && t <= 34 && (t == 32 || annexHevc > 0))
          bump("annexb-hevc-" + std::to_string(t), base + (int64_t)i, "annexb-nal",
               t == 32 ? "HEVC VPS (start code)" : t == 33 ? "HEVC SPS (start code)" : "HEVC PPS (start code)", "media");
      }
    }
    // length-prefixed (MP4 sample data) NAL chains: 3 consecutive valid NALs
    {
      uint32_t l1 = be32(p);
      if (l1 >= 2 && l1 < (8u << 20) && i + 4 + l1 + 4 < n && validH264Nal(p[4])) {
        const uint8_t* q = p + 4 + l1;
        uint32_t l2 = be32(q);
        if (l2 >= 2 && l2 < (8u << 20) && (size_t)(q - d) + 4 + l2 + 5 < n && validH264Nal(q[4])) {
          const uint8_t* r = q + 4 + l2;
          uint32_t l3 = be32(r);
          if (l3 >= 2 && l3 < (8u << 20) && validH264Nal(r[4]) && ((p[4] & 0x1F) <= 5 || (q[4] & 0x1F) <= 5 || (r[4] & 0x1F) <= 5))
            bump("avcc", base + (int64_t)i, "avcc-nal", "H.264 sample data (length-prefixed NAL units)", "media");
        }
      }
    }
    // MP3 / ADTS chains (3 frames)
    if (p[0] == 0xFF && (p[1] & 0xE0) == 0xE0) {
      int l = mp3FrameLen(p);
      if (l > 20 && i + l + l * 2 + 4 < n) {
        int l2 = mp3FrameLen(p + l);
        if (l2 > 20 && mp3FrameLen(p + l + l2) > 20 && (p[l + 1] & 0xFE) == (p[1] & 0xFE)) {
          bump("mp3", base + (int64_t)i, "mp3-frame", "MPEG audio frames", "media");
          i += l;
          continue;
        }
      }
      int a = adtsLen(p);
      if (a > 7 && i + a + 8 < n && adtsLen(p + a) > 7) {
        int a2 = adtsLen(p + a);
        if (i + a + a2 + 8 < n && adtsLen(p + a + a2) > 7) {
          bump("adts", base + (int64_t)i, "adts-frame", "AAC ADTS frames", "media");
          i += a;
          continue;
        }
      }
    }
    if (p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF && (p[3] == 0xE0 || p[3] == 0xE1 || p[3] == 0xDB))
      add(Finding{base + (int64_t)i, "jpeg", "JPEG image start", "image", 1});
    ++i;
  }
  (void)annexH264;
  (void)annexHevc;
  const bool h264Ok = agg.count("annexb-h264-7") && agg.count("annexb-h264-8") && agg.count("annexb-h264-5");
  const bool hevcOk = agg.count("annexb-hevc-32") && agg.count("annexb-hevc-33") && agg.count("annexb-hevc-34");
  for (auto& kv : agg) {
    if (kv.first.rfind("annexb-h264", 0) == 0 && !h264Ok) continue;
    if (kv.first.rfind("annexb-hevc", 0) == 0 && !hevcOk) continue;
    if (kv.second.count >= 2 || kv.first.rfind("mp4-sub", 0) == 0 || kv.first.rfind("annexb", 0) == 0 || kv.first == "avi-idx1")
      add(kv.second);
  }
  return out;
}

// ---------------------------------------------------------------- readable strings
json readableStrings(const std::string& path, int64_t offset, int64_t length, int minLen, int maxCount) {
  FileReader fr(path);
  json out = json::array();
  if (!fr.ok()) return out;
  length = std::min<int64_t>(length, 16 << 20);
  auto buf = fr.bytes(offset, (size_t)std::max<int64_t>(0, length));
  std::string cur;
  int64_t start = 0;
  for (size_t i = 0; i <= buf.size() && (int)out.size() < maxCount; ++i) {
    bool pr = i < buf.size() && buf[i] >= 32 && buf[i] < 127;
    if (pr) {
      if (cur.empty()) start = offset + (int64_t)i;
      cur.push_back((char)buf[i]);
    } else {
      if ((int)cur.size() >= minLen) out.push_back({{"offset", start}, {"text", cur}, {"encoding", "ascii"}});
      cur.clear();
    }
  }
  // UTF-16LE (ASCII range)
  cur.clear();
  for (size_t i = 0; i + 1 < buf.size() && (int)out.size() < maxCount; i += 2) {
    bool pr = buf[i] >= 32 && buf[i] < 127 && buf[i + 1] == 0;
    if (pr) {
      if (cur.empty()) start = offset + (int64_t)i;
      cur.push_back((char)buf[i]);
    } else {
      if ((int)cur.size() >= minLen) out.push_back({{"offset", start}, {"text", cur}, {"encoding", "utf-16le"}});
      cur.clear();
    }
  }
  return out;
}

// ---------------------------------------------------------------- XOR detection
namespace {
struct XorKey {
  std::vector<uint8_t> key;
  int64_t firstAtomEnd = 0;
  std::string format;
  json evidence = json::array();
};

uint8_t keyAt(const std::vector<uint8_t>& k, int64_t pos) { return k[(size_t)(pos % (int64_t)k.size())]; }

/// Decodes 8 bytes at pos with the key and checks they form a box header.
bool validBoxWith(FileReader& fr, const std::vector<uint8_t>* k, int64_t pos, uint32_t* size, std::string* type) {
  uint8_t h[8];
  if (fr.read(pos, h, 8) != 8) return false;
  if (k)
    for (int i = 0; i < 8; ++i) h[i] ^= keyAt(*k, pos + i);
  uint32_t s = be32(h);
  if (!isPrintable4(h + 4)) return false;
  std::string t((const char*)h + 4, 4);
  if (!topAtoms().count(t)) return false;
  if (s != 0 && s != 1 && s < 8) return false;
  if (s > 1 && pos + s > fr.size() + (int64_t)(t == "mdat" ? (1ll << 40) : 0)) return false;
  if (size) *size = s;
  if (type) *type = t;
  return true;
}
}  // namespace

json detectXorObfuscation(const std::string& path) {
  json out = {{"found", false}};
  FileReader fr(path);
  if (!fr.ok() || fr.size() < 64) return out;
  auto head = fr.bytes(0, 64);
  // Already plain?
  std::string sig = signatureAt(head.data(), head.size());
  if (!sig.empty()) {
    out["plain"] = true;
    out["format"] = sig;
    return out;
  }
  static const char* brands[] = {"isom", "mp42", "mp41", "3gp4", "3gp5", "3gp6", "qt  ", "M4V ", "M4A ", "avc1", "iso2", "iso4", "iso5", "iso6", "dash", "MSNV", "XAVC", "heic", "mif1"};
  static const uint32_t minors[] = {0, 0x200, 1, 0x20150617, 0x100};
  std::vector<XorKey> found;
  // Template plaintexts for the first 16 bytes of an MP4 / MOV / 3GP file.
  for (uint32_t ftypSize = 0x10; ftypSize <= 0x40 && found.empty(); ftypSize += 4) {
    for (const char* br : brands) {
      for (uint32_t minor : minors) {
        uint8_t pt[16];
        pt[0] = 0;
        pt[1] = 0;
        pt[2] = (uint8_t)(ftypSize >> 8);
        pt[3] = (uint8_t)ftypSize;
        std::memcpy(pt + 4, "ftyp", 4);
        std::memcpy(pt + 8, br, 4);
        pt[12] = (uint8_t)(minor >> 24);
        pt[13] = (uint8_t)(minor >> 16);
        pt[14] = (uint8_t)(minor >> 8);
        pt[15] = (uint8_t)minor;
        for (int L : {1, 2, 4, 8, 16, 3, 5, 6, 7, 12}) {
          if (L > 16) continue;
          std::vector<uint8_t> k(L);
          bool consistent = true;
          for (int i = 0; i < 16; ++i) {
            uint8_t kb = head[i] ^ pt[i];
            if (i < L) k[i] = kb;
            else if (k[i % L] != kb) {
              // only bytes we are sure of (size high bytes, 'ftyp') must agree
              if (i >= 4 && i < 8) consistent = false;
            }
          }
          if (!consistent) continue;
          if (L == 1 && k[0] == 0) continue;
          bool allZero = true;
          for (auto b : k) allZero &= b == 0;
          if (allZero) continue;
          // confirm: decoded 'ftyp' size, then the next box must be a valid MP4 box
          uint32_t s0 = 0;
          std::string t0;
          if (!validBoxWith(fr, &k, 0, &s0, &t0) || t0 != "ftyp" || s0 != ftypSize) continue;
          uint32_t s1 = 0;
          std::string t1;
          bool xorNext = validBoxWith(fr, &k, s0, &s1, &t1);
          bool plainNext = validBoxWith(fr, nullptr, s0, &s1, &t1);
          if (!xorNext && !plainNext) continue;
          XorKey xk;
          xk.key = k;
          xk.firstAtomEnd = s0;
          xk.format = mp4Flavour(pt, 16);
          xk.evidence.push_back("With the " + std::to_string(L) + "-byte key the first 16 bytes become a valid '" + std::string(br) + "' file-type box of " +
                                std::to_string(ftypSize) + " bytes.");
          xk.evidence.push_back(std::string("The next box ('") + t1 + "') is readable " + (plainNext && !xorNext ? "WITHOUT the key: only the header was altered." : "with the same key."));
          out["coverage"] = plainNext && !xorNext ? "header" : "unknown";
          found.push_back(xk);
          break;
        }
        if (!found.empty()) break;
      }
      if (!found.empty()) break;
    }
  }
  if (found.empty()) {
    out["evidence"] = json::array({"No single-byte or short repeating XOR key turns the start of the file into a known media header (MP4 / MOV / 3GP were tested)."});
    return out;
  }
  XorKey& x = found.front();
  // How far does the transform reach? Follow the box chain with / without key.
  if (out["coverage"] == "unknown") {
    int64_t pos = x.firstAtomEnd;
    int boxes = 0;
    bool whole = true;
    for (int i = 0; i < 64 && pos < fr.size(); ++i) {
      uint32_t s = 0;
      std::string t;
      if (validBoxWith(fr, &x.key, pos, &s, &t)) {
        ++boxes;
        if (s == 0) break;
        if (s == 1) {
          uint8_t b[8];
          fr.read(pos + 8, b, 8);
          for (int j = 0; j < 8; ++j) b[j] ^= keyAt(x.key, pos + 8 + j);
          uint64_t big = (uint64_t)be32(b) << 32 | be32(b + 4);
          pos += (int64_t)big;
        } else {
          pos += s;
        }
      } else if (validBoxWith(fr, nullptr, pos, &s, &t)) {
        whole = false;
        x.evidence.push_back("The box at offset " + std::to_string(pos) + " ('" + t + "') is plain: the key covers only the beginning of the file.");
        break;
      } else {
        break;
      }
    }
    out["coverage"] = whole && boxes > 0 ? "whole" : whole ? "unknown" : "partial";
    if (whole && boxes > 0) x.evidence.push_back(std::to_string(boxes) + " further box headers decode correctly with the key across the file.");
  }
  // where exactly does the transform end? Between the last box header that
  // only reads correctly with the key and the first one that is already
  // plain. The index box's children ('mvhd', 'trak', ...) narrow it down.
  if (out["coverage"] != "whole") {
    int64_t lo = x.firstAtomEnd, hi = fr.size();
    auto plausible = [&](const uint8_t* h, int64_t pos, int64_t end, uint32_t& sz, std::string& t) {
      sz = be32(h);
      if (!isPrintable4(h + 4)) return false;
      t.assign((const char*)h + 4, 4);
      return sz >= 8 && pos + (int64_t)sz <= end;
    };
    std::vector<std::pair<int64_t, int64_t>> spans = {{0, fr.size()}};
    for (int depth = 0; depth < 6 && !spans.empty(); ++depth) {
      std::vector<std::pair<int64_t, int64_t>> nextSpans;
      for (auto& sp : spans) {
        int64_t pos = sp.first;
        for (int i = 0; i < 4096 && pos + 8 <= sp.second; ++i) {
          uint8_t raw[8], dec[8];
          if (fr.read(pos, raw, 8) != 8) break;
          for (int k = 0; k < 8; ++k) dec[k] = raw[k] ^ keyAt(x.key, pos + k);
          uint32_t szK = 0, szP = 0;
          std::string tK, tP;
          bool k = plausible(dec, pos, sp.second, szK, tK), p = plausible(raw, pos, sp.second, szP, tP);
          uint32_t sz;
          std::string t;
          if (k && !p) {
            lo = std::max(lo, pos + 8);
            sz = szK;
            t = tK;
          } else if (p && !k) {
            hi = std::min(hi, pos);
            sz = szP;
            t = tP;
          } else if (k && p) {
            sz = pos < lo ? szK : szP;
            t = pos < lo ? tK : tP;
          } else {
            break;
          }
          if (t == "moov" || t == "trak" || t == "mdia" || t == "minf" || t == "stbl" || t == "edts" || t == "dinf" || t == "udta")
            nextSpans.push_back({pos + 8, pos + sz});
          pos += sz;
        }
      }
      spans.swap(nextSpans);
    }
    out["coverageMin"] = lo;
    out["coverageMax"] = hi;
    // candidate lengths: round numbers first (how such apps usually work), then the bounds
    json cands = json::array();
    std::set<int64_t> seen;
    auto add = [&](int64_t v) {
      if (v >= lo && v <= hi && seen.insert(v).second && cands.size() < 24) cands.push_back(v);
    };
    for (int64_t p2 = 16; p2 <= hi; p2 *= 2) add(p2);
    for (int64_t m : {1000, 4096, 1024, 512})
      for (int64_t v = ((lo + m - 1) / m) * m; v <= hi && v <= lo + 64 * m; v += m) add(v);
    add(hi);
    add(lo);
    out["coverageCandidates"] = cands;
    x.evidence.push_back("The transform ends between byte " + std::to_string(lo) + " and byte " + std::to_string(hi) + "; the exact length is confirmed by decoding the restored copy.");
  }
  char hex[3];
  std::string kh;
  for (auto b : x.key) {
    std::snprintf(hex, 3, "%02x", b);
    kh += hex;
  }
  out["found"] = true;
  out["keyHex"] = kh;
  out["keyLength"] = x.key.size();
  out["format"] = x.format;
  out["headerBytes"] = x.firstAtomEnd;
  out["evidence"] = x.evidence;
  return out;
}

// ---------------------------------------------------------------- identifyFile
json identifyFile(const std::string& path, const std::atomic<bool>* cancel) {
  json r;
  r["path"] = path;
  r["fileName"] = fileNameOf(path);
  r["extension"] = extensionOf(path);
  FileReader fr(path);
  if (!fr.ok()) {
    r["classification"] = "unreadable";
    r["confidence"] = "high";
    r["title"] = "The file cannot be opened (missing, locked or no permission).";
    return r;
  }
  const int64_t size = fr.size();
  r["fileSize"] = size;
  json evidence = json::array(), next = json::array();
  if (size == 0) {
    r["classification"] = "empty";
    r["confidence"] = "high";
    r["title"] = "The file is empty (0 bytes): there is nothing to recover from it.";
    r["evidence"] = json::array({"File size is 0 bytes."});
    return r;
  }
  // ---- sample regions: head, tail, evenly spaced middle samples
  const size_t headN = (size_t)std::min<int64_t>(size, 1 << 20);
  auto head = fr.bytes(0, headN);
  std::string sigFormat, sigExt;
  std::string sig = signatureAt(head.data(), head.size(), &sigFormat, &sigExt);
  r["signature"] = sig;
  r["headHex"] = [&] {
    std::string h;
    char b[4];
    for (size_t i = 0; i < std::min<size_t>(32, head.size()); ++i) {
      std::snprintf(b, sizeof b, "%02x ", head[i]);
      h += b;
    }
    return h;
  }();
  std::vector<Finding> structures = scanStructures(head.data(), head.size(), 0, 120);
  std::vector<std::pair<int64_t, EntropyStat>> profile;
  auto addEntropy = [&](int64_t off, const std::vector<uint8_t>& buf) {
    for (size_t o = 0; o < buf.size(); o += 65536) {
      size_t n = std::min<size_t>(65536, buf.size() - o);
      if (n < 4096 && o > 0) break;
      profile.push_back({off + (int64_t)o, entropyOf(buf.data() + o, n)});
    }
  };
  addEntropy(0, head);
  std::vector<uint8_t> tail;
  if (size > (int64_t)headN) {
    int64_t toff = std::max<int64_t>((int64_t)headN, size - (1 << 20));
    tail = fr.bytes(toff, (size_t)(size - toff));
    auto st = scanStructures(tail.data(), tail.size(), toff, 80);
    structures.insert(structures.end(), st.begin(), st.end());
    addEntropy(toff, tail);
    const int mids = 12;
    for (int m = 1; m <= mids && size > (4 << 20); ++m) {
      if (cancel && *cancel) throw Cancelled();
      int64_t off = (int64_t)((double)size * m / (mids + 1));
      auto mb = fr.bytes(off, 256 * 1024);
      auto ms = scanStructures(mb.data(), mb.size(), off, 30);
      structures.insert(structures.end(), ms.begin(), ms.end());
      addEntropy(off, mb);
    }
  }
  std::sort(profile.begin(), profile.end(), [](auto& a, auto& b) { return a.first < b.first; });
  double emean = 0, emin = 9, emax = 0;
  for (auto& p : profile) {
    emean += p.second.entropy;
    emin = std::min(emin, p.second.entropy);
    emax = std::max(emax, p.second.entropy);
  }
  emean /= std::max<size_t>(1, profile.size());
  json prof = json::array();
  for (auto& p : profile) prof.push_back({{"offset", p.first}, {"entropy", std::round(p.second.entropy * 1000) / 1000}, {"chi2", std::round(p.second.chi2)}});
  r["entropy"] = {{"mean", emean}, {"min", emin}, {"max", emax}, {"profile", prof},
                  {"note", "Entropy near 8 bits/byte means the data looks random. Encrypted data, compressed data and compressed media (H.264, AAC...) all look like that, so high entropy alone proves nothing."}};
  EntropyStat headE = entropyOf(head.data(), std::min<size_t>(head.size(), 4096));
  // ---- structures summary
  json sjs = json::array();
  int mediaStructs = 0;
  int64_t firstMedia = -1;
  std::set<std::string> kinds;
  for (auto& s : structures) {
    sjs.push_back({{"offset", s.offset}, {"kind", s.kind}, {"name", s.name}, {"count", s.count}, {"format", s.format}});
    if (s.format == "media") {
      mediaStructs += s.count;
      kinds.insert(s.kind);
      if (firstMedia < 0 || s.offset < firstMedia) firstMedia = s.offset;
    }
  }
  r["structures"] = sjs;
  // ---- FFmpeg probe (contents, not extension)
  json media = json::object();
  {
    AVFormatContext* f = nullptr;
    std::string err;
    if (openInput(path, &f, err, false, nullptr, 5 << 20) >= 0) {
      int nv = 0, na = 0;
      for (unsigned i = 0; i < f->nb_streams; ++i) {
        auto t = f->streams[i]->codecpar->codec_type;
        if (t == AVMEDIA_TYPE_VIDEO && !(f->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)) ++nv;
        if (t == AVMEDIA_TYPE_AUDIO) ++na;
      }
      media = {{"readable", nv + na > 0}, {"container", f->iformat->name}, {"video", nv}, {"audio", na},
               {"duration", f->duration > 0 ? f->duration / (double)AV_TIME_BASE : 0.0}};
      // read a few packets: an index without data is not playable media
      AVPacket* pk = av_packet_alloc();
      int packets = 0;
      for (int i = 0; i < 200 && av_read_frame(f, pk) >= 0; ++i) {
        ++packets;
        av_packet_unref(pk);
      }
      av_packet_free(&pk);
      media["packetsRead"] = packets;
      avformat_close_input(&f);
    } else {
      media = {{"readable", false}, {"error", err}};
    }
  }
  r["media"] = media;
  // ---- classification
  std::string cls, conf, title, suggested;
  bool mediaReadable = media.value("readable", false);
  if (mediaReadable && media.value("packetsRead", 0) > 0) {
    cls = "media";
    conf = "high";
    std::string cont = media["container"];
    title = "Recognised media: " + (sig.empty() ? cont : sig) + ".";
    evidence.push_back("FFmpeg reads it as '" + cont + "' with " + std::to_string(media["video"].get<int>()) + " video and " +
                       std::to_string(media["audio"].get<int>()) + " audio stream(s), and media packets were read.");
    if (!sig.empty()) evidence.push_back("File signature: " + sig + ".");
    suggested = sigExt;
    std::string ext = r["extension"];
    if (!sigExt.empty() && ext != sigExt && !(ext == "mp4" && (sigExt == "mov" || sigExt == "m4a" || sigExt == "3gp")) &&
        !(ext == "m4v" && sigExt == "mp4") && !(ext == "mts" && sigExt == "m2ts") && !(ext == "m2ts" && sigExt == "mts") &&
        !(ext == "mpg" && sigExt == "mpeg") && !(ext == "mov" && sigExt == "mp4"))
      evidence.push_back(ext.empty() ? "The file has no extension." : "The extension '." + ext + "' does not match the contents.");
    next.push_back("Inspect it in the Media Inspector, or convert it to a standard format.");
    if (ext != sigExt && !sigExt.empty()) next.push_back("Save a copy with the extension ." + sigExt + " (the original is not renamed).");
  } else if (mediaReadable) {
    cls = "damaged-media";
    conf = "medium";
    title = "Media container recognised, but no media data could be read.";
    evidence.push_back("FFmpeg recognises the container ('" + media.value("container", std::string()) + "') but could not read any media packets.");
    next.push_back("Run the Health Check, then Media Repair.");
  } else if (sigFormat == "encryption") {
    cls = "encrypted-known-format";
    conf = "high";
    title = "Encrypted file in a known format: " + sig + ".";
    evidence.push_back("Signature at offset 0: " + sig + ".");
    next.push_back("Decryption is possible only with the original password or key (Encrypted File Inspector > Authorised decryption).");
  } else if (sigFormat == "archive") {
    cls = "compressed";
    conf = "high";
    title = "Compressed data / archive: " + sig + ".";
    evidence.push_back("Signature at offset 0: " + sig + ".");
    suggested = sigExt;
    next.push_back("Extract it with an archive tool; media inside can then be inspected.");
  } else if (!sigFormat.empty() && sigFormat != "media") {
    cls = "non-media";
    conf = "high";
    title = "Not a media file: " + sig + ".";
    evidence.push_back("Signature at offset 0: " + sig + ".");
    suggested = sigExt;
  } else if (!sig.empty() && sigFormat == "media") {
    cls = "damaged-media";
    conf = "medium";
    title = sig + " - recognised by its signature, but it cannot be read as playable media.";
    evidence.push_back("Signature at offset 0: " + sig + ".");
    evidence.push_back("FFmpeg could not open it: " + media.value("error", std::string()));
    suggested = sigExt;
    next.push_back("Run the Health Check, then Media Repair (a reference video may be needed).");
  } else if (mediaStructs > 0) {
    // no valid header, but media structures further in
    json x = detectXorObfuscation(path);
    r["xor"] = x;
    if (x.value("found", false)) {
      cls = "obfuscated-media";
      conf = "high";
      title = "Obfuscated media: the header is hidden by a simple XOR transform (" + x.value("format", std::string("media")) + ").";
      for (auto& e : x["evidence"]) evidence.push_back(e);
      next.push_back("Encrypted File Inspector > Authorised recovery can write a restored copy (the original stays unchanged).");
    } else {
      cls = firstMedia > 0 ? "damaged-media" : "partially-readable";
      conf = "medium";
      std::string what;
      for (auto& k : kinds) what += (what.empty() ? "" : ", ") + k;
      title = "Media structures were found, but the beginning of the file is not a valid media header.";
      evidence.push_back("The file does not start with any known media header.");
      evidence.push_back("Media structures found (" + what + "), the first at byte offset " + std::to_string(firstMedia) + ".");
      if (headE.entropy > 7.5) evidence.push_back("The first 4 KB look random (entropy " + std::to_string(headE.entropy).substr(0, 4) + " bits/byte): the header may be encrypted, overwritten or damaged.");
      next.push_back("Media Repair can rebuild the header when a complete index (moov) exists, or reconstruct it with a reference video from the same camera.");
      next.push_back("If the file came from a vault / safe app, compare it with other files from the same app in the Encrypted File Inspector.");
    }
  } else if (json x = detectXorObfuscation(path); x.value("found", false)) {
    r["xor"] = x;
    cls = "obfuscated-media";
    conf = "high";
    title = "Obfuscated media: a simple XOR transform hides the contents (" + x.value("format", std::string("media")) + ").";
    for (auto& e : x["evidence"]) evidence.push_back(e);
    next.push_back("Encrypted File Inspector > Authorised recovery can write a restored copy (the original stays unchanged).");
  } else if (emean > 7.9 && emin > 7.6) {
    cls = "possibly-encrypted";
    conf = "medium";
    title = "No recognisable structure; the data is uniformly random-looking. This is consistent with encryption, but also with compressed data or with media whose header and index were destroyed - it is not proof of encryption.";
    evidence.push_back("No known file signature at the start and no media structures in the sampled regions.");
    char b[160];
    std::snprintf(b, sizeof b, "Entropy %.3f bits/byte on average (min %.3f) across %zu sampled blocks.", emean, emin, profile.size());
    evidence.push_back(b);
    if (size % 16 == 0) evidence.push_back("The size is a multiple of 16 bytes - consistent with block ciphers such as AES (also true for 1 in 16 random sizes).");
    else evidence.push_back("The size is not a multiple of 16 bytes - unlike padded AES-CBC/ECB (stream modes such as CTR or GCM have no such pattern).");
    next.push_back("Without the original key or password, strongly encrypted data cannot be recovered by any software.");
    next.push_back("Compare several files from the same source, and add a known original if you have one (Encrypted File Inspector).");
  } else if (headE.printableFraction > 0.95) {
    cls = "non-media";
    conf = "medium";
    title = "Text data, not media.";
    evidence.push_back("More than 95 % of the first bytes are printable characters.");
    suggested = "txt";
  } else {
    cls = "unknown";
    conf = "low";
    title = "Unknown binary data: no known signature, no media structure, not uniformly random.";
    char b[128];
    std::snprintf(b, sizeof b, "Entropy %.2f bits/byte on average (min %.2f, max %.2f).", emean, emin, emax);
    evidence.push_back(b);
    next.push_back("Look at the bytes in the hexadecimal viewer, or compare with other files from the same source.");
  }
  r["classification"] = cls;
  r["confidence"] = conf;
  r["title"] = title;
  r["evidence"] = evidence;
  r["suggestedExtension"] = suggested;
  r["nextSteps"] = next;
  r["note"] = "Identification never renames or changes the file.";
  return r;
}

}  // namespace jmt
