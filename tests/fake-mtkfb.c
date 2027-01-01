/* fake-mtkfb.c - the UbiSlate 7DC Star's screen and touch panel for a PC
 * (LD_PRELOAD): the player's real display and input code runs against
 *   /dev/fb0           like MediaTek's mtkfb after a recovery boot: 800x480,
 *                      3 buffers, 32 bpp, showing the second one (yoffset 480);
 *                      with FAKE_MTKFB_16=1 as after a normal boot, 16 bpp
 *   /dev/input/event0  like mtk-tpd: announces ABS_X/ABS_Y, sends only
 *                      ABS_MT_* without slots, with SYN_MT_REPORT
 * As on a panel with its own memory, what is drawn is seen only after
 * FBIOPAN_DISPLAY: that buffer is written to $FAKE_MTKFB_OUT.
 * Taps: $FAKE_MTKFB_TAPS = "ms:x,y ms:x,y ..."  */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define W 800
#define H 480
#define SIZE (W * 4 * H * 3)

static int fb = -1, in = -1, in_w = -1, pans;
static struct fb_var_screeninfo V;
static uint8_t *mem;

static void send_ev(int type, int code, int value)
{
    struct {
        unsigned long sec, usec;
        uint16_t type, code;
        int32_t value;
    } e = { 1, 0, (uint16_t)type, (uint16_t)code, value };
    if (write(in_w, &e, sizeof e) < 0)
        perror("fake-mtkfb");
}

static void contact(int x, int y, int id)
{
    send_ev(EV_ABS, ABS_MT_TOUCH_MAJOR, 20);
    send_ev(EV_ABS, ABS_MT_POSITION_X, x);
    send_ev(EV_ABS, ABS_MT_POSITION_Y, y);
    send_ev(EV_ABS, ABS_MT_TRACKING_ID, id);
    send_ev(EV_SYN, SYN_MT_REPORT, 0);
}

static void *finger(void *arg)
{
    (void)arg;
    const char *s = getenv("FAKE_MTKFB_TAPS");
    int ms, x, y, n, now = 0;
    while (s && sscanf(s, " %d:%d,%d%n", &ms, &x, &y, &n) == 3) {
        usleep((useconds_t)(ms - now) * 1000);
        now = ms;
        s += n;
        send_ev(EV_KEY, BTN_TOUCH, 1);
        contact(x, y, 0);
        send_ev(EV_SYN, SYN_REPORT, 0);
        usleep(40000);
        contact(x, y, 0); /* a second finger elsewhere: must not move the first */
        contact(5, 475, 1);
        send_ev(EV_SYN, SYN_REPORT, 0);
        usleep(40000);
        send_ev(EV_KEY, BTN_TOUCH, 0);
        send_ev(EV_SYN, SYN_MT_REPORT, 0);
        send_ev(EV_SYN, SYN_REPORT, 0);
    }
    return NULL;
}

