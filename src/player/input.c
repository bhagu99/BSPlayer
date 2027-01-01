/* input.c - evdev keyboards, mice, touch panels and game pads with hotplug (inotify) */
#include "input.h"
#include "oldkernel.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <unistd.h>

#define MAX_DEV 24
#define NBITS(x) ((((x) - 1) / (8 * sizeof(long))) + 1)
#define TEST_BIT(bit, arr) ((arr[(bit) / (8 * sizeof(long))] >> ((bit) % (8 * sizeof(long)))) & 1)

typedef struct {
    int fd;
    char name[32];
    char label[64]; /* device name reported by the driver */
    int is_abs;
    int touch;   /* touch screen (vs. graphics tablet/absolute mouse) */
    int mt;      /* only multi-touch axes: track slot 0 */
    int first;   /* slot of the finger that is followed (0 with proto_a and with a button) */
    int proto_a; /* no slots: the contacts of a frame come one after the other,
                  * each ended by SYN_MT_REPORT; slot counts them */
    int has_btn; /* reports BTN_TOUCH/BTN_LEFT itself */
    struct input_absinfo ax, ay;
    int absx, absy, abs_dirty;
    int slot, mt_down, mt_pending; /* mt_pending: -1 none, 0 up, 1 down */
    int rdx, rdy;
    /* button changes of the current frame: delivered at SYN_REPORT, after the
     * position (touch drivers send BTN_TOUCH before ABS_X/ABS_Y) */
    int nbtn, btn_code[4], btn_val[4];
    int taps, tap_x, tap_y; /* shown in Settings to check the touch screen */
    long nev;               /* raw events read (touch check: does the kernel send anything?) */
    /* game pad: D-pad (hat) and left stick become arrow keys */
    int pad;
    struct input_absinfo pax[4]; /* ABS_X, ABS_Y, ABS_HAT0X, ABS_HAT0Y */
    int has_pax[4];
    unsigned stick_dir, hat_dir, dir; /* PD_* bits */
    /* touch test (Settings): every device, used or not, with its latest event */
    int ignored; /* open only for the touch test: events are counted, not used */
    int keyish;  /* has keys or buttons: grabbed in appliance mode */
    int tool_btn; /* contact reported as BTN_TOOL_FINGER / BTN_TOOL_PEN (no BTN_TOUCH) */
    unsigned short vid, pid;
    int last_type, last_code, last_value;
    int64_t last_ms;
    int map; /* game pad: index of its button layout in pad_maps, -1 = standard */
} dev_t_;

/* button layouts the user set, by pad model (see input.h) */
#define MAX_PAD_MAPS 16
static struct {
    unsigned vid, pid;
    char name[64];
    int code[PAD_ROLES];
} pad_maps[MAX_PAD_MAPS];
static int npad_maps;
static char pad_file[512];
static int pad_capture;
static int pad_last = -1; /* index in devs */
static const int pad_canon[PAD_ROLES] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST,
                                          BTN_TL,    BTN_TR,   BTN_SELECT, BTN_START };

static int pad_map_find(unsigned vid, unsigned pid)
{
    for (int i = 0; i < npad_maps; i++)
        if (pad_maps[i].vid == vid && pad_maps[i].pid == pid)
            return i;
    return -1;
}

enum { PD_LEFT = 1, PD_RIGHT = 2, PD_UP = 4, PD_DOWN = 8 };
static const int pad_axes[4] = { ABS_X, ABS_Y, ABS_HAT0X, ABS_HAT0Y };

static dev_t_ devs[MAX_DEV];
static int ndev;
static int ino_fd = -1;
static int input_wd = -1; /* watch on /dev/input (it may appear later) */
static int grab_mode;
static int grab_off; /* input_set_grab(0): another program reads the keys */
static int64_t rescan_at;
static int monitor; /* touch test: keep unused devices open too */

