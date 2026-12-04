# Feature report — JPV Media Toolkit 1.0.0

Status per section of the specification. **Implemented** = code exists and, where stated, is tested; **Partial** = works with the limits given; **Not included** = not in 1.0.0. "Native-tested" means covered by `jmt_tests` / `jmt_fuzz` on Linux (see TEST_REPORT.md). **No item has been tried on Windows or Android yet, and the Flutter screens have not been rendered** (widget tests are written but need `flutter test`, which was not available here).

| # | Section | Status | Notes |
|---|---|---|---|
| 1 | Development instructions | Done | Standalone, modular; Video Editor / DJ Mix / Just Download untouched |
| 2 | Identity | Done | Name, version, developer, JPV Apps, website, `com.jpvapps.mediatoolkit`, copyright line |
| 3 | Philosophy | Done | Offline, no ads / accounts / telemetry / watermark, non-destructive |
| 4 | Dashboard | Implemented (not rendered) | 15 modules with icons and descriptions, active-job card |
| 5 | Simple / Advanced | Implemented (not rendered) | 7 plain tasks; switch keeps files and options (shared `Workspace`) |
| 6–8 | Formats and codecs | Implemented, native-tested | Decode / encode separated; see CODEC_CAPABILITY_REPORT.md |
| 9 | Video Converter | Implemented, native-tested | All listed parameters; estimate when bitrates are known; *Try a 10-second sample* instead of a live preview of the settings |
| 10 | Lossless remux | Implemented, native-tested | Automatic copy; explanation when the container cannot hold the codec |
| 11 | Fix Audio Compatibility | Implemented | Video copied, audio re-encoded (AAC by default); engine path native-tested through the convert group |
| 12 | Audio Converter | Implemented, native-tested | Presets incl. Original / Lossless / Voice / Custom; no resampling unless asked; lossy→lossless warning |
| 13 | Extract Audio | Implemented, native-tested | Original stream or converted; ranges; all tracks (MKA); batch |
| 14 | Intelligent compression | Implemented, native-tested | Quality levels, 10–500 MB / custom targets, strict / approximate, measured-size retries |
| 15 | Dance compression | Implemented, native-tested (synthetic) | Motion analysis, priorities, dim-venue denoise, full duration. 30-min worst-case fixture: 40 / 50 MB met at 240p with encoder frame skipping (≈10 / 16 fps) — see TEST_REPORT.md |
| 16 | Audio compression | Implemented | Six presets; separate from dynamic-range compression |
| 17 | Batch | Implemented (queue logic VM-tested) | Add files / folder (+ subfolders), drop, share; pause (between jobs), resume, cancel, retry, skip, reorder, overall progress / ETA, JSON / CSV report |
| 18 | Media Inspector | Implemented, native-tested | Summary + technical, copy / export |
| 19 | Unknown file identification | Implemented, native-tested | Signatures, structures, entropy (never alone), evidence, confidence |
| 20 | Hex viewer | Implemented (logic VM-tested) | Read-only, random access, offsets, ASCII, hex / text search, go to, structure markers |
| 21 | Video Decoder | Implemented | Container / video / audio / timestamps / frames separately; frame preview; to standard file |
| 22 | Health check | Implemented, native-tested | Seven verdicts, no percentages |
| 23–24 | Repair architecture, MP4/MOV | Implemented, native-tested | Header rebuild incl. orphaned `moov`: all 600 frames identical |
| 25 | Reference-assisted repair | Implemented, native-tested | H.264 with / without B-frames and HEVC reconstructed frame-exact up to the cut (synthetic phone-like recordings) |
| 26 | AVI / MKV / TS repair | Implemented, native-tested | Remux with timestamp repair and damaged-frame removal |
| 27 | Partial recovery | Implemented, native-tested | Readable segments, unavailable sections listed |
| 28 | Audio repair | Implemented, native-tested | WAV header, MP3 frame re-sync |
| 29 | Interrupted recordings | Implemented, native-tested | Same as 25 (missing index) and WAV |
| 30 | Android / camera files | Partial | `moov`-at-end phone layout tested synthetically; real vendor files not tested |
| 31 | Insta360 inspection | Partial | Trailer marker / extension / per-lens streams reported; tested with a synthetic file only; no stitching, trailer metadata not decoded |
| 32 | Encrypted File Inspector | Implemented, native-tested (synthetic) | |
| 33 | Vivo Safe investigation | Implemented, **real Vivo compatibility unverified** | No real sample available; no "Vivo algorithm" claimed |
| 34 | Authorised decryption | Implemented, native-tested | XOR, known pair, AES-CBC/CTR/ECB, OpenSSL PBKDF2 / MD5; wrong key → nothing saved; Keystore explanation |
| 35 | Local-only processing | Done | No network code; `protocol_whitelist=file`; no INTERNET permission (release) |
| 36 | Original protection | Done, native-tested | SHA-256 before / after, `.part` + validation, never overwrite, collision-safe names; optional verified working copy for repairs (copy checked by SHA-256, repair reads the copy) |
| 37 | Strategy selection | Implemented, native-tested | Recommendation + evidence (Advanced) |
| 38 | Repair / recovery preview | Implemented | Player (play, seek, frame step), frame strips repaired vs. original, recovered duration |
| 39 | Output validation | Done, native-tested | Full decode of every frame, duration, streams, size limit |
| 40 | A/V sync repair | Implemented, native-tested | Audio offset / tempo, timestamp repair |
| 41 | VFR → CFR | Implemented, native-tested | Exact NTSC rates (24000/1001 ...) |
| 42 | Resolution / aspect | Implemented, native-tested | Fit, fill, blurred background, pad, stretch, rotation |
| 43 | Metadata editor | Implemented, native-tested | Common fields, artwork, rotation flag, batch, Remove Private Metadata |
| 44 | Social presets | Implemented | 12 presets, per-preset customisation, no permanent platform limits |
| 45 | Queue persistence | Implemented, VM-tested | Interrupted jobs restartable; incomplete files never shown as results |
| 46 | Live save | Implemented, VM-tested | Atomic writes + backup; storage errors shown and retried |
| 47 | Windows drag and drop | Implemented (not run) | Native WM_DROPFILES (from the Video Editor); folders expanded; action menu when no tool is open |
| 48 | Android integration | Implemented (not run) | SAF picker / Save as, content URIs, share / Open with, MediaStore, share sheet, open with; no all-files access |
| 49 | Hardware acceleration | Implemented | Automatic / Hardware preferred / Software only; verified before use; software fallback native-tested (simulated failure) |
| 50 | Performance / memory | Implemented | Streaming, bounded buffers, cancellation, one job at a time, isolates for analysis |
| 51 | Temporary files | Implemented | Free-space check before writing; partial results (`.part`) next to the final file, removed on failure / cancel / next run; the toolkit's own temp folder (location selectable) with automatic and manual cleanup that never deletes outside it; partial media stays next to the result (atomic rename needs the same drive) |
| 52 | Deleted-file recovery | Not included | Separate explanation in Media Recovery (TRIM, overwrite, Android encryption) |
| 53 | History | Implemented, VM-tested | Search, repeat, open, folder, retry, remove (keeps files), export |
| 54 | Diagnostics | Implemented, VM-tested | Local, redaction of names / paths / private metadata, no secrets |
| 55 | Settings | Implemented | 16 categories; import / export / restore |
| 56 | Keyboard / number input | Implemented (widget tests written, not run) | Video Editor NumField; shortcuts ignored while typing |
| 57 | About page | Implemented (widget test written, not run) | All required lines |
| 58 | Licensing | Done | LGPL / permissive only; see DEPENDENCY_LICENSE_REPORT.md |
| 59 | Modular integration | Done | Services API, embeddable UI, versioned C API; see INTEGRATION_GUIDE.md |
| 60 | Reuse | Done | See REUSE.md (checksummed) |
| 61–62 | Build fixes preserved | Done (not run) | Scripts / workflow derived from Video Editor 1.1.0 |
| 63 | GitHub Actions | Done (not run) | 8 independent jobs, pipefail, pinned versions, caches, logs |
| 64–69 | Mandatory engine tests | Done (Linux) | See TEST_REPORT.md |
| 70 | Flutter / usability tests | Partial | Service tests run in the Dart VM; widget tests written, **not run**; beginner checklist provided |
| 71 | Physical devices | **Not done** | No Windows PC / Android device available in this environment |
| 72 | Windows / Android deliverables | **Not produced** | To be produced by CI (installer, ZIP, APKs, AAB) |
| 73 | Source deliverable | Done | `JPVMediaToolkit_v1.0.0_source.zip` |

## Known gaps to close before a public release
1. Run CI; fix any Windows / Android build issue; run the widget tests.
2. Device tests with the beginner checklist (Windows PC, arm64 phone), including real dance-class videos and real phone / camera recordings.
3. A real Vivo Safe sample (and ideally a recovered original) to verify the investigation.
4. Align the FFmpeg build with JPV Video Editor before both share one process (INTEGRATION_GUIDE.md).
