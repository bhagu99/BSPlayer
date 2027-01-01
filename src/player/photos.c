/* photos.c - see photos.h */
#include "photos.h"
#include "media.h"
#include "util.h"
#include "gfx.h"

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>

enum { SMALL = 160, LARGE = 3, WANT = 48, MOST = 20000, ROOTS = 16 };
typedef struct {
    char *path;
    uint32_t *px;
    int w, h, bad, sz;
    int64_t used;
} pic_t;
typedef struct {
    photo_t *v;
    int n, cap;
} list_;

static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    int started, fd;
    /* shared */
    char *root[ROOTS];
    int nroot, look, ready, fresh, gen;
    list_ next;
    pic_t small[SMALL], large[LARGE];
    char *want[WANT]; /* the newest wish last */
    int wsz[WANT], nwant;
    char *lwant[LARGE];
    int lsz;
    char *gone[16]; /* deleted since the last reading of the folders began: it may still have seen them */
    int ngone;
    /* main thread */
    list_ cur;
} P = { .lk = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .fd = -1 };

static void wake(void)
{
    uint64_t one = 1;
    if (write(P.fd, &one, sizeof one) < 0) {}
}

static int is_photo(const char *n)
{
    const char *d = strrchr(n, '.');
    return d && n[0] != '.' && (!strcasecmp(d, ".jpg") || !strcasecmp(d, ".jpeg") || !strcasecmp(d, ".png"));
}

/* the covers of records are in music folders */
static int is_cover(const char *n)
{
    static const char *const c[] = { "cover.", "folder.", "front.", "album.", "albumart" };
    for (int i = 0; i < (int)ARRAY_LEN(c); i++)
        if (!strncasecmp(n, c[i], strlen(c[i])))
            return 1;
    return 0;
}

static void list_free(list_ *l)
{
    for (int i = 0; i < l->n; i++)
        free(l->v[i].path);
    free(l->v);
    memset(l, 0, sizeof *l);
}

static void list_drop(list_ *l, const char *path)
{
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->v[i].path, path)) {
            free(l->v[i].path);
            memmove(l->v + i, l->v + i + 1, (size_t)(--l->n - i) * sizeof *l->v);
            return;
        }
}

static void walk(list_ *l, const char *dir, int depth)
{
    char *nm = xasprintf("%s/.nomedia", dir);
    int hidden = access(nm, F_OK) == 0;
    free(nm);
    DIR *d = hidden ? NULL : opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) && l->n < MOST) {
        if (e->d_name[0] == '.')
            continue;
        int sub = e->d_type == DT_DIR || e->d_type == DT_UNKNOWN;
        if (!sub && !is_photo(e->d_name))
            continue;
        char *p = xasprintf("%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(p, &st) < 0) {
        } else if (S_ISDIR(st.st_mode)) {
            if (depth < 8 && !(depth == 0 && !strcmp(e->d_name, "Android")) && strcasecmp(e->d_name, "lost+found"))
                walk(l, p, depth + 1);
        } else if (S_ISREG(st.st_mode) && st.st_size > 2000 && is_photo(e->d_name) && !is_cover(e->d_name)) {
            if (l->n == l->cap) {
                l->cap = l->cap ? l->cap * 2 : 256;
                l->v = xrealloc(l->v, (size_t)l->cap * sizeof *l->v);
            }
            l->v[l->n++] = (photo_t){ p, (int64_t)st.st_mtime };
            continue;
        }
        free(p);
    }
    closedir(d);
}
static int newer(const void *a, const void *b)
{
    const photo_t *x = a, *y = b;
    return x->t != y->t ? (x->t < y->t ? 1 : -1) : strcmp(y->path, x->path);
}

/* the middle of a photo as a square */
static uint32_t *square(const char *path, int sz)
{
    uint32_t *px = NULL;
    int w, h;
    if (media_load_photo(path, sz, 4096, 1, &px, &w, &h) < 0)
        return NULL;
    int k = MIN(w, h), ox = (w - k) / 2, oy = (h - k) / 2;
    uint32_t *c = malloc((size_t)k * (size_t)k * 4), *o = NULL;
    for (int y = 0; c && y < k; y++)
        memcpy(c + (size_t)y * (size_t)k, px + (size_t)(y + oy) * (size_t)w + ox, (size_t)k * 4);
    free(px);
    if (c)
        o = image_scale(c, k, k, sz, sz);
    free(c);
    return o;
}

