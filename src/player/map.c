/* map.c - see map.h. Squares of the map come from OpenStreetMap's server with curl, a few at a time
 * and only the ones on the screen, and stay in a folder. */
#include "map.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "media.h"

#define SERVER "https://tile.openstreetmap.org"
#define AGENT "MapViewer/1.0"
enum { KEEP = 40, WANT = 40, BATCH = 12, OLD_DAYS = 60, DISK_MB = 150, KEEP_MB = 42 };
extern char **environ;

map_t MAP = { .lat = 20, .lon = 78, .z = 4 };
gps_t GPS;

typedef struct {
    int z, x, y;
} key_;
typedef struct {
    key_ k;
    uint32_t *px;
    int ts, old; /* old: there is a newer one in its file */
    unsigned used;
} tile_t;
typedef struct {
    key_ k;
    int tries;
    int64_t after; /* not asked for again before */
} miss_;
static struct {
    pthread_mutex_t lk;
    pthread_cond_t load, fetch;
    int started, fd, ts;
    char dir[600];
    tile_t t[KEEP];
    unsigned clock;
    key_ want[WANT];
    miss_ miss[WANT];
    int nwant, nmiss;
    int64_t retry; /* nothing is fetched before */
    int busy, failed, nbroken, refused;
} M = { .lk = PTHREAD_MUTEX_INITIALIZER, .load = PTHREAD_COND_INITIALIZER, .fetch = PTHREAD_COND_INITIALIZER, .fd = -1 };

static int same(key_ a, key_ b)
{
    return a.z == b.z && a.x == b.x && a.y == b.y;
}
static void wake(void)
{
    uint64_t one = 1;
    if (write(M.fd, &one, sizeof one) < 0) {}
}
static void name_of(char *b, size_t n, key_ k)
{
    snprintf(b, n, "%s/%d-%d-%d.png", M.dir, k.z, k.x, k.y);
}
static tile_t *find(key_ k)
{
    for (int i = 0; i < KEEP; i++)
        if (M.t[i].px && same(M.t[i].k, k))
            return &M.t[i];
    return NULL;
}

/* larger with soft edges, or the same size */
static uint32_t *resize(const uint32_t *s, int n, int ts)
{
    uint32_t *o = malloc((size_t)ts * (size_t)ts * 4);
    if (!o)
        return NULL;
    if (n == ts) {
        memcpy(o, s, (size_t)ts * (size_t)ts * 4);
        return o;
    }
    for (int y = 0; y < ts; y++) {
        int fy = MAX(0, (int)(((int64_t)(2 * y + 1) * n * 128) / ts) - 128), y0 = fy >> 8, y1 = MIN(y0 + 1, n - 1);
        unsigned b = (unsigned)(fy & 255);
        const uint32_t *r0 = s + (size_t)y0 * (size_t)n, *r1 = s + (size_t)y1 * (size_t)n;
        for (int x = 0; x < ts; x++) {
            int fx = MAX(0, (int)(((int64_t)(2 * x + 1) * n * 128) / ts) - 128), x0 = fx >> 8, x1 = MIN(x0 + 1, n - 1);
            unsigned a = (unsigned)(fx & 255), w00 = (256 - a) * (256 - b) >> 8, w10 = a * (256 - b) >> 8, w01 = (256 - a) * b >> 8,
                     w11 = 256 - w00 - w10 - w01;
            uint32_t p = r0[x0], q = r0[x1], r = r1[x0], t = r1[x1];
            uint32_t rb = ((p & 0xFF00FF) * w00 + (q & 0xFF00FF) * w10 + (r & 0xFF00FF) * w01 + (t & 0xFF00FF) * w11) >> 8;
            uint32_t g = ((p & 0xFF00) * w00 + (q & 0xFF00) * w10 + (r & 0xFF00) * w01 + (t & 0xFF00) * w11) >> 8;
            o[(size_t)y * (size_t)ts + (size_t)x] = 0xFF000000u | (rb & 0xFF00FF) | (g & 0xFF00);
        }
    }
    return o;
}

static void put(key_ k, uint32_t *px, int ts) /* locked */
{
    tile_t *v = find(k);
    for (int i = 0; i < KEEP && !v; i++)
        if (!M.t[i].px)
            v = &M.t[i];
    if (!v) { /* the oldest one; what was only drawn in place of another goes before the squares of the screen */
        int64_t least = INT64_MAX;
        for (int i = 0; i < KEEP; i++) {
            int64_t u = M.t[i].used;
            for (int j = 0; j < M.nwant; j++)
                u |= same(M.want[j], M.t[i].k) ? 1LL << 40 : 0;
            if (u < least)
                least = u, v = &M.t[i];
        }
    }
    free(v->px);
    *v = (tile_t){ k, px, ts, 0, M.clock };
    for (;;) { /* not more than KEEP_MB, but what is on the screen stays */
        size_t all = 0;
        tile_t *o = NULL;
        for (int i = 0; i < KEEP; i++)
            if (M.t[i].px) {
                all += (size_t)M.t[i].ts * (size_t)M.t[i].ts * 4;
                if (&M.t[i] != v && M.t[i].used != M.clock && (!o || M.t[i].used < o->used))
                    o = &M.t[i];
            }
        if (all <= KEEP_MB * 1000000u || !o)
            break;
        free(o->px);
        o->px = NULL;
    }
}

