/* camera.c - see camera.h. The protocol is described in bsp-cam.c. */
#include "camera.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { NBUF = 4, BUFSZ = 720 * 576 * 3 / 2 };
typedef struct {
    uint32_t op;
    int32_t a, b, c;
    int64_t pts;
    uint32_t size, pad;
} msg_t;
#define ACCEL "/sys/class/sensors/accelerometer_sensor/raw_data"
#define SHARED_HERE "/media/phone/" /* the same folder, here and for the helper */
#define SHARED_THERE "/data/media/0/"

camera_t CAM;
static struct {
    int fd, cur, sw, sh; /* cur = the buffer on the screen, -1 = none */
    uint8_t *mem;
    uint8_t in[sizeof(msg_t)];
    size_t nin;
    int64_t since, shot_at;
    char file[600];
} C = { .fd = -1, .cur = -1 };

int cam_there(void)
{
    static int is = -1;
    if (is < 0)
        is = access("/sbin/bsp-cam", X_OK) == 0 || getenv("BSP_CAMERA");
    return is;
}

static int put(const void *p, size_t n)
{
    for (const uint8_t *b = p; n;) {
        ssize_t k = send(C.fd, b, n, MSG_NOSIGNAL);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0) /* also when the helper has not read for long: the screen does not wait for it */
            return -1;
        b += k;
        n -= (size_t)k;
    }
    return 0;
}
static int say(uint32_t op, int a, int b)
{
    msg_t m = { .op = op, .a = a, .b = b };
    return C.fd < 0 ? -1 : put(&m, sizeof m);
}

void cam_close(void)
{
    if (C.fd >= 0)
        close(C.fd); /* the helper switches the camera off */
    if (C.mem)
        munmap(C.mem, (size_t)NBUF * BUFSZ);
    C.fd = C.cur = -1;
    C.mem = NULL;
    C.nin = 0;
    CAM.state = CAM_OFF;
    CAM.w = CAM.h = CAM.shooting = 0;
}

static void fail(const char *why)
{
    LOG("camera: %s", why);
    cam_close();
    CAM.state = CAM_FAILED;
    str_copy(CAM.err, sizeof CAM.err, why);
}

void cam_open(int front)
{
    cam_close();
    CAM.front = front;
    CAM.err[0] = 0;
    CAM.turned = front ? 270 : 90;
    C.since = now_ms();
    char p[] = "/tmp/bsp-cam-XXXXXX"; /* in memory; kernel 3.0 has no memfd_create() */
    int f = mkostemp(p, O_CLOEXEC);
    if (f >= 0)
        unlink(p);
    if (f < 0 || ftruncate(f, (off_t)NBUF * BUFSZ) < 0) {
        if (f >= 0)
            close(f);
        fail("no memory for the pictures");
        return;
    }
    C.mem = mmap(NULL, (size_t)NBUF * BUFSZ, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
    if (C.mem == MAP_FAILED)
        C.mem = NULL;
    /* not blocking: while the helper hangs in its driver only a few more can connect, the next one would wait for ever */
    C.fd = C.mem ? socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0) : -1;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    strcpy(a.sun_path + 1, "bspcam");
    msg_t m = { .op = 'O', .a = front, .b = CAM.flash, .size = BUFSZ };
    struct iovec io = { &m, sizeof m };
    union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int))]; } ct = { 0 };
    struct msghdr mh = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = ct.b, .msg_controllen = sizeof ct.b };
    struct cmsghdr *c = CMSG_FIRSTHDR(&mh);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c), &f, sizeof f);
    int bad = C.fd < 0 || connect(C.fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 7)) < 0 ||
              sendmsg(C.fd, &mh, MSG_NOSIGNAL) != (ssize_t)sizeof m;
    close(f);
    if (bad)
        fail("the camera program does not answer");
    else
        CAM.state = CAM_STARTING;
}

int cam_fd(void)
{
    return C.fd;
}

void cam_flash(int f)
{
    CAM.flash = f;
    say('L', f, 0);
}
void cam_focus(void)
{
    say('F', 0, 0);
}

