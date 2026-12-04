# Reuse from JPV Video Editor 1.1.0

JPV Video Editor 1.1.0 (source attached to the development request) was used as the base for the multimedia engine and the build infrastructure. **The Video Editor itself was not modified.** Smart Track / OpenCV and the editing interface were **not** taken over.

## Reused unchanged

Native files in `packages/jmt_engine/src/reused/`, byte-identical to Video Editor 1.1.0 — verified by `docs/REUSED_FROM_VIDEO_EDITOR_1.1.0.sha256` (CI job `lgpl-codec-audit` runs `sha256sum -c`):

| File | Used for |
|---|---|
| `media.{h,cpp}` | demuxing / decoding helpers, hardware decoding switch |
| `model.{h,cpp}` | single-clip project model needed by the player |
| `compositor.{h,cpp}` | frame rendering for the preview player |
| `audio.{h,cpp}` | audio mixing for the preview player (Signalsmith Stretch, MIT) |
| `player.{h,cpp}` | preview player (`jmt_player_*`) |
| `miniaudio_impl.c` | audio output (miniaudio) |

Third-party headers from the Video Editor tree: `third_party/miniaudio.*`, `third_party/nlohmann/json.hpp`, `third_party/signalsmith-stretch.h` (unchanged).

## Reused with adaptations (documented in the file headers)

| Toolkit file | From the Video Editor | Change |
|---|---|---|
| `core/transcode.cpp` `configure()` | `exporter.cpp` encoder configuration | + MPEG-4 / MPEG-2 / MJPEG quality, OpenH264 frame-skip control |
| `core/plan_validate.cpp` | `planExport` size formulas, strict-retry rule | + priorities, audio-only targets, frame-rate reduction |
| `jmt_api.cpp` `JNI_OnLoad` | `vedit_api.cpp` | same purpose (MediaCodec needs the Java VM) |
| `lib/src/bindings.dart` pattern | `vedit_engine` bindings | new function table |
| `ui/widgets/common.dart` `NumField` | `video_editor` `NumField` (1.1 keyboard/focus fixes) | copied as is |
| `platform/platform_bridge.dart` | `video_editor` PlatformBridge | channel renamed, any file type, SAF "Save as", open / open URL, no microphone |
| Android `MainActivity.kt`, `JobService.kt` | `MainActivity.kt`, `ExportService.kt` | package `com.jpvapps.mediatoolkit`, SAF save, open with, no RECORD_AUDIO |
| Windows `flutter_window.cpp/.h` | same (WM_DROPFILES drag and drop) | channel renamed |
| `jmt_engine/android/build.gradle.kts`, `windows/CMakeLists.txt` | `vedit_engine` plugin build files | renamed, OpenCV removed |
| `app/android/app/build.gradle.kts`, manifest | Video Editor app | application ID, ABI filters, no INTERNET / RECORD_AUDIO |
| `scripts/build_ffmpeg_android.sh` | same | + avfilter, LAME, Opus |
| `scripts/fetch_ffmpeg_windows.ps1`, `build_windows.ps1`, `build_android.sh`, `build_ffmpeg_host_lgpl.sh` | same | names, AAB, 16 KB and INTERNET checks, FFmpeg 8.0 branch |
| `installer/JPVMediaToolkit.iss` | `JPVVideoEditor.iss` | new AppId and names |

Preserved build fixes: windows-2022 runner with VS 2022, bundled FFmpeg DLLs, app-local VC++ runtime, Inno Setup installer + portable ZIP; NDK r28, JDK 17, per-ABI FFmpeg isolation, unversioned SONAMEs, nasm for libvpx/dav1d, 16 KB page alignment, arm64-v8a primary ABI.

## New in the toolkit

App icons (Windows `.ico`, Android launcher, `app/assets/app_icon_1024.png`): new design, generated for the toolkit (the copied platform folders initially carried the Video Editor icon; it was replaced). Everything else: `core/common, capabilities, inspect, identify, health, repair, reconstruct, recover, crypto, frames, mp4atoms` and most of `transcode` / `plan_validate`; the native tests and fuzzer; the whole `media_toolkit` package (services and UI); the Dart engine API (`JmtEngine`, `JmtJob`, `JmtPlayer`).

## Not reused

Smart Track (OpenCV DNN, models), the editing interface (timeline, panels, project store), voice-over recording.
