/* audio.h - playback engine: FFmpeg decoder thread -> ring buffer -> ALSA thread */
#ifndef TM_AUDIO_H
#define TM_AUDIO_H

#include <stdint.h>

enum { AS_STOPPED = 0, AS_LOADING, AS_PLAYING, AS_PAUSED, AS_ERROR };

/* event bits returned by audio_take_events() */
enum { AEV_TRACK_END = 1, AEV_ERROR = 2, AEV_META = 4, AEV_DEVICE = 8 };

typedef struct {
    int state;
    double pos, dur;
    uint32_t serial; /* increments with every audio_play() */
    char path[4096];
    char title[256], artist[256], album[256];
    char codec[32];
    int rate, out_rate, channels, bitrate;
    char device[96]; /* ALSA PCM actually in use */
    int device_ok;
    char error[128];
} audio_status_t;

typedef struct {
    char id[64];     /* stable id saved in settings */
    char label[96];  /* shown in the UI */
    char pcm[3][96]; /* ALSA PCM names, tried in order */
} audio_output_t;

int audio_init(void);
void audio_shutdown(void);

int audio_list_outputs(audio_output_t *out, int max);

void audio_play(const char *path, double start, int paused);
void audio_stop(void);
void audio_set_paused(int paused);
void audio_seek(double pos);
void audio_set_volume(int volume, int muted);
/* gains_db: EQ_BANDS values in dB (see eq.h); takes effect within ~25 ms */
void audio_set_eq(int on, const int *gains_db);
void audio_set_output(const audio_output_t *o);

void audio_get_status(audio_status_t *st);
int audio_event_fd(void);
unsigned audio_take_events(void);
/* Hands over the decoded cover for `serial` (caller frees *px). */
int audio_take_art(uint32_t serial, uint32_t **px, int *w, int *h);

/* Self-test without ALSA: decode a whole file, seek, report speed. */
int audio_decode_test(const char *path);

#endif