static void *loader(void *u)
{
    (void)u;
    pthread_mutex_lock(&M.lk);
    for (;;) {
        int got = -1, ts = M.ts;
        for (int i = 0; i < M.nwant && got < 0; i++) {
            tile_t *t = find(M.want[i]);
            int miss = 0;
            for (int j = 0; j < M.nmiss; j++)
                miss |= same(M.miss[j].k, M.want[i]);
            if ((!t || t->ts != ts || t->old) && !miss)
                got = i;
        }
        if (got < 0) {
            pthread_cond_wait(&M.load, &M.lk);
            continue;
        }
        key_ k = M.want[got];
        char f[700];
        name_of(f, sizeof f, k);
        pthread_mutex_unlock(&M.lk);
        uint32_t *px = NULL, *o = NULL;
        int w = 0, h = 0, old = 0, broken = 0;
        struct stat st;
        if (stat(f, &st) == 0) {
            old = time(NULL) - st.st_mtime > OLD_DAYS * 86400;
            if (media_load_image_file(f, 512, &px, &w, &h) == 0 && w == h && w > 0)
                o = resize(px, w, ts);
            else {
                unlink(f);
                broken = 1;
            }
            free(px);
        }
        pthread_mutex_lock(&M.lk);
        if (o) {
            put(k, o, ts);
            M.nbroken = 0;
            wake();
        }
        if (broken) { /* the server is not asked for the same again and again */
            M.nbroken++;
            M.retry = now_ms() + (30000LL << MIN(M.nbroken, 7));
            if (M.nbroken < 4)
                LOG("map: a square cannot be read");
        }
        if ((!o || old) && M.nmiss < WANT) {
            M.miss[M.nmiss++] = (miss_){ .k = k };
            pthread_cond_signal(&M.fetch);
        }
    }
    return NULL;
}

typedef struct {
    char name[40];
    long long t, n;
} file_;
static int older(const void *a, const void *b)
{
    const file_ *x = a, *y = b;
    return x->t < y->t ? -1 : x->t > y->t;
}
static void tidy(void) /* not more than DISK_MB */
{
    DIR *d = opendir(M.dir);
    file_ *v = NULL;
    int n = 0, cap = 0;
    long long all = 0;
    struct dirent *e;
    char p[700];
    while (d && (e = readdir(d))) {
        struct stat st;
        size_t l = strlen(e->d_name);
        if (l >= sizeof v->name || l < 5)
            continue;
        snprintf(p, sizeof p, "%s/%s", M.dir, e->d_name);
        if (!strcmp(e->d_name + l - 5, ".part"))
            unlink(p);
        else if (!strcmp(e->d_name + l - 4, ".png") && stat(p, &st) == 0) {
            if (n == cap)
                v = xrealloc(v, (size_t)(cap = cap ? cap * 2 : 256) * sizeof *v);
            str_copy(v[n].name, sizeof v->name, e->d_name);
            v[n].t = (long long)st.st_mtime;
            all += v[n++].n = (long long)st.st_size;
        }
    }
    if (d)
        closedir(d);
    if (all > DISK_MB * 1000000LL) {
        qsort(v, (size_t)n, sizeof *v, older);
        for (int i = 0; i < n && all > DISK_MB * 700000LL; i++) {
            snprintf(p, sizeof p, "%s/%s", M.dir, v[i].name);
            unlink(p);
            all -= v[i].n;
        }
    }
    free(v);
}

/* a PNG that is whole ends like this */
static int whole(const char *f)
{
    unsigned char e[8] = "";
    FILE *p = fopen(f, "rbe");
    int ok = p && fseek(p, -8, SEEK_END) == 0 && fread(e, 1, 8, p) == 8 && !memcmp(e, "IEND\xAE\x42\x60\x82", 8);
    if (p)
        fclose(p);
    return ok;
}

static void have(key_ k) /* locked: its file is there */
{
    for (int j = 0; j < M.nmiss; j++)
        if (same(M.miss[j].k, k)) {
            M.miss[j] = M.miss[--M.nmiss];
            break;
        }
    tile_t *t = find(k);
    if (t)
        t->old = 1; /* loaded again */
    pthread_cond_signal(&M.load);
}

/* One curl fetches all that is missing over a few kept connections; each square is shown as soon as its file is
 * whole. When the map has moved on and none of the rest is on the screen, curl is stopped. */
