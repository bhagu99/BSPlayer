/* audio.h - playback engine: FFmpeg decoder thread -> ring buffer -> ALSA thread */
#ifndef TM_AUDIO_H
#define TM_AUDIO_H

#include <stdint.h>

enum { AS_STOPPED = 0, AS_LOADING, AS_PLAYING, AS_PAUSED, AS_ERROR };

/* event bits returned by audio_take_events() */
enum { AEV_TRACK_END = 1, AEV_ERROR = 2, AEV_META = 4, AEV_DEVICE = 8, AEV_LIVE_END = 16 };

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
    int live; /* a live stream: LIVE_BT (phone over Bluetooth), LIVE_AA (Android Auto), LIVE_GAME (retro game) */
    int video; /* playing a video file (picture via video.c) */
} audio_status_t;

/* video files: which streams to play */
typedef struct {
    int astream; /* audio stream index, -1 = the best one */
    int sstream; /* text subtitle stream index, -1 = none, -2 = the default one */
    int hw;      /* hardware decoding allowed */
    int maxh;    /* YouTube: highest picture to ask for (0 = 1080) */
} video_opts_t;

#define TRACKS_MAX 8
typedef struct {
    int n_audio, n_sub;
    int audio_idx[TRACKS_MAX], sub_idx[TRACKS_MAX];
    char audio_label[TRACKS_MAX][64]; /* "English · AAC 5.1" */
    char audio_lang[TRACKS_MAX][24];  /* "English", or "Track 2" */
    char sub_label[TRACKS_MAX][48];   /* "English", "English (forced)" */
    int cur_audio, cur_sub;           /* stream indexes in use, -1 = none */
    char vcodec[24];
    int width, height;
} media_tracks_t;

typedef struct {
    char id[64];     /* stable id saved in settings */
    char label[96];  /* shown in the UI */
    char pcm[3][96]; /* ALSA PCM names, tried in order */
} audio_output_t;

int audio_init(void);
void audio_shutdown(void);

int audio_list_outputs(audio_output_t *out, int max);

void audio_play(const char *path, double start, int paused);
/* Plays a video file: the sound here, the picture through video.c. */
void audio_play_video(const char *path, double start, int paused, const video_opts_t *o);
void audio_get_tracks(media_tracks_t *t);
/* Playback position with sub-millisecond resolution (picture timing). */
double audio_clock(void);
double audio_clock_age(void); /* ms since the sound output last measured it (-1: never) */
/* Plays a live ALSA capture stream (e.g. "bluealsa:DEV=..,PROFILE=a2dp") through
 * the normal output path (EQ, volume, output selection). label = shown title,
 * codec = shown format, kind = LIVE_BT or LIVE_AA. */
enum { LIVE_NONE, LIVE_BT, LIVE_AA, LIVE_GAME };
void audio_play_capture(const char *pcm, const char *label, const char *codec, int kind);
/* Pushed sound (the retro games emulator): stops what plays and takes S16
 * stereo frames at `rate` from audio_push(), through the normal output path. */
void audio_play_push(int rate, const char *label);
/* Adds n frames without blocking; frames that do not fit within max_ms of
 * buffered sound are dropped. Returns the buffered sound in ms, -1 when the
 * pushed source is not playing. (Not counting the device's own buffer.) */
int audio_push(const int16_t *frames, int n, int max_ms);
void audio_stop(void);
void audio_set_paused(int paused);
/* 1: close the sound card so another program (Flycast) can open it; 0: back */
void audio_release_device(int on);
void audio_seek(double pos);
void audio_set_volume(int volume, int muted);
/* louder than the recording, without clipping, and a gentler volume curve: for the
 * loudspeaker of a phone. 1 = off (headphones and everything else) */
void audio_set_speaker_boost(float boost);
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
