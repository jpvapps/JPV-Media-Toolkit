# Integration guide (Super Media Player Pro)

The toolkit is two packages a host app can depend on:

```yaml
dependencies:
  media_toolkit:
    path: ../jpv_media_toolkit/packages/media_toolkit   # services + UI
  jmt_engine:
    path: ../jpv_media_toolkit/packages/jmt_engine      # native engine (FFI plugin)
```

## Services without the toolkit UI

`package:media_toolkit/core.dart` gives the services alone (no widgets; it depends only on Flutter's `foundation`). `package:media_toolkit/media_toolkit.dart` adds the interface.

```dart
import 'package:media_toolkit/core.dart';

final tk = MediaToolkit.create(dataDir: '$appSupport/media_toolkit');   // own settings, queue, history

// downloaded video -> converter
final job = tk.convertToCompatibleMp4(path);
// unsupported audio -> Audio Compatibility Repair (video copied unchanged)
tk.fixAudioCompatibility(path);
// damaged recording -> Media Repair (strategy from the analysis)
tk.repair(path, reference: optionalReferenceVideo);
// music for DJ Mix / the music library
tk.extractAudio(videoPath, codec: 'mp3', container: 'mp3', bitrateKbps: 320);
// compressed video -> share
tk.compressToSize(path, 45, priority: CompressionPriority.audio);

tk.queue.addListener(() { /* job.status, job.progress, job.result, job.output */ });
```

Every call goes through the persistent queue, so the toolkit's safety rules apply unchanged: originals are only read, outputs get collision-safe names, results exist only after validation. `QueueItem.output` is the final file; when `status == JobStatus.done` the file is complete and decodes.

Analyses: `tk.inspect(path)`, `tk.identify(path)`, `tk.engine.recommendRepair(path)`, `tk.capabilities()`.

## Embedding the UI

* Whole toolkit: `MediaToolkitApp(toolkit: tk)` or, inside the host's `MaterialApp`, `ToolkitHome(ws: Workspace(tk))`.
* One tool: `openModule(context, ws, ToolModule.repair, files: [path])`.
* Files from the host (drag and drop, share): `tk.incomingFiles.value = [paths]` — the open tool receives them, otherwise the user is offered actions.

## Native library rules

* **One FFmpeg per process.** JPV Video Editor 1.1.0 (Windows) ships BtbN's `master` LGPL build (avcodec-63); the toolkit defaults to the 8.0 release branch (avcodec-62) because that is what it was tested against. Before both run in one Super Media Player process, build both engines against the **same** FFmpeg build (set `JMT_FFMPEG_WIN_ASSET` to the Video Editor's asset, or vice versa) and re-run both test suites. Two different `avcodec-*.dll` versions side by side work technically on Windows but double the size and risk confusion; on Android, two `libavcodec.so` with the same SONAME in one APK is impossible.
* Library names are distinct (`jmt_engine` vs `vedit_engine`), C symbols are prefixed (`jmt_` vs `ve_`), C++ code is in separate namespaces (`jmt`, and the reused `ve` files are identical to the Video Editor's, so a combined build should compile them once).
* The C API is versioned (`jmt_api_version()`); the Dart package checks it (`JmtEngine.expectedApiVersion`).

## Android host requirements

The host's `MainActivity` must provide the `jpv.media_toolkit/platform` channel (see `app/android/.../MainActivity.kt`) or the toolkit falls back gracefully (no SAF "Save as", no share sheet). The engine plugin loads `libjmt_engine.so` early (`JmtEnginePlugin`) so `JNI_OnLoad` can give FFmpeg the Java VM for MediaCodec.

## Versioning

`mediaToolkitApiVersion` (Dart services) and `JMT_API_VERSION` (C) are both 1. They will be increased only for breaking changes.
