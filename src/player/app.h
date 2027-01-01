/* app.h - application state shared by main.c (logic) and ui.c (rendering) */
#ifndef TM_APP_H
#define TM_APP_H

#include <stdint.h>

#include "aa.h"
#include "audio.h"
#include "bt.h"
#include "camera.h"
#include "font.h"
#include "games.h"
#include "gfx.h"
#include "input.h"
#include "library.h"
#include "map.h"
#include "route.h"
#include "storage.h"
#include "phone.h"
#include "photos.h"
#include "settings.h"
#include "theme.h"
#include "touchdrv.h"
#include "yt.h"

/* Name shown on screen and in --help (binary and data paths keep "tinymusic"). */
#define TM_PLAYER_NAME "BSPlayer"

#ifndef TM_VERSION
#define TM_VERSION "dev"
#endif

/* sidebar order; keys 1-9 select the first nine, 0 = Settings. Phone and Messages
 * are there on a phone only, and only the Android layout draws them. */
enum { V_HOME, V_NOW, V_LIBRARY, V_VIDEOS, V_GAMES, V_YOUTUBE, V_YTMUSIC, V_AAUTO, V_FOLDERS, V_QUEUE, V_PLAYLISTS,
       V_DEVICES, V_BT, V_NETWORK, V_EQ, V_THEMES, V_SETTINGS, V_MENUS, V_PHONE = V_MENUS, V_MESSAGES, V_CAMERA, V_PHOTOS, V_MAP, V_COUNT };

/* search boxes: the two YouTube views, then Retro Games */
#define SEARCH_GAMES YT_KINDS
#define SEARCH_KINDS (YT_KINDS + 1)

/* Retro Games filter chips */
enum { GCHIP_ALL, GCHIP_RECENT, GCHIP_GB, GCHIP_GBC, GCHIP_DC, GCHIP_GAMES, GCHIP_DEMOS, GCHIP_OWN, GCHIP_COUNT };

/* the menu on the game screen (Esc) */
enum { GMENU_RESUME, GMENU_RESTART, GMENU_QUIT, GMENU_COUNT };

enum { FE_DIR, FE_AUDIO, FE_PLAYLIST, FE_VOLUME };

enum { DLG_NONE, DLG_SHUTDOWN, DLG_REBOOT, DLG_DELETE_PLAYLIST, DLG_CLEAR_QUEUE, DLG_BT_FORGET, DLG_BT_RESET,
       DLG_BT_PAIR, DLG_RESUME, DLG_HEAVY, DLG_WIFI_PASS, DLG_WIFI_FORGET, DLG_ABOUT, DLG_PADMAP, DLG_BOX_BACKUP, DLG_BOX_INSTALL,
       DLG_BOX_RESTORE, DLG_POWER, DLG_THREAD_DELETE, DLG_CONTACT_ADD, DLG_CONTACT_DELETE, DLG_PIN, DLG_USSD, DLG_ANDROID, DLG_APN, DLG_PHOTO_DELETE };

