/* settings.h - persistent player preferences (small key=value file) */
#ifndef TM_SETTINGS_H
#define TM_SETTINGS_H

#include "eq.h"

enum { REPEAT_OFF = 0, REPEAT_ALL = 1, REPEAT_ONE = 2 };

typedef struct {
    int volume;      /* 0..100 */
    int muted;
    int shuffle;
    int repeat;      /* REPEAT_* */
    int arrow_nav;   /* 0: Up/Down = volume (default), 1: Up/Down move list selection */
    char output[64]; /* audio output id: "analog", "hdmi", "card:<id>", "default" */
    char resume_path[4096];
    double resume_pos;
    int resume_playing;
    int queue_index;
    int eq_on;
    int eq_preset; /* index into eq_presets, -1 = custom */
    int eq_gains[EQ_BANDS];
    char theme[32]; /* theme id, see theme.c */
    int touch_orient; /* 0..7: rotation / mirroring of touch coordinates */
    /* video defaults (Settings → Video) */
    int v_resume;   /* VRESUME_*: ask before continuing a video */
    int v_next;     /* play the next video in the folder */
    int v_subs;     /* 0 off, 1..3: subtitles when available, small/medium/large */
    int brightness; /* screen brightness in percent, 20..100 */
    int layout;     /* LAYOUT_*: standard, car (touch at arm's length), TV box (remote, seen from a sofa), Android */
    int v_turn;     /* the video screen turned: 0, 90, 180, 270 degrees */
    int v_fit;      /* VFIT_* (video.h): fit, fill, stretch */
    int v_hw;       /* hardware decoding: 1 auto, 0 off */
    int v_delay_ms; /* Bluetooth audio delay: -1 auto, else 0..500 ms */
    int yt_maxh;    /* YouTube video quality: highest picture (360..1080), 0 = automatic */
    int yt_aq;      /* YouTube Music sound quality: YT_AQ_* (yt.h) */
    int stats;      /* system statistics panel in the corner of the screen */
    /* the Android layout */
    int light;      /* light colours */
    int screen_off; /* seconds without a touch until the screen goes off (phones), 0 = never */
    int ring_vol, vibrate;
    int bt_on; /* a phone: Bluetooth is switched on (elsewhere BlueZ remembers it) */
    int data_on, data_roam, airplane; /* mobile data; data in foreign networks; the phone's radio off */
    char apn[200];     /* access point "NAME USER PASSWORD", "" = from Android's list */
    int android_once; /* a phone was switched to the Android layout (once; the user may leave it) */
} settings_t;

enum { LAYOUT_STD, LAYOUT_CAR, LAYOUT_TV, LAYOUT_ANDROID, LAYOUT_COUNT };
enum { VRESUME_ASK, VRESUME_CONTINUE, VRESUME_RESTART };

void settings_defaults(settings_t *s);
int settings_load(settings_t *s, const char *file);
int settings_save(const settings_t *s, const char *file);

#endif
