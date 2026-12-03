/* app.h - application state shared by main.c (logic) and ui.c (rendering) */
#ifndef TM_APP_H
#define TM_APP_H

#include <stdint.h>

#include "audio.h"
#include "bt.h"
#include "font.h"
#include "gfx.h"
#include "library.h"
#include "settings.h"
#include "theme.h"

/* Name shown on screen and in --help (binary and data paths keep "tinymusic"). */
#define TM_PLAYER_NAME "BSPlayer"

#ifndef TM_VERSION
#define TM_VERSION "dev"
#endif

enum { V_NOW, V_LIBRARY, V_FOLDERS, V_QUEUE, V_PLAYLISTS, V_DEVICES, V_BT, V_EQ, V_THEMES,
       V_SETTINGS, V_COUNT };

enum { FE_DIR, FE_AUDIO, FE_PLAYLIST, FE_VOLUME };

enum { DLG_NONE, DLG_SHUTDOWN, DLG_REBOOT, DLG_DELETE_PLAYLIST, DLG_CLEAR_QUEUE, DLG_BT_FORGET, DLG_BT_RESET,
       DLG_BT_PAIR };

/* clickable regions registered while drawing */
enum {
    A_NONE, A_VIEW, A_LIST, A_PLAY, A_PREV, A_NEXT, A_STOP, A_SHUFFLE, A_REPEAT, A_OUTPUT,
    A_SEEKBAR, A_VOLBAR, A_MUTE, A_DLG_YES, A_DLG_NO,
    A_EQ_TOGGLE, A_EQ_PRESET, A_EQ_BAND, A_THEME,
    A_BT_POWER, A_BT_VISIBLE, A_BT_SCAN, A_BT_FORGET, A_BT_RESET,
};
enum { HIT_CONTENT, HIT_BAR, HIT_DIALOG };

typedef struct {
    int x, y, w, h, action, arg, layer;
} hit_t;

typedef struct {
    char *path, *title, *artist;
    int dur;
} qitem_t;

typedef struct {
    char *name, *path;
    int kind;
} fentry_t;

typedef struct {
    int sel, top, visible;
    int free_scroll; /* scrolled by touch: do not force the selection into view */
} list_t;

enum { DIRTY_BAR = 1, DIRTY_FULL = 2 };

/* settings list layout: outputs first, then these */
enum { SET_ARROWS, SET_TOUCH, SET_RESCAN, SET_DIAG, SET_REBOOT, SET_SHUTDOWN, SET_FIXED_COUNT };

typedef struct {
    settings_t set;
    char data_dir[512];
    char settings_file[600], queue_file[600], playlist_dir[600];
    int data_ok;
    int appliance;

    int view;
    list_t lists[V_COUNT];

    track_t **libv; /* library view: sorted snapshot */
    int libn;
    unsigned lib_gen_seen, meta_gen_seen;

    char *cwd; /* NULL = list of volumes */
    fentry_t *fe;
    int fen;

    qitem_t *q;
    int qn, qcap;
    int *order;
    int opos; /* position in order[], -1 = none */

    char **pl;
    int pln;

    audio_output_t outs[16]; /* ALSA cards + connected Bluetooth speakers */
    int nouts;

    audio_status_t as;
    uint32_t art_serial;
    uint32_t *art;
    int art_w, art_h;
    uint32_t *art_big, *art_thumb;
    int art_big_sz, art_thumb_sz;

    int dialog;
    char dialog_arg[600];
    char toast[200];
    int64_t toast_until;

    int mouse_x, mouse_y, cursor_vis;
    int64_t mouse_seen;
    int drag; /* 0, A_SEEKBAR, A_VOLBAR */
    hit_t drag_hit;
    float drag_frac;
    int64_t last_click;
    int last_click_idx;
    int shift, ctrl;

    int dirty;
    int running;
    int resume_pending;
    int fail_count;
    int64_t settings_due, queue_due, last_pos_save;

    /* equalizer view */
    int eq_band;               /* selected band */
    int eq_track_y, eq_track_h; /* slider geometry from the last render */

    /* Bluetooth view: device indexes into BT.dev, in display order */
    int bt_order[BT_MAX_DEV];
    int bt_n;
    int bt_ok; /* Bluetooth support available (D-Bus reachable) */

    /* touch gestures */
    int touch_mode;          /* last pointer input came from a touch screen */
    int touch_down, touch_scrolling, touch_start_x, touch_start_y, touch_start_top;
    hit_t touch_hit;

    /* themes */
    int theme_idx;  /* index into themes[] */
    int theme_cols; /* cards per row in the Themes view (set by ui.c) */
    char diag_status[240]; /* last diagnostics report result (Settings info panel) */

    hit_t hits[256];
    int nhits;

    /* settings view: process CPU sampling */
    long cpu_prev_ticks;
    int64_t cpu_prev_ms;
    int cpu_pct;
} app_t;

extern app_t G;

/* main.c */
int cur_qi(void);
int list_count(int view);

/* ui.c */
void ui_render(int full);
int ui_bar_top(void);
int ui_row_h(void); /* list row height in pixels */
extern const char *const touch_orient_names[8];
const hit_t *ui_hit_test(int x, int y);
void ui_invalidate_art(void);

#endif