/* Devices that were looked at and are of no use. They are not opened again by
 * every rescan: opening a phone's motion sensor or compass switches it on, and
 * that stopped the player for 0.7 to 0.9 s every 3 s (Galaxy Grand Duos). A
 * device that is plugged in later gets a new node, so it is looked at. */
static struct {
    char name[32];
    ino_t ino;
    dev_t rdev;
    struct timespec ctim;
} useless[MAX_DEV];
static int nuseless;

static int is_useless(const char *name, const struct stat *st)
{
    for (int i = 0; i < nuseless; i++)
        if (!strcmp(useless[i].name, name))
            return useless[i].ino == st->st_ino && useless[i].rdev == st->st_rdev &&
                   useless[i].ctim.tv_sec == st->st_ctim.tv_sec && useless[i].ctim.tv_nsec == st->st_ctim.tv_nsec;
    return 0;
}

/* returns 1 when the name is new */
static int set_useless(const char *name, const struct stat *st)
{
    int i = 0;
    while (i < nuseless && strcmp(useless[i].name, name))
        i++;
    if (i >= MAX_DEV)
        return 0;
    int fresh = i == nuseless;
    nuseless += fresh;
    str_copy(useless[i].name, sizeof useless[i].name, name);
    useless[i].ino = st->st_ino;
    useless[i].rdev = st->st_rdev;
    useless[i].ctim = st->st_ctim;
    return fresh;
}

