# Architecture

```
┌──────────────────────────────── app/ (Windows runner, Android MainActivity / JobService) ──┐
│  main.dart: API-version check → MediaToolkit.create(appSupportDir) → MediaToolkitApp       │
└───────────────────────────────────────────────────────────────────────────────────────────┘
┌──────────────────────────────── packages/media_toolkit ───────────────────────────────────┐
│  ui/       Dashboard, 15 module screens, Simple/Advanced, shortcuts, drop/share routing   │
│  core/     MediaToolkit (service facade)                                                   │
│            ├─ operations.dart   one place that builds every engine request                │
│            ├─ job_queue.dart    persistent queue (pause/resume/retry/skip/reorder/report) │
│            ├─ history.dart      searchable history (never stores secrets)                 │
│            ├─ settings.dart     16 categories, validated, live-saved                      │
│            ├─ storage.dart      atomic JSON store: .tmp → rename, .bak fallback           │
│            ├─ presets.dart      social / audio / compression / dance presets              │
│            ├─ diagnostics.dart  local reports, redaction of paths & private metadata      │
│            ├─ hex.dart          read-only random-access byte source                       │
│            └─ engine_gateway.dart  seam to the engine (native or fake in tests)           │
│  platform/ PlatformBridge (method channel), file / folder pickers                         │
└───────────────────────────────────────────────────────────────────────────────────────────┘
┌──────────────────────────────── packages/jmt_engine ──────────────────────────────────────┐
│  lib/      dart:ffi bindings (hand-written), JmtEngine (isolates), JmtJob (polling),       │
│            JmtPlayer                                                                       │
│  src/jmt_api.{h,cpp}   versioned C API (JSON in / JSON out), JNI_OnLoad on Android        │
│  src/core/ (new, namespace jmt)                                                            │
│     common        UTF-8 file I/O, bounded random-access reader, SHA-256, Job, safe outputs │
│     capabilities  decode/encode per codec, hardware encoders verified by opening them      │
│     inspect       streams, colour/HDR/rotation/spherical, chapters, tags, problems         │
│     identify      signatures, structure scanners, entropy, XOR detection, evidence         │
│     plan_validate planning (Video Editor formulas + priorities), full-decode validation   │
│     transcode     conversion / compression / metadata pipeline with strict-size retries   │
│     mp4atoms      MP4/MOV box parser (damaged files, orphaned moov)                        │
│     health        verdicts, checks, readable segments                                      │
│     repair        strategies, salvage remux, header rebuild, WAV / MP3 repair              │
│     reconstruct   reference-assisted rebuild of recordings without an index               │
│     recover       readable video / segments / audio / frames, decoder report              │
│     crypto        investigation, known pair, authorised decryption                         │
│     frames        frame decode / step / export, embedded pictures                          │
│  src/reused/ (unchanged from JPV Video Editor 1.1.0, namespace ve): media, model,          │
│     compositor, audio, player (preview), miniaudio                                         │
└───────────────────────────────────────────────────────────────────────────────────────────┘
                 FFmpeg 8.0 LGPL shared libraries (BtbN on Windows, own build on Android)
```

## Engine principles

* **Read-only inputs.** No engine function opens an input for writing. Inputs are read with `FileReader` (bounded random access) or FFmpeg demuxers.
* **Outputs:** `checkOutputPath` refuses output == input, an existing output and a missing folder. Every job writes `<output>.part`, validates it (container, streams, resolution, codec, full decode of every frame, duration and A/V end difference, size limit) and only then renames it. A failed or cancelled job deletes its `.part`; a stale `.part` from a crash is deleted before the next run.
* **Original check:** SHA-256 of the original before and after each job (`originalUnchanged` in every result).
* **Jobs:** each long operation runs on its own native thread (`Job`): progress, stage, ETA, cancel (`Cancelled` exception unwinds and cleans up). Dart polls; the UI thread never blocks. Analyses run in `Isolate.run`.
* **Bounded memory:** streaming pipelines with bounded buffers; damaged size fields are clamped to the file size; scanners read windows, never whole files.
* **Hardware:** `encoderCandidates(codec, mode)` returns hardware encoders first (Automatic / Hardware preferred) or none (Software only). A hardware encoder that fails mid-job (`hwFailed`) restarts the job in software with a note. Capability reports list a hardware encoder as available only after it was opened on the device.

## Strict target size (compression)

1. Probe, measure motion / brightness (`analyzeVideo`).
2. Plan (Video Editor 1.1.0 `planExport` formulas + priorities): resolution, video / audio bitrate, GOP, feasibility. An impossible target is refused before encoding.
3. Encode, measure the real size. If above the limit and attempts remain:
   * bitrate corrected by the measured overshoot (Video Editor rule), or
   * if the encoder ignored the bitrate (its quality floor): resolution step-down to ≥ 240p,
   * then, at the lowest resolution: uniform frame-rate reduction (only if allowed or priority "size"),
   * then, for OpenH264: frame skipping in the most complex moments (last resort, noted),
   * then stop (nothing left that changes the size) — the job fails with an explanation instead of saving an oversized file.
4. Validate (full decode, duration, size) → rename.

## Reconstruction without an index (interrupted recordings)

Written for this project (untrunc is GPL and is not used). The reference file's `avcC` / `hvcC` gives SPS/PPS and the NAL length size. The `mdat` of the damaged file is scanned for length-prefixed access units, validated by deep H.264 slice-header parsing (reference list modification, dec_ref_pic_marking, QP range), `frame_num` continuity and an emulation-prevention check of the payload. Bytes between video samples are audio chunks (decoded as whole packets, re-encoded to AAC). A two-pass verification decode separates false matches (returned to audio) from real damage (dropped together with dependent frames until the next keyframe). Display order comes from the decoder; timing from the reference frame rate (or the audio length when they disagree by more than 1 %).

## Persistence (live save)

`JsonFileStore` (settings, queue, history, presets): debounced writes to `<file>.tmp`, flush, rename; the previous version is kept as `<file>.bak` and used when the main file is missing or torn. A failed write keeps the data in memory, is shown in Settings and retried with the next change. The queue marks a job that was running at a crash as *interrupted*, deletes its partial file and offers a restart (an FFmpeg encode cannot safely continue from an arbitrary position).

## Temporary files

Partial results are `<output>.part` next to the final file (same drive, so the final rename is atomic). The toolkit's own temporary files (for example a report staged for Android's *Save as*) go to its own folder `jpv_media_toolkit_temp` (inside the data folder or a folder chosen in Settings); cleanup deletes only inside that folder, never by name pattern in a shared location.

## Security model

See [SECURITY.md](SECURITY.md). Decryption requests are never queued, logged or stored; the native copy of the request is wiped after the engine has taken the secret, and the engine scrubs its own copies (`secureZero`).