static void *fetcher(void *u)
{
    (void)u;
    int added = 0; /* since the folder was tidied */
    tidy();
    pthread_mutex_lock(&M.lk);
    for (;;) {
        key_ k[BATCH];
        int n = 0;
        int64_t now = now_ms(), next = INT64_MAX;
        for (int i = 0; i < M.nwant && n < BATCH && !MAP.offline; i++) /* what is on the screen now */
            for (int j = 0; j < M.nmiss; j++)
                if (same(M.want[i], M.miss[j].k)) {
                    int64_t at = MAX(M.retry, M.miss[j].after);
                    if (now >= at)
                        k[n++] = M.want[i];
                    else
                        next = MIN(next, at);
                    break;
                }
        if (!n) {
            if (M.busy) {
                M.busy = 0;
                wake();
            }
            if (next == INT64_MAX) { /* all is there, or nobody looks at the map */
                pthread_cond_wait(&M.fetch, &M.lk);
                continue;
            }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += 1 + MIN(next - now, 10000) / 1000;
            pthread_cond_timedwait(&M.fetch, &M.lk, &ts);
            continue;
        }
        M.busy = 1;
        pthread_mutex_unlock(&M.lk);
        if (added >= 500) { /* the phone is not started again for weeks; curl does not run now */
            tidy();
            added = 0;
        }
        static char url[BATCH][100], out[BATCH][720];
        char *a[24 + 3 * BATCH];
        int c = 0;
        a[c++] = "curl";
        a[c++] = "-sf";
        a[c++] = "--proto";
        a[c++] = "=https";
        a[c++] = "-A";
        a[c++] = AGENT;
        if (access("/etc/ssl/cert.pem", R_OK) == 0) {
            a[c++] = "--cacert";
            a[c++] = "/etc/ssl/cert.pem";
        }
        a[c++] = "--connect-timeout";
        a[c++] = "15";
        a[c++] = "--max-time";
        a[c++] = "60";
        a[c++] = "--max-filesize";
        a[c++] = "1000000";
        a[c++] = "-Z";
        a[c++] = "--parallel-max";
        a[c++] = "4";
        for (int i = 0; i < n; i++) {
            char f[700];
            name_of(f, sizeof f, k[i]);
            snprintf(out[i], sizeof out[i], "%s.part", f);
            snprintf(url[i], sizeof url[i], SERVER "/%d/%d/%d.png", k[i].z, k[i].x, k[i].y);
            a[c++] = "-o";
            a[c++] = out[i];
            a[c++] = url[i];
        }
        a[c] = NULL;
        pid_t pid;
        int st = -1, ok = 0, got[BATCH] = { 0 }, stopped = 0;
        int run = posix_spawnp(&pid, "curl", NULL, NULL, a, environ) == 0;
        for (int last = !run;; ) {
            if (!last) {
                usleep(30000);
                pid_t r = waitpid(pid, &st, WNOHANG);
                last = r == pid || (r < 0 && errno != EINTR);
            }
            int need = 0;
            for (int i = 0; i < n; i++) {
                char f[700];
                if (got[i])
                    continue;
                name_of(f, sizeof f, k[i]);
                if (whole(out[i]) && rename(out[i], f) == 0) {
                    got[i] = 1;
                    ok++;
                    pthread_mutex_lock(&M.lk);
                    have(k[i]);
                    pthread_mutex_unlock(&M.lk);
                    continue;
                }
                if (last)
                    unlink(out[i]);
                pthread_mutex_lock(&M.lk);
                for (int w = 0; w < M.nwant; w++)
                    need |= same(M.want[w], k[i]);
                pthread_mutex_unlock(&M.lk);
            }
            if (last)
                break;
            if (!need && ok < n && !stopped) {
                stopped = 1;
                kill(pid, SIGKILL);
            }
        }
        added += ok;
        pthread_mutex_lock(&M.lk);
        if (!stopped) {
            int why = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
            int few = ok || (why == 22 && n < 4); /* the server has answered, but not with all of them */
            M.failed = !few;
            now = now_ms();
            if (!few) { /* 22: the server said no to everything, and is asked less and less often */
                M.refused = why == 22 ? M.refused + 1 : 0;
                M.retry = MAX(M.retry, now + (10000LL << MIN(M.refused, 5)));
                LOG("map: nothing could be fetched (%d)", why);
            } else
                M.refused = 0;
            for (int i = 0; i < n && few; i++) /* some are missing: those alone wait, each time longer */
                for (int j = 0; j < M.nmiss && !got[i]; j++)
                    if (same(M.miss[j].k, k[i])) {
                        M.miss[j].after = now + (2000LL << MIN(M.miss[j].tries, 7));
                        M.miss[j].tries++; /* not inside MIN(), which would count it twice */
                    }
        }
        wake();
    }
    return NULL;
}

static void start(void)
{
    if (M.started)
        return;
    M.started = 1;
    M.fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    mkdir_p(M.dir);
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 512 * 1024);
    if (pthread_create(&t, &a, loader, NULL) || pthread_create(&t, &a, fetcher, NULL))
        LOG("map: no thread");
    pthread_attr_destroy(&a);
}

void map_init(const char *dir)
{
    char b[120], f[700];
    snprintf(M.dir, sizeof M.dir, "%s", dir);
    snprintf(f, sizeof f, "%s/place.conf", M.dir);
    double la, lo;
    int z;
    if (read_small_file(f, b, sizeof b) >= 0 && sscanf(b, "%lf %lf %d", &la, &lo, &z) == 3 && fabs(la) <= 85 && fabs(lo) <= 180) {
        MAP.lat = la;
        MAP.lon = lo;
        MAP.z = CLAMP(z, MAP_ZMIN, MAP_ZMAX);
    } else { /* about where the clock says */
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        MAP.lon = CLAMP((double)tm.tm_gmtoff / 240.0, -180, 180);
    }
}
void map_save(void)
{
    char b[120], f[700];
    snprintf(f, sizeof f, "%s/place.conf", M.dir);
    int n = snprintf(b, sizeof b, "%.6f %.6f %d\n", MAP.lat, MAP.lon, MAP.z);
    if (M.dir[0] && mkdir_p(M.dir) == 0 && write_file_atomic(f, b, (size_t)n) == 0)
        chmod(f, 0600);
}