/* clickable regions registered while drawing */
enum {
    A_NONE, A_VIEW, A_LIST, A_PLAY, A_PREV, A_NEXT, A_STOP, A_SHUFFLE, A_REPEAT, A_OUTPUT,
    A_SEEKBAR, A_VOLBAR, A_MUTE, A_VOL_STEP, A_DLG_YES, A_DLG_NO, A_DLG_CLOSE,
    A_EQ_TOGGLE, A_EQ_PRESET, A_EQ_BAND, A_THEME,
    A_BT_POWER, A_BT_VISIBLE, A_BT_SCAN, A_BT_FORGET, A_BT_RESET,
    A_SEARCH, A_SEARCH_BOX, A_NET_SCAN, A_NET_FORGET, A_WIFI_SHOW, A_OSK,
    /* videos */
    A_V_CHIP, A_V_BACK, A_V_PICTURE, A_V_PLAY, A_V_REW, A_V_FWD, A_V_PREV, A_V_NEXT, A_V_ATRACK, A_V_SUBS,
    A_V_OPTIONS, A_V_SHEET_AUDIO, A_V_SHEET_SUB, A_V_SHEET_FIT, A_V_TURN, A_V_DELAY, A_V_DELAY_AUTO, A_V_SHEET_CLOSE,
    A_V_UPNEXT, A_V_STRIP,
    /* Android Auto */
    A_AA_OPEN,
    /* Home and Retro Games */
    A_HOME_TILE, A_G_CHIP, A_G_SYNC, A_G_MENU, A_G_PAD, A_G_OPEN_MENU,
    /* the Android layout (droid_logic.h) */
    A_D_FIRST,
    A_D_BACK = A_D_FIRST, A_D_HOME, A_D_DRAWER, A_D_APP, A_D_SHADE, A_D_TILE, A_D_BRIGHT, A_D_CLEAR, A_D_POWER, A_D_UNLOCK,
    A_D_RECENT, A_D_RECENTS_CLEAR, A_D_SETPAGE, A_D_SETROW, A_D_OPT, A_D_RINGVOL, A_D_VOLUME, A_D_FIELD, A_D_FIELD_CLEAR, A_D_TAB,
    A_D_ROW, A_D_GRID, A_D_KEY, A_D_DIAL, A_D_NUMBER, A_D_CALLBTN, A_D_ANSWER, A_D_HANGUP, A_D_CALLVIEW, A_D_LOG, A_D_CONTACT,
    A_D_STAR, A_D_MESSAGE, A_D_THREAD, A_D_NEWMSG, A_D_SEND, A_D_RESEND, A_D_PICK, A_D_SIM, A_D_DIALOG, A_D_FOLDER_UP,
    A_D_SHEET, A_D_ADDNUM, A_D_SAVEQ,
    A_D_MUSIC, A_D_MUALBUM, A_D_MUPLAY, A_D_MUSHUFFLE, A_D_MUARTIST, A_D_MUSEARCH, A_D_MUHEART, A_D_MULYRICS,
    A_D_CAM, A_D_PHOTO, A_D_PHOTOV, A_D_PHBTN, A_D_MAP, A_D_MAPBTN, A_D_MAPROW, A_D_MAPGO,
};
/* text fields of the Android layout */
enum { FD_NONE, FD_APPS, FD_CONTACT, FD_TO, FD_DRAFT, FD_NAME, FD_PIN, FD_SONGS, FD_APN, FD_MAP, FD_COUNT };
/* what is open on the map, and its buttons (A_D_MAPGO) */
enum { MS_NONE, MS_FOUND, MS_PLACE, MS_ROUTE, MS_STEPS };
enum { MG_BACK, MG_CLOSE, MG_WAY, MG_FROM, MG_CAR, MG_GO = MG_CAR + ROUTE_WAYS, MG_STEPS, MG_END };
/* the pages of the Music app (A_D_MUSIC) */
enum { MU_HOME, MU_SONGS, MU_ALBUMS };
#define FAV_NAME "Favourites" /* the playlist of the heart in the player */
/* pages of Settings in the Android layout */
enum { SP_HOME, SP_CONNECTED, SP_SOUND, SP_DISPLAY, SP_STORAGE, SP_BATTERY, SP_SYSTEM, SP_VIDEO, SP_ONLINE, SP_ABOUT, SP_PHONE, SP_UPDATE, SP_COUNT };
/* switches and choices that only the Android layout shows (A_D_OPT) */
enum { OPT_VIBRATE, OPT_SCREENOFF, OPT_LIGHT, OPT_AIRPLANE, OPT_MUTE, OPT_LOCK, OPT_WIFI, OPT_ANDROID, OPT_UPDATE, OPT_DATA, OPT_ROAM, OPT_APN };
/* updates over the air: what usr/lib/tinymusic/sysupdate says */
enum { SU_IDLE, SU_RUNNING, SU_NONE, SU_NEW, SU_READY, SU_FAILED };
/* tiles of the quick settings */
enum { QT_NET, QT_BT, QT_SOUND, QT_AIR, QT_LIGHT, QT_EQ, QT_LOCK, QT_SHUFFLE };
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

enum { DIRTY_BAR = 1, DIRTY_FULL = 2, DIRTY_VIDEO = 4 /* a new picture */ };

/* settings list layout: outputs first, then these. The SET_BOX_ rows (the
 * internal memory of an RK3328 TV box) exist only when G.box is set: use
 * set_kind() and set_count() instead of the raw row number. */
enum { SET_LAYOUT, SET_ARROWS, SET_TOUCH, SET_BRIGHT, SET_V_RESUME, SET_V_NEXT, SET_V_SUBS, SET_V_FIT, SET_V_HW, SET_V_DELAY, SET_YT_QUALITY,
       SET_YT_AUDIO, SET_YT_UPDATE, SET_RESCAN, SET_STATS, SET_PADMAP, SET_DIAG, SET_ABOUT, SET_BOX_BACKUP, SET_BOX_INSTALL, SET_BOX_RESTORE, SET_BOX_USBPC, SET_REBOOT,
       SET_SHUTDOWN, SET_FIXED_COUNT };