static void dev_open(const char *name)
{
    if (strncmp(name, "event", 5) != 0)
        return;
    for (int i = 0; i < ndev; i++)
        if (!strcmp(devs[i].name, name))
            return;
    if (ndev >= MAX_DEV)
        return;
    char path[64];
    snprintf(path, sizeof path, "/dev/input/%s", name);
    struct stat st;
    memset(&st, 0, sizeof st);
    if (stat(path, &st) == 0 && !monitor && is_useless(name, &st))
        return;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return;
    unsigned long ev[NBITS(EV_MAX + 1)], keys[NBITS(KEY_MAX + 1)], abs[NBITS(ABS_MAX + 1)];
    memset(ev, 0, sizeof ev);
    memset(keys, 0, sizeof keys);
    memset(abs, 0, sizeof abs);
    if (ioctl(fd, EVIOCGBIT(0, sizeof ev), ev) < 0) {
        close(fd);
        return;
    }
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
    char dname[128] = "?";
    ioctl(fd, EVIOCGNAME(sizeof dname), dname);
    int has_key = TEST_BIT(EV_KEY, ev);
    int has_rel = TEST_BIT(EV_REL, ev);
    /* a phone's gyroscope and light sensor send relative axes, too, but are no mice */
    if (strstr(dname, "mpu6k") || strstr(dname, "light_sensor"))
        has_rel = 0;
    int has_st = TEST_BIT(ABS_X, abs) && TEST_BIT(ABS_Y, abs);
    int has_mt = TEST_BIT(ABS_MT_POSITION_X, abs) && TEST_BIT(ABS_MT_POSITION_Y, abs);
    int has_btn = TEST_BIT(BTN_TOUCH, keys) || TEST_BIT(BTN_LEFT, keys);
    /* some controllers report contact only as a tool (finger / pen) */
    int has_tool = TEST_BIT(BTN_TOOL_FINGER, keys) || TEST_BIT(BTN_TOOL_PEN, keys);
    int pointer_abs = TEST_BIT(EV_ABS, ev) && (has_st || has_mt) && (has_btn || has_tool || has_mt);
    /* game pads and joysticks (USB, or Bluetooth through the HID drivers) */
    int pad = !pointer_abs && (TEST_BIT(BTN_GAMEPAD, keys) || TEST_BIT(BTN_JOYSTICK, keys) ||
                               TEST_BIT(BTN_TRIGGER, keys) || TEST_BIT(BTN_START, keys));
    struct input_id id;
    memset(&id, 0, sizeof id);
    ioctl(fd, EVIOCGID, &id);
    if (!has_key && !has_rel && !pointer_abs) {
        if (set_useless(name, &st))
            LOG("input: %s '%s' %04x:%04x ignored (abs=%d st=%d mt=%d btn=%d)", path, dname, id.vendor, id.product,
                (int)TEST_BIT(EV_ABS, ev), has_st, has_mt, has_btn);
        if (!monitor) {
            close(fd);
            return;
        }
        dev_t_ *d = &devs[ndev++]; /* the touch test shows whether it sends anything */
        memset(d, 0, sizeof *d);
        d->fd = fd;
        d->ignored = 1;
        d->vid = id.vendor;
        d->pid = id.product;
        str_copy(d->name, sizeof d->name, name);
        str_copy(d->label, sizeof d->label, dname);
        return;
    }
    dev_t_ *d = &devs[ndev++];
    memset(d, 0, sizeof *d);
    d->fd = fd;
    d->vid = id.vendor;
    d->pid = id.product;
    str_copy(d->name, sizeof d->name, name);
    if (pointer_abs) {
        d->is_abs = 1;
        /* MediaTek's touch driver (mtk-tpd, vendor kernels) announces ABS_X and
         * ABS_Y but sends only the multi-touch axes, and without slots */
        int mtk = has_mt && !strcmp(dname, "mtk-tpd");
        /* others (Cypress cyttsp4, the Galaxy Grand Duos) announce every axis
         * there is, with a range of 0..0 for the ones they never send */
        struct input_absinfo sx = { 0 }, mx = { 0 };
        int dead = has_mt && has_st && !has_btn && ioctl(fd, EVIOCGABS(ABS_X), &sx) == 0 &&
                   ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &mx) == 0 && sx.maximum <= sx.minimum && mx.maximum > mx.minimum;
        d->mt = !has_st || mtk || dead;
        d->proto_a = mtk && !TEST_BIT(ABS_MT_SLOT, abs);
        d->has_btn = has_btn || has_tool;
        d->tool_btn = !has_btn && has_tool;
        d->touch = TEST_BIT(BTN_TOUCH, keys) || has_mt || TEST_BIT(BTN_TOOL_FINGER, keys);
        d->mt_pending = -1;
        ioctl(fd, EVIOCGABS(d->mt ? ABS_MT_POSITION_X : ABS_X), &d->ax);
        ioctl(fd, EVIOCGABS(d->mt ? ABS_MT_POSITION_Y : ABS_Y), &d->ay);
    }
    d->map = -1;
    if (pad) {
        d->pad = 1;
        d->map = pad_map_find(id.vendor, id.product);
        for (int k = 0; k < 4; k++)
            if (TEST_BIT(pad_axes[k], abs) && ioctl(fd, EVIOCGABS(pad_axes[k]), &d->pax[k]) == 0)
                d->has_pax[k] = d->pax[k].maximum > d->pax[k].minimum;
    }
    d->keyish = has_key;
    if (grab_mode && !grab_off && has_key)
        ioctl(fd, EVIOCGRAB, 1);
    str_copy(d->label, sizeof d->label, dname);
    LOG("input: %s '%s' %04x:%04x%s st=%d mt=%d btn=%d x %d..%d y %d..%d", path, dname, id.vendor, id.product,
        d->touch ? " (touch screen)" : d->is_abs ? " (absolute pointer)" : d->pad ? " (game pad)" : "", has_st, has_mt,
        has_btn,
        d->ax.minimum, d->ax.maximum, d->ay.minimum, d->ay.maximum);
}

static void dev_close(int i)
{
    LOG("input: %s removed", devs[i].name);
    close(devs[i].fd);
    devs[i] = devs[--ndev];
}

static void scan_dir(void)
{
    DIR *d = opendir("/dev/input");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)))
            dev_open(de->d_name);
        closedir(d);
    }
}

/* /dev/input only exists once the first input device is there (a USB touch
 * screen may enumerate after the player started): watch /dev until then */
