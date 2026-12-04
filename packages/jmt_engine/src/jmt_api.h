/* JPV Media Toolkit native engine - C API used from Dart (dart:ffi).
 * API version 1. Strings returned as char* are malloc'ed UTF-8 JSON: free
 * them with jmt_free_string. All paths are UTF-8. Nothing here writes to an
 * input file; every output goes to a new file (name.part until validated). */
#ifndef JMT_API_H
#define JMT_API_H
#include <stdint.h>
#if defined(_WIN32)
#define JMT_API __declspec(dllexport)
#else
#define JMT_API __attribute__((visibility("default")))
#endif
#ifdef __cplusplus
extern "C" {
#endif

#define JMT_API_VERSION 1

JMT_API const char* jmt_version(void);
JMT_API int jmt_api_version(void);
JMT_API void jmt_free_string(char* s);
JMT_API void jmt_set_hw_decoding(int on);

/* capability report (codecs / containers / hardware) */
JMT_API char* jmt_capabilities(int probeHardware);

/* synchronous analysis (fast; call from a background isolate for big files) */
JMT_API char* jmt_inspect(const char* path);
JMT_API char* jmt_identify(const char* path);
JMT_API char* jmt_mp4_structure(const char* path);
JMT_API char* jmt_plan(const char* requestJson);
JMT_API char* jmt_analyze_video(const char* path, int samples);
JMT_API char* jmt_recommend_repair(const char* path);
JMT_API char* jmt_compare_reference(const char* damaged, const char* reference);
JMT_API char* jmt_known_pair(const char* original, const char* encrypted);
JMT_API char* jmt_strings(const char* path, int64_t offset, int64_t length, int minLen, int maxCount);
JMT_API char* jmt_xor_check(const char* path);

/* frames: RGBA (straight alpha) into out (cap bytes). Returns 0 on success. */
JMT_API int jmt_frame(const char* path, double t, int maxW, int maxH, int tolerant, uint8_t* out, int cap, int* w, int* h, double* actualT);
JMT_API char* jmt_frame_step(const char* path, double t, int direction);

/* background jobs. kind: convert | health | repair | reconstruct | recover |
 * decoder | frames | investigate | decrypt | hash | validate */
JMT_API void* jmt_job_start(const char* kind, const char* requestJson);
/* progress 0..1, elapsed s, eta s (-1 unknown), state (0 running, 1 done, 2 failed, 3 cancelled) */
JMT_API void jmt_job_progress(void* job, double* out4);
JMT_API char* jmt_job_status(void* job);
JMT_API char* jmt_job_result(void* job); /* NULL while running */
JMT_API void jmt_job_cancel(void* job);
JMT_API void jmt_job_free(void* job);

/* preview player (JPV Video Editor 1.1.0 player, reused) */
JMT_API void* jmt_player_create(void);
JMT_API void jmt_player_destroy(void* p);
/* {path, hasVideo, duration, width, height, audioStream} - NULL = ok, else error JSON */
JMT_API char* jmt_player_open(void* p, const char* mediaJson);
JMT_API void jmt_player_set_preview_size(void* p, int w, int h);
JMT_API void jmt_player_play(void* p);
JMT_API void jmt_player_pause(void* p);
JMT_API void jmt_player_seek(void* p, double t);
JMT_API void jmt_player_set_volume(void* p, double v);
/* position, duration, playing, peakL, peakR, limiterDb, frameSeq, renderMs, audioOk */
JMT_API void jmt_player_state(void* p, double* out9);
JMT_API int64_t jmt_player_frame(void* p, uint8_t* out, int cap, int* w, int* h);

#ifdef __cplusplus
}
#endif
#endif