#define SET_BOX_ROWS 4
enum { BOX_IDLE, BOX_RUNNING, BOX_OK, BOX_FAILED };

#define SUBCH_MAX 12
#define SHEET_MAX 48

/* fullscreen video playback */
typedef struct {
    int active;
    char path[4096];
    char title[256];
    int controls;            /* overlay shown */
    int64_t controls_until;  /* hide after this (while playing) */
    int sheet, sheet_sel;    /* Options sheet and its keyboard focus */
    int sheet_n;             /* focusable items of the sheet (set by ui.c) */
    struct {
        int action, arg;
    } sheet_item[SHEET_MAX];
    int fit;      /* VFIT_*, this video only */
    int delay_ms; /* audio delay, -1 = auto */
    int astream;  /* audio stream asked for, -1 = default */
    int sstream;  /* subtitle stream the decoder reads, -1 = none, -2 = default */
    /* subtitle choices: 0 = off, then .srt files, then the file's own streams */
    int nsubch, subch;
    char subch_label[SUBCH_MAX][48];
    int subch_src[SUBCH_MAX];    /* sub_text_at() source */
    int subch_stream[SUBCH_MAX]; /* stream index for the file's own subtitles, -1 = .srt */
    media_tracks_t tracks;
    double dur;
    int ended;
    int upnext;          /* index into vidv counting down to play, -1 = none */
    int64_t upnext_at;
    char bubble[32];     /* "+30 s" after a seek */
    int64_t bubble_until;
    int64_t last_tap;    /* touch: double taps on the sides seek */
    int last_tap_zone, ctl_before_tap;
    int strip_x0;        /* touch: dragging along the bottom strip seeks */
    double strip_pos0, strip_target;
    int64_t last_save;
    /* music paused for the video: restored (still paused) afterwards */
    char music_path[4096];
    double music_pos;
    int had_music;
    int from_view; /* the view to return to (Videos or YouTube) */
    /* video waiting for an answer (resume / too demanding) */
    char pending[4096];
    double pending_pos;
} vplay_t;

/* the Android layout: what is open on top of the view, and the finger */
typedef struct {
    int drawer, shade, lock, recents;
    int set_page;
    int tab;              /* Phone: 0 recent calls, 1 keypad, 2 contacts */
    char dial[48];
    int sheet;            /* Phone: a number's page is open: sheet_num */
    char sheet_num[64];
    char thread[64];      /* Messages: the open conversation, "" = the list */
    int newmsg;           /* Messages: a new one: whom to */
    int field;            /* FD_ that takes the typing */
    char text[FD_COUNT][1300];
    int call_small;       /* the call goes on behind the other screens */
    int call_keys;        /* the keypad during a call */
    int64_t notif_from;   /* notifications older than this were cleared (time) */
    int64_t vol_until;    /* the volume panel is up */
    int vol_y0, vol_y1;   /* where its bar is full and empty */
    int scroll[V_COUNT + 48], smax, supside; /* pixels; the open page's end; supside: 0 is the bottom end */
    int again;            /* the page got shorter while it was drawn: draw it once more */
    int recent[8], nrecent;   /* the last views, newest first */
    uint32_t *shot[8];        /* their pictures, half size */
    int anim;             /* how the next picture comes in: DA_ */
    /* the finger */
    int down, x0, y0, moved, mode, s0;
    int64_t t0, lt;
    int call_vol;         /* loudness of a call, 0..5 */
    int focus, fx, fy;    /* keys: the button under this point has the frame */
    int ly;
    float vy, fling;      /* pixels per ms */
    int64_t fling_t;
    hit_t press;
    int pressed;          /* the press is shown */
    int64_t idle;         /* the last touch or key */
    int batt, charging;   /* percent, -1 = no battery */
    /* music */
    int mu_page, mu_lyrics;
    char mu_album[256], mu_artist[256]; /* the open album, the chosen artist */
    struct { int x, max, y0, y1; } strip[2]; /* rows that move sideways */
    /* camera */
    int cam_timer;        /* 0, 1 = 3 s, 2 = 10 s */
    int64_t cam_at;       /* the photo is taken then, 0 = no */
    int cam_ring, cam_rx, cam_ry; /* where it was told to look */
    int64_t cam_ring_until;
    /* photos */
    char ph_path[600];    /* the open one, "" = all of them */
    int ph_idx, ph_bars, ph_w, ph_h;
    float ph_zoom, ph_x, ph_y; /* 1 = the whole photo; where its middle is */
    int ph_dx;            /* the finger moves to the next one */
    int64_t tap_at;       /* the last tap on a photo or the map: two make it larger */
    int tap_x, tap_y, pan_y;
    /* map */
    int map_follow;       /* the middle goes where the phone goes */
    int map_sheet, map_way; /* MS_, ROUTE_ */
    int map_from_set;     /* the way begins at map_from and not here */
    spot_t map_to, map_from;
    int64_t map_asked;    /* the last request for a way */
    char map_words[200];  /* searched for */
    int hk, hs0, lx;      /* the one under the finger */
    float vx, hfling;
    int64_t hfling_t;
} droid_t;
enum { DA_NONE, DA_OPEN, DA_CLOSE, DA_UP, DA_DOWN, DA_SHADE, DA_SHADE_UP };

