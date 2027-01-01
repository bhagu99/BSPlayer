/* bsp-cam: the two cameras of the Galaxy Grand Duos.
 *
 * Runs Android's camera driver library while the player is connected to the
 * abstract socket "bspcam". Every message is a msg_t; SIZE bytes may follow.
 * player:  O a=camera b=flash, with a file in memory: NBUF times SIZE bytes for the pictures of the preview
 *          R a=buffer          shown, can be used again
 *          S a=turned by       takes a photo; then SIZE bytes: the name of its file
 *          L a=flash           0 off, 1 automatic, 2 on
 *          F                   focus now
 * answers: o a=0 or an error, b=width c=height; then d: a=the camera's place in the phone (degrees), b=1 front
 *          p a=buffer b=width c=height     a picture, NV21
 *          s a=0 or an error, b=bytes      the photo is saved
 *          f a=1                           in focus
 *          x                               the camera has stopped */
#define BSP_MAIN
#include "android.h"

enum { NBUF = 4, M_ERROR = 1, M_SHUTTER = 2, M_FOCUS = 4, M_FRAME = 16, M_JPEG = 256 };
typedef struct { uint32_t op; int32_t a, b, c; int64_t pts; uint32_t size, pad; } msg_t;
typedef struct mem { void *data; size_t size; void *handle; void (*release)(struct mem *); } mem_t;
typedef struct cam cam_t;
typedef struct {
    int (*window)(cam_t *, void *);
    void (*callbacks)(cam_t *, void *, void *, void *, void *, void *);
    void (*msg_on)(cam_t *, int), (*msg_off)(cam_t *, int);
    int (*msg_is)(cam_t *, int), (*start)(cam_t *);
    void (*stop)(cam_t *);
    int (*previews)(cam_t *), (*meta)(cam_t *, int), (*rec)(cam_t *);
    void (*rec_stop)(cam_t *);
    int (*recs)(cam_t *);
    void (*rec_free)(cam_t *, const void *);
    int (*focus)(cam_t *), (*focus_no)(cam_t *), (*shoot)(cam_t *), (*shoot_no)(cam_t *), (*set)(cam_t *, const char *);
    char *(*get)(cam_t *);
    void (*put)(cam_t *, char *);
    int (*cmd)(cam_t *, int, int, int);
    void (*release)(cam_t *);
    int (*dump)(cam_t *, int);
} ops_t;
struct cam { hw_device_t h; ops_t *o; void *priv; };
typedef struct { hw_module_t h; int (*count)(void); int (*info)(int, int *); } mod_t;
/* what our memory for the driver keeps next to it */
typedef struct { mem_t m; size_t each, whole; int mapped; } own_t;

static int fd = -1, have[NBUF], W, H, shooting;
static uint8_t *mem;
static size_t bufsz;
static char file[300];
static lock_t lk, out_lk;
static char P[16000];

static void reply(uint32_t op, int a, int b, int c)
{
    msg_t m = { op, a, b, c, ms(), 0, 0 };
    LOCK(out_lk);
    if (fd >= 0)
        send(fd, &m, sizeof m, 0x4000);
    UNLOCK(out_lk);
}
static int get(void *p, size_t n)
{
    for (uint8_t *b = p; n;) {
        ssize_t_ k = recv(fd, b, n, 0);
        if (k < 0 && errno == 4)
            continue;
        if (k <= 0)
            return -1;
        b += k, n -= (size_t)k;
    }
    return 0;
}

