# Engine C API (version 1)

Header: `packages/jmt_engine/src/jmt_api.h`. Library: `jmt_engine.dll` (Windows), `libjmt_engine.so` (Android). Dart bindings: `package:jmt_engine`.

* All strings are UTF-8; paths may contain spaces, accents and any Unicode (Windows uses wide-character file APIs internally).
* Functions returning `char*` return malloc'ed JSON — free it with `jmt_free_string`.
* `jmt_api_version()` returns `JMT_API_VERSION` (1). It changes only on incompatible changes; the app refuses to start with another version.
* No function writes to an input file.

## Synchronous calls (fast; Dart runs them in a background isolate)

| Function | Returns |
|---|---|
| `jmt_version()` | `jmt_engine 1.0.0 (libavcodec …, libavformat …, libavutil …)` |
| `jmt_capabilities(probeHardware)` | `video[]`, `audio[]` (label, codec, decode, encode, decoders, encoders[name, hardware, available, tested, error]), `containers[]` (read, write), `hardwareDecoding[]`, `filters`, `engine` (versions, configuration, license) |
| `jmt_inspect(path)` | streams, format, duration, colour, HDR, rotation, chapters, tags, device, problems, `summary[]` |
| `jmt_identify(path)` | `classification`, `title`, `confidence`, `evidence[]`, `nextSteps[]`, `structures[]`, `entropy`, `signature`, `xor`, `suggestedExtension` |
| `jmt_mp4_structure(path)` | MP4/MOV box tree, `moov` / `mdat` / `moovComplete`, issues |
| `jmt_plan(json)` | size plan: width, height, videoKbps, audioKbps, feasible, warnings, expectedQuality |
| `jmt_analyze_video(path, samples)` | motion, brightness, lowLight |
| `jmt_recommend_repair(path)` | `strategy`, `reason`, `needsReference`, identification |
| `jmt_compare_reference(damaged, reference)` | `compatible`, codec / size / frame-rate details, notes |
| `jmt_known_pair(original, protected)` | shift, keystream shape, key length, evidence |
| `jmt_strings(path, offset, length, minLen, max)` | readable strings with offsets |
| `jmt_xor_check(path)` | XOR detection: found, key, coverage candidates, evidence |
| `jmt_frame(path, t, maxW, maxH, tolerant, out, cap, &w, &h, &t)` | RGBA frame (0 = success) |
| `jmt_frame_step(path, t, dir)` | `{ok, t, frameDuration}` previous / next frame time |

## Jobs

```c
void* j = jmt_job_start(kind, requestJson);   // NULL = unknown kind
jmt_job_progress(j, out4);                    // fraction, elapsed s, eta s (-1), state 0 run / 1 done / 2 failed / 3 cancelled
char* st = jmt_job_status(j);                 // {"stage": ..., extra}
char* r  = jmt_job_result(j);                 // NULL while running
jmt_job_cancel(j);
jmt_job_free(j);                              // cancels if running, joins the thread
```

| kind | Request (main keys) |
|---|---|
| `convert` | `input`, `output`, `container`, `video{mode copy/drop/encode, codec, encoder, hardware auto/hardware/software, width, height, fit, aspect, fps, quality, crf, bitrateKbps, pixelFormat, keyframeSeconds, denoise, rotationMetadata}`, `audio{mode, codec, bitrateKbps, sampleRate, channels, vbr, normalize, dynamicRangeCompression, streams, offsetMs, tempo}`, `range{from,to}`, `target{megabytes, strict, maxAttempts, autoResolution, priority, allowFrameRateReduction}`, `metadata{copy, set, remove, removePrivate, coverImage}`, `subtitles`, `keepCoverArt`, `keepChapters` |
| `health` | `input`, `quick` |
| `repair` | `input`, `output`, `strategy` (auto, remux, header, reference, rawstream, wav, mp3, deobfuscate, reencode), `reference`, `allowReencode` |
| `reconstruct` | `input`, `reference`, `output` |
| `recover` | `input`, `outputDir`, `export[]` (video, segments, audio, frames, thumbnails) |
| `decoder` | `input` |
| `frames` | `input`, `outputDir`, `interval`, `format`, `from`, `to` |
| `investigate` | `files[]`, `knownOriginal`, `knownEncrypted` |
| `decrypt` | `input`, `output`, `method` (auto-xor, xor, pair, aes, openssl), `keyHex`, `ivHex`, `mode`, `password`, `kdf`, `iterations` |
| `hash` | `input` |
| `validate` | `input`, `expect{...}` |

Every job result has `ok`; on failure `error` (plain language). File-producing jobs add `output`, `bytes`, `validation`, `notes`, `originalSha256`, `originalUnchanged`.

## Player

`jmt_player_create / destroy / open(json) / set_preview_size / play / pause / seek / set_volume / state(out9) / frame(out, cap, &w, &h)` — the JPV Video Editor 1.1.0 preview player.
