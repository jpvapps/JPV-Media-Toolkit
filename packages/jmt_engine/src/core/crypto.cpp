#include "crypto.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

#include "identify.h"
#include "mp4atoms.h"
#include "transcode.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/aes.h>
#include <libavutil/hmac.h>
#include <libavutil/md5.h>
#include <libavutil/mem.h>
}

namespace jmt {

namespace {

void secureZero(void* p, size_t n) {
  volatile uint8_t* v = (volatile uint8_t*)p;
  while (n--) *v++ = 0;
}

struct Secret {
  std::vector<uint8_t> b;
  ~Secret() {
    if (!b.empty()) secureZero(b.data(), b.size());
  }
};

void scrubString(json& j, const char* key) {
  if (j.contains(key) && j[key].is_string()) {
    std::string& s = j[key].get_ref<std::string&>();
    secureZero(s.data(), s.size());
    j.erase(key);
  }
}

bool fromHex(const std::string& h, std::vector<uint8_t>& out) {
  out.clear();
  std::string s;
  for (char c : h)
    if (!std::isspace((unsigned char)c) && c != ':' && c != '-') s.push_back(c);
  if (s.rfind("0x", 0) == 0) s = s.substr(2);
  if (s.size() % 2) return false;
  for (size_t i = 0; i < s.size(); i += 2) {
    int v = 0;
    for (int k = 0; k < 2; ++k) {
      char c = s[i + k];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= c - '0';
      else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
      else return false;
    }
    out.push_back((uint8_t)v);
  }
  return true;
}

std::string hex(const uint8_t* d, size_t n) {
  std::string s;
  char b[3];
  for (size_t i = 0; i < n; ++i) {
    std::snprintf(b, 3, "%02x", d[i]);
    s += b;
  }
  return s;
}

std::string hexSpaced(const std::vector<uint8_t>& v, size_t n) {
  std::string s;
  char b[4];
  for (size_t i = 0; i < std::min(n, v.size()); ++i) {
    std::snprintf(b, 4, "%02x ", v[i]);
    s += b;
  }
  return s;
}

/// Recognised content after decryption: media, or at least a known format.
json judgeOutput(const std::string& path) {
  FileReader fr(path);
  auto head = fr.bytes(0, (size_t)std::min<int64_t>(fr.size(), 1 << 20));
  std::string fmt, ext;
  std::string sig = signatureAt(head.data(), head.size(), &fmt, &ext);
  auto st = scanStructures(head.data(), head.size(), 0, 40);
  int media = 0;
  for (auto& s : st)
    if (s.format == "media") media += s.count;
  AVFormatContext* f = nullptr;
  std::string err;
  bool readable = false;
  if (openInput(path, &f, err) >= 0) {
    AVPacket* pk = av_packet_alloc();
    readable = av_read_frame(f, pk) >= 0;
    av_packet_free(&pk);
    avformat_close_input(&f);
  }
  return {{"signature", sig}, {"format", fmt}, {"extension", ext}, {"mediaStructures", media}, {"mediaReadable", readable},
          {"recognised", readable || (!sig.empty() && fmt != "text")}};
}

// ------------------------------------------------------------------ crypto primitives (libavutil)
void pbkdf2Sha256(const uint8_t* pw, size_t pwLen, const uint8_t* salt, size_t saltLen, int iters, uint8_t* out, size_t outLen) {
  AVHMAC* h = av_hmac_alloc(AV_HMAC_SHA256);
  uint32_t block = 1;
  size_t done = 0;
  std::vector<uint8_t> s(saltLen + 4);
  std::memcpy(s.data(), salt, saltLen);
  uint8_t u[32], t[32];
  while (done < outLen) {
    s[saltLen] = (uint8_t)(block >> 24);
    s[saltLen + 1] = (uint8_t)(block >> 16);
    s[saltLen + 2] = (uint8_t)(block >> 8);
    s[saltLen + 3] = (uint8_t)block;
    av_hmac_calc(h, s.data(), (unsigned)s.size(), pw, (unsigned)pwLen, u, 32);
    std::memcpy(t, u, 32);
    for (int i = 1; i < iters; ++i) {
      av_hmac_calc(h, u, 32, pw, (unsigned)pwLen, u, 32);
      for (int k = 0; k < 32; ++k) t[k] ^= u[k];
    }
    size_t n = std::min<size_t>(32, outLen - done);
    std::memcpy(out + done, t, n);
    done += n;
    ++block;
  }
  secureZero(u, 32);
  secureZero(t, 32);
  av_hmac_free(h);
}

/// OpenSSL EVP_BytesToKey with MD5 and one iteration (openssl enc default before 1.1.0 / without -pbkdf2).
void bytesToKeyMd5(const uint8_t* pw, size_t pwLen, const uint8_t* salt, uint8_t* key, size_t keyLen, uint8_t* iv) {
  std::vector<uint8_t> prev, buf;
  std::vector<uint8_t> out;
  while (out.size() < keyLen + 16) {
    buf = prev;
    buf.insert(buf.end(), pw, pw + pwLen);
    buf.insert(buf.end(), salt, salt + 8);
    uint8_t d[16];
    av_md5_sum(d, buf.data(), (int)buf.size());
    prev.assign(d, d + 16);
    out.insert(out.end(), d, d + 16);
    secureZero(d, 16);
  }
  if (keyLen > 64) keyLen = 64;
  std::memcpy(key, out.data(), keyLen);
  std::memcpy(iv, out.data() + keyLen, 16);
  secureZero(out.data(), out.size());
  secureZero(buf.data(), buf.size());
  secureZero(prev.data(), prev.size());
}

/// Streams [dataOffset, end) of `in` through AES into `out`.
/// mode: cbc / ecb (PKCS#7 padding checked when `padding`), ctr (128-bit big-endian counter).
bool aesStream(Job& job, const std::string& in, const std::string& out, int64_t dataOffset, const std::string& mode, const std::vector<uint8_t>& key,
               std::vector<uint8_t> iv, bool padding, std::string& err) {
  FileReader fr(in);
  if (!fr.ok()) {
    err = "Cannot read the input.";
    return false;
  }
  int64_t len = fr.size() - dataOffset;
  if (len <= 0) {
    err = "No data after the header offset.";
    return false;
  }
  if ((mode == "cbc" || mode == "ecb") && len % 16) {
    err = "The data length is not a multiple of 16 bytes, so it cannot be AES-" + mode + " data at this offset.";
    return false;
  }
  if (mode != "ecb" && iv.size() != 16) {
    err = "AES-" + mode + " needs a 16-byte IV / initial counter.";
    return false;
  }
  struct AVAES* aes = av_aes_alloc();
  bool decryptDir = mode != "ctr";
  if (av_aes_init(aes, key.data(), (int)key.size() * 8, decryptDir ? 1 : 0) < 0) {
    av_free(aes);
    err = "Invalid key length (AES needs 16, 24 or 32 bytes).";
    return false;
  }
  FILE* fo = openFile(out, "wb");
  if (!fo) {
    av_free(aes);
    err = "Cannot create the output file.";
    return false;
  }
  const size_t B = 1 << 20;
  std::vector<uint8_t> ib(B), ob(B);
  uint8_t ctr[16], ks[16];
  if (mode == "ctr") std::memcpy(ctr, iv.data(), 16);
  bool ok = true;
  for (int64_t o = 0; o < len && ok; o += (int64_t)B) {
    size_t n = (size_t)std::min<int64_t>((int64_t)B, len - o);
    if (fr.read(dataOffset + o, ib.data(), n) != n) {
      ok = false;
      err = "Read error.";
      break;
    }
    if (mode == "ctr") {
      for (size_t i = 0; i < n; i += 16) {
        av_aes_crypt(aes, ks, ctr, 1, nullptr, 0);
        for (int k = 0; k < 16 && i + k < n; ++k) ob[i + k] = ib[i + k] ^ ks[k];
        for (int k = 15; k >= 0; --k)
          if (++ctr[k]) break;
      }
    } else {
      av_aes_crypt(aes, ob.data(), ib.data(), (int)(n / 16), mode == "cbc" ? iv.data() : nullptr, 1);
    }
    size_t w = n;
    if (padding && mode != "ctr" && o + (int64_t)n >= len) {
      uint8_t p = ob[n - 1];
      bool good = p >= 1 && p <= 16;
      for (int k = 0; good && k < p; ++k) good = ob[n - 1 - k] == p;
      if (!good) {
        ok = false;
        err = "The padding at the end is not valid: the key, IV, mode or offset does not match this file.";
        break;
      }
      w = n - p;
    }
    if (std::fwrite(ob.data(), 1, w, fo) != w) {
      ok = false;
      err = "Write error (disk full?).";
    }
    job.setProgress(0.9 * (double)(o + (int64_t)n) / len);
    if (job.cancelled()) {
      ok = false;
      err = "Cancelled";
    }
  }
  secureZero(ks, 16);
  secureZero(ctr, 16);
  secureZero(ob.data(), ob.size());
  av_free(aes);
  if (std::fclose(fo) != 0) ok = false;
  if (!ok) removeFile(out);
  return ok;
}

/// Applies a XOR key over [0, coverEnd) (repeating key), copying the rest.
bool xorStream(Job& job, const std::string& in, const std::string& out, const std::vector<uint8_t>& key, int64_t coverEnd, std::string& err) {
  FileReader fr(in);
  FILE* fo = openFile(out, "wb");
  if (!fr.ok() || !fo) {
    if (fo) std::fclose(fo);
    err = "Cannot read the input or create the output.";
    return false;
  }
  const size_t B = 4 << 20;
  std::vector<uint8_t> buf(B);
  bool ok = true;
  for (int64_t o = 0; o < fr.size(); o += (int64_t)B) {
    size_t n = fr.read(o, buf.data(), B);
    for (size_t i = 0; i < n && o + (int64_t)i < coverEnd; ++i) buf[i] ^= key[(size_t)((o + (int64_t)i) % (int64_t)key.size())];
    if (std::fwrite(buf.data(), 1, n, fo) != n) {
      ok = false;
      err = "Write error (disk full?).";
      break;
    }
    job.setProgress(0.9 * (double)(o + (int64_t)n) / std::max<int64_t>(1, fr.size()));
    if (job.cancelled()) {
      ok = false;
      err = "Cancelled";
      break;
    }
  }
  if (std::fclose(fo) != 0) ok = false;
  if (!ok) removeFile(out);
  return ok;
}

}  // namespace

json redactSecrets(const json& r) {
  json c = r;
  for (const char* k : {"password", "keyHex", "ivHex", "passphrase", "key"})
    if (c.contains(k)) c[k] = "(hidden)";
  return c;
}

// ------------------------------------------------------------------ known pair
json analyzeKnownPair(const std::string& original, const std::string& encrypted) {
  json r;
  FileReader fo(original), fe(encrypted);
  if (!fo.ok() || !fe.ok()) return {{"ok", false}, {"error", "Both files must be readable."}};
  r["ok"] = true;
  r["originalSize"] = fo.size();
  r["encryptedSize"] = fe.size();
  int64_t diff = fe.size() - fo.size();
  r["sizeDifference"] = diff;
  json ev = json::array();
  // alignment: is a block of the original found unchanged in the protected copy?
  const size_t probe = 4096;
  int64_t probeAt = std::min<int64_t>(fo.size() / 2, 8 << 20);
  auto ob = fo.bytes(probeAt, probe);
  int64_t shift = INT64_MIN;
  if (ob.size() == probe) {
    for (int64_t cand : {diff, (int64_t)0, diff > 0 ? diff : (int64_t)0}) {
      auto eb = fe.bytes(probeAt + cand, probe);
      if (eb.size() == probe && std::memcmp(eb.data(), ob.data(), probe) == 0) {
        shift = cand;
        break;
      }
    }
  }
  if (shift != INT64_MIN) {
    r["plainDataFound"] = true;
    r["shift"] = shift;
    ev.push_back("A block from the middle of the original appears unchanged in the protected copy" + std::string(shift ? " (shifted by " + std::to_string(shift) + " bytes)" : "") + ": the media data itself is NOT encrypted.");
  } else {
    r["plainDataFound"] = false;
    shift = diff > 0 ? diff : 0;
    ev.push_back("The middle of the original does not appear unchanged in the protected copy: the data is transformed throughout, or shifted unpredictably.");
  }
  // keystream over the first 1 MB (encrypted[i + shift] XOR original[i])
  size_t n = (size_t)std::min<int64_t>(std::min<int64_t>(fo.size(), fe.size() - std::max<int64_t>(0, shift)), 1 << 20);
  auto a = fo.bytes(0, n);
  auto b = fe.bytes(std::max<int64_t>(0, shift), n);
  n = std::min(a.size(), b.size());
  std::vector<uint8_t> ks(n);
  for (size_t i = 0; i < n; ++i) ks[i] = a[i] ^ b[i];
  int64_t lastNonZero = -1;
  for (size_t i = 0; i < n; ++i)
    if (ks[i]) lastNonZero = (int64_t)i;
  std::string shape;
  if (lastNonZero < 0) {
    shape = "identical";
    ev.push_back("The compared region is identical apart from the offset: the protection only adds or moves bytes.");
  } else if (lastNonZero < (int64_t)n - 4096) {
    shape = "header-only";
    r["coveredBytes"] = lastNonZero + 1;
    ev.push_back("Only the first " + std::to_string(lastNonZero + 1) + " bytes differ; everything after them is identical.");
  } else {
    // smallest period of the keystream (repeating key)
    int period = 0;
    for (int p = 1; p <= 4096 && !period; ++p) {
      bool rep = true;
      for (size_t i = (size_t)p; i < std::min<size_t>(n, 65536) && rep; ++i) rep = ks[i] == ks[i - (size_t)p];
      if (rep) period = p;
    }
    if (period) {
      shape = "repeating-key";
      r["keyLength"] = period;
      ev.push_back("The difference is a repeating " + std::to_string(period) + "-byte pattern: a simple XOR obfuscation, reversible for other files that use the same key.");
    } else {
      auto e = entropyOf(ks.data(), std::min<size_t>(n, 1 << 16));
      shape = "non-repeating";
      char bb[200];
      std::snprintf(bb, sizeof bb, "The difference does not repeat (entropy %.2f bits/byte): consistent with real encryption (e.g. AES). Other files need their own key.", e.entropy);
      ev.push_back(bb);
    }
  }
  r["keystreamShape"] = shape;
  r["keystreamHead"] = hex(ks.data(), std::min<size_t>(32, ks.size()));
  r["evidence"] = ev;
  secureZero(ks.data(), ks.size());
  return r;
}

// ------------------------------------------------------------------ investigation
json runInvestigation(Job& job, const json& req) {
  std::vector<std::string> files;
  for (auto& f : req.value("files", json::array()))
    if (f.is_string()) files.push_back(f.get<std::string>());
  if (files.empty()) return {{"ok", false}, {"error", "No files to investigate."}};
  json per = json::array();
  std::vector<std::vector<uint8_t>> heads, tails;
  std::vector<int64_t> sizes;
  for (size_t i = 0; i < files.size(); ++i) {
    if (job.cancelled()) throw Cancelled();
    job.setStage("Examining " + fileNameOf(files[i]), {{"file", (int)i + 1}, {"files", (int)files.size()}});
    job.setProgress(0.8 * i / files.size());
    json id = identifyFile(files[i], nullptr);
    FileReader fr(files[i]);
    auto h = fr.bytes(0, 256);
    int64_t sz = fr.size();
    auto t = fr.bytes(std::max<int64_t>(0, sz - 256), (size_t)std::min<int64_t>(256, sz));
    heads.push_back(h);
    tails.push_back(t);
    sizes.push_back(sz);
    json strings = readableStrings(files[i], std::max<int64_t>(0, sz - 65536), 65536, 6, 20);
    json headStrings = readableStrings(files[i], 0, 65536, 6, 20);
    json x = id.contains("xor") ? id["xor"] : detectXorObfuscation(files[i]);
    per.push_back({{"file", files[i]},
                   {"name", fileNameOf(files[i])},
                   {"size", sz},
                   {"sizeMod16", sz % 16},
                   {"classification", id["classification"]},
                   {"confidence", id["confidence"]},
                   {"title", id["title"]},
                   {"evidence", id["evidence"]},
                   {"headHex", hexSpaced(h, 48)},
                   {"tailHex", hexSpaced(t.size() > 48 ? std::vector<uint8_t>(t.end() - 48, t.end()) : t, 48)},
                   {"entropy", id["entropy"]},
                   {"structures", id["structures"]},
                   {"stringsAtStart", headStrings},
                   {"stringsAtEnd", strings},
                   {"xor", x}});
  }
  json cmp;
  if (files.size() > 1) {
    // common header / footer bytes
    size_t pre = 256, suf = 256;
    for (size_t i = 1; i < files.size(); ++i) {
      size_t p = 0;
      while (p < std::min(heads[0].size(), heads[i].size()) && heads[0][p] == heads[i][p]) ++p;
      pre = std::min(pre, p);
      size_t s = 0;
      while (s < std::min(tails[0].size(), tails[i].size()) && tails[0][tails[0].size() - 1 - s] == tails[i][tails[i].size() - 1 - s]) ++s;
      suf = std::min(suf, s);
    }
    cmp["commonHeaderBytes"] = pre;
    cmp["commonHeaderHex"] = hexSpaced(heads[0], pre);
    cmp["commonFooterBytes"] = suf;
    cmp["commonFooterHex"] = suf ? hexSpaced(std::vector<uint8_t>(tails[0].end() - (long)suf, tails[0].end()), suf) : "";
    int mod16 = 0;
    for (auto s : sizes) mod16 += s % 16 == 0;
    cmp["sizesMultipleOf16"] = mod16;
    // shared keystream evidence: XOR of the first 32 bytes of two files
    int samePos = 0, compared = 0;
    for (size_t i = 1; i < files.size(); ++i) {
      for (size_t k = 0; k < std::min<size_t>(32, std::min(heads[0].size(), heads[i].size())); ++k) {
        ++compared;
        if (heads[0][k] == heads[i][k]) ++samePos;
      }
    }
    cmp["sameBytesInFirst32"] = compared ? (double)samePos / compared : 0.0;
    json ev = json::array();
    if (pre >= 4) ev.push_back("All files start with the same " + std::to_string(pre) + " bytes: a common format or header written by the app that created them.");
    if (suf >= 8) ev.push_back("All files end with the same " + std::to_string(suf) + " bytes: a common footer (possibly the app's own record).");
    if (mod16 == (int)files.size() && files.size() >= 3) ev.push_back("Every size is a multiple of 16 bytes - consistent with a block cipher (AES-CBC / ECB).");
    else if (mod16 < (int)files.size()) ev.push_back("Not every size is a multiple of 16 bytes - unlike padded block encryption (CTR / GCM / stream transforms have no such rule).");
    double same = cmp["sameBytesInFirst32"];
    if (same > 0.5 && pre < 8) ev.push_back("The first 32 bytes match in " + std::to_string((int)(same * 100)) + " % of positions although the files differ: typical of a transform with a reused key over similar media headers.");
    cmp["evidence"] = ev;
  }
  json r = {{"ok", true}, {"files", per}};
  if (!cmp.is_null()) r["comparison"] = cmp;
  std::string ko = req.value("knownOriginal", std::string()), ke = req.value("knownEncrypted", std::string());
  if (!ko.empty() && !ke.empty()) {
    job.setStage("Comparing with the known original");
    r["knownPair"] = analyzeKnownPair(ko, ke);
  }
  // next steps
  json next = json::array();
  int obf = 0, enc = 0, media = 0, damaged = 0;
  for (auto& p : per) {
    std::string c = p["classification"];
    obf += c == "obfuscated-media";
    enc += c == "possibly-encrypted" || c == "encrypted-known-format";
    media += c == "media";
    damaged += c == "damaged-media" || c == "partially-readable";
  }
  if (media) next.push_back(std::to_string(media) + " file(s) are ordinary media (perhaps renamed): open them in the Media Inspector or convert them.");
  if (obf) next.push_back(std::to_string(obf) + " file(s) have a header hidden by a simple transform: Authorised recovery > Detected transform writes a restored copy.");
  if (damaged) next.push_back(std::to_string(damaged) + " file(s) contain media structures behind a damaged or altered header: try Media Repair, or supply a known original.");
  if (enc) {
    next.push_back(std::to_string(enc) + " file(s) look encrypted. Without the original key or password they cannot be decrypted by any software.");
    next.push_back("If the app derived its key from hardware-backed Android Keystore material of the old phone, the key may not be obtainable outside that phone at all.");
    next.push_back("If you have one original video and its protected copy, add both: the comparison shows whether the protection is a simple reversible transform.");
  }
  r["nextSteps"] = next;
  r["note"] = "All analysis ran on this device. Nothing was uploaded or changed.";
  job.setProgress(1);
  return r;
}

// ------------------------------------------------------------------ decryption
json runDecrypt(Job& job, json req) {
  const std::string in = req.value("input", std::string()), out = req.value("output", std::string());
  const std::string method = req.value("method", std::string("auto-xor"));
  // pull secrets out of the request immediately and wipe the copies
  Secret key, iv, pw;
  if (req.contains("keyHex") && req["keyHex"].is_string()) fromHex(req["keyHex"].get<std::string>(), key.b);
  if (req.contains("ivHex") && req["ivHex"].is_string()) fromHex(req["ivHex"].get<std::string>(), iv.b);
  if (req.contains("password") && req["password"].is_string()) {
    const std::string& p = req["password"].get_ref<const std::string&>();
    pw.b.assign(p.begin(), p.end());
  }
  scrubString(req, "keyHex");
  scrubString(req, "ivHex");
  scrubString(req, "password");
  if (!fileExists(in)) return {{"ok", false}, {"error", "The file does not exist."}};
  std::string bad = checkOutputPath(in, out);
  if (!bad.empty()) return {{"ok", false}, {"error", bad}};
  const std::string inSha = sha256File(in);
  const std::string part = out + ".part";
  if (fileExists(part)) removeFile(part);
  std::string err;
  bool ok = false;
  json notes = json::array();
  job.setStage("Recovering");
  if (method == "auto-xor" || method == "xor") {
    std::vector<uint8_t> k;
    int64_t cover = 0;
    if (method == "auto-xor") {
      json x = detectXorObfuscation(in);
      if (!x.value("found", false)) return {{"ok", false}, {"error", "No simple header transform was confirmed for this file."}};
      fromHex(x["keyHex"], k);
      std::string cov = x.value("coverage", std::string("unknown"));
      if (cov == "whole") {
        cover = INT64_MAX;
      } else {
        // try the candidate lengths; keep the first whose restored copy decodes cleanly
        job.setStage("Finding where the transform ends");
        for (auto& c : x.value("coverageCandidates", json::array())) {
          int64_t n = c.get<int64_t>();
          std::string e2;
          if (!xorStream(job, in, part, k, n, e2)) continue;
          json j = judgeOutput(part);
          bool good = j.value("mediaReadable", false);
          if (good) {
            // complete decode: a slightly too short length can leave damaged index entries
            json v = validateOutput(part, {{"fullDecode", true}}, nullptr);
            good = v.value("ok", false);
          }
          removeFile(part);
          if (good) {
            cover = n;
            break;
          }
        }
        if (cover <= 0) {
          secureZero(k.data(), k.size());
          return {{"ok", false}, {"error", "The transform was identified, but no tested length produced a playable file."}};
        }
      }
      notes.push_back("Transform confirmed by the file's structure: " + std::to_string(k.size()) + "-byte XOR over " +
                      (cover == INT64_MAX ? std::string("the whole file") : "the first " + std::to_string(cover) + " bytes") +
                      " (the restored copy decodes).");
    } else {
      k = key.b;
      std::string cov = req.value("coverage", std::string("header"));
      cover = cov == "whole" ? INT64_MAX : req.value("headerBytes", (int64_t)0);
      if (k.empty() || cover <= 0) return {{"ok", false}, {"error", "A key (hex) and the covered length are required."}};
    }
    ok = xorStream(job, in, part, k, cover, err);
    secureZero(k.data(), k.size());
  } else if (method == "pair") {
    std::string ko = req.value("knownOriginal", std::string()), ke = req.value("knownEncrypted", std::string());
    json pa = analyzeKnownPair(ko, ke);
    std::string shape = pa.value("keystreamShape", std::string());
    if (shape == "repeating-key") {
      int L = pa["keyLength"];
      FileReader a(ko), b(ke);
      int64_t sh = pa.value("shift", (int64_t)0);
      auto x = a.bytes(0, (size_t)L);
      auto y = b.bytes(std::max<int64_t>(0, sh), (size_t)L);
      std::vector<uint8_t> k((size_t)L);
      for (int i = 0; i < L; ++i) k[(size_t)i] = x[(size_t)i] ^ y[(size_t)i];
      ok = xorStream(job, in, part, k, INT64_MAX, err);
      secureZero(k.data(), k.size());
      notes.push_back("Repeating " + std::to_string(L) + "-byte transform learnt from your known original / protected pair.");
    } else if (shape == "header-only") {
      int64_t cov = pa["coveredBytes"];
      FileReader a(ko), b(ke);
      auto x = a.bytes(0, (size_t)cov);
      auto y = b.bytes(0, (size_t)cov);
      std::vector<uint8_t> k((size_t)cov);
      for (int64_t i = 0; i < cov; ++i) k[(size_t)i] = x[(size_t)i] ^ y[(size_t)i];
      ok = xorStream(job, in, part, k, cov, err);
      secureZero(k.data(), k.size());
      notes.push_back("Header transform of " + std::to_string(cov) + " bytes learnt from your known pair (applies only if this file used the same transform - checked below).");
    } else {
      return {{"ok", false}, {"error", "The known pair does not show a reusable transform (" + shape + "). Real encryption needs the key."}, {"pairAnalysis", pa}};
    }
  } else if (method == "aes") {
    std::string mode = req.value("mode", std::string("cbc"));
    if (key.b.size() != 16 && key.b.size() != 24 && key.b.size() != 32) return {{"ok", false}, {"error", "The AES key must be 16, 24 or 32 bytes (32, 48 or 64 hex digits)."}};
    ok = aesStream(job, in, part, req.value("dataOffset", (int64_t)0), mode, key.b, iv.b, req.value("padding", mode != "ctr"), err);
  } else if (method == "openssl") {
    FileReader fr(in);
    auto h = fr.bytes(0, 16);
    if (h.size() < 16 || std::memcmp(h.data(), "Salted__", 8) != 0) return {{"ok", false}, {"error", "This is not an OpenSSL 'Salted__' file."}};
    if (pw.b.empty()) return {{"ok", false}, {"error", "The password is required."}};
    int bits = req.value("keyBits", 256);
    Secret k, v;
    k.b.resize((size_t)bits / 8);
    v.b.resize(16);
    std::string kdf = req.value("kdf", std::string("pbkdf2"));
    if (kdf == "md5") {
      bytesToKeyMd5(pw.b.data(), pw.b.size(), h.data() + 8, k.b.data(), k.b.size(), v.b.data());
    } else {
      int it = std::clamp(req.value("iterations", 10000), 1, 10000000);
      std::vector<uint8_t> kv(k.b.size() + 16);
      pbkdf2Sha256(pw.b.data(), pw.b.size(), h.data() + 8, 8, it, kv.data(), kv.size());
      std::memcpy(k.b.data(), kv.data(), k.b.size());
      std::memcpy(v.b.data(), kv.data() + k.b.size(), 16);
      secureZero(kv.data(), kv.size());
    }
    ok = aesStream(job, in, part, 16, "cbc", k.b, v.b, true, err);
  } else {
    return {{"ok", false}, {"error", "Unknown method."}};
  }
  if (!ok) {
    removeFile(part);
    if (err == "Cancelled") throw Cancelled();
    return {{"ok", false}, {"error", err.empty() ? "Recovery failed." : err}, {"originalUnchanged", sha256File(in) == inSha}};
  }
  job.setStage("Checking the result");
  json judge = judgeOutput(part);
  if (!judge.value("recognised", false)) {
    removeFile(part);
    return {{"ok", false},
            {"error", "The result is not a recognisable file: the key, password or method does not match this file. Nothing was saved."},
            {"originalUnchanged", sha256File(in) == inSha}};
  }
  json v;
  if (judge.value("mediaReadable", false)) {
    v = validateOutput(part, {{"fullDecode", false}, {"allowDecodeErrors", true}}, &job, 0.9, 0.1);
  }
  if (!renameFile(part, out)) {
    removeFile(part);
    return {{"ok", false}, {"error", "Could not rename the finished file."}};
  }
  json r = {{"ok", true}, {"output", out}, {"bytes", fileSize(out)}, {"result", judge}, {"notes", notes}, {"originalSha256", inSha}};
  if (!v.is_null()) r["validation"] = v;
  if (!judge.value("mediaReadable", false)) r["notes"].push_back("The result is a recognised file (" + judge.value("signature", std::string()) + ") but not playable media.");
  r["originalUnchanged"] = sha256File(in) == inSha;
  return r;
}

}  // namespace jmt