typedef struct {
    settings_t set;
    droid_t dr;
    char data_dir[512];
    char settings_file[600], queue_file[600], playlist_dir[600];
    int data_ok;
    int appliance;

    int view;
    list_t lists[V_COUNT];

    unsigned libv_gen; /* changes with libv */
    track_t **libv; /* library view: sorted snapshot (music only) */
    int libn;

    /* Videos view */
    track_t **vidv;  /* every video, sorted by path */
    char **vtop;     /* top-level folder of each video on its drive ("" = none) */
    int vidn;
    int *vf, vfn;    /* the videos shown: indexes into vidv for the selected chip */
    char *chips[12]; /* folder chips; chip 0 = All, nchips + 1 = Continue watching */
    int nchips, vchip;
    int vid_cols, vid_row_h; /* grid geometry from the last render */
    unsigned vpos_seen;
    char vpos_file[600];
    int64_t vpos_due;
    vplay_t vp;
    unsigned lib_gen_seen, meta_gen_seen;

    char *cwd; /* NULL = list of volumes */
    fentry_t *fe;
    int fen;

    qitem_t *q;
    int qn, qcap;
    int *order;
    int opos; /* position in order[], -1 = none */

    char **pl;
    int *pl_songs; /* how many songs each has */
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

    int no_aa; /* the board cannot run Android Auto: its menu is not shown */
    int phone; /* a phone (Galaxy Grand Duos GT-I9082): its Home key goes to Home */

    /* the phone: updates over the air, Wi-Fi switch */
    int sysup;            /* there is a program for it */
    int sysup_state;      /* SU_ */
    int sysup_pct;        /* of the download, -1 = not downloading */
    int sysup_mb;
    char sysup_ver[40], sysup_text[240];
    int wifi_off;

    /* RK3328 TV box: backup / install / restore of the internal memory */
    int box;       /* the board has these Settings rows */
    int box_state; /* BOX_ */
    int box_op;    /* the SET_BOX_ row that is running or ran last */
    char box_status[400]; /* the tool's last line */
    char usbpc[160];      /* "Connect to a computer": the status line of usr/lib/tinymusic/usbpc */
    /* game pad buttons (Settings): the user presses each button in turn */
    int padmap_on;            /* the pads' buttons arrive unmapped */
    int padmap_step;          /* 0..PAD_ROLES-1: the button asked for */
    int padmap_codes[8];      /* what the pad sent for the buttons so far, 0 = skipped */
    int padmap_have;          /* the pad is known (its first button came) */
    unsigned padmap_vid, padmap_pid;
    char padmap_name[64];
    long long padmap_until;   /* the step is skipped then */
    int pad_labels;           /* the latest pad button came from a pad with the user's layout */

    hit_t hits[256];
    int nhits;

    /* YouTube views: search box (keyboard focus) and what is typed */
    int search_focus[SEARCH_KINDS];
    char search[SEARCH_KINDS][256];
    unsigned yt_gen_seen[YT_KINDS], yt_thumb_seen;
    int yt_cols, yt_row_h; /* YouTube grid geometry from the last render */

    /* Network view / Wi-Fi password dialog */
    unsigned net_gen_seen;
    int64_t net_next;
    char wifi_ssid[64];
    char wifi_pass[128];
    int wifi_sae, wifi_show;
    /* on-screen keyboard: wanted after a tap/click, shown while something
     * takes text (osk_visible); a real keyboard's keys hide it */
    int osk_want, osk_page, osk_shift; /* shift: 0 off, 1 next letter, 2 caps lock */
    int osk_down;                      /* key held down: row*32+col+1, 0 none */
    int64_t osk_shift_t;               /* last Shift tap (double tap: caps lock) */

    /* Android Auto: full screen (the phone's picture, touch goes to the phone) */
    int aa_full;
    int aa_touching;      /* a finger / the mouse button is down on the picture */
    int aa_prev_state;    /* AA_* at the last status event */
    aa_status_t aa;
    /* Home: the selected tile (a view) and the grid geometry */
    int home_sel, home_cols;

    /* Retro Games */
    int *gf, gfn;        /* the games shown: indexes into GL.v */
    int gchip;           /* GCHIP_* */
    unsigned games_gen_seen, gsync_gen_seen;
    int game_cols, game_row_h; /* grid geometry from the last render */
    int game_full;       /* the game screen is up */
    int dc_full;         /* Flycast runs: the display, the keys and the sound card are its */
    int64_t dc_hold;     /* Esc / Home held since (ms), 0 = not held: a long press ends Flycast */
    int game_menu, game_menu_sel; /* its menu (Esc) */
    unsigned game_keys;  /* buttons held on keyboards and game pads (GB_*) */
    unsigned game_touch; /* button held on the touch screen */
    uint32_t *game_px;   /* the newest picture, game_frame_size() pixels */
    size_t game_px_cap;  /* pixels allocated */
    int game_px_ok;

    /* settings view: process CPU sampling */
    long cpu_prev_ticks;
    int64_t cpu_prev_ms;
    int cpu_pct;
} app_t;

