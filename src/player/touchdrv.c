/* touchdrv.c - see touchdrv.h */
#include "touchdrv.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* hid-multitouch device classes (drivers/hid/hid-multitouch.c) */
#define MT_CLS_DEFAULT 0x0001
#define MT_CLS_WIN_8 0x0012
#define MT_CLS_EGALAX 0x0103

static char sysroot[256]; /* "" or the fake tree of TM_SYSFS */
static int fake;
static char save_path[600];

static struct {
    unsigned vid, pid;
    int choice;
} saved[16];
static int nsaved;

/* hid-multitouch keeps the first new_id of a device until the next boot */
static struct {
    unsigned vid, pid, cls;
} mt_ids[16];
static int nmt_ids;

/* what to do once the HID device of an interface appears (after usbtouchscreen let go) */
static struct {
    unsigned vid, pid;
    int choice;
    int64_t until;
} want;

/* saved choices applied automatically: at most twice per controller instance */
static struct {
    char key[80];
    int tries;
} applied[16];
static int napplied;

static const char *const names[TD_COUNT] = {
    "Automatic", "Multitouch", "Multitouch (Windows 8)", "Multitouch (eGalax)", "Generic HID", "eGalax USB",
};
static const char *const helps[TD_COUNT] = {
    "the driver Linux picks by itself",
    "hid-multitouch: most HDMI touch screens",
    "hid-multitouch in Windows 8 mode: newer controllers",
    "hid-multitouch with eGalax settings",
    "hid-generic: single touch, like a mouse that jumps",
    "usbtouchscreen: older eGalax / Waveshare controllers",
};

const char *touchdrv_choice_name(int c)
{
    return c >= 0 && c < TD_COUNT ? names[c] : "?";
}

const char *touchdrv_choice_help(int c)
{
    return c >= 0 && c < TD_COUNT ? helps[c] : "";
}

static int family(int c)
{
    return c == TD_MT_WIN8 || c == TD_MT_EGALAX ? TD_MULTITOUCH : c;
}

int touchdrv_choice_of_driver(const char *driver)
{
    if (!strcmp(driver, "hid-multitouch"))
        return TD_MULTITOUCH;
    if (!strcmp(driver, "hid-generic"))
        return TD_GENERIC;
    if (!strcmp(driver, "usbtouchscreen"))
        return TD_USBTOUCH;
    return TD_AUTO;
}