/* ---- places and pixels: the whole world is one square of ts << z pixels */
static void world(double lat, double lon, double size, double *x, double *y)
{
    double s = sin(CLAMP(lat, -85.05, 85.05) * M_PI / 180);
    *x = (lon + 180) / 360 * size;
    *y = (0.5 - log((1 + s) / (1 - s)) / (4 * M_PI)) * size;
}
static void place(double x, double y, double size, double *lat, double *lon)
{
    *lon = x / size * 360 - 180;
    *lat = 90 - 360 * atan(exp((y / size - 0.5) * 2 * M_PI)) / M_PI;
}
static int square(int ts) /* as two fingers left it */
{
    return MAP.k > 0 ? (int)(ts * MAP.k + 0.5) : ts;
}
static double size_of(int ts)
{
    return (double)square(ts) * (double)(1 << MAP.z);
}

void map_xy(double lat, double lon, int ts, double *x, double *y)
{
    double cx, cy, sz = size_of(ts);
    world(MAP.lat, MAP.lon, sz, &cx, &cy);
    world(lat, lon, sz, x, y);
    *x -= cx;
    *y -= cy;
    if (*x > sz / 2) /* the other way round the earth is shorter */
        *x -= sz;
    if (*x < -sz / 2)
        *x += sz;
}
void map_pan(double dx, double dy, int ts)
{
    double x, y, sz = size_of(ts);
    world(MAP.lat, MAP.lon, sz, &x, &y);
    x = fmod(x + dx + sz, sz);
    y = CLAMP(y + dy, 0, sz - 1);
    place(x, y, sz, &MAP.lat, &MAP.lon);
}
void map_zoom(int d, double dx, double dy, int ts)
{
    double k = MAP.k > 0 ? MAP.k : 1;
    int z = CLAMP(MAP.z + (d > 0 ? k < 0.95 ? 0 : d : k > 1.05 ? 0 : d), MAP_ZMIN, MAP_ZMAX); /* to the next whole step */
    if (z == MAP.z && (MAP.k == 1 || (d > 0 && k >= 1))) /* at the last step, + must not make it smaller */
        return;
    map_pan(dx, dy, ts);
    MAP.z = z;
    MAP.k = 1;
    map_pan(-dx, -dy, ts);
}
void map_at(double dx, double dy, int ts, double *lat, double *lon)
{
    double x, y, sz = size_of(ts);
    world(MAP.lat, MAP.lon, sz, &x, &y);
    place(fmod(x + dx + sz, sz), CLAMP(y + dy, 0, sz - 1), sz, lat, lon);
}
double map_origin(int ts, double *x, double *y)
{
    double sz = size_of(ts);
    world(MAP.lat, MAP.lon, sz, x, y);
    return sz;
}
void map_fit(double x0, double y0, double x1, double y1, int w, int h, int ts)
{
    double k = 0;
    MAP.k = 1;
    for (MAP.z = 17; MAP.z > MAP_ZMIN; MAP.z--) {
        double sz = size_of(ts);
        k = MIN(w / MAX((x1 - x0) * sz, 1), h / MAX((y1 - y0) * sz, 1));
        if (k >= 1)
            break;
    }
    MAP.k = CLAMP(k, 1, 1.4);
    place((x0 + x1) / 2, (y0 + y1) / 2, 1, &MAP.lat, &MAP.lon);
}
double map_metre(int ts)
{
    return size_of(ts) / (40075016.7 * cos(MAP.lat * M_PI / 180));
}

/* A part of a square (sx, sy, sw in its pixels) on dw x dh pixels of the screen. Same size: copied. */
static void blit(uint32_t *dst, int stride, int w, int h, const tile_t *t, double sx, double sy, double sw, int dx, int dy, int dw, int dh)
{
    int x0 = MAX(0, -dx), x1 = MIN(dw, w - dx), y0 = MAX(0, -dy), y1 = MIN(dh, h - dy);
    if (x1 <= x0 || y1 <= y0 || dw < 1 || dh < 1)
        return;
    int same_ = dw == t->ts && dh == t->ts && sw == t->ts;
    uint32_t step = (uint32_t)(sw * 65536 / dw), from = (uint32_t)(sx * 65536) + step / 2;
    for (int y = y0; y < y1; y++) {
        uint32_t *o = dst + (size_t)(dy + y) * (size_t)stride + dx;
        int r = MIN((int)(sy + (y + 0.5) * sw / dh), t->ts - 1);
        const uint32_t *p = t->px + (size_t)r * (size_t)t->ts;
        if (same_) {
            memcpy(o + x0, p + x0, (size_t)(x1 - x0) * 4);
            continue;
        }
        uint32_t u = from + step * (uint32_t)x0;
        for (int x = x0; x < x1; x++, u += step)
            o[x] = p[u >> 16];
    }
}

/* two fingers: f = how much farther apart than before, around (x, y) from the middle */
void map_scale(double f, double x, double y, int ts)
{
    map_pan(x, y, ts);
    MAP.k = CLAMP((MAP.k > 0 ? MAP.k : 1) * f, MAP.z <= MAP_ZMIN ? 1 : 0.1, MAP.z >= MAP_ZMAX ? 1.4 : 10);
    while (MAP.k > 1.4143 && MAP.z < MAP_ZMAX)
        MAP.z++, MAP.k /= 2;
    while (MAP.k < 0.7071 && MAP.z > MAP_ZMIN)
        MAP.z--, MAP.k *= 2;
    if (MAP.z >= MAP_ZMAX) /* a quick movement went past the last step: no giant or tiny squares */
        MAP.k = MIN(MAP.k, 1.4143);
    if (MAP.z <= MAP_ZMIN)
        MAP.k = MAX(MAP.k, 1);
    map_pan(-x, -y, ts);
}

