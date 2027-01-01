/* map.c - see map.h. Squares of the map come from OpenStreetMap's server with curl, a few at a time
 * and only the ones on the screen, and stay in a folder. */
#include "map.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <spawn.h>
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
enum { KEEP = 40, WANT = 40, BATCH = 4, OLD_DAYS = 60, DISK_MB = 150 };
extern char **environ;

map_t MAP = { .lat = 20, .lon = 78, .z = 4 };
gps_t GPS;

typedef struct {
    int z, x, y;
} key_;
typedef struct {
    key_ k;
    uint32_t *px;
    int ts;
    unsigned used;
} tile_t;
static struct {
    pthread_mutex_t lk;
    pthread_cond_t load, fetch;
    int started, fd, ts;
    char dir[600];
    tile_t t[KEEP];
    unsigned clock;
    key_ want[WANT], miss[WANT];
    int nwant, nmiss;
    int64_t retry; /* nothing is fetched before */
    int busy, failed, nbroken;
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
    if (!v) {
        v = &M.t[0];
        for (int i = 1; i < KEEP; i++)
            if (M.t[i].used < v->used)
                v = &M.t[i];
    }
    free(v->px);
    *v = (tile_t){ k, px, ts, M.clock };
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
                miss |= same(M.miss[j], M.want[i]);
            if ((!t || t->ts != ts) && !miss)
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
            M.miss[M.nmiss++] = k;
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

static void *fetcher(void *u)
{
    (void)u;
    tidy();
    pthread_mutex_lock(&M.lk);
    for (;;) {
        key_ k[BATCH];
        int n = 0;
        int64_t now = now_ms();
        for (int i = 0; i < M.nwant && n < BATCH && now >= M.retry && !MAP.offline; i++) /* what is on the screen now */
            for (int j = 0; j < M.nmiss; j++)
                if (same(M.want[i], M.miss[j]))
                    k[n++] = M.want[i];
        if (!n) {
            if (M.busy) {
                M.busy = 0;
                wake();
            }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += now < M.retry ? 2 : 60;
            pthread_cond_timedwait(&M.fetch, &M.lk, &ts);
            continue;
        }
        M.busy = 1;
        pthread_mutex_unlock(&M.lk);
        static char url[BATCH][100], out[BATCH][720];
        char *a[40];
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
        a[c++] = "2";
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
        int st = -1, ok = 0;
        if (posix_spawnp(&pid, "curl", NULL, NULL, a, environ) == 0)
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        int got[BATCH];
        for (int i = 0; i < n; i++) {
            struct stat s;
            char f[700];
            name_of(f, sizeof f, k[i]);
            FILE *p = stat(out[i], &s) == 0 && s.st_size > 60 ? fopen(out[i], "rbe") : NULL;
            unsigned char e[8] = ""; /* a PNG that is whole ends like this */
            got[i] = p && fseek(p, -8, SEEK_END) == 0 && fread(e, 1, 8, p) == 8 && !memcmp(e, "IEND\xAE\x42\x60\x82", 8);
            if (p)
                fclose(p);
            got[i] = got[i] && rename(out[i], f) == 0;
            if (!got[i])
                unlink(out[i]);
            ok += got[i];
        }
        pthread_mutex_lock(&M.lk);
        for (int i = 0; i < n; i++)
            for (int j = 0; j < M.nmiss && got[i]; j++)
                if (same(M.miss[j], k[i])) {
                    M.miss[j] = M.miss[--M.nmiss];
                    tile_t *t = find(k[i]);
                    if (t)
                        t->ts = 0; /* loaded again */
                    break;
                }
        M.failed = !ok;
        if (ok < n)
            M.retry = MAX(M.retry, now_ms() + (ok ? 2000 : 10000));
        if (!ok)
            LOG("map: nothing could be fetched (%d)", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        pthread_cond_signal(&M.load);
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
static double size_of(int ts)
{
    return (double)ts * (double)(1 << MAP.z);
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
    int z = CLAMP(MAP.z + d, MAP_ZMIN, MAP_ZMAX);
    if (z == MAP.z)
        return;
    map_pan(dx, dy, ts);
    MAP.z = z;
    map_pan(-dx, -dy, ts);
}
double map_metre(int ts)
{
    return size_of(ts) / (40075016.7 * cos(MAP.lat * M_PI / 180));
}

static void blit(uint32_t *dst, int stride, int w, int h, const uint32_t *src, int ts, int dx, int dy)
{
    int x0 = MAX(0, -dx), x1 = MIN(ts, w - dx);
    for (int y = MAX(0, -dy); y < ts && dy + y < h && x1 > x0; y++)
        memcpy(dst + (size_t)(dy + y) * (size_t)stride + dx + x0, src + (size_t)y * (size_t)ts + x0, (size_t)(x1 - x0) * 4);
}

void map_draw(uint32_t *dst, int stride, int w, int h, int ts, uint32_t none)
{
    start();
    double cx, cy, sz = size_of(ts);
    world(MAP.lat, MAP.lon, sz, &cx, &cy);
    int64_t left = (int64_t)floor(cx) - w / 2, top = (int64_t)floor(cy) - h / 2;
    int n = 1 << MAP.z;
    pthread_mutex_lock(&M.lk);
    M.clock++;
    M.ts = ts;
    M.nwant = 0;
    for (int64_t ty = top < 0 ? -1 : top / ts; ty * ts < top + h; ty++)
        for (int64_t tx = left < 0 ? -((-left + ts - 1) / ts) : left / ts; tx * ts < left + w; tx++) {
            int px = (int)(tx * ts - left), py = (int)(ty * ts - top);
            key_ k = { MAP.z, (int)(((tx % n) + n) % n), (int)ty };
            tile_t *t = NULL;
            if (ty >= 0 && ty < n) {
                if (M.nwant < WANT)
                    M.want[M.nwant++] = k;
                t = find(k);
            }
            if (t && t->ts == ts) {
                t->used = M.clock;
                blit(dst, stride, w, h, t->px, ts, px, py);
                continue;
            }
            /* not there yet: a part of a square of less detail */
            int up = 1;
            for (t = NULL; ty >= 0 && ty < n && up <= 4 && k.z - up >= 0; up++) {
                t = find((key_){ k.z - up, k.x >> up, k.y >> up });
                if (t && t->ts == ts)
                    break;
                t = NULL;
            }
            int ox = t ? (k.x & ((1 << up) - 1)) * ts : 0, oy = t ? (k.y & ((1 << up) - 1)) * ts : 0;
            if (t)
                t->used = M.clock;
            for (int y = MAX(0, -py); y < ts && py + y < h; y++) {
                uint32_t *o = dst + (size_t)(py + y) * (size_t)stride + px;
                const uint32_t *r = t ? t->px + (size_t)((oy + y) >> up) * (size_t)ts : NULL;
                for (int x = MAX(0, -px); x < ts && px + x < w; x++)
                    o[x] = r ? r[(ox + x) >> up] : none;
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
            on |= same(M.want[i], M.miss[j]);
        if (!on)
            M.miss[j--] = M.miss[--M.nmiss];
    }
    MAP.busy = M.busy;
    MAP.failed = M.failed && M.nmiss;
    pthread_cond_signal(&M.load);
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

void gps_on(int on)
{
    if (!on) {
        if (gfd >= 0)
            close(gfd); /* the helper switches it off */
        gfd = -1;
        GPS.on = 0;
        return;
    }
    if (gfd >= 0 || !gps_there() || now_ms() < gtry)
        return;
    gtry = now_ms() + 5000;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path + 1, "bspgps", 6);
    gfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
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
    GPS.seen = GPS.used = GPS.best = 0;
    GPS.since = now_ms();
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
            int s, us, b;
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
                GPS.have = what = 1;
            } else if (sscanf(gb, "sat %d %d %d", &s, &us, &b) == 3) {
                what |= s != GPS.seen || us != GPS.used || b != GPS.best;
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
