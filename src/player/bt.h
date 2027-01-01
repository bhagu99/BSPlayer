/* bt.h - Bluetooth control through BlueZ over D-Bus.
 *
 * Audio itself flows through bluez-alsa:
 *   phone -> Pi : the player captures "bluealsa:DEV=<addr>,PROFILE=a2dp"
 *   Pi -> speaker/headphones : the player outputs to the same PCM name.
 * This module handles devices, pairing (it is the BlueZ agent), connecting,
 * stream detection and AVRCP track info/commands. All calls are asynchronous;
 * results arrive as events. Without libdbus (TM_BLUETOOTH unset) every
 * function goes to bt_phone.c instead: a phone with Android's Bluetooth library
 * behind its helper bsp-bt, or nothing, and bt_init() returns -1. */
#ifndef TM_BT_H
#define TM_BT_H

#include <stdint.h>

#define BT_MAX_DEV 32

typedef struct {
    char path[128];
    char addr[18];
    char name[96];
    char icon[32];
    int paired, trusted, connected;
    int rssi, has_rssi;
    int audio_sink;   /* renders audio (speakers/headphones): we can stream to it */
    int audio_source; /* sends audio (phones): it can stream to us */
    int busy;         /* pairing / connecting in progress */
} bt_dev_t;

/* a pairing request that needs the user (shown as a dialog) */
enum {
    BT_PROMPT_NONE,
    BT_PROMPT_CONFIRM,   /* "does this 6-digit code match the phone?" Yes/No */
    BT_PROMPT_AUTHORIZE, /* "allow <device> to pair?" Yes/No */
    BT_PROMPT_SHOW,      /* "type <code> on <device>" (information only) */
};

typedef struct {
    int kind;
    char addr[18];
    char name[96];
    char code[16];
} bt_prompt_t;

typedef struct {
    int available; /* bluetoothd running with an adapter */
    int agent_ok;    /* our pairing agent is registered with BlueZ */
    int receiver_ok; /* bluez-alsa (A2DP sink/source) is running */
    bt_prompt_t prompt;
    char adapter[64];
    int powered, discoverable, discovering, pairable;
    bt_dev_t dev[BT_MAX_DEV];
    int ndev;
    /* a phone streaming to us */
    int streaming;
    char stream_addr[18];
    char stream_name[96];
    /* AVRCP info of that phone */
    char player_path[160];
    char status[16]; /* playing, paused, stopped */
    char title[256], artist[256], album[256];
    int duration_ms, position_ms;
    int64_t position_at;
    /* a phone with calls on a headset */
    int headset;    /* a headset for calls is connected */
    int call_sound; /* it has the sound of the call */
    int keys[8], nkeys; /* BTEV_KEY: KEY_ codes of its buttons, the oldest first */
} bt_state_t;

extern bt_state_t BT;

enum {
    BTEV_DEVICES = 1,      /* device list / adapter state changed */
    BTEV_STREAM_START = 2, /* a phone started streaming (BT.stream_addr) */
    BTEV_STREAM_STOP = 4,  /* the phone stopped streaming */
    BTEV_TRACK = 8,        /* AVRCP track info changed */
    BTEV_SINK_CHANGED = 16, /* a speaker/headphone connected or disconnected */
    BTEV_MESSAGE = 32,     /* bt_take_message() has text for the user */
    BTEV_KEY = 128,        /* buttons on the headphones: BT.keys */
    BTEV_PROMPT = 64,      /* BT.prompt appeared or went away */
};

/* answers the current BT_PROMPT_CONFIRM/AUTHORIZE (or dismisses a SHOW) */
void bt_prompt_answer(int accept);

int bt_init(const char *alias);
int bt_fd(void);
void bt_dispatch(void); /* call when bt_fd() is readable */
void bt_tick(void);     /* call about once a second */
unsigned bt_take_events(void);
const char *bt_take_message(void);

void bt_set_powered(int on);
void bt_set_visible(int on); /* discoverable + pairable for ~3 min */
void bt_scan(int on);        /* look for speakers/headphones for ~25 s */
void bt_activate(const char *addr); /* pair+connect / connect / disconnect */
void bt_connect(const char *addr);
void bt_remove(const char *addr);   /* forget (unpair) */
int bt_forget_all(void);            /* forget every paired device; returns how many */
void bt_player(const char *method); /* AVRCP: Play, Pause, Next, Previous, Stop */
int bt_position_ms(void);           /* extrapolated playback position */
const bt_dev_t *bt_find(const char *addr);
int bt_enabled(void); /* compiled with Bluetooth support */

/* what plays, for the headphones' display; does nothing through BlueZ */
typedef struct {
    int state; /* 0 stopped, 1 plays, 2 pause */
    double pos, dur;
    const char *title, *artist, *album;
} bt_now_t;
void bt_now(const bt_now_t *n);
void bt_call_state(int batt); /* calls, network or battery (percent) may have changed (see phone.h) */
void bt_call_sound(int on);  /* the sound of the call to the headset, or back to the phone */

#endif