/* the driver's settings are one text: key=value;key=value */
static char *par(const char *key)
{
    size_t n = strlen(key);
    for (char *p = P; p && *p;) {
        if (!strncmp(p, key, n) && p[n] == '=')
            return p + n + 1;
        p = strchr(p, ';');
        p = p ? p + 1 : NULL;
    }
    return NULL;
}
static int par_can(const char *key, const char *val) /* one of the values in a list */
{
    size_t n = strlen(val);
    for (char *p = par(key); p && *p && *p != ';'; p++)
        if (!strncmp(p, val, n) && (!p[n] || p[n] == ',' || p[n] == ';') && (p[-1] == '=' || p[-1] == ','))
            return 1;
    return 0;
}
static void par_set(const char *key, const char *val)
{
    char *p = par(key);
    size_t n = strlen(val), all = strlen(P);
    if (all + strlen(key) + n + 3 >= sizeof P)
        return;
    if (!p) {
        snprintf(P + all, sizeof P - all, "%s%s=%s", all ? ";" : "", key, val);
        return;
    }
    char *e = strchr(p, ';');
    if (!e)
        e = P + all;
    memmove(p + n, e, strlen(e) + 1);
    memcpy(p, val, n);
}
static void flash(int f)
{
    const char *v = f == 2 ? "on" : f == 1 ? "auto" : "off";
    if (par_can("flash-mode-values", v))
        par_set("flash-mode", v);
}

static void mem_free(mem_t *m)
{
    own_t *o = (own_t *)m;
    if (o && o->mapped)
        munmap(m->data, o->whole);
    else if (o)
        free(m->data);
    free(o);
}
static mem_t *mem_get(int f, size_t each, unsigned n, void *u)
{
    (void)u;
    own_t *o = calloc(1, sizeof *o);
    if (!o)
        return NULL;
    o->each = each;
    o->whole = each * n;
    o->m.size = o->whole;
    o->m.release = mem_free;
    if (f >= 0) {
        o->m.data = mmap(NULL, o->whole, 3, 1, f, 0);
        o->mapped = 1;
    } else
        o->m.data = malloc(o->whole);
    o->m.handle = o;
    if (!o->m.data || o->m.data == (void *)-1) {
        free(o);
        return NULL;
    }
    return &o->m;
}

static void cb_notify(int t, int a, int b, void *u)
{
    (void)b, (void)u;
    if (t == M_ERROR) {
        say("camera: error %d", a);
        reply('x', a, 0, 0);
    } else if (t == M_FOCUS)
        reply('f', a, 0, 0);
}
static void photo(const uint8_t *p, size_t n)
{
    /* under a name the gallery does not look at, until it is whole: also when the battery is taken out */
    char t[320];
    const char *e = file + strlen(file);
    while (e > file && e[-1] != '/')
        e--;
    snprintf(t, sizeof t, "%.*s.photo.part", (int)(e - file), file);
    int f = open(t, 01 | 0100 | 01000, 0664), bad = f < 0;
    for (size_t k = 0; !bad && k < n;) {
        ssize_t_ w = write(f, p + k, n - k);
        if (w <= 0)
            bad = 1;
        else
            k += (size_t)w;
    }
    if (f >= 0) {
        syscall(95, f, 1023, 1023); /* as files of Android's cameras: fchown to media_rw */
        syscall(94, f, 0664);       /* fchmod */
        syscall(118, f);            /* fsync */
        bad |= close(f) != 0;
        if (!bad && rename(t, file))
            bad = 1;
        if (bad)
            unlink(t);
    }
    say("camera: photo of %u bytes: %s", (unsigned)n, bad ? "NOT saved" : "saved");
    reply('s', bad ? -2 : 0, (int)n, 0);
}
static void cb_data(int t, const mem_t *m, unsigned i, void *meta, void *u)
{
    (void)meta, (void)u;
    if (!m)
        return;
    own_t *o = m->handle;
    size_t each = o ? o->each : m->size;
    const uint8_t *p = (uint8_t *)m->data + i * each;
    if (t & M_JPEG) {
        size_t n = each;
        if (n > 4 && p[0] == 0xFF && p[1] == 0xD8)
            photo(p, n);
        else
            reply('s', -1, 0, 0);
        shooting = 2;
        return;
    }
    size_t n = (size_t)(W * H * 3 / 2);
    if (!(t & M_FRAME) || each < n || n > bufsz)
        return;
    int b = -1;
    LOCK(lk);
    for (int k = 0; k < NBUF && b < 0; k++)
        if (!have[k])
            have[b = k] = 1;
    UNLOCK(lk);
    if (b < 0)
        return;
    memcpy(mem + (size_t)b * bufsz, p, n);
    reply('p', b, W, H);
}
static void cb_time(int64_t t, int k, const mem_t *m, unsigned i, void *u) { (void)t, (void)k, (void)m, (void)i, (void)u; }