int cam_shoot(const char *dir, int side)
{
    if (CAM.state != CAM_ON || CAM.shooting)
        return -1;
    if (strncmp(dir, SHARED_HERE, sizeof SHARED_HERE - 1) || mkdir_p(dir) < 0) {
        str_copy(CAM.err, sizeof CAM.err, "the folder for photos cannot be used");
        return -1;
    }
    chmod(dir, 0775);
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char d[32];
    strftime(d, sizeof d, "IMG_%Y%m%d_%H%M%S", &tm);
    snprintf(C.file, sizeof C.file, "%.500s/%s.jpg", dir, d);
    for (int i = 2; access(C.file, F_OK) == 0 && i < 100; i++)
        snprintf(C.file, sizeof C.file, "%.500s/%s_%d.jpg", dir, d, i);
    char there[600];
    int n = snprintf(there, sizeof there, SHARED_THERE "%.560s", C.file + sizeof SHARED_HERE - 1);
    msg_t m = { .op = 'S', .a = (CAM.front ? CAM.turned - side + 360 : CAM.turned + side) % 360, .size = (uint32_t)n };
    if (n > 270 || put(&m, sizeof m) < 0 || put(there, (size_t)n) < 0)
        return -1;
    CAM.shooting = 1;
    C.shot_at = now_ms();
    return 0;
}

int cam_take(void)
{
    int what = 0;
    while (C.fd >= 0) {
        ssize_t n = recv(C.fd, C.in + C.nin, sizeof(msg_t) - C.nin, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && errno == EAGAIN)
            break;
        if (n <= 0) {
            fail("the camera program stopped");
            return what | CAM_CHANGED;
        }
        C.nin += (size_t)n;
        if (C.nin < sizeof(msg_t))
            continue;
        C.nin = 0;
        msg_t m;
        memcpy(&m, C.in, sizeof m);
        switch (m.op) {
        case 'o':
            if (m.a) {
                char b[80];
                snprintf(b, sizeof b, "the camera does not start (%d)", m.a);
                fail(b);
                return what | CAM_CHANGED;
            }
            break;
        case 'd': CAM.turned = ((m.a % 360) + 360) % 360; break;
        case 'p':
            if (m.a < 0 || m.a >= NBUF)
                break;
            if (m.b < 16 || m.c < 16 || m.b > 2000 || m.c > 2000 || (size_t)m.b * (size_t)m.c * 3 / 2 > BUFSZ) {
                say('R', m.a, 0);
                break;
            }
            if (C.cur >= 0)
                say('R', C.cur, 0);
            C.cur = m.a;
            C.sw = m.b;
            C.sh = m.c;
            CAM.w = CAM.turned % 180 ? m.c : m.b;
            CAM.h = CAM.turned % 180 ? m.b : m.c;
            if (CAM.state != CAM_ON) {
                LOG("camera: first picture after %d ms, %dx%d, turned %d", (int)(now_ms() - C.since), m.b, m.c, CAM.turned);
                CAM.state = CAM_ON;
                what |= CAM_CHANGED;
            }
            what |= CAM_PICTURE;
            break;
        case 's':
            CAM.shooting = 0;
            if (m.a) {
                LOG("camera: no photo: %d", m.a);
                snprintf(CAM.err, sizeof CAM.err, "The photo was not saved (%d)", m.a);
            } else {
                LOG("camera: photo of %d bytes after %d ms", m.b, (int)(now_ms() - C.shot_at));
                CAM.saved++;
                CAM.err[0] = 0;
                str_copy(CAM.last, sizeof CAM.last, C.file);
            }
            what |= CAM_SAVED | CAM_CHANGED;
            break;
        case 'x':
            fail("the camera stopped");
            return what | CAM_CHANGED;
        }
    }
    return what;
}

int cam_tick(void)
{
    int64_t now = now_ms();
    if (CAM.state == CAM_STARTING && now - C.since > 15000) {
        fail("the camera does not answer");
        return CAM_CHANGED;
    }
    if (CAM.shooting && now - C.shot_at > 15000) {
        fail("the camera did not finish the photo");
        return CAM_CHANGED;
    }
    return 0;
}