static void spath(char *out, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void spath(char *out, size_t n, const char *fmt, ...)
{
    char rel[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(rel, sizeof rel, fmt, ap);
    va_end(ap);
    snprintf(out, n, "%s%s", sysroot, rel);
}

static void rd(const char *path, char *buf, size_t n)
{
    if (read_small_file(path, buf, n) < 0)
        buf[0] = 0;
    buf[strcspn(buf, "\r\n")] = 0;
}

/* the name of the driver a sysfs device is bound to ("none") */
static void driver_of(const char *dev, char *out, size_t n)
{
    char p[700], t[512];
    snprintf(p, sizeof p, "%s/driver", dev);
    ssize_t r = readlink(p, t, sizeof t - 1);
    if (r <= 0) {
        str_copy(out, n, "none");
        return;
    }
    t[r] = 0;
    str_copy(out, n, path_basename(t));
}

/* write one value to a sysfs file (relative to the root); 0 or -errno */
static int sysw(const char *rel, const char *val)
{
    char p[700];
    snprintf(p, sizeof p, "%s%s", sysroot, rel);
    int fd = open(p, O_WRONLY | O_CLOEXEC | (fake ? O_APPEND | O_CREAT : 0), 0644);
    int err = 0;
    if (fd < 0) {
        err = errno;
    } else {
        if (write(fd, val, strlen(val)) < 0 || (fake && write(fd, "\n", 1) < 0))
            err = errno;
        close(fd);
    }
    LOG("touch: write %s \"%s\": %s", rel, val, err ? strerror(err) : "ok");
    if (fake)
        printf("write %s %s%s%s\n", rel, val, err ? " FAILED " : "", err ? strerror(err) : "");
    return -err;
}

static int is_hid_name(const char *s)
{
    unsigned a, b, c, d;
    return strlen(s) == 19 && sscanf(s, "%4x:%4x:%4x.%4x", &a, &b, &c, &d) == 4;
}

/* "event3 event4": the input nodes under DIR/input/input* */
static void events_of(const char *dir, char *out, size_t n)
{
    char p[700];
    snprintf(p, sizeof p, "%s/input", dir);
    DIR *d = opendir(p);
    if (!d)
        return;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (strncmp(de->d_name, "input", 5) != 0)
            continue;
        char q[800];
        snprintf(q, sizeof q, "%s/%s", p, de->d_name);
        DIR *e = opendir(q);
        if (!e)
            continue;
        struct dirent *ee;
        while ((ee = readdir(e))) {
            if (strncmp(ee->d_name, "event", 5) != 0)
                continue;
            size_t l = strlen(out);
            snprintf(out + l, n - l, "%s%s", l ? " " : "", ee->d_name);
        }
        closedir(e);
    }
    closedir(d);
}

/* does the HID report descriptor declare the digitizer usage page (touch screens, pens)? */
static int is_digitizer(const char *hiddir)
{
    char p[700];
    snprintf(p, sizeof p, "%s/report_descriptor", hiddir);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    unsigned char b[4096];
    ssize_t r = read(fd, b, sizeof b);
    close(fd);
    for (ssize_t i = 0; i + 1 < r; i++)
        if ((b[i] == 0x05 && b[i + 1] == 0x0D) || (i + 2 < r && b[i] == 0x06 && b[i + 1] == 0x0D && b[i + 2] == 0x00))
            return 1;
    return 0;
}

static int saved_choice(unsigned vid, unsigned pid)
{
    for (int i = 0; i < nsaved; i++)
        if (saved[i].vid == vid && saved[i].pid == pid)
            return saved[i].choice;
    return TD_AUTO;
}

static int scan_one(const char *ifname, tdev_t *t)
{
    char dir[600], v[128];
    spath(dir, sizeof dir, "/sys/bus/usb/devices/%s", ifname);
    char ifdrv[32];
    driver_of(dir, ifdrv, sizeof ifdrv);
    char p[700];
    snprintf(p, sizeof p, "%s/bInterfaceClass", dir);
    rd(p, v, sizeof v);
    if (strcmp(v, "03") != 0 && strcmp(ifdrv, "usbtouchscreen") != 0)
        return 0; /* not HID */
    memset(t, 0, sizeof *t);
    str_copy(t->iface, sizeof t->iface, ifname);
    char devname[32];
    str_copy(devname, sizeof devname, ifname);
    devname[strcspn(devname, ":")] = 0;
    char ddir[600];
    spath(ddir, sizeof ddir, "/sys/bus/usb/devices/%s", devname);
    snprintf(p, sizeof p, "%s/idVendor", ddir);
    rd(p, v, sizeof v);
    t->vid = (unsigned)strtoul(v, NULL, 16);
    snprintf(p, sizeof p, "%s/idProduct", ddir);
    rd(p, v, sizeof v);
    t->pid = (unsigned)strtoul(v, NULL, 16);
    char man[64], prod[64];
    snprintf(p, sizeof p, "%s/manufacturer", ddir);
    rd(p, man, sizeof man);
    snprintf(p, sizeof p, "%s/product", ddir);
    rd(p, prod, sizeof prod);
    if (man[0] && prod[0] && !strstr(prod, man))
        snprintf(t->name, sizeof t->name, "%s %s", man, prod);
    else
        str_copy(t->name, sizeof t->name, prod[0] ? prod : man[0] ? man : "USB device");
    str_copy(t->driver, sizeof t->driver, ifdrv);
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)))
            if (is_hid_name(de->d_name)) {
                str_copy(t->hid, sizeof t->hid, de->d_name);
                break;
            }
        closedir(d);
    }
    if (t->hid[0] && strcmp(ifdrv, "usbtouchscreen") != 0) {
        char hdir[700];
        snprintf(hdir, sizeof hdir, "%s/%s", dir, t->hid);
        driver_of(hdir, t->driver, sizeof t->driver);
        t->digitizer = is_digitizer(hdir);
        events_of(hdir, t->events, sizeof t->events);
    } else {
        events_of(dir, t->events, sizeof t->events);
        if (!strcmp(ifdrv, "usbtouchscreen"))
            t->digitizer = 1;
    }
    t->saved = saved_choice(t->vid, t->pid);
    return 1;
}

