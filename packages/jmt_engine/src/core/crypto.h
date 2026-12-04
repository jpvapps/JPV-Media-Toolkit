// Encrypted / unknown file investigation and authorised decryption.
// No password guessing, no key search, no bypassing of any protection: keys
// and passwords come from the user; simple transforms are only accepted when
// the container structure confirms them. Secrets are never logged or
// returned and are wiped from memory after use (best effort).
#pragma once
#include "common.h"

namespace jmt {

/// Investigation of one or more files (e.g. from a phone's safe / vault app).
/// request: {files: [...], knownOriginal?, knownEncrypted?}
/// Returns per-file evidence (identification, header / footer bytes, entropy
/// regions, structures, readable strings), cross-file comparison (common
/// header / footer, size patterns, shared-keystream evidence), the known-pair
/// analysis when an original is supplied, and recommended next steps.
json runInvestigation(Job& job, const json& request);

/// Compares a known original with its protected copy: offset alignment,
/// keystream shape (none / header-only / repeating key / non-repeating).
json analyzeKnownPair(const std::string& original, const std::string& encrypted);

/// Authorised recovery / decryption to a new file.
/// request: {input, output, method:
///   "auto-xor" (detected header transform) |
///   "xor" {keyHex, coverage: "header"|"whole", headerBytes} |
///   "pair" {knownOriginal, knownEncrypted} (transform learnt from the user's own pair) |
///   "aes" {mode: cbc|ctr|ecb, keyHex, ivHex, dataOffset, padding} |
///   "openssl" {password, kdf: md5|pbkdf2, iterations, keyBits}}
/// The output is kept only if it is recognised media (or another known
/// format); otherwise it is deleted and the key is reported as not matching.
json runDecrypt(Job& job, json request);

/// Removes secrets from a request before it is stored anywhere.
json redactSecrets(const json& request);

}  // namespace jmt
