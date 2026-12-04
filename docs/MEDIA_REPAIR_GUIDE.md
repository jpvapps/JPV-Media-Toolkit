# Media repair guide

Repairs never touch the original: the result is a new file (`name_repaired.mp4`, `name_repaired_01.mp4`, ...) that is kept only if it decodes. The original's SHA-256 is compared before and after.

## 1. Check first

**Media Repair → choose the file.** The health check reads the whole file and gives one of:

| Verdict | Meaning |
|---|---|
| Healthy | Opens, every frame decodes, timestamps are consistent |
| Playable with warnings | Plays, but with small problems (gaps, a few undecodable frames, wrong duration) |
| Repair may be possible | Structure damaged but the media data looks intact |
| Partial recovery may be possible | Only some parts decode |
| Unsupported format | No decoder for this format in this build |
| Possibly encrypted | No media structure; looks like protected data (see the Encrypted File Inspector) |
| Insufficient recoverable data | Nothing decodable was found |

No recovery percentages are shown — the app cannot know how much a damaged file "should" contain. Readable time ranges and the decodable duration are shown instead.

## 2. Strategy (least invasive first)

| Strategy | When | What it does |
|---|---|---|
| Rebuild header | MP4/MOV whose first bytes are damaged but whose index (`moov`) still exists, including an orphaned `moov` without its header | Writes a fresh `ftyp`, keeps all byte offsets; no re-encoding |
| Reference reconstruction | Recording stopped abruptly (battery, crash, card removed): `mdat` present, index missing | Needs a short healthy video **from the same camera / phone with the same settings**. H.264 (with or without B-frames) and HEVC; AAC / PCM audio between the video samples |
| Rebuild container | Readable container with timestamp gaps, broken packets, wrong duration (AVI, MKV, TS, MP4) | Copies the streams into a new container, fixes timestamps, removes frames that do not decode together with the frames depending on them |
| Wrap raw stream | Raw H.264 / H.265 elementary stream | Puts it into MP4 with a correct frame rate |
| WAV | Wrong or missing RIFF/data sizes (interrupted recordings) | New header from the real data length |
| MP3 | Damaged frames, broken Xing/Info header | Keeps only frames that decode, new Xing header |
| Undo XOR | First bytes (or the whole file) altered with a simple XOR | Restores a copy; the key is verified by decoding |
| Re-encode | Nothing lossless works (optional, Settings → Repair) | Re-encodes everything that decodes |

Advanced Mode shows the evidence behind the recommendation and lets you choose another strategy.

## 3. Check the result

The repaired file is validated (opens, every frame decodes, duration). The preview shows frames of the repaired file next to the original as far as it decodes; open it in the player to step through frames. Recovered duration vs. expected duration is shown.

## Limits

* Data that is missing or overwritten cannot be recreated; frames depending on damaged frames are removed until the next keyframe.
* Reference reconstruction requires matching settings (codec, resolution, profile, frame rate). The app compares the reference and refuses a mismatch.
* Insta360 `.insv` / `.lrv`: recognised by the Insta360 trailer marker and the extension; dual-lens recordings show one video stream per lens. The streams can be inspected, converted and repaired as ordinary video, but nothing is stitched or re-projected, and the trailer's camera metadata is not decoded. Only a synthetic sample was tested (no real Insta360 recording was available).
* Android / camera variants that were not available as test samples (e.g. vendor-specific MP4 boxes) may need the "Rebuild container" or "Re-encode" fallback.
* Deleted files are a separate topic (not part of 1.0.0) — see the note in Media Recovery.

## Media Recovery vs. Media Repair

Repair tries to produce one complete playable file. Recovery saves whatever decodes — the whole readable video, each undamaged segment separately, the sound, still frames, embedded pictures — and lists the unavailable sections.