int touchdrv_scan(tdev_t *out, int max)
{
    char dir[600];
    spath(dir, sizeof dir, "/sys/bus/usb/devices");
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    tdev_t all[32];
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d)) && n < 32)
        if (strchr(de->d_name, ':') && scan_one(de->d_name, &all[n]))
            n++;
    closedir(d);
    /* touch controllers first, then by name: stable while the list is shown */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0; j--) {
            tdev_t *a = &all[j - 1], *b = &all[j];
            int swap = b->digitizer != a->digitizer ? b->digitizer > a->digitizer : strcmp(b->iface, a->iface) < 0;
            if (!swap)
                break;
            tdev_t t = *a;
            *a = *b;
            *b = t;
        }
    int k = MIN(n, max);
    memcpy(out, all, (size_t)k * sizeof *out);
    return k;
}

static void save_choices(void)
{
    if (!save_path[0])
        return;
    strbuf_t sb = { 0 };
    sb_printf(&sb, "# USB touch controller drivers chosen in Settings > Touch screen test\n");
    for (int i = 0; i < nsaved; i++)
        sb_printf(&sb, "%04x:%04x %d\n", saved[i].vid, saved[i].pid, saved[i].choice);
    if (write_file_atomic(save_path, sb.data ? sb.data : "", sb.len) < 0)
        LOG("touch: cannot save %s: %s", save_path, strerror(errno));
    sb_free(&sb);
}

static void remember(unsigned vid, unsigned pid, int choice)
{
    int i = 0;
    while (i < nsaved && !(saved[i].vid == vid && saved[i].pid == pid))
        i++;
    if (choice == TD_AUTO) {
        if (i < nsaved)
            saved[i] = saved[--nsaved];
    } else {
        if (i == nsaved) {
            if (nsaved >= (int)ARRAY_LEN(saved))
                return;
            nsaved++;
        }
        saved[i].vid = vid;
        saved[i].pid = pid;
        saved[i].choice = choice;
    }
    save_choices();
}

void touchdrv_keep(unsigned vid, unsigned pid, int choice)
{
    remember(vid, pid, choice);
}

void touchdrv_init(const char *data_dir)
{
    const char *fs = getenv("TM_SYSFS");
    fake = fs && *fs;
    str_copy(sysroot, sizeof sysroot, fake ? fs : "");
    nsaved = 0;
    save_path[0] = 0;
    if (!data_dir)
        return;
    snprintf(save_path, sizeof save_path, "%s/touch-drivers.txt", data_dir);
    FILE *f = fopen(save_path, "r");
    if (!f)
        return;
    char line[128];
    while (fgets(line, sizeof line, f) && nsaved < (int)ARRAY_LEN(saved)) {
        unsigned vid, pid;
        int c;
        if (line[0] != '#' && sscanf(line, "%x:%x %d", &vid, &pid, &c) == 3 && c > TD_AUTO && c < TD_COUNT) {
            saved[nsaved].vid = vid;
            saved[nsaved].pid = pid;
            saved[nsaved].choice = c;
            nsaved++;
            LOG("touch: %04x:%04x uses %s (saved)", vid, pid, names[c]);
        }
    }
    fclose(f);
}

/* the driver bound to the HID device / the interface right now */
static void current(const tdev_t *d, char *hid_drv, size_t n1, char *if_drv, size_t n2)
{
    char p[600];
    spath(p, sizeof p, "/sys/bus/usb/devices/%s", d->iface);
    driver_of(p, if_drv, n2);
    if (d->hid[0]) {
        char h[700];
        snprintf(h, sizeof h, "%s/%s", p, d->hid);
        driver_of(h, hid_drv, n1);
    } else {
        str_copy(hid_drv, n1, "none");
    }
}