static pic_t *find(pic_t *v, int n, const char *path, int sz)
{
    for (int i = 0; i < n; i++)
        if (v[i].path && v[i].sz == sz && !strcmp(v[i].path, path))
            return &v[i];
    return NULL;
}
static void keep(pic_t *v, int n, char *path, int sz, uint32_t *px, int w, int h)
{
    pic_t *p = v;
    for (int i = 0; i < n; i++) {
        if (!v[i].path) {
            p = &v[i];
            break;
        }
        if (v[i].used < p->used)
            p = &v[i];
    }
    free(p->path);
    free(p->px);
    *p = (pic_t){ path, px, w, h, !px, sz, now_ms() };
}

static int lwanted(const char *path, int sz)
{
    int on = 0;
    for (int i = 0; i < LARGE; i++)
        on |= P.lwant[i] && P.lsz == sz && !strcmp(P.lwant[i], path);
    return on;
}

static void *worker(void *u)
{
    (void)u;
    pthread_mutex_lock(&P.lk);
    for (;;) {
        /* the open photo first, then the small ones, then the photos beside it */
        char *path = NULL;
        int large = 0, sz = 0;
        for (int pass = 0; pass < 3 && !path; pass++) {
            if (pass == 1 && P.nwant) {
                P.nwant--;
                path = P.want[P.nwant];
                sz = P.wsz[P.nwant];
                if (find(P.small, SMALL, path, sz)) {
                    free(path);
                    path = NULL;
                    pass--;
                }
            } else if (pass != 1)
                for (int i = pass ? 1 : 0; i < (pass ? LARGE : 1) && !path; i++)
                    if (P.lwant[i] && !find(P.large, LARGE, P.lwant[i], P.lsz)) {
                        path = xstrdup(P.lwant[i]);
                        sz = P.lsz;
                        large = 1;
                    }
        }
        if (!path && P.look) {
            P.look = 0;
            while (P.ngone)
                free(P.gone[--P.ngone]);
            char *r[ROOTS];
            int n = P.nroot;
            for (int i = 0; i < n; i++)
                r[i] = xstrdup(P.root[i]);
            pthread_mutex_unlock(&P.lk);
            list_ l = { 0 };
            int64_t t0 = now_ms();
            for (int i = 0; i < n; i++) {
                walk(&l, r[i], 0);
                free(r[i]);
            }
            if (l.n)
                qsort(l.v, (size_t)l.n, sizeof *l.v, newer);
            pthread_mutex_lock(&P.lk);
            if (!P.ready)
                LOG("photos: %d found in %d ms", l.n, (int)(now_ms() - t0));
            for (int i = 0; i < P.ngone; i++)
                list_drop(&l, P.gone[i]);
            list_free(&P.next);
            P.next = l;
            P.fresh = P.ready = 1;
            wake();
            continue;
        }
        if (!path) {
            pthread_cond_wait(&P.cv, &P.lk);
            continue;
        }
        pthread_mutex_unlock(&P.lk);
        uint32_t *px = NULL;
        int w = sz, h = sz;
        if (large) {
            if (media_load_photo(path, sz, 2048, 0, &px, &w, &h) < 0)
                px = NULL;
        } else
            px = square(path, sz);
        pthread_mutex_lock(&P.lk);
        if (large && !lwanted(path, sz)) { /* the finger was faster: it must not push out the one on the screen */
            free(px);
            free(path);
            continue;
        }
        if (large) { /* wanted, so one of the others is not, or a place is empty: it goes there */
            for (int i = 0; i < LARGE; i++)
                if (P.large[i].path)
                    P.large[i].used = lwanted(P.large[i].path, P.large[i].sz) ? INT64_MAX / 2 : 0;
            keep(P.large, LARGE, path, sz, px, w, h);
        } else
            keep(P.small, SMALL, path, sz, px, w, h);
        wake();
    }
    return NULL;
}

