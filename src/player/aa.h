/* aa.h - Android Auto: runs the bsp-aa helper and passes its picture, status
 * and the touch screen between it and the player.
 *
 * The helper (src/aa, GPL-3.0, a separate program) talks to the phone over
 * USB. Its H.264 picture comes back through a pipe and is decoded by video.c
 * in live mode; its sound goes into the ALSA loopback, whose other end the
 * player plays like a Bluetooth stream (LIVE_AA). */
#ifndef TM_AA_H
#define TM_AA_H

enum { AA_OFF, AA_WAITING, AA_CONNECTING, AA_PROJECTING, AA_ERROR };
enum { AAE_STATUS = 1, AAE_NATIVE = 2 }; /* aa_take_events() */
enum { AA_TOUCH_DOWN = 0, AA_TOUCH_UP = 1, AA_TOUCH_MOVE = 2 };

/* Android key codes the helper accepts */
#define AA_KEY_HOME 3
#define AA_KEY_BACK 4
#define AA_KEY_ENTER 23 /* DPAD_CENTER */
#define AA_KEY_SEARCH 84
#define AA_KEY_PLAY_PAUSE 85
#define AA_KEY_NEXT 87
#define AA_KEY_PREVIOUS 88

typedef struct {
    int state;         /* AA_* */
    char phone[64];    /* while connecting / projecting */
    char error[160];   /* AA_ERROR */
    int vw, vh;        /* picture size (projecting) */
    int available;     /* the helper is installed */
} aa_status_t;

/* Starts the helper (if installed); screen = display size, picks the picture size. */
void aa_init(int screen_w, int screen_h);
void aa_shutdown(void);
/* restarts the helper when it exits; call about once a second */
void aa_tick(void);
int aa_event_fd(void);
unsigned aa_take_events(void);
void aa_get_status(aa_status_t *st);

/* the picture is passed to video.c only while this is on */
void aa_set_showing(int on);
void aa_focus(int projected);
void aa_touch(int action, int x, int y); /* x/y in picture pixels */
void aa_key(int code, int down);
void aa_night(int on);

#endif