/* dst pixel (x, y) is the sensor's pixel (ax + y * bx ..): a table for each side */
static void draw(const uint8_t *nv, int sw, int sh, int turned, int mirror, uint32_t *dst, int stride, int w, int h)
{
    static int *tx, *ty, cap;
    static uint8_t clampv[1024], *cl;
    if (!cl) {
        for (int i = 0; i < 1024; i++)
            clampv[i] = (uint8_t)CLAMP(i - 384, 0, 255);
        cl = clampv + 384;
    }
    if (cap < w + h) {
        cap = w + h;
        tx = xrealloc(tx, (size_t)cap * sizeof *tx);
        ty = xrealloc(ty, (size_t)cap * sizeof *ty);
    }
    int uw = turned % 180 ? sh : sw, uh = turned % 180 ? sw : sh;
    /* the part with the shape of the box */
    int cw = uw, ch = (int)((int64_t)uw * h / w);
    if (ch > uh)
        ch = uh, cw = (int)((int64_t)uh * w / h);
    int ox = (uw - cw) / 2, oy = (uh - ch) / 2;
    /* for an upright picture turned clockwise: where x and y are on the sensor */
    for (int x = 0; x < w; x++) {
        int u = ox + (int)((int64_t)x * cw / w);
        u = mirror ? uw - 1 - u : u;
        tx[x] = turned == 90 ? sh - 1 - u : turned == 180 ? sw - 1 - u : turned == 270 ? u : u;
    }
    for (int y = 0; y < h; y++) {
        int v = oy + (int)((int64_t)y * ch / h);
        ty[y] = turned == 90 ? v : turned == 180 ? sh - 1 - v : turned == 270 ? sw - 1 - v : v;
    }
    const uint8_t *uv = nv + sw * sh;
    for (int y = 0; y < h; y++) {
        uint32_t *o = dst + (size_t)y * (size_t)stride;
        int v = ty[y];
        for (int x = 0; x < w; x++) {
            int sx, sy;
            if (turned % 180)
                sx = v, sy = tx[x];
            else
                sx = tx[x], sy = v;
            const uint8_t *c = uv + (sy >> 1) * sw + (sx & ~1);
            int l = nv[sy * sw + sx], cr = c[0] - 128, cb = c[1] - 128;
            /* full range, as JPEG */
            o[x] = 0xFF000000u | (uint32_t)cl[l + ((359 * cr) >> 8)] << 16 | (uint32_t)cl[l - ((88 * cb + 183 * cr) >> 8)] << 8 |
                   cl[l + ((454 * cb) >> 8)];
        }
    }
}

static uint8_t *demo;
int cam_draw(uint32_t *dst, int stride, int w, int h)
{
    if (demo)
        draw(demo, 640, 480, CAM.turned, CAM.front, dst, stride, w, h);
    else if (C.cur >= 0 && C.mem)
        draw(C.mem + (size_t)C.cur * BUFSZ, C.sw, C.sh, CAM.turned, CAM.front, dst, stride, w, h);
    else
        return -1;
    return 0;
}

/* Samsung's file: "x, y, z", 16384 = the weight of things; y grows upwards, x to the right */
int cam_side(void)
{
    static int side;
    char b[64];
    int x, y, z;
    if (read_small_file(ACCEL, b, sizeof b) < 0 || sscanf(b, "%d , %d , %d", &x, &y, &z) != 3)
        return 0;
    if (MAX(abs(x), abs(y)) * 2 < abs(z)) /* flat on a table: as it was held before */
        return side;
    return side = abs(y) >= abs(x) ? (y >= 0 ? 0 : 180) : x > 0 ? 270 : 90;
}

void cam_demo(int on)
{
    free(demo);
    demo = NULL;
    if (!on)
        return;
    demo = xmalloc(640 * 480 * 3 / 2);
    /* a hill under a sky, as the sensor of the back camera sees it: lying on its side */
    for (int y = 0; y < 480; y++)
        for (int x = 0; x < 640; x++) {
            int ux = 479 - y, uy = x; /* upright */
            int hill = 380 + (ux - 240) * (ux - 240) / 400;
            int sun = (ux - 350) * (ux - 350) + (uy - 130) * (uy - 130) < 45 * 45;
            demo[y * 640 + x] = (uint8_t)(sun ? 235 : uy > hill ? 105 - (uy - hill) / 8 : 190 - uy / 8);
            if (!(x & 1) && !(y & 1)) {
                uint8_t *c = demo + 640 * 480 + (y >> 1) * 640 + x;
                c[0] = (uint8_t)(sun ? 150 : uy > hill ? 105 : 100); /* V: red */
                c[1] = (uint8_t)(sun ? 40 : uy > hill ? 90 : 160);   /* U: blue */
            }
        }
    CAM.state = CAM_ON;
    CAM.turned = 90;
    CAM.w = 480;
    CAM.h = 640;
}