static int fake_open(const char *path)
{
    if (!strcmp(path, "/dev/fb0")) {
        fb = memfd_create("fb0", 0);
        if (fb < 0 || ftruncate(fb, SIZE) < 0)
            return -1;
        mem = mmap(NULL, SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
        V.xres = V.xres_virtual = W;
        V.yres = H;
        V.yres_virtual = H * 3;
        if (getenv("FAKE_MTKFB_16")) {
            V.bits_per_pixel = 16;
            V.red.offset = 11;
            V.green.offset = 5;
        } else {
            V.bits_per_pixel = 32;
            V.red.offset = 16;
            V.green.offset = 8;
            V.transp.offset = 24;
            V.yoffset = H;
        }
        return fb;
    }
    if (!strcmp(path, "/dev/input/event0") && in < 0) {
        int p[2];
        if (pipe2(p, O_NONBLOCK) < 0)
            return -1;
        in = p[0];
        in_w = p[1];
        pthread_t t;
        pthread_create(&t, NULL, finger, NULL);
        return in;
    }
    return -2;
}

#define OPEN(name)                                                 \
    int name(const char *path, int flags, ...)                     \
    {                                                              \
        static int (*real)(const char *, int, ...);                \
        va_list ap;                                                \
        va_start(ap, flags);                                       \
        int mode = va_arg(ap, int);                                \
        va_end(ap);                                                \
        int r = fake_open(path);                                   \
        if (r != -2)                                               \
            return r;                                              \
        if (!strncmp(path, "/dev/dri/", 9)) {                      \
            errno = ENOENT;                                        \
            return -1;                                             \
        }                                                          \
        if (!real)                                                 \
            real = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, #name); \
        return real(path, flags, mode);                            \
    }
OPEN(open)
OPEN(open64)

DIR *opendir(const char *path)
{
    static DIR *(*real)(const char *);
    if (!real)
        real = (DIR *(*)(const char *))dlsym(RTLD_NEXT, "opendir");
    const char *d = getenv("FAKE_MTKFB_INPUTDIR"); /* holds a file event0 */
    return real(d && !strcmp(path, "/dev/input") ? d : path);
}

static void bit(void *arg, size_t n, int b)
{
    if ((size_t)b / 8 < n)
        ((uint8_t *)arg)[b / 8] |= (uint8_t)(1 << b % 8);
}

static int fb_ioctl(unsigned long req, void *arg)
{
    if (req == FBIOGET_VSCREENINFO) {
        memcpy(arg, &V, sizeof V);
    } else if (req == FBIOGET_FSCREENINFO) {
        struct fb_fix_screeninfo f;
        memset(&f, 0, sizeof f);
        strcpy(f.id, "mtkfb");
        f.smem_len = SIZE;
        f.line_length = W * V.bits_per_pixel / 8;
        memcpy(arg, &f, sizeof f);
    } else if (req == FBIOPUT_VSCREENINFO) {
        struct fb_var_screeninfo *v = arg;
        if (v->bits_per_pixel == 32 && (v->green.offset != 8 || v->transp.offset != 24 ||
                                        v->red.offset + v->blue.offset != 16)) {
            fprintf(stderr, "fake-mtkfb: ASSERT in mtkfb_check_var\n"); /* a crash on the tablet */
            abort();
        }
        V = *v;
    } else if (req == FBIOPAN_DISPLAY) {
        struct fb_var_screeninfo *v = arg;
        V.yoffset = v->yoffset;
        pans++;
        const char *out = getenv("FAKE_MTKFB_OUT");
        FILE *f = out ? fopen(out, "wb") : NULL;
        if (f) {
            fprintf(f, "MTKFB pans=%d yoffset=%u bpp=%u\n", pans, V.yoffset, V.bits_per_pixel);
            fwrite(mem + (size_t)V.yoffset * W * 4, 1, (size_t)W * H * 4, f);
            fclose(f);
        }
        usleep(16000); /* waits for the next refresh */
    } else {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int in_ioctl(unsigned long req, void *arg)
{
    unsigned nr = _IOC_NR(req);
    size_t n = _IOC_SIZE(req);
    if (_IOC_TYPE(req) != 'E')
        return errno = ENOTTY, -1;
    if (_IOC_DIR(req) == _IOC_READ)
        memset(arg, 0, n);
    if (nr == 0x06) {
        strncpy(arg, "mtk-tpd", n);
    } else if (nr == 0x20) {
        bit(arg, n, EV_SYN);
        bit(arg, n, EV_KEY);
        bit(arg, n, EV_ABS);
    } else if (nr == 0x20 + EV_KEY) {
        bit(arg, n, BTN_TOUCH);
    } else if (nr == 0x20 + EV_ABS) {
        static const int a[] = { ABS_X, ABS_Y, ABS_PRESSURE, ABS_MT_TOUCH_MAJOR, ABS_MT_TOUCH_MINOR,
                                 ABS_MT_POSITION_X, ABS_MT_POSITION_Y, ABS_MT_TRACKING_ID };
        for (size_t i = 0; i < sizeof a / sizeof a[0]; i++)
            bit(arg, n, a[i]);
    } else if (nr >= 0x40 && nr < 0x80) {
        int c = (int)nr - 0x40;
        ((struct input_absinfo *)arg)->maximum = c == ABS_X || c == ABS_MT_POSITION_X ? W : H;
    }
    return 0;
}

int ioctl(int fd, unsigned long req, ...)
{
    static int (*real)(int, unsigned long, ...);
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd >= 0 && fd == fb)
        return fb_ioctl(req, arg);
    if (fd >= 0 && fd == in)
        return in_ioctl(req, arg);
    if (!real)
        real = (int (*)(int, unsigned long, ...))dlsym(RTLD_NEXT, "ioctl");
    return real(fd, req, arg);
}