void map_draw(uint32_t *dst, int stride, int w, int h, int ts0, uint32_t none)
{
    start();
    int ts = square(ts0);
    double cx, cy, sz = size_of(ts0);
    world(MAP.lat, MAP.lon, sz, &cx, &cy);
    int64_t left = (int64_t)floor(cx) - w / 2, top = (int64_t)floor(cy) - h / 2;
    int n = 1 << MAP.z;
    pthread_mutex_lock(&M.lk);
    M.clock++;
    if (!MAP.moving || !M.ts)
        M.ts = ts; /* made again in this size when the fingers are off */
    M.nwant = 0;
    for (int64_t ty = top < 0 ? -((-top + ts - 1) / ts) : top / ts; ty * ts < top + h; ty++)
        for (int64_t tx = left < 0 ? -((-left + ts - 1) / ts) : left / ts; tx * ts < left + w; tx++) {
            int px = (int)(tx * ts - left), py = (int)(ty * ts - top);
            key_ k = { MAP.z, (int)(((tx % n) + n) % n), (int)ty };
            tile_t *t = NULL;
            int in = ty >= 0 && ty < n;
            if (in) {
                if (M.nwant < WANT)
                    M.want[M.nwant++] = k;
                t = find(k);
            }
            if (t) { /* maybe in another size */
                t->used = M.clock;
                blit(dst, stride, w, h, t, 0, 0, t->ts, px, py, ts, ts);
                continue;
            }
            /* not there yet: a part of a square of less detail */
            int up = 1;
            for (; in && up <= 4 && k.z - up >= 0; up++)
                if ((t = find((key_){ k.z - up, k.x >> up, k.y >> up })))
                    break;
            if (t) {
                double part = (double)t->ts / (1 << up);
                t->used = M.clock;
                blit(dst, stride, w, h, t, (k.x & ((1 << up) - 1)) * part, (k.y & ((1 << up) - 1)) * part, part, px, py, ts, ts);
            } else
                for (int y = MAX(0, -py); y < ts && py + y < h; y++) {
                    uint32_t *o = dst + (size_t)(py + y) * (size_t)stride + px;
                    for (int x = MAX(0, -px); x < ts && px + x < w; x++)
                        o[x] = none;
                }
            /* after zooming out: what was there before, smaller */
            for (int d = 2; d >= 1 && in && k.z + d <= MAP_ZMAX; d--)
                for (int q = 0; q < 1 << (2 * d); q++) {
                    int qx = q & ((1 << d) - 1), qy = q >> d, x0 = qx * ts >> d, y0 = qy * ts >> d;
                    if (!(t = find((key_){ k.z + d, (k.x << d) + qx, (k.y << d) + qy })))
                        continue;
                    t->used = M.clock;
                    blit(dst, stride, w, h, t, 0, 0, t->ts, px + x0, py + y0, ((qx + 1) * ts >> d) - x0, ((qy + 1) * ts >> d) - y0);
                }
        }
    /* the middle first */
    for (int i = 0; i < M.nwant; i++)
        for (int j = i + 1; j < M.nwant; j++) {
            double a = hypot((M.want[i].x + 0.5) * ts - cx, (M.want[i].y + 0.5) * ts - cy);
            double b = hypot((M.want[j].x + 0.5) * ts - cx, (M.want[j].y + 0.5) * ts - cy);
            if (b < a) {
                key_ k = M.want[i];
                M.want[i] = M.want[j];
                M.want[j] = k;
            }
        }
    for (int j = 0; j < M.nmiss; j++) { /* nobody looks there any more */
        int on = 0;
        for (int i = 0; i < M.nwant; i++)
            on |= same(M.want[i], M.miss[j].k);
        if (!on)
            M.miss[j--] = M.miss[--M.nmiss];
    }
    MAP.busy = M.busy;
    MAP.failed = M.failed && M.nmiss;
    pthread_cond_signal(&M.load);
    pthread_cond_signal(&M.fetch);
    pthread_mutex_unlock(&M.lk);
}

void map_leave(void)
{
    if (!M.nwant) /* only this thread fills it */
        return;
    pthread_mutex_lock(&M.lk);
    M.nwant = M.nmiss = 0; /* map_draw() fills both again */
    pthread_cond_signal(&M.fetch);
    pthread_mutex_unlock(&M.lk);
}

int map_fd(void)
{
    return M.fd;
}
int map_take(void)
{
    uint64_t k;
    return M.fd >= 0 && read(M.fd, &k, sizeof k) > 0;
}

int map_put_tile(int z, int x, int y, const uint32_t *px)
{
    char f[700];
    mkdir_p(M.dir);
    name_of(f, sizeof f, (key_){ z, x, y });
    pthread_mutex_lock(&M.lk);
    uint32_t *o = resize(px, 256, M.ts ? M.ts : 384);
    if (o)
        put((key_){ z, x, y }, o, M.ts ? M.ts : 384);
    pthread_mutex_unlock(&M.lk);
    return o ? 0 : -1;
}

