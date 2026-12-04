# Changelog

## 1.0.0 — first release (source)

New standalone app, designed to be integrated later into Super Media Player Pro.

### Added
- Native engine `jmt_engine` (C++17, FFmpeg 8.0 LGPL) with a versioned C API (API version 1) and Dart bindings.
- Conversion with automatic lossless remux, Fix Audio Compatibility, audio conversion and extraction, metadata editing without re-encoding, Remove Private Metadata.
- Target-size compression with motion analysis, strict maximum size, measured-size retries, resolution step-down, optional frame-rate reduction and — as the last resort for OpenH264 — encoder frame skipping; dance-class mode.
- Inspection, unknown-file identification (signatures, structures, entropy, evidence, confidence), MP4 box tree, read-only hex viewer.
- Health check with plain verdicts; Video Decoder report.
- Repair: MP4/MOV header rebuild (including orphaned `moov`), reference-video reconstruction of recordings without an index (H.264 with and without B-frames, HEVC), container remux with timestamp repair and damaged-frame removal, raw stream wrapping, WAV and MP3 repair, XOR de-obfuscation, re-encode fallback.
- Recovery of readable video, segments, audio, frames and embedded pictures, with unavailable sections listed.
- Encrypted-file investigation (multi-file comparison, known pair) and authorised decryption (XOR, known pair, AES-CBC/CTR/ECB, OpenSSL `Salted__` with PBKDF2 or legacy MD5); secrets scrubbed from memory, never stored.
- Original-file protection everywhere: `.part` + validation + rename, never overwrite, collision-safe names, SHA-256 of the original before and after.
- Persistent processing queue, history, live-saved settings, diagnostics with redaction, presets with per-preset customisation (social media, audio, compression).
- Flutter interface for all 15 dashboard modules with Simple and Advanced Mode; Windows drag and drop; Android share / "Open with", Storage Access Framework "Save as", MediaStore, background job notification.
- Build scripts, Inno Setup installer, GitHub Actions with 8 independent jobs.

### Reused from JPV Video Editor 1.1.0
See [docs/REUSE.md](docs/REUSE.md).

### Known limitations
See [docs/TEST_REPORT.md](docs/TEST_REPORT.md) and [docs/FEATURE_REPORT.md](docs/FEATURE_REPORT.md): no Windows / Android build or device test yet, Vivo Safe compatibility unverified, HEVC encoding on Android only through hardware encoders (Windows also via kvazaar), an upstream FFmpeg 8.0 VP9 memory leak on some damaged files.