/* The driver waits for ever for Broadcom's service for the HDMI socket, which Android starts. It
 * runs from the first use of a camera until this program ends, and is started again when it has died. */
static void tvserver(void)
{
    static int pid;
    if (pid > 0 && !syscall(114, pid, 0, 1, 0)) /* wait4, WNOHANG: 0 = it runs */
        return;
    pid = fork();
    if (pid == 0) {
        prctl(1, 9, 0, 0, 0); /* ends with this program */
        execl("/system/bin/tvserver", "tvserver", (char *)NULL);
        _exit(1);
    }
}

/* A driver that hangs cannot be helped: this program is ended after so many seconds and "start" runs it again.
 * 0 = all is well. */
static void hang_limit(int s)
{
    int32_t t[4] = { 0, 0, s, 0 };
    syscall(104, 0, t, 0); /* setitimer: SIGALRM */
}

static void session(int which, int fl)
{
    hang_limit(14); /* the player gives up after 15 */
    tvserver();
    static const mod_t *M;
    const hw_module_t *m = NULL;
    cam_t *d = NULL;
    char id[2] = { (char)('0' + which), 0 };
    int r = M ? 0 : hw_module("camera", NULL, &m);
    if (!r && !M)
        M = (const mod_t *)m;
    int inf[2] = { which, 90 };
    if (!r && which >= M->count())
        r = -1;
    if (!r)
        r = M->info(which, inf);
    if (!r)
        r = M->h.methods->open(&M->h, id, (void **)&d);
    if (r || !d) {
        say("camera: camera %d does not open: %d", which, r);
        reply('o', r ? r : -1, 0, 0);
        hang_limit(0);
        return;
    }
    ops_t *o = d->o;
    o->callbacks(d, cb_notify, cb_data, cb_time, mem_get, NULL);
    char *s = o->get(d);
    snprintf(P, sizeof P, "%s", s ? s : "");
    if (s && o->put)
        o->put(d, s);
    static const char *const size[] = { "640x480", "720x480", "480x320", "352x288", "320x240" };
    W = H = 0;
    for (int i = 0; i < 5 && !W; i++)
        if (par_can("preview-size-values", size[i])) {
            par_set("preview-size", size[i]);
            W = atoi(size[i]), H = atoi(strchr(size[i], 'x') + 1);
        }
    if (!W && par("preview-size"))
        W = atoi(par("preview-size")), H = atoi(strchr(par("preview-size"), 'x') + 1);
    par_set("preview-format", "yuv420sp");
    /* the largest photo it makes */
    char best[24] = "";
    long area = 0;
    for (char *p = par("picture-size-values"); p && *p && *p != ';';) {
        char *x = strchr(p, 'x');
        long a = x ? atoi(p) * (long)atoi(x + 1) : 0;
        if (a > area) {
            size_t n = 0;
            while (p[n] && p[n] != ',' && p[n] != ';' && n < sizeof best - 1)
                n++;
            memcpy(best, p, n);
            best[n] = 0;
            area = a;
        }
        while (*p && *p != ',' && *p != ';')
            p++;
        p += *p == ',';
    }
    if (best[0])
        par_set("picture-size", best);
    par_set("jpeg-quality", "93");
    if (par_can("focus-mode-values", "continuous-picture"))
        par_set("focus-mode", "continuous-picture");
    else if (par_can("focus-mode-values", "auto"))
        par_set("focus-mode", "auto");
    flash(fl);
    int r1 = o->set(d, P), r2 = o->window ? o->window(d, NULL) : 0;
    o->msg_on(d, M_ERROR | M_SHUTTER | M_FOCUS | M_FRAME | M_JPEG);
    int r3 = W && H ? o->start(d) : -1;
    say("camera: %d: settings %d, window %d, preview %dx%d %d, photos %s, turned %d", which, r1, r2, W, H, r3, best, inf[1]);
    hang_limit(0);
    reply('o', r3, W, H);
    reply('d', inf[1], inf[0] == 1, 0);
    msg_t q;
    while (!r3) {
        hang_limit(0);
        pollfd_t p = { fd, P_IN, 0 };
        int k = poll(&p, 1, shooting ? 20 : 1000);
        hang_limit(14); /* the driver can hang in each of these, too */
        if (shooting == 2) { /* the driver stops the preview for a photo */
            shooting = 0;
            o->start(d);
            o->msg_on(d, M_FRAME);
        }
        if (k <= 0)
            continue;
        if (get(&q, sizeof q))
            break;
        if (q.op == 'R' && q.a >= 0 && q.a < NBUF) {
            LOCK(lk);
            have[q.a] = 0;
            UNLOCK(lk);
        } else if (q.op == 'L') {
            flash(q.a);
            o->set(d, P);
        } else if (q.op == 'F')
            o->focus(d);
        else if (q.op == 'S') {
            char n[280];
            if (q.size >= sizeof n || get(n, q.size))
                break;
            n[q.size] = 0;
            if (shooting || strncmp(n, "/data/media/0/", 14) || strstr(n, "/../")) {
                reply('s', -3, 0, 0);
                continue;
            }
            snprintf(file, sizeof file, "%s", n);
            char deg[8];
            snprintf(deg, sizeof deg, "%d", ((q.a % 360) + 360) % 360);
            par_set("rotation", deg);
            o->set(d, P);
            shooting = 1;
            if ((r = o->shoot(d))) {
                say("camera: no photo: %d", r);
                shooting = 0;
                reply('s', r, 0, 0);
            }
        }
    }
    for (int i = 0; shooting == 1 && i < 50; i++) /* the last photo is still saved */
        usleep(100000);
    shooting = 0;
    hang_limit(14);
    o->msg_off(d, 0xFFFF);
    o->stop(d);
    o->release(d);
    if (d->h.close)
        d->h.close(d);
    hang_limit(0);
    say("camera: off");
}