static void watch_input_dir(void)
{
    if (ino_fd < 0 || input_wd >= 0)
        return;
    input_wd = inotify_add_watch(ino_fd, "/dev/input", IN_CREATE | IN_ATTRIB);
    if (input_wd >= 0)
        scan_dir();
}

void input_set_grab(int on)
{
    grab_off = !on;
    if (!grab_mode)
        return;
    for (int i = 0; i < ndev; i++)
        if (devs[i].keyish)
            ioctl(devs[i].fd, EVIOCGRAB, on ? 1 : 0);
    LOG("input: keys %s", on ? "grabbed again" : "released for another program");
}

int input_init(int grab)
{
    grab_mode = grab;
    ino_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (ino_fd >= 0)
        inotify_add_watch(ino_fd, "/dev", IN_CREATE);
    watch_input_dir();
    scan_dir();
    return 0;
}

void input_tick(void)
{
    /* safety net for missed hotplug events */
    int64_t now = now_ms();
    if (now < rescan_at)
        return;
    rescan_at = now + 3000;
    watch_input_dir();
    scan_dir();
}

int input_device_count(void)
{
    return ndev;
}

int input_describe(char *buf, size_t n)
{
    int touch = 0, abs_ptr = 0;
    buf[0] = 0;
    for (int i = 0; i < ndev; i++) {
        dev_t_ *d = &devs[i];
        if (!d->is_abs || d->ignored)
            continue;
        if (d->touch)
            touch++;
        else
            abs_ptr++;
        size_t l = strlen(buf);
        if (d->taps)
            snprintf(buf + l, n - l, "%s%d taps, last at %d%% / %d%% (%s%s)", l ? "; " : "", d->taps,
                     d->tap_x * 100 / 65535, d->tap_y * 100 / 65535, d->label, d->touch ? "" : ", pointer");
        else
            snprintf(buf + l, n - l, "%sno taps yet, %ld events received (%s%s)", l ? "; " : "", d->nev, d->label,
                     d->touch ? "" : ", pointer");
    }
    if (!touch && !abs_ptr) { /* list what the Pi does see */
        snprintf(buf, n, "no touch screen detected; input devices: ");
        for (int i = 0; i < ndev; i++) {
            size_t l = strlen(buf);
            snprintf(buf + l, n - l, "%s%s", i ? ", " : "", devs[i].label);
        }
        if (!ndev) {
            size_t l = strlen(buf);
            snprintf(buf + l, n - l, "none");
        }
    }
    return touch + abs_ptr;
}

void input_set_monitor(int on)
{
    monitor = on;
    if (on) {
        scan_dir();
        return;
    }
    for (int i = ndev - 1; i >= 0; i--)
        if (devs[i].ignored) {
            close(devs[i].fd);
            devs[i] = devs[--ndev];
        }
}

