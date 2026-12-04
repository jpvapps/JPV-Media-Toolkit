# Upstream FFmpeg 8.0 memory leak (VP9 decoder, damaged input)

Found by the toolkit's robustness fuzzer (`jmt_fuzz`). `damaged_synthetic.webm` is a fuzzer-mutated copy of the synthetic
fixture `av.webm` (test pattern + generated tone; no personal content).

`ffmpeg_only_decode.c` contains **no toolkit code**: it opens the file, decodes every stream to the end and frees
everything. Built with AddressSanitizer against FFmpeg 8.0 it reports a leak (86,714 bytes in 3 allocations) when the
VP9 stream is decoded — with and without decoder threads — and none for the Opus stream or for the undamaged file.
See `result.txt`.

```
gcc -g -fsanitize=address -I<ffmpeg>/include ffmpeg_only_decode.c -L<ffmpeg>/lib -lavformat -lavcodec -lswresample -lavutil -o ff_only
ASAN_OPTIONS=detect_leaks=1 ./ff_only damaged_synthetic.webm 1 0     # args: file, thread count, stream index
```

Impact on the toolkit: about 85 KB per decode of such a damaged file; bounded, not a crash. To re-check with newer FFmpeg
releases and to report upstream (trac.ffmpeg.org) if still present.