int touchdrv_set(const tdev_t *d, int choice, int keep, char *msg, size_t n)
{
    msg[0] = 0;
    if (choice < 0 || choice >= TD_COUNT) {
        snprintf(msg, n, "unknown driver choice");
        return -1;
    }
    char hd[32], id_[32];
    current(d, hd, sizeof hd, id_, sizeof id_);
    char usbid[24];
    snprintf(usbid, sizeof usbid, "%04x %04x", d->vid, d->pid);
    LOG("touch: %04x:%04x %s (%s, %s): trying %s", d->vid, d->pid, d->iface, id_, hd, names[choice]);
    if (keep)
        remember(d->vid, d->pid, choice);

    /* off usbtouchscreen first: the interface goes back to usbhid, a new HID device appears */
    if (!strcmp(id_, "usbtouchscreen") && choice != TD_USBTOUCH) {
        sysw("/sys/bus/usb/drivers/usbtouchscreen/unbind", d->iface);
        sysw("/sys/bus/usb/drivers/usbtouchscreen/remove_id", usbid);
        sysw("/sys/bus/usb/drivers/usbhid/bind", d->iface);
        want.vid = d->vid;
        want.pid = d->pid;
        want.choice = choice;
        want.until = now_ms() + 10000;
        snprintf(msg, n, "Back on the USB HID driver; %s follows when the controller reappears", names[choice]);
        return 0;
    }
    char rel[200];
    switch (choice) {
    case TD_USBTOUCH: {
        if (!fake && system("modprobe -q usbtouchscreen") != 0)
            LOG("touch: modprobe usbtouchscreen failed");
        if (strcmp(id_, "none") != 0 && strcmp(id_, "usbtouchscreen") != 0) {
            snprintf(rel, sizeof rel, "/sys/bus/usb/drivers/%s/unbind", id_);
            sysw(rel, d->iface);
        }
        sysw("/sys/bus/usb/drivers/usbtouchscreen/new_id", usbid); /* binds the free interface */
        current(d, hd, sizeof hd, id_, sizeof id_);
        if (!fake && strcmp(id_, "usbtouchscreen") != 0) {
            sysw("/sys/bus/usb/drivers/usbtouchscreen/bind", d->iface);
            current(d, hd, sizeof hd, id_, sizeof id_);
        }
        if (!fake && strcmp(id_, "usbtouchscreen") != 0) {
            sysw("/sys/bus/usb/drivers/usbhid/bind", d->iface); /* do not leave it without a driver */
            snprintf(msg, n, "usbtouchscreen did not accept %04x:%04x; it is back on the USB HID driver", d->vid,
                     d->pid);
            return -1;
        }
        break;
    }
    case TD_MULTITOUCH: case TD_MT_WIN8: case TD_MT_EGALAX: {
        if (!d->hid[0]) {
            snprintf(msg, n, "%04x:%04x has no HID device yet: try again in a moment", d->vid, d->pid);
            return -1;
        }
        unsigned cls = choice == TD_MT_WIN8 ? MT_CLS_WIN_8 : choice == TD_MT_EGALAX ? MT_CLS_EGALAX : MT_CLS_DEFAULT;
        if (strcmp(hd, "none") != 0) {
            snprintf(rel, sizeof rel, "/sys/bus/hid/drivers/%s/unbind", hd);
            sysw(rel, d->hid);
        }
        int k = 0;
        while (k < nmt_ids && !(mt_ids[k].vid == d->vid && mt_ids[k].pid == d->pid))
            k++;
        int class_note = 0;
        if (k == nmt_ids) {
            char v[48];
            snprintf(v, sizeof v, "3 %x %x %x", d->vid, d->pid, cls);
            sysw("/sys/bus/hid/drivers/hid-multitouch/new_id", v); /* binds the free device */
            if (nmt_ids < (int)ARRAY_LEN(mt_ids)) {
                mt_ids[nmt_ids].vid = d->vid;
                mt_ids[nmt_ids].pid = d->pid;
                mt_ids[nmt_ids].cls = cls;
                nmt_ids++;
            }
        } else {
            class_note = mt_ids[k].cls != cls;
        }
        current(d, hd, sizeof hd, id_, sizeof id_);
        if (fake || strcmp(hd, "hid-multitouch") != 0)
            sysw("/sys/bus/hid/drivers/hid-multitouch/bind", d->hid);
        if (class_note) {
            snprintf(msg, n, "Multitouch again, with the settings of the first try: other settings need a restart%s",
                     keep ? " (saved)" : "");
            return 0;
        }
        break;
    }
    case TD_GENERIC:
        if (!d->hid[0]) {
            snprintf(msg, n, "%04x:%04x has no HID device yet: try again in a moment", d->vid, d->pid);
            return -1;
        }
        if (strcmp(hd, "none") != 0) {
            snprintf(rel, sizeof rel, "/sys/bus/hid/drivers/%s/unbind", hd);
            sysw(rel, d->hid);
        }
        /* hid-generic steps back when a special driver matches; for this one bind it does not */
        sysw("/sys/module/hid/parameters/ignore_special_drivers", "1");
        sysw("/sys/bus/hid/drivers/hid-generic/bind", d->hid);
        sysw("/sys/module/hid/parameters/ignore_special_drivers", "0");
        break;
    case TD_AUTO:
        if (d->hid[0]) {
            if (strcmp(hd, "none") != 0) {
                snprintf(rel, sizeof rel, "/sys/bus/hid/drivers/%s/unbind", hd);
                sysw(rel, d->hid);
            }
            sysw("/sys/bus/hid/drivers_probe", d->hid);
        } else {
            sysw("/sys/bus/usb/drivers_probe", d->iface);
        }
        break;
    }
    if (fake) {
        snprintf(msg, n, "%s requested", names[choice]);
        return 0;
    }
    current(d, hd, sizeof hd, id_, sizeof id_);
    const char *now = !strcmp(id_, "usbtouchscreen") ? id_ : hd;
    if (choice != TD_AUTO && family(touchdrv_choice_of_driver(now)) != family(choice)) {
        snprintf(msg, n, "%s did not take %04x:%04x (now: %s)", names[choice], d->vid, d->pid, now);
        return -1;
    }
    snprintf(msg, n, "%04x:%04x now uses %s%s", d->vid, d->pid, now, keep ? " (saved)" : "");
    return 0;
}

