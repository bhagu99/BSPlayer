/* video.h - video playback engine: decoder thread, picture queue, subtitles.
 *
 * audio.c opens video files: it plays their sound, which is the clock, and
 * hands the picture packets to this module. A decoder thread turns them into
 * pictures already scaled for the screen; the UI thread shows each picture
 * when the sound clock reaches it (a picture that is far behind is skipped). */
#ifndef TM_VIDEO_H
#define TM_VIDEO_H

#include <stddef.h>
#include <stdint.h>

struct AVCodecParameters;
struct AVPacket;

enum { VFIT_FIT, VFIT_FILL, VFIT_STRETCH, VFIT_COUNT };

#include "gfx.h"

typedef struct {
    const uint32_t *px; /* 0x??RRGGBB, w x h, valid until the next video_take() */
    int w, h;           /* size on the screen */
    double pts;
    /* video layer pictures (px NULL): the YUV buffer, the part of it to show
     * (s*), its colours; slot is passed to video_scanout() once it is shown */
    const vbuf_t *vb;
    int sx, sy, sw, sh;
    int bt709;
    int slot;
    long seq; /* changes with every picture taken */
} vframe_t;

typedef struct {
    int active;
    int width, height, rotation;
    double fps;
    char codec[40]; /* decoder in use, e.g. "h264", "h264_v4l2m2m" or "h264_v4l2request" */
    int hw;         /* decoded by the GPU / video engine (2 = a stateless decoder) */
    int direct;     /* the decoder's pictures go to the video layer without a copy */
    int failed;     /* no decoder for this picture format */
    long shown, dropped;
    /* dropped, by cause: the decoder was late, its data came late (network,
     * drive), the display was more than 0.1 s behind */
    long late, starved, skipped;
} vinfo_t;

int video_init(void);
void video_shutdown(void);

/* ---- audio.c (the demuxer). The begin/close/flush calls are made with the
 *      audio engine's lock held; feed may block while the queue is full. */
void video_begin(const struct AVCodecParameters *par, int tb_num, int tb_den, double t0, double fps,
                 int rotation, uint32_t gen, double drop_before, int want_hw);
void video_close(void);
void video_flush(uint32_t gen, double drop_before);
void video_start_at(uint32_t gen, double drop_before); /* after video_flush(), before the first packet: another place */
/* 1 while the first picture after the start or a skip is still to come (full:
 * the sound has no room left, so no more packets come either) */
int video_first_pending(uint32_t gen, int full);
int video_feed(const struct AVPacket *pkt, uint32_t gen);
void video_set_eof(uint32_t gen);

/* ---- live H.264 stream (Android Auto, aa.c): each picture is shown as
 *      soon as it is decoded; the sound plays separately. video_close() ends it. */
void video_live_begin(int width, int height, int want_hw);
int video_live_feed(const uint8_t *data, int size); /* one access unit (Annex B) */

/* ---- UI thread */
int video_event_fd(void);
void video_take_events(void);
void video_set_screen(int w, int h, int fit);
void video_set_delay(double sec); /* extra audio delay (Bluetooth): the picture waits */
double video_clock(void);
/* Shows the next due picture: returns 1 and fills *out when there is a new one.
 * *wait = seconds until the next picture is due (-1: none queued). */
int video_take(vframe_t *out, double *wait);
double video_next_wait(void);     /* seconds until the next picture is due now (-1: none queued) */
void video_note_show(double ms);  /* how long putting a picture on the display took */
/* how long one step of the UI thread took while a video plays: the longest
 * one is named in the video log line */
void video_note_step(const char *name, double ms);
void video_note_wait(int asked_ms, int slept_ms);
/* the longest sleep of the UI thread while a video plays */
#define VIDEO_NAP_MS 30
/* video_next_wait() gave no picture (wait < 0) or one far ahead: logged, a few times in 10 s */
void video_note_far(double wait); /* the wait for the next event: asked for and real */
int video_current(vframe_t *out); /* the picture on screen now */
/* Pictures for the video layer (YUV in display buffers) instead of pixels. */
void video_set_planes(int on);
/* The video layer now shows this picture slot (-1: none): the slot it showed
 * before may be reused. */
void video_scanout(int slot);
void video_get_info(vinfo_t *vi);
/* H.264 hardware decoder (V4L2 memory-to-memory) present? */
int video_hw_h264_available(void);
/* the processor's "stateless" decoders can be used (RK3328 TV box: H.264,
 * HEVC, VP9, VP8 and MPEG-2, 8-bit); which streams they really take shows
 * when a video is played */
int video_hw_stateless(void);

/* ---- subtitles (cue store shared by .srt files and the file's own text
 *      subtitles; src tells them apart) */
#define SUB_SRC_FILE 1000 /* + index of the .srt file; embedded = stream index */
void sub_clear(void);
void sub_add(int src, double start, double end, const char *text);
/* ASS "dialogue" event text (FFmpeg's subtitle decoders) -> plain text */
void sub_add_ass(int src, double start, double end, const char *ass);
int sub_load_srt(const char *path, int src); /* cue count, -1 = unreadable */
int sub_text_at(int src, double t, char *buf, size_t n);
/* .srt files next to a video: "name.srt", "name.en.srt", ... */
int sub_find_files(const char *video, char (*paths)[1024], char (*labels)[48], int max);

/* Self test: decode every picture, convert, seek. */
int video_decode_test(const char *path);
int yuvpx_selftest(void); /* yuvpx.c */
int video_skip_selftest(const char *path); /* the sound waits for the picture after a skip */

#endif
