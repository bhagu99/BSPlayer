/* bsp-gps: the satellite receiver of the Galaxy Grand Duos.
 *
 * Runs Android's driver library for it. The receiver is only on while somebody
 * is connected to the abstract socket "bspgps", which then gets lines:
 *   fix LAT LON ALT SPEED BEARING ACCURACY TIME   degrees, metres, m/s, seconds since 1970; -1 = unknown
 *   sat SEEN USED BEST ABOVE                      BEST: the strongest signal, dB; ABOVE: how many should be there
 * and sends:
 *   lto SIZE, then so many bytes                  the satellites' ways for the next days
 *   pos LAT LON METRES                            about where it is, so far off at most; 0 0 0 = that was wrong, forget it
 * Without a place the receiver looks for every satellite at every speed and hears only strong ones.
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

static int fd = -1, nfix, most, above;
static lock_t lk;
static double at_lat, at_lon; /* about where it is, under lk */
static float at_m; /* metres it may be off; 0 = not known */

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
    LOCK(lk); /* for a service that starts again on the way */
    at_lat = l->lat, at_lon = l->lon, at_m = 10000;
    UNLOCK(lk);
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
    out(b, snprintf(b, sizeof b, "sat\t%d\t%d\t%d\t%d\n", seen, used, (int)best, above));
}
static void cb_status(uint16_t *s) { say("gps: state %d", s[2]); }
static int nmea, clock_ok;
static int64_t told_at;
static void cb_nmea(int64_t t, const char *s, int n)
{
    (void)t;
    nmea++;
    if (n > 12 && !memcmp(s + 3, "GSV,", 4)) { /* $GPGSV,messages,number,satellites,... */
        int c = 0, i = 0;
        for (; i < n && c < 3; i++)
            c += s[i] == ',';
        int v = 0;
        for (; i < n && s[i] >= '0' && s[i] <= '9'; i++)
            v = v * 10 + s[i] - '0';
        if (v > above)
            above = v;
    }
    if (n > 30 && !memcmp(s, "$PGLOR,1,UNC,", 13)) { /* ...,how wrong its clock can be; the largest number = it has none */
        int i = 13;
        while (i < n && s[i] != ',')
            i++;
        int ok = i + 11 < n && memcmp(s + i, ",4294967295", 11) != 0;
        if (ok != clock_ok)
            say("gps: the receiver %s the time", ok ? "knows" : "does not know");
        clock_ok = ok;
    }
    if (ms() - told_at > 60000) {
        told_at = ms();
        say("gps: %d messages, %d satellites expected above, %d heard, %d positions", nmea, above, most, nfix);
    }
}
/* the satellites' ways for the next days, from the player */
typedef struct { size_t size; int (*init)(void *), (*inject)(char *, int); } xtra_t;
static const xtra_t *xtra;
static char aid[300000];
static int aidn;
static volatile int want_time, want_aid, want_place; /* asked for in the driver's own thread: given from main() */
static void cb_want(void) { want_aid = 1; }
static void cb_time(void) { want_place = want_time = 1; }
static void cb_cap(uint32_t c) /* also when its service has started again and knows nothing */
{
    say("gps: can do %x", c);
    want_place = want_time = want_aid = 1;
}
static void give(const gps_t *g)
{
    if (want_place) {
        want_place = 0;
        LOCK(lk);
        double la = at_lat, lo = at_lon;
        float m = at_m;
        UNLOCK(lk);
        if (m > 0)
            say("gps: place given, within %d km: %d", (int)(m / 1000), g->location(la, lo, m));
    }
    if (want_time) {
        int32_t t[2] = { 0, 0 }, b[2] = { 0, 0 };
        want_time = 0;
        syscall(263, 7, b); /* the time since the start, sleep included, as Android counts it */
        syscall(263, 0, t);
        if (t[0] > 1700000000)
            say("gps: time given: %d", g->time(t[0] * 1000LL + t[1] / 1000000, b[0] * 1000LL + b[1] / 1000000, 1000));
    }
    if (want_aid && aidn) {
        want_aid = 0;
        say("gps: satellite data, %d bytes: %d", aidn, xtra ? xtra->inject(aid, aidn) : -99);
    }
}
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
        pollfd_t w = { n, P_IN, 0 };
        if (poll(&w, 1, 0) > 0 && w.rev & P_HUP) { /* gone while it waited here: the receiver stays off */
            close(n);
            continue;
        }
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
            static struct { size_t size; void *f[9]; } cb = { sizeof cb, { cb_loc, cb_status, cb_sv, cb_nmea, cb_cap, nop, nop, cb_thread, cb_time } };
            if (!g || g->size < sizeof *g || (r = g->init(&cb))) {
                say("gps: the driver does not start: %d, size %d", r, g ? (int)g->size : 0);
                close(n);
                return 1;
            }
            static struct { void *f[2]; } xc = { { cb_want, cb_thread } };
            xtra = g->ext("gps-xtra");
            if (xtra && (r = xtra->init(&xc))) {
                say("gps: takes no satellite data: %d", r);
                xtra = NULL;
            }
        }
        LOCK(lk);
        fd = n;
        at_m = 0;
        UNLOCK(lk);
        nfix = most = nmea = above = 0;
        told_at = ms();
        int r1 = g->mode(0, 0, 1000, 0, 0), r2 = g->start();
        say("gps: on %d %d", r1, r2);
        char x[80];
        int k = 0; /* "lto SIZE" and so many bytes */
        /* Without the time the satellites' data is worth nothing. What is given before the driver has reached its
         * service gets lost, so it is given after the start, and once more a little later. */
        int64_t again = ms() + 300, started = ms();
        for (;;) {
            if (again && ms() >= again) {
                want_place = want_time = want_aid = 1;
                again = ms() - started < 2000 ? started + 3000 : 0;
            }
            give(g);
            pollfd_t q = { n, P_IN, 0 };
            int got = poll(&q, 1, 300);
            if (!got || (got < 0 && errno == 4))
                continue;
            if (got < 0 || recv(n, x + k, 1, 0) != 1)
                break;
            if (x[k] != '\n') {
                k = k < (int)sizeof x - 2 ? k + 1 : 0;
                continue;
            }
            x[k] = 0;
            k = 0;
            int size = 0, at = 0;
            if (!memcmp(x, "pos\t", 4)) {
                char *e = x + 4;
                double la = strtod(e, &e), lo = strtod(e, &e);
                float m = (float)strtod(e, &e);
                LOCK(lk);
                at_lat = la, at_lon = lo, at_m = m;
                UNLOCK(lk);
                if (m <= 0) {
                    g->stop();
                    g->del(0x0004); /* the position alone */
                    above = 0;
                    say("gps: looks without a place: %d", g->start());
                    again = ms() + 300;
                } else {
                    want_place = !again;
                }
                continue;
            }
            if (memcmp(x, "lto\t", 4))
                continue;
            aidn = 0;
            for (char *q = x + 4; *q >= '0' && *q <= '9' && size < (int)sizeof aid; q++)
                size = size * 10 + *q - '0';
            if (size < 1 || size > (int)sizeof aid)
                break;
            while (at < size) {
                int r = (int)recv(n, aid + at, (size_t)(size - at), 0);
                if (r <= 0)
                    break;
                at += r;
            }
            if (at < size)
                break;
            aidn = size;
            want_aid = !again; /* else soon, after the time */
        }
        g->stop();
        say("gps: off after %d positions", nfix);
        LOCK(lk);
        fd = -1;
        UNLOCK(lk);
        close(n);
    }
}
