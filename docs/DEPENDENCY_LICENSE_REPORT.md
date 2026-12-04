# Dependency and licence report

Audit of everything bundled with JPV Media Toolkit 1.0.0. Conclusion: **LGPL-2.1+ / permissive components only — no GPL, no non-free code.** This is a technical audit, not legal advice.

## Native

| Component | Version | Licence | How it is used | Where |
|---|---|---|---|---|
| FFmpeg (libavcodec, libavformat, libavfilter, libavutil, libswscale, libswresample) | 8.0 | LGPL-2.1-or-later | **Shared libraries**, dynamically linked, replaceable by the user | Windows DLLs, Android .so, Linux tests |
| OpenH264 | 2.6.0 (Android) / BtbN (Windows) | BSD-2-Clause | H.264 software encoder via FFmpeg | all |
| dav1d | 1.5.1 (Android) | BSD-2-Clause | AV1 decoder via FFmpeg | all |
| libvpx | 1.15.2 (Android) | BSD-3-Clause | VP8 / VP9 encode + decode | all |
| LAME | 3.100 (Android) | LGPL-2.0-or-later | MP3 encoder (static inside FFmpeg's LGPL libavcodec) | all |
| Opus | 1.5.2 (Android) | BSD-3-Clause | Opus encoder | all |
| kvazaar, libaom, SVT-AV1 and the other libraries of BtbN's LGPL build | BtbN release | BSD / ISC / MIT / LGPL (BtbN's LGPL variant) | Windows only, inside the FFmpeg DLLs | Windows |
| miniaudio | (from Video Editor 1.1.0) | Public domain or MIT-0 | audio output of the preview player | engine |
| Signalsmith Stretch | (from Video Editor 1.1.0) | MIT | time-stretch in the reused audio mixer | engine |
| nlohmann/json | 3.12 | MIT | JSON | engine |
| Microsoft Visual C++ runtime | VS 2022 | Microsoft redistributable licence (redist.txt files) | app-local next to the exe | Windows |

The exact library list of the Windows FFmpeg build is recorded at build time in `third_party/ffmpeg-win64/licenses/ffmpeg-buildconf.txt` and shipped in the app's `licenses` folder; the download script **refuses a build configured with `--enable-gpl` or `--enable-nonfree`**. The Android and Linux build scripts refuse a configuration with `CONFIG_GPL`. CI job `lgpl-codec-audit` checks the scripts, searches the engine sources for GPL code and verifies the reused files.

### Not used (GPL or non-free)
x264, x265, fdk-aac, untrunc (GPL — the reconstruction algorithm was written independently for this project), any GPL-only FFmpeg filter (the code uses `gblur` and `atadenoise` instead of `boxblur` / `hqdn3d`).

## LGPL obligations (FFmpeg, LAME)

* FFmpeg is shipped as separate shared libraries; the user can replace them with a compatible build (same major versions) — no relinking of the app is needed.
* Licence texts are shipped (`licenses/`, `THIRD_PARTY_LICENSES.md`, `FFMPEG_LICENSE.txt` on Windows) and shown in About → *Show all licences*.
* The corresponding FFmpeg source is the public release tag `n8.0` (and BtbN's published build scripts for Windows); `scripts/build_ffmpeg_android.sh` reproduces the Android build exactly. When distributing binaries, keep this source information available (for example by offering the scripts and tags together with the download).
* No modifications were made to FFmpeg or LAME.

## Patent note (H.264, HEVC, AAC)

Licences above are copyright licences. Codec patents are separate: Cisco's OpenH264 patent coverage applies only to **Cisco-distributed binaries**, not to OpenH264 compiled from source (as in these builds). Hardware encoders / decoders of the device and Android's MediaCodec are normally covered by the device maker. Seek advice if you distribute the app commercially in regions where codec patents are enforced.

## Dart / Flutter

| Package | Licence |
|---|---|
| Flutter SDK, Dart SDK | BSD-3-Clause |
| ffi | BSD-3-Clause |
| file_selector (+ platform implementations) | BSD-3-Clause |
| path_provider (+ platform implementations; used by the app) | BSD-3-Clause |
| plugin_platform_interface, cross_file | BSD-3-Clause |
| flutter_lints (development only) | BSD-3-Clause |

Flutter collects the licences of all packages into the app; they appear in About → *Show all licences* (`showLicensePage`).

## Project code

Original code © 2026 Jose Prince Varghese / JPV Apps. Code reused from JPV Video Editor 1.1.0 belongs to the same owner. See [REUSE.md](REUSE.md).
