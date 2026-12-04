# Test report — JPV Media Toolkit 1.0.0

Date: 3 December 2026. Environment: Linux x86-64 development container (2 CPU cores), FFmpeg 8.0 built as LGPL (`--enable-avfilter --enable-libopenh264 --enable-libdav1d --enable-libvpx --enable-libmp3lame --enable-libopus`, network disabled), GCC 13, Dart SDK 3.14.2. All logs are in [`docs/test-logs/`](test-logs/).

## What was NOT tested (read first)

| Not tested | Why / consequence |
|---|---|
| **Windows build, installer, portable ZIP** | No Windows machine, Visual Studio or Flutter engine here. To be produced and checked by CI (`windows` job) and the beginner checklist |
| **Android build, APKs, AAB, 16 KB alignment check** | No Android SDK / NDK build was run here. CI `ffmpeg-android` + `android` jobs |
| **Flutter widget tests** (`packages/media_toolkit/test/widget_test.dart`) | Written (dashboard, navigation, Simple/Advanced keeping files, drop/share routing, number field focus / Escape / arrows, shortcuts while typing, queue controls, history, settings persistence, About page). They need the Flutter test engine, which was not available; only the analyzer checked them. CI `dart-flutter` job runs them |
| **Any physical device**, real hardware encoders (NVENC / QSV / AMF / MediaCodec), Windows drag and drop, Android share / SAF / MediaStore | No device available |
| **Screens** | No screen has been rendered; no screenshots exist |
| **Real-world media** | All fixtures are synthetic (generated test patterns, noise, tones). No real dance-class video, phone recording, Insta360 file or Vivo Safe file was available |
| **Vivo Safe compatibility** | **Unverified** — no real sample |

## Summary of what was tested

| Suite | Result | Log |
|---|---|---|
| Native engine tests (`jmt_tests`, 8 groups) | **171 passed, 0 failed** | `native_tests_full.log`, `native_tests_report.json` |
| 30-minute high-motion compression (100 / 20 / 10 MB) | **4 passed, 0 failed** | `native_long_compression_100_20_10MB.log` |
| 30-minute high-motion compression (40 / 50 MB) | **4 passed, 0 failed** | `native_long_compression_40_50MB.log` |
| Robustness fuzz, ASan + UBSan (`jmt_fuzz`, 300 inputs) | **0 crashes / sanitizer errors, 0 hangs, 0 engine leaks**; 5 upstream FFmpeg leaks (VP9) | `fuzz_asan_300.log` |
| Dart service tests (queue, live save, settings, history, redaction, hex, presets, request builders, temp-file cleanup) in the Dart VM | **26 passed, 0 failed** | `dart_media_toolkit_core_tests.log` |
| Dart ↔ native integration (`dart:ffi` against the real engine library) | **9 passed, 0 failed** | `dart_jmt_engine_integration_tests.log` |
| `dart analyze` (jmt_engine, media_toolkit, app) | **No issues** | — |
| Offline check: FFmpeg `protocol_whitelist` against a network-enabled FFmpeg | no connection with the whitelist | `offline_protocol_whitelist_check.txt` |
| Capability report of the test build | recorded | `capabilities_linux_host.txt` |

## 1. Conversion (spec 64) — group `convert`, 56 checks

Real decoding and encoding with the shipped codec set (no x264 / x265):
* Lossless remux MP4 → MKV, MKV → MP4, MOV → MP4, TS → MP4: first 90 decoded frames identical to the original.
* WAV → FLAC: decoded samples bit-identical. WAV → MP3 (LAME), MP3 → WAV, extraction of a time range to MP3, audio copy and re-encode.
* Fix Audio Compatibility: video frames bit-identical after the audio-only repair.
* VFR → CFR with exact rates 30000/1001, 25/1, 24000/1001.
* Resolution / aspect / fit / fill / blurred background / rotation; ranges (copy cuts at keyframes, noted).
* Audio offset (lossless timestamp shift 250 ms) and tempo; measured with timestamps.
* Metadata: set / copy / remove, Remove Private Metadata (location removed, title kept), cover art, chapters.
* Hardware: unavailable hardware encoder → software (OpenH264); encoder failing mid-stream (simulated) → restarted in software, complete output; HEVC encoding refused on this build with an explanation (decode works).

## 2. Compression (spec 65) — groups `compress` (10 checks) and `compress-long`

| Input | Target | Result |
|---|---|---|
| av.mp4 (synthetic) | 2 MB balanced | 1,951,348 bytes, 640×360, 1 attempt |
| av.mp4 | 1 MB, priority size | 964,517 bytes, 426×240 |
| dance3min.mp4 (3 min, synthetic high motion) | 10 MB | 9,883,746 bytes, 426×240 |
| dance3min.mp4 | 20 MB, priority audio | 19,689,796 bytes, 640×360 |
| VP9 two-pass | 0.8 MB | 776,852 bytes |

