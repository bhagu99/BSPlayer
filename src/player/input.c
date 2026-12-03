/* input.c - evdev keyboards, mice and touch panels with hotplug (inotify) */
#include "input.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MAX_DEV 16
#define NBITS(x) ((((x) - 1) / (8 * sizeof(long))) + 1)
#define TEST_BIT(bit, arr) ((arr[(bit) / (8 * sizeof(long))] >> ((bit) % (8 * sizeof(long)))) & 1)

typedef struct {
    int fd;
    char name[32];
    char label[64]; /* device name reported by the driver */
    int is_abs;
    int touch;   /* touch screen (vs. graphics tablet/absolute mouse) */
    int mt;      /* only multi-touch axes: track slot 0 */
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
} dev_t_;

static dev_t_ devs[MAX_DEV];
static int ndev;
static int ino_fd = -1;
static int input_wd = -1; /* watch on /dev/input (it may appear later) */
static int grab_mode;
static int64_t rescan_at;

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
    int has_key = TEST_BIT(EV_KEY, ev);
    int has_rel = TEST_BIT(EV_REL, ev);
    int has_st = TEST_BIT(ABS_X, abs) && TEST_BIT(ABS_Y, abs);
    int has_mt = TEST_BIT(ABS_MT_POSITION_X, abs) && TEST_BIT(ABS_MT_POSITION_Y, abs);
    int has_btn = TEST_BIT(BTN_TOUCH, keys) || TEST_BIT(BTN_LEFT, keys);
    int pointer_abs = TEST_BIT(EV_ABS, ev) && (has_st || has_mt) && (has_btn || has_mt);
    char dname[128] = "?";
    ioctl(fd, EVIOCGNAME(sizeof dname), dname);
    if (!has_key && !has_rel && !pointer_abs) {
        static char logged[MAX_DEV][32]; /* the rescan reopens these: log each once */
        static int nlogged;
        for (int i = 0; i < nlogged; i++)
            if (!strcmp(logged[i], name)) {
                close(fd);
                return;
            }
        if (nlogged < MAX_DEV)
            str_copy(logged[nlogged++], sizeof logged[0], name);
        LOG("input: %s '%s' ignored (abs=%d st=%d mt=%d btn=%d)", path, dname, TEST_BIT(EV_ABS, ev), has_st,
            has_mt, has_btn);
        close(fd);
        return;
    }
    dev_t_ *d = &devs[ndev++];
    memset(d, 0, sizeof *d);
    d->fd = fd;
    str_copy(d->name, sizeof d->name, name);
    if (pointer_abs) {
        d->is_abs = 1;
        d->mt = !has_st;
        d->has_btn = has_btn;
        d->touch = TEST_BIT(BTN_TOUCH, keys) || has_mt;
        d->mt_pending = -1;
        ioctl(fd, EVIOCGABS(d->mt ? ABS_MT_POSITION_X : ABS_X), &d->ax);
        ioctl(fd, EVIOCGABS(d->mt ? ABS_MT_POSITION_Y : ABS_Y), &d->ay);
    }
    if (grab_mode && has_key)
        ioctl(fd, EVIOCGRAB, 1);
    str_copy(d->label, sizeof d->label, dname);
    struct input_id id;
    memset(&id, 0, sizeof id);
    ioctl(fd, EVIOCGID, &id);
    LOG("input: %s '%s' %04x:%04x%s st=%d mt=%d btn=%d x %d..%d y %d..%d", path, dname, id.vendor, id.product,
        d->touch ? " (touch screen)" : d->is_abs ? " (absolute pointer)" : "", has_st, has_mt, has_btn,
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
        if (!d->is_abs)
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

static void read_dev(int i, input_cb cb, void *ud)
{
    dev_t_ *d = &devs[i];
    struct input_event ev[64];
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
            struct input_event *e = &ev[k];
            d->nev++;
            if (d->is_abs && d->nev <= 60) /* first touches, verbatim, for the report */
                LOG("input: %s ev %ld: type %d code %d value %d", d->name, d->nev, e->type, e->code, e->value);
            in_event_t o;
            memset(&o, 0, sizeof o);
            if (e->type == EV_KEY) {
                if (e->code == BTN_LEFT || e->code == BTN_RIGHT || e->code == BTN_MIDDLE ||
                    e->code == BTN_TOUCH) {
                    o.type = IE_BUTTON;
                    o.code = e->code == BTN_TOUCH ? BTN_LEFT : e->code;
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
            } else if (e->type == EV_ABS && d->is_abs) {
                if (!d->mt && e->code == ABS_X) {
                    d->absx = norm(e->value, &d->ax);
                    d->abs_dirty = 1;
                } else if (!d->mt && e->code == ABS_Y) {
                    d->absy = norm(e->value, &d->ay);
                    d->abs_dirty = 1;
                } else if (d->mt && e->code == ABS_MT_SLOT) {
                    d->slot = e->value;
                } else if (d->mt && d->slot == 0 && e->code == ABS_MT_POSITION_X) {
                    d->absx = norm(e->value, &d->ax);
                    d->abs_dirty = 1;
                } else if (d->mt && d->slot == 0 && e->code == ABS_MT_POSITION_Y) {
                    d->absy = norm(e->value, &d->ay);
                    d->abs_dirty = 1;
                } else if (d->mt && !d->has_btn && d->slot == 0 && e->code == ABS_MT_TRACKING_ID) {
                    d->mt_pending = e->value >= 0 ? 1 : 0; /* first finger down / up */
                }
            } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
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
