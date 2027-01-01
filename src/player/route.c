/* route.c - see route.h */
#include "route.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>

#define AGENT "MapViewer/1.0"
#define SEARCH_AT "https://photon.komoot.io/api/"
#define ROUTE_AT "https://routing.openstreetmap.de/"
enum { MAX_ANSWER = 24 << 20, MAX_POINTS = 200000, MAX_TURNS = 3000, MAX_FOUND = 10 };
extern char **environ;

route_t RT;

/* ---- JSON: only what is needed here. A pointer is at the beginning of a value; NULL = not there */
static const char *js_ws(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        p++;
    return p;
}
static const char *js_skip(const char *p) /* to after the value */
{
    int deep = 0;
    p = js_ws(p);
    do {
        if (*p == '"') {
            for (p++; *p && *p != '"'; p++)
                if (*p == '\\' && p[1])
                    p++;
            if (!*p)
                return NULL;
            p++;
        } else if (*p == '{' || *p == '[') {
            deep++;
            p++;
        } else if (*p == '}' || *p == ']') {
            if (--deep < 0)
                return NULL;
            p++;
        } else if (!*p) {
            return NULL;
        } else if (deep && (*p == ',' || *p == ':')) {
            p++;
        } else {
            const char *q = p;
            while (*p && !strchr(",:]}[{\" \n\r\t", *p))
                p++;
            if (p == q)
                return NULL;
        }
        p = js_ws(p);
    } while (deep);
    return p;
}
static const char *js_get(const char *o, const char *key)
{
    size_t n = strlen(key);
    if (!o || *(o = js_ws(o)) != '{')
        return NULL;
    for (o = js_ws(o + 1); o && *o == '"';) {
        int hit = !strncmp(o + 1, key, n) && o[n + 1] == '"';
        o = js_skip(o);
        if (!o || *o != ':')
            return NULL;
        o = js_ws(o + 1);
        if (hit)
            return o;
        o = js_skip(o);
        if (!o || *o != ',')
            return NULL;
        o = js_ws(o + 1);
    }
    return NULL;
}
static const char *js_first(const char *a) /* of an array */
{
    if (!a || *(a = js_ws(a)) != '[')
        return NULL;
    a = js_ws(a + 1);
    return *a == ']' ? NULL : a;
}
static const char *js_next(const char *v)
{
    v = js_skip(v);
    return v && *v == ',' ? js_ws(v + 1) : NULL;
}
static double js_num(const char *v, double none)
{
    char *e;
    if (!v)
        return none;
    double d = strtod(v, &e);
    return e == v || !isfinite(d) ? none : d;
}
static int js_hex(const char *p)
{
    int v = 0;
    for (int i = 0; i < 4; i++) {
        int c = p[i] | 32, x = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (x < 0)
            return -1;
        v = v << 4 | x;
    }
    return v;
}
/* as UTF-8, without control characters; 1 = there is a text */
static int js_str(const char *v, char *b, size_t n)
{
    size_t o = 0;
    b[0] = 0;
    if (!v || *v != '"')
        return 0;
    for (v++; *v && *v != '"'; v++) {
        unsigned c = (unsigned char)*v;
        if (c == '\\') {
            v++;
            if (!*v)
                break;
            c = *v == 'n' || *v == 't' || *v == 'r' || *v == 'b' || *v == 'f' ? ' ' : (unsigned char)*v;
            if (*v == 'u') {
                int x = js_hex(v + 1);
                if (x < 0)
                    continue;
                v += 4;
                if (x >= 0xD800 && x < 0xDC00 && v[1] == '\\' && v[2] == 'u') {
                    int y = js_hex(v + 3);
                    if (y >= 0xDC00 && y < 0xE000) {
                        x = 0x10000 + ((x - 0xD800) << 10) + (y - 0xDC00);
                        v += 6;
                    }
                }
                if (x < 32 || (x >= 0xD800 && x < 0xE000))
                    continue;
                char u[4];
                int k = 0;
                if (x < 0x80)
                    u[k++] = (char)x;
                else if (x < 0x800)
                    u[k++] = (char)(0xC0 | x >> 6), u[k++] = (char)(0x80 | (x & 63));
                else if (x < 0x10000)
                    u[k++] = (char)(0xE0 | x >> 12), u[k++] = (char)(0x80 | (x >> 6 & 63)), u[k++] = (char)(0x80 | (x & 63));
                else
                    u[k++] = (char)(0xF0 | x >> 18), u[k++] = (char)(0x80 | (x >> 12 & 63)), u[k++] = (char)(0x80 | (x >> 6 & 63)),
                    u[k++] = (char)(0x80 | (x & 63));
                if (o + (size_t)k >= n)
                    break;
                memcpy(b + o, u, (size_t)k);
                o += (size_t)k;
                continue;
            }
        }
        if (o + 1 >= n)
            break;
        b[o++] = c < 32 ? ' ' : (char)c;
    }
    while (o && ((unsigned char)b[o - 1] & 0xC0) == 0x80) { /* not half a letter at the end */
        size_t k = o - 1;
        while (k && ((unsigned char)b[k] & 0xC0) == 0x80)
            k--;
        unsigned char l = (unsigned char)b[k];
        size_t want = l >= 0xF0 ? 4 : l >= 0xE0 ? 3 : l >= 0xC0 ? 2 : 1;
        if (k + want > o)
            o = k;
        break;
    }
    b[o] = 0;
    return o > 0;
}