static void start(void)
{
    if (P.started)
        return;
    P.started = 1;
    P.fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 1024 * 1024);
    if (pthread_create(&t, &a, worker, NULL))
        LOG("photos: no thread");
    pthread_attr_destroy(&a);
}

void photos_look(const char *const *roots, int n)
{
    start();
    pthread_mutex_lock(&P.lk);
    for (int i = 0; i < P.nroot; i++)
        free(P.root[i]);
    P.nroot = MIN(n, (int)ROOTS);
    for (int i = 0; i < P.nroot; i++)
        P.root[i] = xstrdup(roots[i]);
    P.look = 1;
    pthread_cond_signal(&P.cv);
    pthread_mutex_unlock(&P.lk);
}

int photos_list(const photo_t **v)
{
    *v = P.cur.v;
    return P.cur.n;
}
int photos_ready(void)
{
    pthread_mutex_lock(&P.lk);
    int r = P.ready && !P.fresh;
    pthread_mutex_unlock(&P.lk);
    return r;
}

int photos_delete(const char *path)
{
    if (unlink(path) < 0)
        return -1;
    for (int i = 0; i < P.cur.n; i++)
        if (!strcmp(P.cur.v[i].path, path)) {
            char *p = P.cur.v[i].path;
            memmove(P.cur.v + i, P.cur.v + i + 1, (size_t)(--P.cur.n - i) * sizeof *P.cur.v);
            pthread_mutex_lock(&P.lk); /* the folders may be read just now, or have been */
            list_drop(&P.next, path);
            if (P.ngone < (int)ARRAY_LEN(P.gone))
                P.gone[P.ngone++] = xstrdup(path);
            else {
                P.look = 1;
                pthread_cond_signal(&P.cv);
            }
            pthread_mutex_unlock(&P.lk);
            if (p != path)
                free(p);
            break;
        }
    return 0;
}

const uint32_t *photos_small(const char *path, int sz)
{
    start();
    pthread_mutex_lock(&P.lk);
    pic_t *p = find(P.small, SMALL, path, sz);
    const uint32_t *px = NULL;
    if (p) {
        p->used = now_ms();
        px = p->px;
    } else {
        int have = 0;
        for (int i = 0; i < P.nwant && !have; i++)
            have = P.wsz[i] == sz && !strcmp(P.want[i], path);
        if (!have) {
            if (P.nwant == WANT) { /* the oldest wish has gone off the screen */
                free(P.want[0]);
                memmove(P.want, P.want + 1, sizeof P.want - sizeof *P.want);
                memmove(P.wsz, P.wsz + 1, sizeof P.wsz - sizeof *P.wsz);
                P.nwant--;
            }
            P.want[P.nwant] = xstrdup(path);
            P.wsz[P.nwant++] = sz;
            pthread_cond_signal(&P.cv);
        }
    }
    pthread_mutex_unlock(&P.lk);
    return px; /* only more than SMALL others would take it away */
}

const uint32_t *photos_large(const char *path, const char *near1, const char *near2, int atleast, int *w, int *h, int *bad)
{
    const char *k[LARGE] = { path, near1, near2 };
    start();
    pthread_mutex_lock(&P.lk);
    P.lsz = atleast;
    for (int i = 0; i < LARGE; i++)
        if (!k[i] || !P.lwant[i] || strcmp(k[i], P.lwant[i])) {
            free(P.lwant[i]);
            P.lwant[i] = k[i] ? xstrdup(k[i]) : NULL;
        }
    pic_t *p = find(P.large, LARGE, path, atleast);
    *bad = p && p->bad;
    *w = p ? p->w : 0;
    *h = p ? p->h : 0;
    const uint32_t *px = p ? p->px : NULL; /* stays: it is the one wanted */
    pthread_cond_signal(&P.cv);
    pthread_mutex_unlock(&P.lk);
    return px;
}

const uint32_t *photos_have(const char *path, int atleast, int *w, int *h)
{
    pthread_mutex_lock(&P.lk);
    pic_t *p = find(P.large, LARGE, path, atleast);
    const uint32_t *px = p ? p->px : NULL;
    *w = p ? p->w : 0;
    *h = p ? p->h : 0;
    pthread_mutex_unlock(&P.lk);
    return px;
}