int input_list(in_devinfo_t *out, int max)
{
    int n = 0;
    for (int i = 0; i < ndev && n < max; i++) {
        const dev_t_ *d = &devs[i];
        in_devinfo_t *o = &out[n++];
        memset(o, 0, sizeof *o);
        str_copy(o->node, sizeof o->node, d->name);
        str_copy(o->label, sizeof o->label, d->label);
        o->vid = d->vid;
        o->pid = d->pid;
        o->kind = d->ignored ? "not used (no position or keys)"
                  : d->touch ? "touch screen"
                  : d->is_abs ? "absolute pointer"
                  : d->pad    ? "game pad"
                  : "keyboard / mouse";
        o->used_touch = d->is_abs && !d->ignored;
        o->nev = d->nev;
        o->taps = d->taps;
        o->last_type = d->last_type;
        o->last_code = d->last_code;
        o->last_value = d->last_value;
        o->last_ms = d->last_ms;
    }
    /* by node number: event2 before event10 */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && atoi(out[j].node + 5) < atoi(out[j - 1].node + 5); j--) {
            in_devinfo_t t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

const char *input_event_name(int type, int code, char *buf, size_t n)
{
    static const struct {
        int type, code;
        const char *name;
    } names[] = {
        { EV_KEY, BTN_TOUCH, "BTN_TOUCH" },     { EV_KEY, BTN_LEFT, "BTN_LEFT" },
        { EV_KEY, BTN_RIGHT, "BTN_RIGHT" },     { EV_KEY, BTN_TOOL_FINGER, "BTN_TOOL_FINGER" },
        { EV_KEY, BTN_TOOL_PEN, "BTN_TOOL_PEN" }, { EV_KEY, BTN_STYLUS, "BTN_STYLUS" },
        { EV_ABS, ABS_X, "ABS_X" },             { EV_ABS, ABS_Y, "ABS_Y" },
        { EV_ABS, ABS_PRESSURE, "ABS_PRESSURE" }, { EV_ABS, ABS_MT_SLOT, "ABS_MT_SLOT" },
        { EV_ABS, ABS_MT_POSITION_X, "ABS_MT_POSITION_X" }, { EV_ABS, ABS_MT_POSITION_Y, "ABS_MT_POSITION_Y" },
        { EV_ABS, ABS_MT_TRACKING_ID, "ABS_MT_TRACKING_ID" }, { EV_REL, REL_X, "REL_X" },
        { EV_REL, REL_Y, "REL_Y" },             { EV_REL, REL_WHEEL, "REL_WHEEL" },
        { EV_MSC, MSC_SCAN, "MSC_SCAN" },
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (names[i].type == type && names[i].code == code)
            return names[i].name;
    if (type == EV_KEY)
        snprintf(buf, n, "key %d", code);
    else
        snprintf(buf, n, "type %d code %d", type, code);
    return buf;
}

int input_pollfds(struct pollfd *pfd, int max)
{
    int n = 0;
    if (ino_fd >= 0 && n < max) {
        pfd[n].fd = ino_fd;
        pfd[n].events = POLLIN;
        pfd[n].revents = 0;
        n++;
    }
    for (int i = 0; i < ndev && n < max; i++) {
        pfd[n].fd = devs[i].fd;
        pfd[n].events = POLLIN;
        pfd[n].revents = 0;
        n++;
    }
    return n;
}

static int norm(int v, const struct input_absinfo *a)
{
    if (a->maximum <= a->minimum)
        return 0;
    long r = (long)(v - a->minimum) * 65535 / (a->maximum - a->minimum);
    return (int)CLAMP(r, 0, 65535);
}

/* a pad axis as -1 / 0 / 1 (the stick needs more than half of its travel) */
static int pad_axis(const dev_t_ *d, int k, int v)
{
    const struct input_absinfo *a = &d->pax[k];
    if (!d->has_pax[k])
        return 0;
    if (k >= 2) /* hats: -1..1 */
        return v < 0 ? -1 : v > 0 ? 1 : 0;
    long mid = ((long)a->minimum + a->maximum) / 2, half = ((long)a->maximum - a->minimum) / 2;
    if (half <= 0)
        return 0;
    long off = (long)v - mid;
    return off < -half / 2 ? -1 : off > half / 2 ? 1 : 0;
}

/* arrow key presses and releases for the pad's changed directions */
static void pad_dirs(dev_t_ *d, input_cb cb, void *ud)
{
    unsigned now = d->stick_dir | d->hat_dir;
    static const struct {
        unsigned bit;
        int key;
    } m[4] = { { PD_LEFT, KEY_LEFT }, { PD_RIGHT, KEY_RIGHT }, { PD_UP, KEY_UP }, { PD_DOWN, KEY_DOWN } };
    for (int k = 0; k < 4; k++) {
        if ((now ^ d->dir) & m[k].bit) {
            in_event_t o = { .type = IE_KEY, .code = m[k].key, .value = (now & m[k].bit) ? 1 : 0, .pad = 1 };
            cb(&o, ud);
        }
    }
    d->dir = now;
}

static void read_dev(int i, input_cb cb, void *ud)
{
    dev_t_ *d = &devs[i];
    raw_event_t ev[64];
    for (;;) {
        ssize_t r = read(d->fd, ev, sizeof ev);
        if (r < 0) {
            if (errno == EAGAIN || errno == EINTR)
                return;
            dev_close(i); /* ENODEV: unplugged */
            return;
        }
        if (r == 0)
            return;
        int n = (int)(r / (ssize_t)sizeof ev[0]);
        for (int k = 0; k < n; k++) {
            raw_event_t *e = &ev[k];
            d->nev++;
            if (e->type != EV_SYN) {
                d->last_type = e->type;
                d->last_code = e->code;
                d->last_value = e->value;
                d->last_ms = now_ms();
            }
            if (d->ignored)
                continue;
            if (d->is_abs && d->nev <= 60) /* first touches, verbatim, for the report */
                LOG("input: %s ev %ld: type %d code %d value %d", d->name, d->nev, e->type, e->code, e->value);
            in_event_t o;
            memset(&o, 0, sizeof o);
            if (e->type == EV_KEY) {
                int tool = d->tool_btn && (e->code == BTN_TOOL_FINGER || e->code == BTN_TOOL_PEN);
                if (e->code == BTN_LEFT || e->code == BTN_RIGHT || e->code == BTN_MIDDLE ||
                    e->code == BTN_TOUCH || tool) {
                    o.type = IE_BUTTON;
                    o.code = e->code == BTN_TOUCH || tool ? BTN_LEFT : e->code;
                    o.value = e->value ? 1 : 0;
                    o.touch = d->touch;
                    if (d->nbtn < 4) { /* delivered with the frame, see SYN_REPORT */
                        d->btn_code[d->nbtn] = o.code;
                        d->btn_val[d->nbtn] = o.value;
                        d->nbtn++;
                    }
                    continue;
                } else {
                    o.type = IE_KEY;
                    o.code = e->code;
                    o.value = e->value;
                    o.pad = d->pad;
                    if (d->pad && e->code >= BTN_MISC) {
                        pad_last = (int)(d - devs);
                        if (!pad_capture && d->map >= 0 && d->map < npad_maps) {
                            /* the user's layout: what this pad sends -> the standard button */
                            o.pad = 2;
                            for (int r = 0; r < PAD_ROLES; r++)
                                if (pad_maps[d->map].code[r] == e->code) {
                                    o.code = pad_canon[r];
                                    break;
                                }
                        }
                    }
                }
                cb(&o, ud);
            } else if (e->type == EV_REL) {
                if (e->code == REL_X)
                    d->rdx += e->value;
                else if (e->code == REL_Y)
                    d->rdy += e->value;
                else if (e->code == REL_WHEEL) {
                    o.type = IE_WHEEL;
                    o.value = e->value;
                    cb(&o, ud);
                }
            } else if (e->type == EV_ABS && d->pad) {
                for (int k = 0; k < 4; k++) {
                    if (e->code != pad_axes[k])
                        continue;
                    int v = pad_axis(d, k, e->value);
                    unsigned *dir = k < 2 ? &d->stick_dir : &d->hat_dir;
                    unsigned neg = (k & 1) ? PD_UP : PD_LEFT, pos = (k & 1) ? PD_DOWN : PD_RIGHT;
                    *dir = (*dir & ~(neg | pos)) | (v < 0 ? neg : v > 0 ? pos : 0);
                    pad_dirs(d, cb, ud);
                }
            } else if (e->type == EV_ABS && d->is_abs) {
                if (!d->mt && e->code == ABS_X) {
                    d->absx = norm(e->value, &d->ax);
                    d->abs_dirty = 1;
                } else if (!d->mt && e->code == ABS_Y) {
                    d->absy = norm(e->value, &d->ay);
                    d->abs_dirty = 1;
                } else if (d->mt && e->code == ABS_MT_SLOT) {
                    d->slot = e->value;
                } else if (d->mt && d->slot == d->first && e->code == ABS_MT_POSITION_X) {
                    d->absx = norm(e->value, &d->ax);
                    d->abs_dirty = 1;
                } else if (d->mt && d->slot == d->first && e->code == ABS_MT_POSITION_Y) {
                    d->absy = norm(e->value, &d->ay);
                    d->abs_dirty = 1;
                } else if (d->mt && !d->has_btn && e->code == ABS_MT_TRACKING_ID) {
                    /* the finger that came first leads, whatever slot it got */
                    if (!d->proto_a && e->value >= 0 && !d->mt_down && d->mt_pending != 1)
                        d->first = d->slot;
                    if (d->slot != d->first)
                        continue;
                    d->mt_pending = e->value >= 0 ? 1 : 0; /* first finger down / up */
                }
            } else if (e->type == EV_SYN && e->code == SYN_MT_REPORT) {
                if (d->proto_a)
                    d->slot++;
            } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
                if (d->proto_a)
                    d->slot = 0;
                if (d->rdx || d->rdy) {
                    o.type = IE_MOVE;
                    o.dx = d->rdx;
                    o.dy = d->rdy;
                    d->rdx = d->rdy = 0;
                    cb(&o, ud);
                }
                if (d->abs_dirty) {
                    o.type = IE_ABS;
                    o.ax = d->absx;
                    o.ay = d->absy;
                    o.touch = d->touch;
                    d->abs_dirty = 0;
                    cb(&o, ud);
                }
                for (int b = 0; b < d->nbtn; b++) {
                    if (d->is_abs && d->btn_code[b] == BTN_LEFT && d->btn_val[b]) {
                        d->taps++;
                        d->tap_x = d->absx;
                        d->tap_y = d->absy;
                        if (d->taps <= 3)
                            LOG("input: %s tap %d at %d,%d (of 65535)", d->name, d->taps, d->absx, d->absy);
                    }
                    in_event_t be = { .type = IE_BUTTON, .code = d->btn_code[b], .value = d->btn_val[b],
                                      .touch = d->touch };
                    cb(&be, ud);
                }
                d->nbtn = 0;
                if (d->mt_pending == 1 && d->mt_down == 0) {
                    d->taps++;
                    d->tap_x = d->absx;
                    d->tap_y = d->absy;
                }
                if (d->mt_pending >= 0 && d->mt_pending != d->mt_down) {
                    in_event_t b = { .type = IE_BUTTON, .code = BTN_LEFT, .value = d->mt_pending,
                                     .touch = 1 };
                    d->mt_down = d->mt_pending;
                    cb(&b, ud);
                }
                d->mt_pending = -1;
            }
        }
    }
}

void input_dispatch(const struct pollfd *pfd, int n, input_cb cb, void *ud)
{
    for (int k = 0; k < n; k++) {
        if (!pfd[k].revents)
            continue;
        if (pfd[k].fd == ino_fd) {
            char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
            ssize_t r;
            while ((r = read(ino_fd, buf, sizeof buf)) > 0) {
                for (char *p = buf; p < buf + r;) {
                    struct inotify_event *ie = (struct inotify_event *)p;
                    if (ie->wd == input_wd && ie->len)
                        dev_open(ie->name);
                    else if (ie->len && !strcmp(ie->name, "input"))
                        watch_input_dir();
                    p += sizeof *ie + ie->len;
                }
            }
            continue;
        }
        for (int i = 0; i < ndev; i++)
            if (devs[i].fd == pfd[k].fd) {
                read_dev(i, cb, ud);
                break;
            }
    }
}

/* ---------------- game pad button layouts ---------------- */

static void pad_maps_apply(void)
{
    for (int i = 0; i < ndev; i++)
        if (devs[i].pad)
            devs[i].map = pad_map_find(devs[i].vid, devs[i].pid);
}

static void pad_maps_save(void)
{
    if (!pad_file[0])
        return;
    char tmp[540];
    snprintf(tmp, sizeof tmp, "%s.tmp", pad_file);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fputs("# BSPlayer game pad button layouts: vendor:product, then what the pad sends for\n"
          "# A B X Y L R Select Start (0 = standard), then its name\n", f);
    for (int i = 0; i < npad_maps; i++) {
        fprintf(f, "%04x:%04x", pad_maps[i].vid, pad_maps[i].pid);
        for (int r = 0; r < PAD_ROLES; r++)
            fprintf(f, " %d", pad_maps[i].code[r]);
        fprintf(f, " %s\n", pad_maps[i].name);
    }
    if (fclose(f) == 0)
        rename(tmp, pad_file);
}

void input_pads_file(const char *path)
{
    str_copy(pad_file, sizeof pad_file, path ? path : "");
    npad_maps = 0;
    FILE *f = pad_file[0] ? fopen(pad_file, "r") : NULL;
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f) && npad_maps < MAX_PAD_MAPS) {
            unsigned vid, pid;
            int c[PAD_ROLES], used = 0;
            if (sscanf(line, "%x:%x %d %d %d %d %d %d %d %d %n", &vid, &pid, &c[0], &c[1], &c[2], &c[3], &c[4], &c[5],
                       &c[6], &c[7], &used) < 10)
                continue;
            int ok = 1;
            for (int r = 0; r < PAD_ROLES; r++)
                ok &= c[r] == 0 || (c[r] >= BTN_MISC && c[r] < KEY_MAX);
            if (!ok || pad_map_find(vid, pid) >= 0)
                continue;
            pad_maps[npad_maps].vid = vid;
            pad_maps[npad_maps].pid = pid;
            memcpy(pad_maps[npad_maps].code, c, sizeof c);
            line[strcspn(line, "\r\n")] = 0;
            str_copy(pad_maps[npad_maps].name, sizeof pad_maps[0].name, used ? line + used : "");
            npad_maps++;
        }
        fclose(f);
    }
    pad_maps_apply();
}