int main(int c, char **v)
{
    (void)v;
    signal(13, (void *)1);
    if (c == 1) {
        int f = open("/data/bsplayer/log/camera.log", 01 | 0100 | 01000, 0644);
        if (f >= 0)
            dup2(f, 1), dup2(f, 2);
    }
    int l = abstract_listen("bspcam");
    if (l < 0)
        return 1;
    for (;;) {
        int n = root_accept(l);
        if (n < 0) {
            usleep(100000);
            continue;
        }
        pollfd_t w = { n, P_IN, 0 };
        if (poll(&w, 1, 0) > 0 && w.rev & P_HUP) { /* the player has given up waiting: no camera for that one */
            close(n);
            continue;
        }
        msg_t m = { 0 };
        struct { uint32_t len; int level, type, fd; } ct = { 0, 0, 0, -1 };
        struct { void *p; size_t n; } io = { &m, sizeof m };
        struct { void *name; unsigned nl; void *iov; size_t niov; void *ctl; size_t nctl; int fl; } mh = { NULL, 0, &io, 1, &ct, sizeof ct, 0 };
        ssize_t_ k = recvmsg(n, &mh, 0x40000000);
        mem = (void *)-1;
        fd = n;
        if (k == sizeof m && m.op == 'O' && ct.fd >= 0 && ct.type == 1 && m.a >= 0 && m.a < 4 && m.size >= 4096 && m.size <= 4u << 20)
            mem = mmap(NULL, (size_t)NBUF * m.size, 3, 1, ct.fd, 0);
        if (mem != (void *)-1) {
            bufsz = m.size;
            memset(have, 0, sizeof have);
            session(m.a, m.b);
            munmap(mem, (size_t)NBUF * bufsz);
        }
        if (ct.fd >= 0)
            close(ct.fd);
        LOCK(out_lk);
        fd = -1;
        UNLOCK(out_lk);
        close(n);
    }
}