int map_selftest(void)
{
    map_t keep = MAP;
    double x, y, la, lo;
    int bad = 0;
    /* square 15/23446/15193 of the usual numbering has this place on it */
    MAP = (map_t){ .lat = 12.9716, .lon = 77.5946, .z = 15 };
    world(MAP.lat, MAP.lon, 256.0 * 32768, &x, &y);
    bad += (int)(x / 256) != 23446 || (int)(y / 256) != 15193;
    place(x, y, 256.0 * 32768, &la, &lo);
    bad += fabs(la - 12.9716) > 1e-7 || fabs(lo - 77.5946) > 1e-7;
    double m = map_metre(256); /* 100 m to the east */
    map_xy(12.9716, 77.5946 + 100 / (111319.49 * cos(12.9716 * M_PI / 180)), 256, &x, &y);
    bad += fabs(x - 100 * m) > 0.5 || fabs(y) > 0.01;
    map_xy(12.98, 77.60, 256, &x, &y); /* a place under the finger stays there */
    map_zoom(2, x, y, 256);
    double x2, y2;
    map_xy(12.98, 77.60, 256, &x2, &y2);
    bad += fabs(x - x2) > 0.01 || fabs(y - y2) > 0.01 || MAP.z != 17;
    double m0 = map_metre(256);
    for (int i = 0; i < 20; i++) /* two fingers: seven times smaller around it */
        map_scale(0.907, x, y, 256);
    map_xy(12.98, 77.60, 256, &x2, &y2);
    bad += fabs(x - x2) > 2 || fabs(y - y2) > 2 || MAP.z != 14 || fabs(map_metre(256) / m0 / pow(0.907, 20) - 1) > 0.01;
    map_zoom(1, 0, 0, 256);
    bad += MAP.k != 1;
    MAP.z = MAP_ZMAX - 1; /* fingers that jump: never more than the last step */
    map_scale(30, 0, 0, 256);
    bad += MAP.z != MAP_ZMAX || MAP.k > 1.42;
    map_zoom(1, 0, 0, 256); /* there is nothing larger: it stays as it is */
    bad += MAP.z != MAP_ZMAX || MAP.k < 1.41;
    MAP.z = MAP_ZMIN + 1;
    MAP.k = 1;
    map_scale(0.01, 0, 0, 256);
    bad += MAP.z != MAP_ZMIN || MAP.k < 1;
    MAP = (map_t){ .lat = 0, .lon = 179.9, .z = 3 };
    map_xy(0, -179.9, 256, &x, &y);
    bad += x < 0 || x > 3;
    map_pan(100, 0, 256);
    bad += MAP.lon > 0;
    printf("map: places and pixels %s\n", bad ? "WRONG" : "ok");
    MAP = keep;
    return bad;
}

/* ---- the receiver ---- */
static int gfd = -1;
static char gb[1000];
static size_t gn;
static int64_t gtry;

int gps_there(void)
{
    static int is = -1;
    if (is < 0)
        is = access("/sbin/bsp-gps", X_OK) == 0 || getenv("TM_ANDROID_SHOTS");
    return is;
}

/* Where the satellites will be in the next days: with it the receiver finds them in seconds, and weaker ones
 * too. It is the chip maker's file for everybody; nothing about this phone or its place is sent. */
#define LTO "https://gllto.glpals.com/7day/v2/latest/lto2.dat"
static atomic_int lto_state; /* 1 = being fetched, 2 = a new one is there */
static void lto_name(char *b, size_t n, const char *end)
{
    snprintf(b, n, "%s/satellites.dat%s", M.dir, end);
}
static double lto_age(void) /* hours */
{
    char f[700];
    struct stat st;
    lto_name(f, sizeof f, "");
    return stat(f, &st) || st.st_size < 1000 ? 1e9 : fabs((double)(time(NULL) - st.st_mtime)) / 3600;
}
static void *lto_get(void *u)
{
    (void)u;
    char f[700], p[700];
    lto_name(f, sizeof f, "");
    lto_name(p, sizeof p, ".new");
    int pem = access("/etc/ssl/cert.pem", R_OK) == 0;
    char *a[] = { "curl", "-sf", "--proto", "=https", "-A", AGENT, "--connect-timeout", "15", "--max-time", "60", "--max-filesize", "300000",
                  "-o", p, LTO, pem ? "--cacert" : NULL, "/etc/ssl/cert.pem", NULL };
    pid_t pid;
    struct stat s;
    int st = -1;
    mkdir_p(M.dir);
    if (posix_spawnp(&pid, "curl", NULL, NULL, a, environ) == 0)
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    int ok = st == 0 && stat(p, &s) == 0 && s.st_size > 1000 && rename(p, f) == 0;
    if (!ok)
        unlink(p);
    LOG("gps: satellite data %s", ok ? "fetched" : "could not be fetched");
    atomic_store(&lto_state, ok ? 2 : 0);
    return NULL;
}
/* It goes to the helper piece by piece: that one may be busy with its driver for seconds, and neither may the
 * screen wait for it nor may it get a half file. */