/* ---- answers */
typedef struct {
    int kind; /* 1 search, 2 route */
    int gen, way, bad;
    spot_t *found;
    int nfound;
    float *pt, *at;
    double ox, oy;
    int n, nturn;
    turn_t *turn;
    float len, secs, start, gap;
    spot_t dest;
} answer_t;
static void drop(answer_t *a)
{
    free(a->found);
    free(a->pt);
    free(a->at);
    free(a->turn);
    memset(a, 0, sizeof *a);
}

static double metres(double la, double lo, double la2, double lo2)
{
    double x = (lo2 - lo) * cos((la + la2) * M_PI / 360), y = la2 - la;
    return hypot(x, y) * 111319.49;
}
static void read_search(const char *j, answer_t *a)
{
    a->found = calloc(MAX_FOUND, sizeof *a->found);
    const char *fs = js_get(j, "features");
    a->bad = !a->found || !fs;
    for (const char *f = a->bad ? NULL : js_first(fs); f && a->nfound < MAX_FOUND; f = js_next(f)) {
        const char *p = js_get(f, "properties"), *c = js_first(js_get(js_get(f, "geometry"), "coordinates"));
        spot_t *s = &a->found[a->nfound];
        double lon = js_num(c, 999), lat = js_num(c ? js_next(c) : NULL, 999);
        if (fabs(lat) > 85 || fabs(lon) > 180)
            continue;
        memset(s, 0, sizeof *s);
        s->lat = lat;
        s->lon = lon;
        char street[96], no[24], t[96];
        int st = js_str(js_get(p, "street"), street, sizeof street);
        if (st && js_str(js_get(p, "housenumber"), no, sizeof no)) {
            size_t l = strlen(street);
            snprintf(street + l, sizeof street - l, " %s", no);
        }
        if (!js_str(js_get(p, "name"), s->name, sizeof s->name)) {
            if (!st)
                continue;
            str_copy(s->name, sizeof s->name, street);
            st = 0;
        }
        static const char *const part[] = { "street", "district", "city", "state", "country" };
        size_t o = 0;
        for (int i = st ? 0 : 1; i < 5; i++) {
            if (!i)
                str_copy(t, sizeof t, street);
            else if (!js_str(js_get(p, part[i]), t, sizeof t))
                continue;
            if (!strcmp(t, s->name) || (o && strstr(s->where, t)))
                continue;
            int k = snprintf(s->where + o, sizeof s->where - o, "%s%s", o ? ", " : "", t);
            if (k < 0 || (size_t)k >= sizeof s->where - o) {
                s->where[o] = 0;
                break;
            }
            o += (size_t)k;
        }
        int twice = 0; /* each entrance of a station is a place of its own */
        for (int i = 0; i < a->nfound; i++)
            twice |= !strcmp(a->found[i].name, s->name) && metres(a->found[i].lat, a->found[i].lon, lat, lon) < 400;
        a->nfound += !twice;
    }
}

static void to_world(double lat, double lon, double *x, double *y)
{
    double s = sin(CLAMP(lat, -85.05, 85.05) * M_PI / 180);
    *x = (lon + 180) / 360;
    *y = 0.5 - log((1 + s) / (1 - s)) / (4 * M_PI);
}

