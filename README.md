# JPV Media Toolkit 1.0.0

**Professional multimedia conversion, inspection, repair and recovery made simple.**

Developed by Jose Prince Varghese · JPV Apps · https://jpvapps.com
Windows (x64) and Android (application ID `com.jpvapps.mediatoolkit`).

JPV Media Toolkit converts, compresses, inspects and repairs video and audio files on your own device. It works completely offline: no ads, no subscriptions, no account, no online activation, no telemetry, no watermarks. Files are never uploaded and **original files are never modified**; every result is a new, validated file.

> **Status of this source release — please read.** The native engine was built and tested on Linux in this development environment, and the Dart layer was analysed and partly tested there (details in [docs/TEST_REPORT.md](docs/TEST_REPORT.md)). **No Windows or Android build has been produced yet, no Flutter widget test has been run, and nothing has been tried on a physical device.** No screenshots are included, because none of the screens has been rendered yet. The GitHub Actions workflow in `.github/workflows/build.yml` is the intended way to produce and verify the Windows installer, the portable ZIP, the APKs and the AAB.

## Modules

| Module | What it does |
|---|---|
| Video Converter | Format, codec, resolution, frame rate, aspect, bitrates, pixel format, hardware acceleration; automatic lossless remux when only the container changes; 10-second test sample |
| Audio Converter | MP3, AAC/M4A, FLAC, WAV, Opus, Vorbis, AIFF, WMA, AC3 with presets (Original, Lossless, High Quality, Standard, Small, Voice, Custom) |
| Video Compressor | Quality levels or a target size (10–500 MB or custom), strict maximum or approximate, verified after encoding with automatic retries; dance-class mode |
| Audio Compressor | Presets for dance music, voice, podcasts, WhatsApp, general listening, archival (kept separate from dynamic-range compression) |
| Batch Processing | Persistent queue: pause / resume, cancel, retry, skip, reorder, overall progress and ETA, JSON / CSV report |
| Extract Audio | Original stream without re-encoding, or converted; ranges; all tracks |
| Media Inspector | Beginner summary + technical report, unknown-file identification with confidence and evidence, MP4 box tree, read-only hex viewer |
| Video Decoder | Container / video / audio / timestamps / frames reported separately, frame preview, conversion to a standard file |
| Media Repair | Health check (verdicts, no percentages), recommended least-invasive strategy with evidence, header rebuild, reference-video reconstruction, remux with timestamp repair, WAV / MP3 repair, XOR de-obfuscation; before / after preview |
| Media Recovery | Saves what still decodes (whole, per segment, audio, frames, embedded pictures) and lists unavailable sections |
| Encrypted File Inspector | Multi-file investigation (for example Vivo Safe folder files), known-pair analysis, authorised decryption with your own key / password |
| Metadata Editor | Common audio / video fields, artwork, rotation flag, batch, Remove Private Metadata — without re-encoding |
| Player and Preview | Playback, seeking, frame stepping (the JPV Video Editor 1.1.0 player) |
| Processing History | Searchable; repeat, open, show in folder, retry, remove (never deletes files), export |
| Settings | 16 categories, live-saved; import / export / restore defaults; codec capability report; diagnostics export |

Simple Mode offers plain tasks ("Make this video smaller", "Fix a video that will not play", ...). Advanced Mode exposes codecs, bitrates, stream mapping, file structures and repair evidence. Switching keeps the selected files and settings.

## Repository layout

```
app/                      Windows + Android app shell (main.dart, Android/Windows platform code)
packages/jmt_engine/      native engine (C++17 / FFmpeg LGPL) + dart:ffi bindings
  src/core/               new toolkit code (namespace jmt)
  src/reused/             files reused unchanged from JPV Video Editor 1.1.0 (checksummed)
  src/tests/              native tests (jmt_tests) and the robustness fuzzer (jmt_fuzz)
packages/media_toolkit/   services (queue, history, settings, diagnostics, presets) + Flutter UI
scripts/                  FFmpeg builds, app builds, test runner, fixture generator
installer/                Inno Setup script
docs/                     all reports and guides, licence texts, test logs
.github/workflows/        CI: 8 independent jobs
```

## Building

See [docs/BUILD_GUIDE.md](docs/BUILD_GUIDE.md). In short: push the folder to a GitHub repository and run the **Build JPV Media Toolkit** workflow, or locally run `scripts/build_windows.ps1` (Windows, VS 2022, Flutter 3.50) or `scripts/build_android.sh` (NDK r28, JDK 17).

## Documentation

| | |
|---|---|
| [ARCHITECTURE](docs/ARCHITECTURE.md) | Layers, engine design, safety model |
| [FEATURE_REPORT](docs/FEATURE_REPORT.md) | Every spec section: implemented / partial / not included |
| [TEST_REPORT](docs/TEST_REPORT.md) | What was actually tested, results, what was not tested |
| [BUILD_GUIDE](docs/BUILD_GUIDE.md) | Windows, Android, CI, native tests |
| [INTEGRATION_GUIDE](docs/INTEGRATION_GUIDE.md) | Using the toolkit inside Super Media Player Pro |
| [ENGINE_API](docs/ENGINE_API.md) | Versioned C API and JSON requests |
| [REUSE](docs/REUSE.md) | What was reused from JPV Video Editor 1.1.0 and what is new |
| [MEDIA_REPAIR_GUIDE](docs/MEDIA_REPAIR_GUIDE.md) | Repair strategies and their limits |
| [ENCRYPTED_FILE_INSPECTION_GUIDE](docs/ENCRYPTED_FILE_INSPECTION_GUIDE.md) | Investigation and authorised decryption |
| [VIVO_SAFE_RECOVERY_LIMITATIONS](docs/VIVO_SAFE_RECOVERY_LIMITATIONS.md) | What can and cannot be done for Vivo Safe files |
| [CODEC_CAPABILITY_REPORT](docs/CODEC_CAPABILITY_REPORT.md) | Decode / encode per platform build |
| [DEPENDENCY_LICENSE_REPORT](docs/DEPENDENCY_LICENSE_REPORT.md) / [THIRD_PARTY_LICENSES](docs/THIRD_PARTY_LICENSES.md) | Licensing audit (LGPL, no GPL) |
| [PRIVACY](docs/PRIVACY.md) / [SECURITY](docs/SECURITY.md) | Privacy statement, security model |
| [BEGINNER_TEST_CHECKLIST](docs/BEGINNER_TEST_CHECKLIST.md) | Hands-on checklist for the first Windows / Android test |
| [CHANGELOG](CHANGELOG.md) | |

Copyright © 2026 Jose Prince Varghese / JPV Apps, for original components to the extent owned by the project owner. Third-party components keep their own copyright and licence notices (see [docs/THIRD_PARTY_LICENSES.md](docs/THIRD_PARTY_LICENSES.md)).
