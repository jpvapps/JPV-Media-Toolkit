# Vivo Safe folder files — what is and is not possible

## The honest status

**Compatibility with real Vivo Safe files has NOT been verified.** No real file from a Vivo Safe folder (and no matching original) was available while version 1.0.0 was developed. Every capability below was tested only with **synthetic** files made to imitate the cases (renamed media, altered headers, XOR-obfuscated files, OpenSSL / AES-encrypted files, damaged files). Nothing in this app claims a "Vivo Safe decryption algorithm" — no such universal algorithm is known, and different Vivo models, Android / Funtouch / OriginOS versions and vault apps store protected files differently.

## What the app does with your files

The Encrypted File Inspector examines the evidence and tells you which of these applies:

| Finding | Typical cause | What the app can do |
|---|---|---|
| Ordinary media, wrong / no extension | Vault only renamed / hid the file | Open, play, convert directly |
| Media structures behind an altered header | Header bytes changed or removed | Media Repair (header rebuild / remux) |
| Simple XOR (header or whole file), verified | Lightweight obfuscation | Restores a playable copy, verified by decoding |
| Known encrypted format (e.g. OpenSSL) | Password-based encryption | Decrypts with **your** password |
| Random data, no structure, sizes multiple of 16 | Real encryption (e.g. AES) | Only with the original key — see below |
| Incomplete copy / damaged | Copy interrupted, failing storage | Media Recovery saves what decodes |

## If the files are really encrypted

* Without the key, **no software can decrypt properly encrypted files**. This app does not try to guess or crack keys.
* Phone vaults often derive their key from material in the phone's secure hardware (Android Keystore / TEE). If the phone is broken, that key may be **unrecoverable**, even for the manufacturer.
* Things worth checking:
  1. Is the old phone repairable enough to boot? Opening the Safe on the original phone (with your PIN / account) and exporting the files is the most reliable route.
  2. Vivo Cloud / account backups, the vault app's own backup or export function, a computer backup made earlier.
  3. If a previous tool recovered one file: keep that recovered file **and** its protected original together — the known-pair analysis shows whether the protection is a simple transform that would then work for all files.
  4. Keep the original files unchanged and work only on copies (the app never modifies originals anyway).

## Privacy

These are private family videos. Investigation and recovery run only on your device; nothing is uploaded, and reports can be exported with file names and paths redacted.