static int kind_of(const char *type, const char *mod)
{
    static const struct { const char *m; int k; } v[] = {
        { "uturn", TURN_BACK },       { "sharp right", TURN_SHARP_RIGHT }, { "right", TURN_RIGHT }, { "slight right", TURN_SLIGHT_RIGHT },
        { "sharp left", TURN_SHARP_LEFT }, { "left", TURN_LEFT },          { "slight left", TURN_SLIGHT_LEFT },
    };
    if (!strcmp(type, "arrive"))
        return TURN_ARRIVE;
    if (!strcmp(type, "depart") || !strcmp(type, "notification") || !strncmp(type, "exit r", 6))
        return TURN_NONE;
    if (!strcmp(type, "roundabout") || !strcmp(type, "rotary"))
        return TURN_ROUND;
    int k = TURN_STRAIGHT;
    for (size_t i = 0; i < ARRAY_LEN(v); i++)
        if (!strcmp(mod, v[i].m))
            k = v[i].k;
    /* the road only gets another name, or goes on */
    if (!strcmp(type, "new name") || (k == TURN_STRAIGHT && (!strcmp(type, "continue") || !strcmp(type, "turn"))))
        return TURN_NONE;
    return k;
}

static void read_route(const char *j, answer_t *a)
{
    char code[32];
    const char *r = js_first(js_get(j, "routes"));
    js_str(js_get(j, "code"), code, sizeof code);
    a->bad = 1;
    if (strcmp(code, "Ok") || !r) {
        if (!strcmp(code, "NoRoute") || !strcmp(code, "NoSegment"))
            a->bad = 2;
        return;
    }
    a->len = (float)js_num(js_get(r, "distance"), 0);
    a->secs = (float)js_num(js_get(r, "duration"), 0);
    /* the line: differences of 1/100000 degree, 5 bits a letter */
    const char *g = js_get(r, "geometry");
    size_t gl = g && *g == '"' ? strcspn(g + 1, "\"") : 0;
    int cap = (int)MIN(gl / 2 + 1, (size_t)MAX_POINTS);
    a->pt = malloc((size_t)cap * 2 * sizeof *a->pt);
    a->at = malloc((size_t)cap * sizeof *a->at);
    a->turn = calloc(MAX_TURNS, sizeof *a->turn);
    if (!gl || !a->pt || !a->at || !a->turn)
        return;
    int64_t v[2] = { 0, 0 };
    double la = 0, lo = 0, all = 0;
    const char *p = g + 1, *e = p + gl;
    while (p < e && a->n < cap) {
        int ok = 1;
        for (int i = 0; i < 2 && ok; i++) {
            int64_t d = 0;
            int sh = 0, c = 32;
            while (c >= 32 && sh < 40) {
                if (p < e && *p == '\\') /* JSON writes it twice */
                    p++;
                if (p >= e) {
                    ok = 0;
                    break;
                }
                c = *p++ - 63;
                if (c < 0 || c > 63) {
                    ok = 0;
                    break;
                }
                d |= (int64_t)(c & 31) << sh;
                sh += 5;
            }
            v[i] += d & 1 ? ~(d >> 1) : d >> 1;
        }
        double la2 = (double)v[0] / 1e5, lo2 = (double)v[1] / 1e5, x, y;
        if (!ok || fabs(la2) > 90 || fabs(lo2) > 180)
            break;
        to_world(la2, lo2, &x, &y);
        if (!a->n)
            a->ox = x, a->oy = y;
        else
            all += metres(la, lo, la2, lo2);
        a->pt[2 * a->n] = (float)(x - a->ox);
        a->pt[2 * a->n + 1] = (float)(y - a->oy);
        a->at[a->n++] = (float)all;
        la = la2, lo = lo2;
    }
    if (a->n < 2 || p < e) /* too long, or damaged: a part of it would mislead */
        return;
    double way = 0, secs = 0;
    for (const char *l = js_first(js_get(r, "legs")); l; l = js_next(l))
        for (const char *s = js_first(js_get(l, "steps")); s; s = js_next(s)) {
            const char *m = js_get(s, "maneuver");
            char type[32], mod[24], ref[40];
            turn_t *t = &a->turn[a->nturn];
            js_str(js_get(m, "type"), type, sizeof type);
            js_str(js_get(m, "modifier"), mod, sizeof mod);
            t->kind = kind_of(type, mod);
            t->exit = (int)js_num(js_get(m, "exit"), 0);
            t->at = (float)way;
            t->t = (float)secs;
            if (!js_str(js_get(s, "name"), t->road, sizeof t->road) && js_str(js_get(s, "ref"), ref, sizeof ref))
                str_copy(t->road, sizeof t->road, ref);
            way += MAX(js_num(js_get(s, "distance"), 0), 0);
            secs += MAX(js_num(js_get(s, "duration"), 0), 0);
            if (t->kind != TURN_NONE && (a->nturn < MAX_TURNS - 1 || t->kind == TURN_ARRIVE)) /* the last place is for the end */
                a->nturn++;
            else {
                if (!strncmp(type, "exit r", 6) && a->nturn && t[-1].kind == TURN_ROUND && !t[-1].road[0])
                    str_copy(t[-1].road, sizeof t->road, t->road);
                memset(t, 0, sizeof *t);
            }
        }
    const char *w = js_first(js_get(j, "waypoints"));
    a->start = (float)js_num(js_get(w, "distance"), 0);
    for (; w; w = js_next(w))
        a->gap = (float)js_num(js_get(w, "distance"), 0);
    /* both lengths are a little different: the turns are put on the line */
    for (int i = 0; i < a->nturn && way > 0; i++)
        a->turn[i].at *= (float)(all / way);
    a->len = (float)all;
    a->bad = 0;
}

