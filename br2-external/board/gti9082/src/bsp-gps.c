/* bsp-gps: the satellite receiver of the Galaxy Grand Duos.
 *
 * Runs Android's driver library for it. The receiver is only on while somebody
 * is connected to the abstract socket "bspgps", which then gets lines:
 *   fix LAT LON ALT SPEED BEARING ACCURACY TIME   degrees, metres, m/s, seconds since 1970; -1 = unknown
 *   sat SEEN USED BEST                            BEST: the strongest signal, dB
 * Positions go nowhere else, and never into the log. */
#define BSP_MAIN
#include "android.h"

typedef struct {
    size_t size;
    int (*init)(void *), (*start)(void), (*stop)(void);
    void (*cleanup)(void);
    int (*time)(int64_t, int64_t, int), (*location)(double, double, float);
    void (*del)(uint16_t);
    int (*mode)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    const void *(*ext)(const char *);
} gps_t;
typedef struct { size_t size; uint16_t fl; double lat, lon, alt; float speed, bearing, acc; int64_t t; } loc_t;
typedef struct {
    size_t size;
    int num;
    struct { size_t size; int prn; float snr, el, az; } s[32];
    uint32_t eph, alm, used;
} sv_t;

static int fd = -1, nfix, most;
static lock_t lk;

static void out(const char *b, int n)
{
    LOCK(lk);
    if (fd >= 0)
        send(fd, b, (size_t)n, 0x4040); /* an application that does not read misses it */
    UNLOCK(lk);
}
static void cb_loc(loc_t *l)
{
    char b[200];
    if (!(l->fl & 1))
        return;
    if (!nfix++)
        say("gps: first position");
    int n = snprintf(b, sizeof b, "fix\t%.7f\t%.7f\t%.1f\t%.2f\t%.1f\t%.1f\t%ld\n", l->lat, l->lon, l->fl & 2 ? l->alt : -1,
                     l->fl & 4 ? (double)l->speed : -1, l->fl & 8 ? (double)l->bearing : -1, l->fl & 16 ? (double)l->acc : -1,
                     (long)(l->t / 1000));
    out(b, n);
}
static void cb_sv(sv_t *s)
{
    char b[60];
    float best = 0;
    int used = __builtin_popcount(s->used), seen = 0;
    for (int i = 0; i < s->num && i < 32; i++) {
        seen += s->s[i].snr > 0;
        if (s->s[i].snr > best)
            best = s->s[i].snr;
    }
    if (seen > most) {
        most = seen;
        say("gps: %d satellites, best signal %d dB", seen, (int)best);
    }
    out(b, snprintf(b, sizeof b, "sat\t%d\t%d\t%d\n", seen, used, (int)best));
}
static void cb_status(uint16_t *s) { say("gps: state %d", s[2]); }
static void cb_nmea(int64_t t, const char *s, int n) { (void)t, (void)s, (void)n; }
static void cb_cap(uint32_t c) { say("gps: can do %x", c); }
static void nop(void) {}
static unsigned long cb_thread(const char *name, void (*f)(void *), void *arg)
{
    unsigned long t = 0;
    (void)name;
    pthread_create(&t, NULL, (void *(*)(void *))(void *)f, arg);
    return t;
}

int main(int c, char **v)
{
    (void)v;
    signal(13, (void *)1);
    if (c == 1) {
        int f = open("/data/bsplayer/log/gps.log", 01 | 0100 | 01000, 0644);
        if (f >= 0)
            dup2(f, 1), dup2(f, 2);
    }
    int l = abstract_listen("bspgps");
    if (l < 0)
        return 1;
    const gps_t *g = NULL;
    for (;;) {
        pollfd_t p = { l, P_IN, 0 };
        poll(&p, 1, -1);
        int n = root_accept(l);
        if (n < 0)
            continue;
        if (!g) { /* loaded when it is wanted for the first time */
            static const unsigned gr[] = { 1000, 1001, 1021, 3003 };
            const hw_module_t *m = NULL;
            struct { hw_device_t h; const gps_t *(*get)(void *); } *d = NULL;
            setgroups(4, gr), setgid(1000), setuid(1000); /* as in Android's system service */
            int r = hw_module("gps", NULL, &m);
            if (!r)
                r = m->methods->open(m, "gps", (void **)&d);
            if (!r && d)
                g = d->get(d);
            static struct { size_t size; void *f[9]; } cb = { sizeof cb, { cb_loc, cb_status, cb_sv, cb_nmea, cb_cap, nop, nop, cb_thread, nop } };
            if (!g || g->size < sizeof *g || (r = g->init(&cb))) {
                say("gps: the driver does not start: %d, size %d", r, g ? (int)g->size : 0);
                close(n);
                return 1;
            }
        }
        LOCK(lk);
        fd = n;
        UNLOCK(lk);
        nfix = most = 0;
        int32_t t[2] = { 0, 0 };
        syscall(263, 0, t); /* the clock helps with finding satellites */
        if (t[0] > 1700000000)
            g->time(t[0] * 1000LL + t[1] / 1000000, ms(), 2000);
        int r1 = g->mode(0, 0, 1000, 0, 0), r2 = g->start();
        say("gps: on %d %d", r1, r2);
        char x[64];
        while (recv(n, x, sizeof x, 0) > 0) {
        }
        g->stop();
        say("gps: off after %d positions", nfix);
        LOCK(lk);
        fd = -1;
        UNLOCK(lk);
        close(n);
    }
}