Every output is fully decoded after encoding (validation), with full duration and audio.

**30-minute high-motion fixture** (`dance30min.mp4`: synthetic 720p30, continuous panning, hue rotation and per-frame sensor noise — a deliberately harsh worst case, harder to compress than a real class video):

| Target | Result | Frame rate kept |
|---|---|---|
| 100 MB | 99,004,303 bytes (99.0 %), 426×240, 1 attempt, full 30 min, every frame decoded | 30 fps (54,000 frames) |
| 50 MB | 49,161,306 bytes (98.3 %), 426×240, 2 attempts (first 67.2 MB), full 30 min, every frame decoded, audio present | ≈ 16.4 fps average (29,496 frames; encoder frame skipping) |
| 40 MB | 39,026,521 bytes (97.6 %), 426×240, 2 attempts (first 68.5 MB), full 30 min, every frame decoded, audio present | ≈ 10 fps average (17,961 frames; encoder frame skipping) |
| 20 MB | refused before encoding: "about 48 kbps for the picture — too little for a watchable video" | — |
| 10 MB | refused before encoding (about 5 kbps for the picture) | — |

**Finding and fix during testing:** the first run of the 40 MB target failed. OpenH264 does not go below a content-dependent bitrate floor (on this fixture about 240 kbit/s at 240p) unless it may skip frames, so the strict retries had no effect. The engine now tries, in order: resolution step-down, uniform frame-rate reduction (only if allowed or priority "size"), OpenH264 frame skipping (last resort, noted in the result), then stops early. With this, 40 and 50 MB are met **on this worst-case fixture at the cost of motion smoothness** (see below). Real class videos have far less noise and should keep more frames; this is unverified until real videos are tested. Enabling *Allow a lower frame rate* gives evenly reduced motion instead of skipped frames.

## 3. Repair (spec 66) — group `repair`, 45 checks

* MP4 with destroyed header (first 40 bytes overwritten): rebuilt; **all 600 frames identical** to the undamaged original. Same with the optional verified working copy (copy checked by SHA-256, original unchanged).
* Interrupted recordings (index missing), synthetic phone-like files with `moov` at the end, cut at 55–80 %: without a reference the repair stops and asks for one; with a matching reference: **H.264 with B-frames 503 frames, H.264 without B-frames 325, HEVC 380 — every recovered frame bit-identical to an original frame, in order**; audio recovered; damaged file and reference unchanged. A reference from another camera (MPEG-4) is rejected and nothing is saved.
* Truncated MP4 salvaged (361 frames identical); MOV / AVI / MKV with damaged packets: frames before the damage identical, damaged frames removed with their dependants.
* WAV with wrong sizes and with a destroyed header: samples bit-identical. MP3 with 3 corrupted sections: damaged frames removed, output decodes, 14.59 s of 15 s kept. Raw H.264 stream wrapped into MP4: all frames identical.
* Health check: truncated MP4 → *repair may be possible*; damaged MOV → *playable with warnings*. AVI with a missing index: rebuilt with an index, frames identical. Damaged + truncated MKV: 533 readable frames recovered.
* Partially readable file: 2 readable segments, audio and 9 frames exported, the unavailable section (10.15–14.09 s) reported, nothing invented for the gap. Video Decoder reports container / video / audio separately.

## 4. Encrypted files (spec 67) — group `encrypted`, 18 checks (synthetic files only)

* XOR-obfuscated header detected and reversed: restored file **byte-identical** (SHA-256); whole-file repeating XOR key reversed byte-identically.
* OpenSSL AES-256-CBC (PBKDF2) with the correct password: byte-identical; **wrong password rejected, nothing saved**. AES-128-CTR with the user's key and IV: byte-identical; wrong key rejected, nothing saved.
* Camera file (`moov` at the end) with the first 64 KB scrambled: media structures and the intact index found (*damaged media*); with the index destroyed as well it is reported as *possibly encrypted — not proof*. Multi-file investigation with comparison; known pair: header-only difference, repeating 4-byte key, and real AES-CTR reported as non-repeating (key needed). Random data: no transform "found" (no false recovery).
* Identification (group `identify`): random data only *possibly encrypted* with medium confidence; gzip classified as compressed, structured binary as unknown — not as encrypted; OpenSSL `Salted__` recognised as a known encrypted format.
* **No password or key appears in any result**; `redactSecrets` hides them.

## 5. Original-file safety (spec 68) — group `safety`, 14 checks