/* ---- the one that asks */
typedef struct {
    int kind, gen, way;
    char url[700];
    spot_t dest;
} job_t;
static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    int started, fd, gen[3];
    job_t job[3]; /* one waits of each kind */
    answer_t done[3];
} R = { .lk = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .fd = -1 };

static int stale(const job_t *j)
{
    pthread_mutex_lock(&R.lk);
    int s = j->gen != R.gen[j->kind];
    pthread_mutex_unlock(&R.lk);
    return s;
}

static char *ask(const job_t *j)
{
    int p[2];
    if (pipe2(p, O_CLOEXEC))
        return NULL;
    int pem = access("/etc/ssl/cert.pem", R_OK) == 0;
    char *a[] = { "curl", "-s", "--proto", "=https", "--compressed", "-A", AGENT, "--connect-timeout", "15", "--max-time", "60", (char *)j->url,
                  pem ? "--cacert" : NULL, "/etc/ssl/cert.pem", NULL };
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, p[1], 1);
    pid_t pid;
    int st = -1, ok = posix_spawnp(&pid, "curl", &fa, NULL, a, environ) == 0;
    posix_spawn_file_actions_destroy(&fa);
    close(p[1]);
    char *b = NULL;
    size_t n = 0, cap = 0;
    while (ok) {
        struct pollfd q = { p[0], POLLIN, 0 };
        int r = poll(&q, 1, 250);
        if (stale(j)) /* nobody waits for it any more */
            break;
        if (r == 0 || (r < 0 && errno == EINTR))
            continue;
        if (n + 65537 > cap) {
            char *c = cap < MAX_ANSWER ? realloc(b, cap ? cap * 2 : 131072) : NULL;
            if (!c)
                break;
            b = c;
            cap = cap ? cap * 2 : 131072;
        }
        ssize_t k = read(p[0], b + n, cap - n - 1);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0) {
            ok = 2;
            break;
        }
        n += (size_t)k;
    }
    close(p[0]);
    if (ok) {
        if (ok != 2)
            kill(pid, SIGKILL);
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    }
    if (ok != 2 || st || !n) {
        free(b);
        return NULL;
    }
    b[n] = 0;
    return b;
}

static void *worker(void *u)
{
    (void)u;
    pthread_mutex_lock(&R.lk);
    for (;;) {
        while (!R.job[1].kind && !R.job[2].kind)
            pthread_cond_wait(&R.cv, &R.lk);
        int k = R.job[2].kind ? 2 : 1;
        job_t j = R.job[k];
        R.job[k].kind = 0;
        pthread_mutex_unlock(&R.lk);
        answer_t a = { .kind = j.kind, .gen = j.gen, .way = j.way, .bad = 1, .dest = j.dest };
        char *t = ask(&j);
        if (t && j.kind == 1)
            read_search(t, &a);
        else if (t)
            read_route(t, &a);
        free(t);
        pthread_mutex_lock(&R.lk);
        if (a.gen == R.gen[a.kind]) {
            drop(&R.done[a.kind]);
            R.done[a.kind] = a;
            uint64_t one = 1;
            if (write(R.fd, &one, sizeof one) < 0) {}
        } else
            drop(&a);
    }
    return NULL;
}

