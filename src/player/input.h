/* input.h - evdev keyboards, mice, touch panels and game pads with hotplug */
#ifndef TM_INPUT_H
#define TM_INPUT_H

#include <poll.h>
#include <stddef.h>

enum { IE_KEY, IE_MOVE, IE_BUTTON, IE_WHEEL, IE_ABS };

typedef struct {
    int type;
    int code;   /* IE_KEY/IE_BUTTON: evdev code */
    int value;  /* IE_KEY: 0 release, 1 press, 2 autorepeat; IE_BUTTON: 0/1; IE_WHEEL: steps */
    int dx, dy; /* IE_MOVE */
    int ax, ay; /* IE_ABS: 0..65535 */
    int touch;  /* event comes from a touch screen (no cursor, tap/drag gestures) */
    int pad;    /* IE_KEY from a game pad: its buttons (BTN_*), and its D-pad and
                 * stick as KEY_LEFT/RIGHT/UP/DOWN. 2: the pad has a button
                 * layout set by the user, so BTN_SOUTH is the button marked A,
                 * BTN_EAST the one marked B (see input_pad_set_map) */
} in_event_t;

typedef void (*input_cb)(const in_event_t *ev, void *ud);

/* grab = 1: take exclusive access so key presses never reach the console */
int input_init(int grab);
/* 0: let another program (Flycast) read the keyboards and pads: the grab is
 * lifted until input_set_grab(1); nothing changes when grab was off */
void input_set_grab(int on);
int input_pollfds(struct pollfd *pfd, int max);
void input_dispatch(const struct pollfd *pfd, int n, input_cb cb, void *ud);
int input_device_count(void);
/* call about once a second: picks up devices whose hotplug event was missed */
void input_tick(void);
/* describes the detected touch screens (for the Settings screen); returns how many */
int input_describe(char *buf, size_t n);

/* touch test: every input device with its event count and latest event */
typedef struct {
    char node[16];  /* event3 */
    char label[64]; /* name the driver gives it */
    unsigned vid, pid;
    const char *kind;
    int used_touch; /* the player reads it as a touch screen / absolute pointer */
    long nev, taps;
    int last_type, last_code, last_value;
    long long last_ms; /* now_ms() of the latest event, 0: none yet */
} in_devinfo_t;
/* on = 1: also open devices the player does not use, to count their events */
void input_set_monitor(int on);
int input_list(in_devinfo_t *out, int max);
const char *input_event_name(int type, int code, char *buf, size_t n);

/* Game pad button layouts. Pads differ in what their buttons send (the button
 * marked A is BTN_SOUTH on one and BTN_EAST or BTN_THUMB on another), so the
 * user can tell, per pad model, which button is which. A layout lists what
 * the pad sends for A, B, X, Y, L, R, Select, Start (0: not set); those then
 * arrive as BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR,
 * BTN_SELECT, BTN_START. */
#define PAD_ROLES 8
/* the file the layouts are kept in: read now, written on every change */
void input_pads_file(const char *path);
/* on: pad buttons arrive as the pad sends them (for asking the user) */
void input_pad_capture(int on);
/* the idx-th connected pad; -1 when there are fewer */
int input_pad_info(int idx, char *name, size_t n, unsigned *vid, unsigned *pid, int *mapped);
/* index (for input_pad_info) of the pad whose button came last, -1: none */
int input_pad_last(void);
/* codes = NULL: back to the standard layout */
void input_pad_set_map(unsigned vid, unsigned pid, const char *name, const int *codes);

#endif