void photos_forget(void)
{
    pthread_mutex_lock(&P.lk);
    for (int i = 0; i < LARGE; i++) {
        free(P.lwant[i]);
        P.lwant[i] = NULL;
        free(P.large[i].path);
        free(P.large[i].px);
        memset(&P.large[i], 0, sizeof P.large[i]);
    }
    pthread_mutex_unlock(&P.lk);
}

int photos_fd(void)
{
    return P.fd;
}

int photos_take(void)
{
    uint64_t k;
    if (P.fd < 0 || read(P.fd, &k, sizeof k) < 0)
        return 0;
    pthread_mutex_lock(&P.lk);
    if (P.fresh) {
        list_free(&P.cur);
        P.cur = P.next;
        memset(&P.next, 0, sizeof P.next);
        P.fresh = 0;
    }
    pthread_mutex_unlock(&P.lk);
    return 1;
}

/* ---- the folder that tests/make-photos.py makes */
int photos_selftest(const char *dir)
{
    int bad = 0, n = 0;
    const photo_t *v;
    photos_look(&dir, 1);
    for (int i = 0; i < 500 && !(n = (photos_take(), photos_list(&v))); i++)
        usleep(10000);
    bad += n < 9;
    for (int i = 1; i < n; i++)
        bad += v[i].t > v[i - 1].t;
    printf("photos: %d, the newest first: %s\n", n, bad ? "WRONG" : "ok");
    for (int i = 0; i < 9 && i < n; i++) {
        static const char at[9] = " 01320132"; /* the red quarter: 0 upper left, 1 upper right, 2 lower left, 3 lower right */
        uint32_t *px;
        int w, h, large = i == 8;
        if (media_load_photo(v[i].path, large ? 200 : 300, 2048, 0, &px, &w, &h) < 0) {
            printf("photos: %s cannot be read\n", v[i].path);
            bad++;
            continue;
        }
        if (large) {
            int ok = w == 408 && h == 306;
            printf("photos: a large one is read at an eighth of its size: %dx%d %s\n", w, h, ok ? "ok" : "WRONG");
            bad += !ok;
            free(px);
            ok = media_load_photo(v[i].path, 200, 2048, 1, &px, &w, &h) == 0 && w == 320 && (px[0] & 255) > 200;
            printf("photos: the small one inside is used: %s\n", ok ? "ok" : "WRONG");
            bad += !ok;
            free(px);
            ok = media_load_photo(v[i].path, 300, 2048, 1, &px, &w, &h) == 0 && w == 408 && (px[0] & 255) < 60;
            printf("photos: but not when it is too small: %s\n", ok ? "ok" : "WRONG");
            bad += !ok;
            free(px);
            continue;
        }
        int q = -1, want = at[i + 1] - '0', ok = i < 4 ? w == 640 && h == 480 : w == 480 && h == 640;
        for (int k = 0; k < 4; k++) {
            uint32_t c = px[(size_t)(k & 2 ? h * 3 / 4 : h / 4) * (size_t)w + (size_t)(k & 1 ? w * 3 / 4 : w / 4)];
            if ((c >> 16 & 255) > 200 && (c >> 8 & 255) < 60)
                q = q < 0 ? k : 9;
        }
        ok = ok && q == want;
        printf("photos: turned %d: %dx%d, red at %d %s\n", i + 1, w, h, q, ok ? "ok" : "WRONG");
        bad += !ok;
        free(px);
    }
    char huge[600];
    uint32_t *px;
    int w, h;
    snprintf(huge, sizeof huge, "%s/.huge.png", dir); /* few bytes, but 9000x9000 */
    if (access(huge, R_OK) == 0) {
        int ok = media_load_photo(huge, 200, 2048, 0, &px, &w, &h) < 0;
        printf("photos: one that is too large for the memory is refused: %s\n", ok ? "ok" : "WRONG");
        bad += !ok;
        if (!ok)
            free(px);
    }
    return bad;
}