static void put_job(job_t *j)
{
    if (RT.offline)
        return;
    pthread_mutex_lock(&R.lk);
    if (!R.started) {
        pthread_t t;
        pthread_attr_t at;
        R.started = 1;
        R.fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&at, 256 * 1024);
        if (pthread_create(&t, &at, worker, NULL))
            LOG("route: no thread");
        pthread_attr_destroy(&at);
    }
    j->gen = ++R.gen[j->kind];
    R.job[j->kind] = *j;
    pthread_cond_signal(&R.cv);
    pthread_mutex_unlock(&R.lk);
}

void route_search(const char *words, double lat, double lon)
{
    static const char hex[] = "0123456789ABCDEF";
    job_t j = { .kind = 1 };
    size_t o = (size_t)snprintf(j.url, sizeof j.url, SEARCH_AT "?limit=%d&lang=en&lat=%.2f&lon=%.2f&q=", MAX_FOUND, lat, lon);
    for (const unsigned char *p = (const unsigned char *)words; *p && o + 4 < sizeof j.url; p++) {
        if ((*p >= '0' && *p <= '9') || ((*p | 32) >= 'a' && (*p | 32) <= 'z'))
            j.url[o++] = (char)*p;
        else {
            j.url[o++] = '%';
            j.url[o++] = hex[*p >> 4];
            j.url[o++] = hex[*p & 15];
        }
    }
    j.url[o] = 0;
    RT.searching = 1;
    RT.search_failed = 0;
    put_job(&j);
}

void route_find(const spot_t *to, double lat, double lon, int way)
{
    static const char *const at[] = { "routed-car/route/v1/driving", "routed-bike/route/v1/bike", "routed-foot/route/v1/foot" };
    job_t j = { .kind = 2, .way = way, .dest = *to };
    snprintf(j.url, sizeof j.url, ROUTE_AT "%s/%.5f,%.5f;%.5f,%.5f?overview=full&steps=true&geometries=polyline", at[CLAMP(way, 0, ROUTE_WAYS - 1)],
             lon, lat, to->lon, to->lat);
    RT.routing = 1;
    RT.route_failed = 0;
    put_job(&j);
}

static void forget_route(void)
{
    free(RT.pt);
    free(RT.at);
    free(RT.turn);
    RT.pt = RT.at = NULL;
    RT.turn = NULL;
    RT.n = RT.nturn = RT.next = RT.lost = RT.arrived = RT.fix = 0;
    RT.done = RT.off = 0;
}
void route_clear(void)
{
    pthread_mutex_lock(&R.lk);
    R.gen[1]++;
    R.gen[2]++;
    R.job[1].kind = R.job[2].kind = 0;
    pthread_mutex_unlock(&R.lk);
    forget_route();
    RT.go = RT.routing = RT.searching = RT.route_failed = 0;
}

int route_fd(void)
{
    return R.fd;
}
int route_take(void)
{
    uint64_t k;
    if (R.fd < 0 || read(R.fd, &k, sizeof k) <= 0)
        return 0;
    for (int i = 1; i < 3; i++) {
        pthread_mutex_lock(&R.lk);
        answer_t a = R.done[i];
        int now = a.kind && a.gen == R.gen[i];
        memset(&R.done[i], 0, sizeof R.done[i]);
        pthread_mutex_unlock(&R.lk);
        if (!now) {
            drop(&a);
        } else if (i == 1) {
            RT.searching = 0;
            RT.search_failed = a.bad;
            RT.asked = 1;
            free(RT.found);
            RT.found = a.found;
            RT.nfound = a.nfound;
            RT.found_gen = (RT.found_gen + 1) & 0xFFFF;
        } else {
            RT.routing = 0;
            if (RT.go && RT.arrived) { /* not needed any more */
                drop(&a);
                continue;
            }
            RT.route_failed = a.bad;
            if (a.bad) { /* an old route stays */
                drop(&a);
                continue;
            }
            forget_route();
            RT.pt = a.pt, RT.at = a.at, RT.turn = a.turn;
            RT.n = a.n, RT.nturn = a.nturn, RT.ox = a.ox, RT.oy = a.oy;
            RT.len = a.len, RT.secs = a.secs, RT.start = a.start, RT.gap = a.gap, RT.way = a.way, RT.dest = a.dest;
            LOG("route: %d points, %d turns", a.n, a.nturn);
        }
    }
    return 1;
}

