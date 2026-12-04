/* Minimal FFmpeg-only decode loop (no project code): open, decode every
 * stream to the end, free everything. argv[2] = decoder thread count. */
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(int argc, char** argv) {
  AVFormatContext* ic = NULL;
  if (avformat_open_input(&ic, argv[1], NULL, NULL) < 0) return 1;
  avformat_find_stream_info(ic, NULL);
  AVCodecContext* d[16] = {0};
  for (unsigned i = 0; i < ic->nb_streams && i < 16; i++) {
    const AVCodec* c = avcodec_find_decoder(ic->streams[i]->codecpar->codec_id);
    if (!c || (argc > 3 && (int)i != atoi(argv[3]))) continue;
    d[i] = avcodec_alloc_context3(c);
    avcodec_parameters_to_context(d[i], ic->streams[i]->codecpar);
    d[i]->thread_count = atoi(argv[2]);
    if (avcodec_open2(d[i], c, NULL) < 0) avcodec_free_context(&d[i]);
    else { fprintf(stderr, "stream %u: %s (threads %d)\n", i, c->name, d[i]->thread_count); }
  }
  AVPacket* p = av_packet_alloc();
  AVFrame* f = av_frame_alloc();
  while (av_read_frame(ic, p) >= 0) {
    if (p->stream_index < 16 && d[p->stream_index]) {
      avcodec_send_packet(d[p->stream_index], p);
      while (avcodec_receive_frame(d[p->stream_index], f) >= 0) av_frame_unref(f);
    }
    av_packet_unref(p);
  }
  for (int i = 0; i < 16; i++)
    if (d[i]) {
      avcodec_send_packet(d[i], NULL);
      while (avcodec_receive_frame(d[i], f) >= 0) av_frame_unref(f);
      avcodec_free_context(&d[i]);
    }
  av_frame_free(&f);
  av_packet_free(&p);
  avformat_close_input(&ic);
  return 0;
}