void input_pad_capture(int on)
{
    pad_capture = on;
    if (on)
        pad_last = -1;
}

int input_pad_info(int idx, char *name, size_t n, unsigned *vid, unsigned *pid, int *mapped)
{
    for (int i = 0; i < ndev; i++) {
        if (!devs[i].pad || devs[i].ignored || idx-- > 0)
            continue;
        if (name)
            str_copy(name, n, devs[i].label);
        if (vid)
            *vid = devs[i].vid;
        if (pid)
            *pid = devs[i].pid;
        if (mapped)
            *mapped = devs[i].map >= 0;
        return 0;
    }
    return -1;
}

int input_pad_last(void)
{
    if (pad_last < 0 || pad_last >= ndev || !devs[pad_last].pad)
        return -1;
    int idx = 0;
    for (int i = 0; i < pad_last; i++)
        idx += devs[i].pad && !devs[i].ignored;
    return idx;
}

void input_pad_set_map(unsigned vid, unsigned pid, const char *name, const int *codes)
{
    int i = pad_map_find(vid, pid);
    if (!codes) {
        if (i < 0)
            return;
        memmove(&pad_maps[i], &pad_maps[i + 1], (size_t)(npad_maps - i - 1) * sizeof pad_maps[0]);
        npad_maps--;
    } else {
        if (i < 0) {
            if (npad_maps >= MAX_PAD_MAPS) /* forget the oldest */
                memmove(&pad_maps[0], &pad_maps[1], (size_t)(--npad_maps) * sizeof pad_maps[0]);
            i = npad_maps++;
        }
        pad_maps[i].vid = vid;
        pad_maps[i].pid = pid;
        str_copy(pad_maps[i].name, sizeof pad_maps[i].name, name ? name : "");
        memcpy(pad_maps[i].code, codes, sizeof pad_maps[i].code);
    }
    pad_maps_apply();
    pad_maps_save();
}
