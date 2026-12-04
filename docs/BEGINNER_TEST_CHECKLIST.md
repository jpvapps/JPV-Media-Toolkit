# Beginner test checklist (first Windows / Android test)

Tick each item on a real device. Use **copies** of your files for the first tests. Write down anything unexpected (screenshot + what you did) — then export *Settings → Diagnostics → Export diagnostics* and keep it with your notes.

## Install and start
- [ ] Windows: installer runs without administrator rights; the app starts from the Start menu. Portable ZIP: unzip, start `jpv_media_toolkit.exe`.
- [ ] Android: install the `arm64-v8a` APK (or universal); the app starts; its name is "JPV Media Toolkit".
- [ ] About (ⓘ / F1) shows: JPV Media Toolkit, Version 1.0.0, Developed by Jose Prince Varghese, JPV Apps, https://jpvapps.com, the purpose text and the copyright line.
- [ ] Settings → Hardware Acceleration → *Codec and hardware capabilities* → *Test hardware encoders*: note which encoders work.

## Simple Mode (the default)
- [ ] *Make this video smaller*: a phone video → 50 MB target → result is at most 50 MB, plays, has sound, full length.
- [ ] Dance class: a 30-minute class → *Optimise for dance classes* → 45 MB → result ≤ 45 MB, full 30 minutes, music in sync. Look at fast movements: note the quality. Try once with *Allow a lower frame rate* on and compare.
- [ ] *Convert this video to MP4*: an MKV or MOV → plays in the phone gallery / Windows Media Player.
- [ ] *Convert this music to MP3*: a FLAC / M4A → MP3 plays, title / artist kept.
- [ ] *Extract music from a video*: original sound saved as M4A without re-encoding.
- [ ] *Identify this unknown file*: rename a copy of a video to `test.dat` → the inspector says it is a video and that the extension does not match.
- [ ] *Fix a video that will not play*: (if you have one) → health verdict, recommendation, repaired file plays.
- [ ] Original files: after each test, the original still plays and its size / date are unchanged.

## Advanced Mode
- [ ] Switch to Advanced (top-right switch or Ctrl+M) **while files are selected** → files and options stay.
- [ ] Video Converter: change codec, resolution, frame rate 25, bitrate; *Try a 10-second sample*; then the full conversion.
- [ ] Media Inspector: Technical tab, MP4 structure, Hex tab: *Go to offset* `0x0`, find hex `66 74 79 70` (ftyp).
- [ ] Metadata Editor: change the title; *Remove private metadata* on a phone video with location → new file has no location.

## Batch and queue
- [ ] Batch Processing: add 3 files (+ a folder on Windows) → compress → watch overall progress and time left.
- [ ] Pause the queue; reorder by dragging; skip one; resume; cancel a running job (incomplete file disappears); retry it.
- [ ] Close the app during a job, start it again → the job is shown as *interrupted*, its partial file is gone, *Retry* works.
- [ ] Export the processing report (JSON / CSV).

## Typing (keyboard on Windows, on-screen keyboard on Android)
- [ ] In every number field: click selects the value, typing replaces it; decimals (`12.5`, also `12,5`); negative values where allowed; Backspace / Delete / arrows / Ctrl+A / copy / paste; Enter applies; Escape restores.
- [ ] While typing in any field, Ctrl+M / Escape / Ctrl+O do **not** trigger app actions.

## Windows specifics
- [ ] Drag a file from Explorer onto the dashboard → action menu; onto an open tool → added to it.
- [ ] Paths with spaces, accents and non-Latin letters (e.g. `D:\Vidéos\ಡಾನ್ಸ್ class.mp4`), files on a USB drive and a network share.
- [ ] *Show in folder* opens Explorer with the result selected.

## Android specifics
- [ ] From the Gallery: Share a video → JPV Media Toolkit → choose *Compress* → result → *Share* → WhatsApp.
- [ ] *Save to folder...* (choose an SD card / USB / Documents folder) and *Add to Gallery*.
- [ ] Start a long compression, turn the screen off for a few minutes → it continues (notification with progress).
- [ ] The app never asks for "all files access".

## Encrypted / Vivo Safe files (copies only!)
- [ ] Encrypted File Inspector → add several protected files → *Investigate* → note the category and evidence for each and export the report (redacted).
- [ ] If you have a recovered file and its protected original: add them as the known pair and investigate again.
- [ ] If a transform is detected: *Restore a copy* → does it play?
- [ ] Send the exported (redacted) report to the developer if the result is unclear — never the private videos themselves.

## History and settings
- [ ] Processing History: search, open output, open folder, remove an entry (the file stays).
- [ ] Change a few settings, close and reopen the app → they are kept. Export / import settings; restore defaults.