/* ---- guidance */
int route_follow(double lat, double lon, double acc)
{
    static double ox, oy, ux, uy; /* an earlier place, and the direction from there */
    if (RT.n < 2)
        return 0;
    double x, y, best = 1e18, raw = 1e18, off = 1e18, where = RT.done;
    to_world(lat, lon, &x, &y);
    x -= RT.ox;
    y -= RT.oy;
    double m = 40075016.7 * cos(lat * M_PI / 180); /* metres of the whole width here */
    if (!RT.fix) {
        RT.fix = 1;
        ux = uy = 0;
        ox = x, oy = y;
    }
    double went = hypot(x - ox, y - oy) * m;
    if (went > 8) {
        ux = (x - ox) * m / went, uy = (y - oy) * m / went;
        ox = x, oy = y;
    }
    /* The nearest place of the line is not always the right one: both directions of a road lie side by
     * side, and a way can come back to where it began. So a jump along the line costs something (not more
     * than 30 m: real short cuts are followed), and so does a part that goes the other way. */
    for (int pass = 0; pass < 2 && (!pass || raw > 60); pass++)
        for (int i = 0; i + 1 < RT.n; i++) {
            if (!pass && (RT.at[i + 1] < RT.done - 150 || RT.at[i] > RT.done + 1500))
                continue;
            double ax = RT.pt[2 * i], ay = RT.pt[2 * i + 1], bx = RT.pt[2 * i + 2] - ax, by = RT.pt[2 * i + 3] - ay, l = bx * bx + by * by;
            double t = l > 0 ? CLAMP(((x - ax) * bx + (y - ay) * by) / l, 0.0, 1.0) : 0;
            double d = hypot(x - ax - t * bx, y - ay - t * by) * m, at = RT.at[i] + t * (RT.at[i + 1] - RT.at[i]);
            double cost = d + CLAMP((fabs(at - RT.done) - 2 * went - 30) * 0.05, 0.0, 30.0) + (bx * ux + by * uy < -0.5 * sqrt(l) ? 12 : 0);
            raw = MIN(raw, d);
            if (cost < best - 0.01) {
                best = cost;
                off = d;
                where = at;
            }
        }
    RT.off = (float)off;
    double usual = MAX(45, MIN(acc, 100) * 1.5), lim = usual;
    if (hypot(x - RT.pt[0], y - RT.pt[1]) * m < RT.start + 45) /* it begins at a road, and that can be far from here */
        lim = MAX(lim, RT.start + 45);
    if (off > lim) {
        RT.lost++;
        return 0;
    }
    RT.lost = 0;
    RT.done = (float)where;
    int was = RT.next;
    for (RT.next = 0; RT.next < RT.nturn - 1 && RT.turn[RT.next].at < RT.done + 6; RT.next++) {}
    if (RT.len - RT.done < 25 && off <= usual)
        RT.arrived = 1;
    return RT.next != was;
}

float route_left(float *secs)
{
    float m = MAX(RT.len - RT.done, 0);
    if (!secs)
        return m;
    *secs = RT.len > 0 ? RT.secs * m / RT.len : 0;
    if (RT.nturn && RT.turn[RT.nturn - 1].t > 0) { /* each part has its own speed */
        const turn_t *b = &RT.turn[CLAMP(RT.next, 0, RT.nturn - 1)];
        float a0 = RT.next ? b[-1].at : 0, t0 = RT.next ? b[-1].t : 0;
        float f = b->at > a0 ? CLAMP((RT.done - a0) / (b->at - a0), 0.0f, 1.0f) : 1;
        *secs = MAX(RT.secs - t0 - f * (b->t - t0), 0);
    }
    return m;
}

const char *turn_words(const turn_t *t, char *b, int n)
{
    static const char *const w[] = { "Go on",       "Go straight on", "Keep left", "Turn left", "Turn sharp left", "Keep right", "Turn right",
                                     "Turn sharp right", "Turn round",     "",          "Your destination" };
    if (t->kind == TURN_ROUND && t->exit > 0)
        snprintf(b, (size_t)n, "Roundabout: exit %d", t->exit);
    else
        snprintf(b, (size_t)n, "%s", t->kind == TURN_ROUND ? "Into the roundabout" : w[CLAMP(t->kind, 0, TURN_ARRIVE)]);
    return b;
}

