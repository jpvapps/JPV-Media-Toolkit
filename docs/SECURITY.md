# Security

## Model

JPV Media Toolkit opens untrusted files (damaged, unknown, deliberately malformed). The engine is written to fail safely:

* **Bounded reads.** All size fields from files (MP4 boxes, RIFF chunks, EBML elements, NAL lengths, MP3 frames) are checked against the real file size before use; scanners read fixed windows (`FileReader`), never the whole file.
* **No writes to inputs.** Inputs are opened read-only; outputs are new `.part` files renamed only after validation; existing files are never overwritten; output == input is refused.
* **Resource cleanup on every error path** (RAII guards for half-built output streams, `Pipeline` destructor, cancellation unwinding).
* **No shell, no network.** The engine never starts processes and has no network code (FFmpeg is built with `--disable-network`). The Android release build has no `INTERNET` permission.
* **Secrets.** Decryption keys / passwords are moved into the job, copied into wiped buffers (`secureZero`) and scrubbed from the request JSON; the Dart side wipes its native copy of the request and clears the input field. Decryption is never queued, logged or stored in history.
* **No bypass functionality.** No password cracking, key guessing, credential extraction, exploit-based extraction or circumvention of device authentication. Authorised decryption works only with material the user supplies.

## Robustness testing

* `jmt_fuzz` (AddressSanitizer + UndefinedBehaviorSanitizer) mutates 15 seed files (bit flips, random blocks, truncation, huge / zero / tiny box and chunk sizes, huge dimensions, insertions, deletions, EBML unknown sizes, NAL length fields, all-zero) and runs every analysis and repair entry point on each. Each input runs in its own process with a 120 s timeout; crashes, sanitizer reports, hangs and engine memory leaks fail the run. Leaks that FFmpeg alone also produces on the same input are reported as upstream and kept as reproducers.
* Safety tests: original unchanged (SHA-256) after every operation type, existing outputs never overwritten, disk full during writing, process killed during writing (`kill -9`), cancellation.

Results: [TEST_REPORT.md](TEST_REPORT.md).

## Known issue

FFmpeg 8.0's built-in VP9 decoder leaks about 85 KB per decode of certain damaged VP9 (WebM) files — reproduced with a program containing no toolkit code. It is bounded and harmless in practice; the reproducer files are produced by the fuzzer. To be re-checked with newer FFmpeg releases.

## Reporting

Please report security problems privately to JPV Apps (https://jpvapps.com).