extern app_t G;

/* menus the board does not have, and Home's tiles (every menu but Home itself) */
static inline int view_hidden(int v)
{
    return (v == V_AAUTO && G.no_aa) || (v >= V_MENUS && !G.phone);
}
static inline int view_step(int v, int d)
{
    do
        v = (v + d + V_MENUS) % V_MENUS;
    while (view_hidden(v));
    return v;
}
static inline int home_tiles(void)
{
    return V_MENUS - 1 - (G.no_aa ? 1 : 0);
}
static inline int home_view(int tile)
{
    return tile + 1 + (G.no_aa && tile + 1 >= V_AAUTO);
}

/* Settings: the row kind (SET_) of fixed row k, and how many fixed rows there are */
static inline int set_kind(int k)
{
    return (!G.box && k >= SET_BOX_BACKUP) ? k + SET_BOX_ROWS : k;
}
static inline int set_count(void)
{
    return SET_FIXED_COUNT - (G.box ? 0 : SET_BOX_ROWS);
}

/* main.c */
int cur_qi(void);
int list_count(int view);

/* ui.c */
void ui_render(int full);
void ui_render_video(int dirty); /* fullscreen video screen */
void ui_render_aa(int dirty);    /* fullscreen Android Auto */
void ui_render_game(int dirty);  /* fullscreen retro game */
/* The animated logo while the player starts, shuts down or restarts.
 * t = seconds since it began, out = 0..1 fading away at its end. */
enum { SPLASH_START, SPLASH_OFF, SPLASH_RESTART, SPLASH_BYE };
void ui_render_splash(int mode, double t, double out);
int ui_bar_top(void);
const char *ui_view_name(int v);
int ui_render_camera(void);   /* only the camera's picture: 0 = all has to be drawn */
int ui_map_square(void);
/* the Android layout (droid_ui.h) */
int droid_on(void);
int *droid_scroll(void);
int droid_dp(float v);
void droid_shade_drag(int y, int start); /* the shade follows the finger */
int droid_shade_max(void);
/* the Android layout's music player (droid_music.h) */
int droid_music_list(const int **out);
const char *droid_music_album(int a);
const char *droid_music_artist(int a);
int droid_lyrics_line(double pos, double *next);
void droid_lyrics_demo(const char *t);
int fav_has(const char *path); /* main.c: the song is in Favourites */
int ui_row_h(void); /* list row height in pixels */
int osk_visible(void); /* main.c: the on-screen keyboard is up */
extern const char *const touch_orient_names[8];
const hit_t *ui_hit_test(int x, int y);
void ui_invalidate_art(void);

#endif