/* ---- */
void route_demo(void)
{
    answer_t a = { .kind = 1 };
    read_search("{\"features\":[{\"properties\":{\"name\":\"Gateway of India\",\"street\":\"Apollo Bandar\",\"city\":\"Mumbai\",\"country\":\"India\"},\"geometry\":"
                "{\"coordinates\":[72.8347,18.922]}},{\"properties\":{\"name\":\"Gateway Park\",\"city\":\"Nagpur\",\"state\":\"Maharashtra\",\"country\":\"India\"},"
                "\"geometry\":{\"coordinates\":[78.0083,20.0071]}},{\"properties\":{\"name\":\"Gateway Hotel\",\"street\":\"Station Road\",\"city\":\"Nashik\","
                "\"country\":\"India\"},\"geometry\":{\"coordinates\":[73.79,19.99]}}]}", &a);
    free(RT.found);
    RT.found = a.found;
    RT.nfound = a.nfound;
    RT.asked = 1;
    RT.searching = RT.search_failed = RT.routing = RT.route_failed = 0;
    memset(&a, 0, sizeof a);
    read_route("{\"code\":\"Ok\",\"routes\":[{\"geometry\":\"mjayB}ca{MyB??ka@g_@??ia@o_A?\",\"distance\":2940,\"duration\":312,\"legs\":[{\"steps\":["
               "{\"distance\":67,\"name\":\"\",\"maneuver\":{\"type\":\"depart\"}},"
               "{\"distance\":575,\"name\":\"Station Road\",\"maneuver\":{\"type\":\"turn\",\"modifier\":\"right\"}},"
               "{\"distance\":574,\"name\":\"Market Street\",\"maneuver\":{\"type\":\"turn\",\"modifier\":\"left\"}},"
               "{\"distance\":574,\"name\":\"Ring Road\",\"maneuver\":{\"type\":\"roundabout\",\"modifier\":\"right\",\"exit\":2}},"
               "{\"distance\":1148,\"name\":\"Park Lane\",\"maneuver\":{\"type\":\"turn\",\"modifier\":\"slight left\"}},"
               "{\"distance\":0,\"name\":\"\",\"maneuver\":{\"type\":\"arrive\"}}]}]}]}", &a);
    forget_route();
    RT.pt = a.pt, RT.at = a.at, RT.turn = a.turn, RT.n = a.n, RT.nturn = a.nturn, RT.ox = a.ox, RT.oy = a.oy, RT.len = a.len, RT.secs = a.secs;
    RT.way = ROUTE_CAR;
    RT.dest = RT.found[1];
}

