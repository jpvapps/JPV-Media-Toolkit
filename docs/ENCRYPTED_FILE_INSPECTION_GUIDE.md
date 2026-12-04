# Encrypted file inspection and authorised recovery

**Everything runs on your device.** Files, previews, metadata, keys and passwords are never uploaded — not to AI services, cloud storage, repair servers, diagnostics services or online converters. The app has no network permission on Android. Files are only read; any restored copy is a new file.

## What the inspector can tell you

Add one or more files (Encrypted File Inspector → *Files to investigate*) and press **Investigate**. For each file:

* **Category**, with confidence and the evidence it is based on:
  * *media* — an ordinary (possibly renamed) video or audio file;
  * *damaged / partially readable media* — real media structures behind damage;
  * *obfuscated media* — the beginning (or the whole file) was altered with a simple reversible transform (XOR); the key and the covered length are detected and **verified by decoding** the restored copy;
  * *encrypted (known format)* — recognised encryption containers: OpenSSL `Salted__`, OpenPGP (armoured), age, LUKS volumes, AES Crypt (only the OpenSSL format can be decrypted here, with your password). Archives and documents (ZIP, 7z, PDF, ...) are identified as such; whether their contents are password-protected is not checked;
  * *possibly encrypted* — no media structure and random-looking data. **High entropy alone is not proof**: compressed media looks random too;
  * *compressed / non-media / unknown binary*.
* First and last bytes (hex), readable text near the start and the end, entropy profile, recognisable structures and their offsets.

With several files the **comparison** shows common header / footer bytes, sizes modulo 16 (a block-cipher hint) and whether the files share the same first bytes (same key / same transform).

### Known pair

If you have one video that plays **and** its protected copy (for example a file a previous tool recovered), add both under *Optional: a known pair*. The comparison aligns them and shows whether the difference is:
* identical except a header → only the header was altered;
* a short repeating key → simple XOR, recoverable for all files protected the same way;
* non-repeating → real encryption; the pair does not reveal the key.

## Authorised recovery

Only for files you own or are authorised to recover — the app asks you to confirm.

| Method | You provide |
|---|---|
| Detected simple transform | nothing (only offered when the transform was detected and verified) |
| Known pair | the original + protected pair |
| XOR with a key | the key (hex) |
| AES | key (hex), IV (hex, not for ECB), mode CBC / CTR / ECB |
| OpenSSL file | the password; PBKDF2-SHA256 (`openssl enc -pbkdf2`, iterations) or legacy MD5 key derivation |

* A wrong key or password is detected (the result is not a recognisable file) and **nothing is saved**.
* The key / password field is cleared after use. It is never written to the queue, the history, a report or a log; the engine wipes its copies from memory.
* The app never guesses keys, cracks passwords, bypasses device security or extracts keys from devices.

## When software cannot help

If the files were encrypted with a key held in the phone's hardware (Android Keystore / TEE / StrongBox), the key normally cannot be read out of the phone at all, and it is gone if the phone is dead. Then only the original phone (working, with your account / PIN), or a backup made by the vault app, can decrypt the files. See [VIVO_SAFE_RECOVERY_LIMITATIONS.md](VIVO_SAFE_RECOVERY_LIMITATIONS.md).

## Decoding, decompression, decryption

* **Decoding** turns compressed video / audio (H.264, AAC...) into pictures and sound — the Video Decoder does this.
* **Decompression** unpacks archives (ZIP, 7z, ...).
* **Decryption** needs the key the data was encrypted with. No decoder can play encrypted data.