void touchdrv_tick(void)
{
    if (!nsaved && !want.until)
        return;
    tdev_t t[TD_MAX];
    int n = touchdrv_scan(t, TD_MAX);
    int64_t now = now_ms();
    for (int i = 0; i < n; i++) {
        int c = t[i].saved;
        if (want.until && now < want.until && t[i].vid == want.vid && t[i].pid == want.pid && t[i].hid[0]) {
            c = want.choice;
            want.until = 0;
            if (c == TD_AUTO)
                continue;
        } else if (c == TD_AUTO || family(touchdrv_choice_of_driver(t[i].driver)) == family(c)) {
            continue;
        } else {
            char key[80];
            snprintf(key, sizeof key, "%s/%s", t[i].iface, t[i].hid);
            int k = 0;
            while (k < napplied && strcmp(applied[k].key, key))
                k++;
            if (k == napplied) {
                if (napplied >= (int)ARRAY_LEN(applied))
                    napplied = 0;
                k = napplied++;
                str_copy(applied[k].key, sizeof applied[k].key, key);
                applied[k].tries = 0;
            }
            if (applied[k].tries++ >= 2)
                continue;
        }
        char msg[200];
        touchdrv_set(&t[i], c, 0, msg, sizeof msg);
        LOG("touch: saved choice: %s", msg);
    }
    if (want.until && now >= want.until)
        want.until = 0;
}

int touchdrv_selftest(void)
{
    if (!fake) {
        printf("touch: set TM_SYSFS to a fake sysfs tree\n");
        return 1;
    }
    tdev_t t[TD_MAX];
    int n = touchdrv_scan(t, TD_MAX);
    printf("touch: %d USB HID interface(s)\n", n);
    for (int i = 0; i < n; i++)
        printf("touch: %s %04x:%04x \"%s\" driver %s, %s, inputs [%s], hid %s\n", t[i].iface, t[i].vid, t[i].pid,
               t[i].name, t[i].driver, t[i].digitizer ? "touch controller" : "other HID", t[i].events,
               t[i].hid[0] ? t[i].hid : "-");
    if (!n || !t[0].digitizer)
        return 1;
    for (int c = 0; c < TD_COUNT; c++) {
        char msg[200];
        printf("touch: -> %s\n", names[c]);
        int r = touchdrv_set(&t[0], c, c == TD_GENERIC, msg, sizeof msg);
        printf("touch: %s: %s\n", r ? "FAILED" : "ok", msg);
        if (r)
            return 1;
    }
    printf("touch: saved file:\n");
    char buf[512];
    if (read_small_file(save_path, buf, sizeof buf) > 0)
        fputs(buf, stdout);
    return 0;
}