int route_selftest(void)
{
    int bad = 0;
#define CHECK(what, c) do { int ok_ = (c); bad += !ok_; printf("route: %s: %s\n", what, ok_ ? "ok" : "WRONG"); } while (0)
    static const char found[] =
        "{\"features\":[{\"properties\":{\"name\":\"Red \\\"Fort\\\"\",\"street\":\"Ring Road\",\"housenumber\":\"7\",\"city\":\"Delhi\",\"state\":\"Delhi\","
        "\"x\":[1,{\"name\":\"no\"}],\"country\":\"Indi\\u0101\"},\"geometry\":{\"type\":\"Point\",\"coordinates\":[77.24,28.65]}},"
        "{\"geometry\":{\"coordinates\":[300,1]},\"properties\":{\"name\":\"off the map\"}},"
        "{\"geometry\":{\"coordinates\":[-3.5, 7.25]},\"properties\":{\"street\":\"Only Street\",\"city\":\"Town\"}}]}";
    answer_t a = { .kind = 1 };
    read_search(found, &a);
    CHECK("places", !a.bad && a.nfound == 2 && !strcmp(a.found[0].name, "Red \"Fort\"") && !strcmp(a.found[0].where, "Ring Road 7, Delhi, Indi\xC4\x81") &&
                        fabs(a.found[0].lat - 28.65) < 1e-9 && !strcmp(a.found[1].name, "Only Street") && fabs(a.found[1].lon + 3.5) < 1e-9);
    drop(&a);
    for (size_t n = 0; n < sizeof found; n++) { /* cut anywhere: no crash */
        char *c = strdup(found);
        c[n] = 0;
        read_search(c, &a);
        drop(&a);
        free(c);
    }
    /* 0,0 - 0,0.01 - 0.01,0.01 - 0.01,0.02: east, left, right */
    static const char way[] =
        "{\"code\":\"Ok\",\"routes\":[{\"geometry\":\"???o}@o}@??o}@\",\"distance\":3340,\"duration\":334,\"legs\":[{\"steps\":["
        "{\"distance\":1113,\"duration\":30,\"name\":\"A\",\"maneuver\":{\"type\":\"depart\",\"modifier\":\"right\"}},"
        "{\"distance\":1113,\"duration\":104,\"name\":\"B\",\"maneuver\":{\"type\":\"turn\",\"modifier\":\"left\"}},"
        "{\"distance\":500,\"duration\":100,\"name\":\"C\",\"maneuver\":{\"type\":\"roundabout\",\"modifier\":\"right\",\"exit\":2}},"
        "{\"distance\":614,\"duration\":100,\"name\":\"D\",\"maneuver\":{\"type\":\"new name\",\"modifier\":\"straight\"}},"
        "{\"distance\":0,\"name\":\"\",\"maneuver\":{\"type\":\"arrive\"}}]}]}]}";
    memset(&a, 0, sizeof a);
    read_route(way, &a);
    CHECK("a route", !a.bad && a.n == 4 && a.nturn == 3 && a.turn[0].kind == TURN_LEFT && !strcmp(a.turn[0].road, "B") && fabs(a.turn[0].at - 1113) < 3 &&
                         a.turn[1].kind == TURN_ROUND && a.turn[1].exit == 2 && a.turn[2].kind == TURN_ARRIVE && fabs(a.len - 3339) < 5);
    route_t keep = RT;
    memset(&RT, 0, sizeof RT);
    RT.pt = a.pt, RT.at = a.at, RT.turn = a.turn, RT.n = a.n, RT.nturn = a.nturn, RT.ox = a.ox, RT.oy = a.oy, RT.len = a.len, RT.secs = a.secs;
    int ch = route_follow(0.0001, 0.005, 10);
    CHECK("on the way", !ch && RT.next == 0 && fabs(RT.done - 556) < 5 && fabs(RT.off - 11) < 3 && !RT.lost);
    float s;
    route_left(&s);
    CHECK("the time left goes by the speed of each part", fabs(s - 319) < 2);
    ch = route_follow(0.003, 0.0101, 10);
    CHECK("the next turn", ch && RT.next == 1 && fabs(RT.done - 1447) < 8);
    route_follow(0.003, 0.02, 10);
    route_follow(0.003, 0.021, 10);
    CHECK("another road", RT.lost == 2 && RT.next == 1);
    route_follow(0.01, 0.01995, 10);
    CHECK("there", RT.arrived && !RT.lost && RT.next == 2 && route_left(&s) < 10 && s < 2);
    drop(&a);
    { /* 500 m east, back 16 m beside it: a wide road and a U turn */
        static float pt[8], at[4] = { 0, 500, 516, 1016 };
        static const double la[4] = { 0, 0, 0.000144, 0.000144 }, lo[4] = { 0, 0.004492, 0.004492, 0 };
        turn_t tn[2] = { { .kind = TURN_BACK, .at = 500 }, { .kind = TURN_ARRIVE, .at = 1016 } };
        memset(&RT, 0, sizeof RT);
        to_world(0, 0, &RT.ox, &RT.oy);
        for (int i = 0; i < 4; i++) {
            double x, y;
            to_world(la[i], lo[i], &x, &y);
            pt[2 * i] = (float)(x - RT.ox), pt[2 * i + 1] = (float)(y - RT.oy);
        }
        RT.pt = pt, RT.at = at, RT.turn = tn, RT.n = 4, RT.nturn = 2, RT.len = 1016, RT.secs = 100;
        int right = 1;
        route_follow(0.000085, 0, 10); /* nearer to the end than to the start */
        CHECK("not there at the start", !RT.arrived && RT.done < 30);
        for (int i = 1; i <= 9; i++) {
            route_follow(i == 3 ? 0.00009 : 0, i * 50 / 111319.49, 10);
            right &= fabs(RT.done - 50 * i) < 30 && RT.next == 0;
        }
        for (int i = 9; i >= 1; i--) {
            route_follow(i == 5 ? 0.00005 : 0.000144, i * 50 / 111319.49, 10);
            right &= fabs(RT.done - (1016 - 50 * i)) < 30;
        }
        route_follow(0.000144, 0, 10);
        CHECK("both directions of a road", right && RT.arrived);
        memset(&RT, 0, sizeof RT);
        RT.pt = pt, RT.at = at, RT.turn = tn, RT.n = 4, RT.nturn = 2, RT.len = 1016, RT.start = 200;
        to_world(0, 0, &RT.ox, &RT.oy);
        for (int i = 0; i < 6; i++)
            route_follow(-0.0018 + i * 0.0002, 0, 10);
        CHECK("the way to the first road", !RT.lost && !RT.arrived);
    }
    RT = keep;
    for (size_t n = 0; n < sizeof way; n++) {
        char *c = strdup(way);
        c[n] = 0;
        memset(&a, 0, sizeof a);
        read_route(c, &a);
        drop(&a);
        free(c);
    }
    return bad;
}