static uint8_t *lto;
static size_t lto_n, lto_at;
static void lto_drop(void)
{
    free(lto);
    lto = NULL;
    lto_n = lto_at = 0;
}
static void lto_load(void)
{
    enum { MOST = 300000, HEAD = 32 };
    char f[700];
    int fetched = 2;
    atomic_compare_exchange_strong(&lto_state, &fetched, 0); /* this is the new one */
    lto_drop();
    lto_name(f, sizeof f, "");
    FILE *p = fopen(f, "rbe");
    lto = p ? malloc(HEAD + MOST) : NULL;
    size_t n = lto ? fread(lto + HEAD, 1, MOST, p) : 0;
    if (p)
        fclose(p);
    if (n < 1000) {
        lto_drop();
        return;
    }
    char h[HEAD];
    int k = snprintf(h, sizeof h, "lto\t%d\n", (int)n);
    lto_at = (size_t)(HEAD - k);
    memcpy(lto + lto_at, h, (size_t)k);
    lto_n = HEAD + n;
}
static void lto_push(void)
{
    while (lto && lto_at < lto_n) {
        ssize_t w = send(gfd, lto + lto_at, lto_n - lto_at, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return; /* later; when the helper has gone gps_take() sees it */
        lto_at += (size_t)w;
    }
    lto_drop();
}
/* About where it is. The receiver then knows which satellites are above and how fast they come or go, and hears
 * them where it heard none in four minutes without (GT-I9082, in a room). The position found last is the best
 * guess, but what the person says goes before it: the place the way is to begin at. Else what the map shows, when
 * that is no whole country. A guess that was wrong is followed by the next one. */
static struct { double lat, lon; int there; } hint;
static int place_tried; /* 0 = none given yet, 1 = given, 2 = taken back: the guess may have been wrong */
static int found; /* since it was switched on */
static int64_t place_at, saved_at;
static void fix_name(char *b, size_t n)
{
    snprintf(b, n, "%s/found.conf", M.dir);
}
static void fix_save(void)
{
    char f[700], b[120];
    fix_name(f, sizeof f);
    int n = snprintf(b, sizeof b, "%.4f %.4f %lld\n", GPS.lat, GPS.lon, (long long)time(NULL));
    if (M.dir[0] && mkdir_p(M.dir) == 0 && write_file_atomic(f, b, (size_t)n) == 0)
        chmod(f, 0600);
}
static unsigned wrong; /* guesses taken back: the next one comes from elsewhere */
static double gps_guess(double *la, double *lo) /* metres it may be off; 0 = no idea */
{
    struct { double la, lo, m; } c[3];
    unsigned n = 0;
    char f[700], b[120];
    double x, y;
    long long t;
    if (hint.there) { /* the person said so */
        c[n].la = hint.lat, c[n].lo = hint.lon;
        c[n++].m = 30000;
    }
    fix_name(f, sizeof f);
    if (read_small_file(f, b, sizeof b) >= 0 && sscanf(b, "%lf %lf %lld", &x, &y, &t) == 3 && fabs(x) <= 90 && fabs(y) <= 180) {
        double h = floor(fabs((double)(time(NULL) - (time_t)t)) / 3600);
        if (h < 30 * 24) {
            c[n].la = x, c[n].lo = y;
            c[n++].m = MIN(10000 + 3000 * h, 150000);
        }
    }
    if (MAP.z >= 9) {
        c[n].la = MAP.lat, c[n].lo = MAP.lon;
        c[n++].m = 50000;
    }
    if (!n)
        return 0;
    *la = c[wrong % n].la, *lo = c[wrong % n].lo;
    return c[wrong % n].m;
}
static void place_send(int known)
{
    char b[100];
    double la = 0, lo = 0, m = known ? gps_guess(&la, &lo) : 0;
    if (gfd < 0 || lto || (known && m <= 0))
        return; /* not into the middle of the satellites' data */
    int n = snprintf(b, sizeof b, "pos\t%.4f\t%.4f\t%.0f\n", la, lo, m);
    if (send(gfd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) == n) {
        place_tried = known ? 1 : 2;
        wrong += !known;
        place_at = now_ms();
    }
}
static void place_tick(void)
{
    if (found)
        return;
    if (!place_tried || (place_tried == 2 && now_ms() - place_at > 240000))
        place_send(1);
    else if (place_tried == 1 && now_ms() - place_at > 240000 && GPS.seen < 3)
        place_send(0);
}
void gps_hint(double lat, double lon)
{
    hint.lat = lat, hint.lon = lon, hint.there = 1;
    wrong = 0;
    place_tried = 0; /* gps_tick() sends it */
}

int gps_tick(void) /* while the map is looked at */
{
    static int64_t next;
    static int tries;
    if (gfd < 0 || !M.dir[0])
        return 0;
    lto_push();
    place_tick();
    int st = atomic_load(&lto_state);
    if (st == 2 && !lto) {
        lto_load();
        lto_push();
    } else if (!st && now_ms() >= next && !MAP.offline) {
        next = now_ms() + (60000LL << MIN(tries, 3)); /* up to 8 minutes when it does not come */
        if (lto_age() < 24) {
            tries = 0;
            return lto != NULL;
        }
        tries++;
        atomic_store(&lto_state, 1);
        pthread_t t;
        if (pthread_create(&t, NULL, lto_get, NULL) == 0)
            pthread_detach(t);
        else
            atomic_store(&lto_state, 0);
    }
    return lto != NULL;
}

void gps_on(int on)
{
    if (!on) {
        if (gfd >= 0)
            close(gfd); /* the helper switches it off */
        gfd = -1;
        GPS.on = 0;
        lto_drop();
        return;
    }
    if (gfd >= 0 || !gps_there() || now_ms() < gtry)
        return;
    gtry = now_ms() + 5000;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path + 1, "bspgps", 6);
    gfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0); /* a helper that hangs must not stop the screen */
    if (gfd < 0 || connect(gfd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 7)) < 0) {
        if (gfd >= 0)
            close(gfd);
        gfd = -1;
        GPS.fails++;
        return;
    }
    gn = 0;
    GPS.on = 1;
    GPS.fails = 0;
    GPS.seen = GPS.used = GPS.best = GPS.above = 0;
    found = place_tried = 0;
    place_send(1); /* before the satellites' data */
    GPS.since = now_ms();
    if (lto_age() < 24 * 7)
        lto_load(); /* gps_tick() sends it */
}
int gps_fd(void)
{
    return gfd;
}

