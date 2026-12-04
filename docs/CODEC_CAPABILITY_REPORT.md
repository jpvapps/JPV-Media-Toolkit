# Codec capability report

Decoding and encoding are listed separately. **The app never shows an encoder as available unless this build contains it — and a hardware encoder only after it was opened successfully on the device** (Settings → Hardware Acceleration → *Codec and hardware capabilities* → *Test hardware encoders*). If a hardware encoder fails during a job, the job restarts with a software encoder.

## Measured: Linux test build (FFmpeg 8.0 LGPL, this development environment)

Produced by `jmt_capabilities(1)` on the build used for every native test (`docs/test-logs/capabilities_linux_host.txt`). Configuration: `--enable-avfilter --enable-libopenh264 --enable-libdav1d --enable-libvpx --enable-libmp3lame --enable-libopus`, licence *LGPL version 2.1 or later*. No hardware devices in this environment.

### Video
| Codec | Decode | Encode | Encoders in this build |
|---|---|---|---|
| H.264 / AVC | yes | yes | libopenh264 |
| H.265 / HEVC | yes | no | - |
| AV1 | yes | no | - |
| VP8 | yes | yes | libvpx |
| VP9 | yes | yes | libvpx-vp9 |
| MPEG-2 | yes | yes | mpeg2video |
| MPEG-4 Part 2 | yes | yes | mpeg4 |
| Motion JPEG | yes | yes | mjpeg |
| WMV (VC-1 / WMV3) | yes | no | - |
| WMV2 | yes | yes | wmv2 |
| ProRes | yes | yes | prores_ks |

### Audio
| Codec | Decode | Encode | Encoders in this build |
|---|---|---|---|
| MP3 | yes | yes | libmp3lame |
| AAC / M4A | yes | yes | aac |
| FLAC | yes | yes | flac |
| Vorbis (OGG) | yes | yes | vorbis |
| Opus | yes | yes | libopus, opus |
| ALAC | yes | yes | alac |
| WAV (PCM 16-bit) | yes | yes | pcm_s16le |
| WAV (PCM 24-bit) | yes | yes | pcm_s24le |
| AIFF (PCM) | yes | yes | pcm_s16be |
| WMA v2 | yes | yes | wmav2 |
| AC3 | yes | yes | ac3 |
| E-AC3 | yes | yes | eac3 |
| AMR-NB | yes | no | - |
| AMR-WB | yes | no | - |
| MP2 | yes | yes | mp2 |

### Containers
| Container | Read | Write |
|---|---|---|
| MP4 | yes | yes |
| MOV | yes | yes |
| MKV | yes | yes |
| WebM | yes | yes |
| AVI | yes | yes |
| M4V | yes | yes |
| MPEG / MPG / VOB (program stream) | yes | yes |
| TS / MTS / M2TS (transport stream) | yes | yes |
| 3GP | yes | yes |
| FLV | yes | yes |
| WMV / ASF | yes | yes |
| Raw H.264 | yes | yes |
| Raw H.265 | yes | yes |
| MP3 | yes | yes |
| WAV | yes | yes |
| AAC (ADTS) | yes | yes |
| M4A | yes | yes |
| FLAC | yes | yes |
| OGG | yes | yes |
| Opus (Ogg) | yes | yes |
| AIFF | yes | yes |
| AC3 | yes | yes |
| E-AC3 | yes | yes |
| AMR | yes | yes |
| WMA (ASF) | yes | yes |

## Expected: Windows build (BtbN FFmpeg 8.0 LGPL shared) — not verified yet

Decoding: as above plus hardware decoding (D3D11VA / DXVA2) where the GPU supports it.

| Codec | Encoders expected |
|---|---|
| H.264 / AVC | libopenh264; h264_nvenc / h264_qsv / h264_amf / h264_mf (hardware, if the GPU supports it) |
| H.265 / HEVC | hevc_nvenc / hevc_qsv / hevc_amf / hevc_mf (hardware), libkvazaar (software, BSD-3; slower, fallback) |
| AV1 | libsvtav1, libaom-av1; av1_nvenc / av1_qsv / av1_amf (hardware) |
| VP8 | libvpx |
| VP9 | libvpx-vp9 |
| MPEG-2 | mpeg2video |
| MPEG-4 Part 2 | mpeg4 |
| Motion JPEG | mjpeg |
| WMV (VC-1 / WMV3) | - (decode only) |
| WMV2 | wmv2 |
| ProRes | prores_ks |

## Expected: Android build (scripts/build_ffmpeg_android.sh) — not verified on a device yet

Decoding: software decoders as above (dav1d for AV1) plus MediaCodec hardware decoders.

| Codec | Encoders expected |
|---|---|
| H.264 / AVC | h264_mediacodec (hardware, device-dependent), libopenh264 |
| H.265 / HEVC | hevc_mediacodec (hardware, device-dependent) only |
| AV1 | av1_mediacodec on devices with an AV1 encoder only |
| VP8 | libvpx |
| VP9 | libvpx-vp9 (slow on phones) |
| MPEG-2 | mpeg2video |
| MPEG-4 Part 2 | mpeg4 |
| Motion JPEG | mjpeg |
| WMV (VC-1 / WMV3) | - (decode only) |
| WMV2 | wmv2 |
| ProRes | prores_ks |

## Consequences users see

* **H.265 / HEVC encoding**: on Windows with a hardware encoder or, as a slower fallback, kvazaar (BSD-3); on Android only with a MediaCodec hardware encoder; not in the Linux test build (x265 is GPL and is never used). Where no HEVC encoder works, choosing HEVC is refused with an explanation. HEVC **decoding** works everywhere.
* **H.264 software encoding** uses OpenH264 (BSD). It has no constant-quality mode, so quality levels are mapped to bitrates; at very small size targets it has a quality floor (see TEST_REPORT.md, long compression test).
* **AV1 encoding** on Android only with a hardware AV1 encoder; AV1 decoding everywhere (dav1d).
* **AMR** can be decoded but not encoded (the encoders are not LGPL-compatible in these builds).
* **WMV (VC-1)** can be decoded, not encoded; WMV2 can be encoded.
* No GPL or non-free components: no x264, x265, fdk-aac.