* SHA-256 of the original unchanged after conversion, failure, cancellation, compression, repair, metadata edit and recovery.
* Cancelled job: no output, no partial file. Existing output refused (never overwritten); output = input refused; collision-safe names (`_01`).
* Process killed (`kill -9`) during conversion: no final output, only a recognisable `.part`, removed and replaced at the next run.
* Storage full (3 MB tmpfs): refused cleanly by the free-space check. Disk full **during** writing (34 MB tmpfs): failed cleanly, partial file removed, original unchanged.
* Unicode / accented / spaced file names for input and output.
* **Offline:** an HLS playlist and an ffconcat list pointing at a local TCP listener are refused and no connection is made. Because the test build has no network support, the mechanism (`protocol_whitelist=file`) was additionally checked against the system's network-enabled FFmpeg 6.1: without the whitelist a direct URL connected; with it nothing connected (`offline_protocol_whitelist_check.txt`).

## 6. Security and robustness (spec 69)

`jmt_fuzz` with AddressSanitizer + UndefinedBehaviorSanitizer, seed 20261203, 300 mutated inputs from 15 seeds (MP4, MOV, MKV, WebM, AVI, TS, MP3, WAV, FLAC, M4A, SRT, JPEG, HEVC / H.264 phone files) with bit flips, random blocks, truncation, huge / zero / tiny box and chunk sizes, huge dimensions, insertions, deletions, EBML unknown sizes, NAL length fields and all-zero data. Every input goes through identification, inspection, MP4 parsing, XOR detection, strings, strategy recommendation, health analysis, frame decoding, known-pair analysis, repair (auto / remux, with and without re-encoding) and reconstruction, each input in its own process with a 120 s timeout.

Final result (re-run on the final build): **300 mutated files, 0 crashes / sanitizer errors, 0 hangs, 0 engine leaks, 5 upstream FFmpeg leaks** (all on damaged WebM / VP9 inputs).

Findings during testing:
* **Fixed:** codec / filter contexts of a half-built output stream leaked when setup failed (now freed by a scope guard).
* **Upstream (FFmpeg 8.0):** the built-in VP9 decoder leaks 86,714 bytes when decoding certain damaged WebM files. Reproduced with a program containing no toolkit code (`test-logs/upstream_ffmpeg_vp9_leak/`). Bounded, no crash; the fuzzer classifies it automatically and fails only on leaks that FFmpeg alone does not produce.

## 7. Dart layer (spec 70, partly)

VM tests (`core_test.dart`, 26): collision-safe names with Windows / Unicode paths; live-saved settings (validation, clamping, restore after restart, fallback to the backup after a torn write, reported write errors, import / export / defaults, unknown keys kept); request builders (extract, Fix Audio, metadata without re-encoding, compression targets, dance preset, beginner descriptions, per-preset customisation); queue (order, continue after failure, stop when "continue" is off, pause / reorder / skip / retry / cancel, crash recovery with interrupted job and removed partial file, decryption never queueable, JSON / CSV report with redaction); history without secrets and removal keeping files; redaction of paths / private metadata / secrets; diagnostics listing hardware honestly; hex viewer (random access in a 5 MB file, forward / backward and case-insensitive search, input parsing, read-only); temporary-file cleanup deletes only inside the toolkit's own `jpv_media_toolkit_temp` folder (look-alike files in the system temp folder and in the chosen parent folder survive).

Integration (`engine_test.dart`, 9, real engine library): API version and engine version string, capability report (no untested hardware encoder shown as available), inspection / identification in background isolates, RGBA frame decode, convert job with progress / validated output / original unchanged, existing output never overwritten, cancellation removes the partial file, unknown job kind rejected, wrong password saves nothing and is not echoed.

**Defect found and fixed during this test session:** the first version of the automatic temporary-file cleanup deleted every item in the shared system temp folder whose name started with `jmt_` / `processing_report_` / `jpv_media_toolkit_`. It surfaced when the Dart tests ran it on the development machine and removed the build and fixture folders of this session (only development scratch data was affected; the project and the saved logs were not). On a user's computer it could have deleted other programs' files with such names. Fixed: the toolkit now has its own `jpv_media_toolkit_temp` folder and deletes only inside it; two regression tests cover this. The native suite, the fuzz run and the 40 / 50 MB long targets were re-run after the rebuild; the 100 / 20 / 10 MB long-target log is from before it (the compression code has not changed since).

## 8. Physical device testing (spec 71)

**Not performed.** Use [BEGINNER_TEST_CHECKLIST.md](BEGINNER_TEST_CHECKLIST.md) on a Windows PC and an arm64 Android phone after the CI build.