int gps_take(void)
{
    int what = 0;
    while (gfd >= 0) {
        ssize_t n = recv(gfd, gb + gn, sizeof gb - 1 - gn, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && errno == EAGAIN)
            break;
        if (n <= 0) {
            gps_on(0);
            return 1;
        }
        gn += (size_t)n;
        gb[gn] = 0;
        for (char *e; (e = strchr(gb, '\n'));) {
            *e = 0;
            double la, lo, al, sp, be, ac;
            int s, us, b, up = 0;
            if (sscanf(gb, "fix %lf %lf %lf %lf %lf %lf", &la, &lo, &al, &sp, &be, &ac) == 6 && fabs(la) <= 90 && fabs(lo) <= 180) {
                if (!GPS.at)
                    LOG("gps: a position after %d s", (int)((now_ms() - GPS.since) / 1000));
                GPS.lat = la;
                GPS.lon = lo;
                GPS.alt = al;
                GPS.speed = (float)sp;
                GPS.bearing = (float)be;
                GPS.acc = (float)ac;
                GPS.at = now_ms();
                GPS.have = what = found = 1;
                hint.there = 0;
                wrong = 0;
                if (!saved_at || GPS.at - saved_at > 300000) {
                    saved_at = GPS.at;
                    fix_save();
                }
            } else if (sscanf(gb, "sat %d %d %d %d", &s, &us, &b, &up) >= 3) {
                what |= s != GPS.seen || us != GPS.used || b != GPS.best || up != GPS.above;
                GPS.above = up;
                GPS.seen = s;
                GPS.used = us;
                GPS.best = b;
            }
            gn -= (size_t)(e + 1 - gb);
            memmove(gb, e + 1, gn + 1);
        }
        if (gn >= sizeof gb - 1)
            gn = 0;
    }
    return what;
}

/* the helper's lines, and what it is told about the place: a pipe instead of it */
int gps_selftest(const char *dir)
{
    gps_t keep = GPS;
    map_t mk = MAP;
    char dk[sizeof M.dir], b[300], f[700];
    int p[2], bad = 0;
    str_copy(dk, sizeof dk, M.dir);
    str_copy(M.dir, sizeof M.dir, dir);
    fix_name(f, sizeof f);
    unlink(f);
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, p))
        return 1;
    gfd = p[0];
    gn = 0;
    GPS = (gps_t){ .on = 1 };
#define TOLD(want) (n = recv(p[1], b, sizeof b - 1, 0), b[n > 0 ? n : 0] = 0, n > 0 ? !strcmp(b, want) : !*(want))
    ssize_t n;
    MAP = (map_t){ .lat = 20, .lon = 78, .z = 4 };
    found = place_tried = 0;
    place_tick();
    bad += !TOLD(""); /* a whole country is no place */
    MAP.z = 12;
    place_tick();
    place_tick();
    bad += !TOLD("pos\t20.0000\t78.0000\t50000\n");
    gps_hint(21, -79.5);
    place_tick();
    bad += !TOLD("pos\t21.0000\t-79.5000\t30000\n");
    place_at -= 300000; /* nothing heard for so long: it was wrong */
    place_tick();
    bad += !TOLD("pos\t0.0000\t0.0000\t0\n");
    const char *l = "sat\t3\t0\t11\t12\nsat\t2\t1\t9\nfix\t20.5\t78.25\t-1\t0\t-1\t8\t1700000000\n";
    bad += write(p[1], l, strlen(l)) < 0 || !gps_take();
    bad += GPS.seen != 2 || GPS.above != 0 || !GPS.have || GPS.lat != 20.5 || GPS.acc != 8;
    place_at -= 300000;
    place_tick();
    bad += !TOLD(""); /* it knows better now */
    found = place_tried = 0;
    place_tick();
    bad += !TOLD("pos\t20.5000\t78.2500\t10000\n"); /* the next time from there */
    GPS.seen = 0;
    place_at -= 300000;
    place_tick();
    bad += !TOLD("pos\t0.0000\t0.0000\t0\n");
    place_at -= 300000;
    place_tick();
    bad += !TOLD("pos\t20.0000\t78.0000\t50000\n"); /* it was not there: what the map shows */
    gps_hint(22, 79);
    place_tick();
    bad += !TOLD("pos\t22.0000\t79.0000\t30000\n"); /* said by the person, before what was found */
#undef TOLD
    printf("map: the receiver is told about the place: %s\n", bad ? "WRONG" : "ok");
    close(p[0]);
    close(p[1]);
    unlink(f);
    gfd = -1;
    found = place_tried = hint.there = 0;
    saved_at = 0;
    wrong = 0;
    GPS = keep;
    MAP = mk;
    str_copy(M.dir, sizeof M.dir, dk);
    return bad;
}
