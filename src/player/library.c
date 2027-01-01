/* library.c - mounted volumes, background scanning and metadata probing.
 *
 * Ownership rules (keep these in mind when touching this file):
 *  - L.tracks (the array) is only accessed with L.lk held.
 *  - track_t objects are only freed by the main thread, with L.lk held,
 *    and every free bumps L.remove_gen.
 *  - The probe thread writes tag fields with L.lk held, once per track,
 *    and only if remove_gen did not change while it was probing.
 *  - The main thread may read track fields without the lock (strings are
 *    immutable once published). */
#include "library.h"
#include "media.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define COVER_SZ 320 /* the largest a cover is drawn in a list */

#define MAX_TRACKS 200000
#define MAX_DEPTH  24
#define BATCH      256
#define MAX_STATIC 4

library_t L = {
    .lk = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
    .mounts_fd = -1,
};

static char *static_roots[MAX_STATIC];
static int nstatic;

void lib_lock(void)
{
    pthread_mutex_lock(&L.lk);
}

void lib_unlock(void)
{
    pthread_mutex_unlock(&L.lk);
}

static void thread_nice(int n)
{
    /* Linux: setpriority on a TID affects only that thread */
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), n);
}

static void track_free(track_t *t)
{
    free(t->path);
    free(t->name);
    free(t->title);
    free(t->artist);
    free(t->album);
    free(t->thumb);
    free(t);
}

static volume_t *vol_by_uid(int uid) /* locked */
{
    for (int i = 0; i < MAX_VOLUMES; i++)
        if (L.vols[i].used && L.vols[i].uid == uid)
            return &L.vols[i];
    return NULL;
}

static void remove_tracks_of(int uid) /* locked, main thread */
{
    int j = 0;
    for (int i = 0; i < L.ntracks; i++) {
        if (L.tracks[i]->vol == uid)
            track_free(L.tracks[i]);
        else
            L.tracks[j++] = L.tracks[i];
    }
    L.ntracks = j;
    L.remove_gen++;
    L.gen++;
    L.probe_cursor = 0;
    L.thumb_cursor = 0;
}

/* ---------------- folders being watched ----------------
 * The scanner tells the kernel about every folder it reads; lib_watch_tick()
 * picks up what happened in them, so that a file copied over the data cable
 * shows up by itself. The kernel's limit (8192 folders) only means that later
 * folders need "Search for new music and videos". */

typedef struct {
    int wd, uid;
    char *dir;
} watch_t;
static int watch_fd = -1;
static watch_t *watches; /* locked */
static int nwatches, cap_watches;

static void watch_dir(int uid, const char *dir)
{
    if (watch_fd < 0)
        return;
    int wd = inotify_add_watch(watch_fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE | IN_CREATE | IN_ONLYDIR);
    if (wd < 0)
        return;
    lib_lock();
    int i = 0;
    while (i < nwatches && watches[i].wd != wd) /* the same folder again keeps its number */
        i++;
    if (i == nwatches) {
        if (nwatches == cap_watches)
            watches = xrealloc(watches, (size_t)(cap_watches = cap_watches ? cap_watches * 2 : 64) * sizeof *watches);
        watches[nwatches++] = (watch_t){ wd, uid, NULL };
    }
    free(watches[i].dir);
    watches[i].dir = xstrdup(dir);
    watches[i].uid = uid;
    lib_unlock();
}

/* ---------------- scanner ---------------- */

typedef struct {
    int uid;
    track_t *batch[BATCH];
    int n;
    int aborted;
} scan_ctx_t;

static void scan_flush(scan_ctx_t *c)
{
    lib_lock();
    volume_t *v = vol_by_uid(c->uid);
    if (!v || c->aborted) {
        for (int i = 0; i < c->n; i++)
            track_free(c->batch[i]);
        c->aborted = 1;
    } else {
        int room = MAX_TRACKS - L.ntracks;
        int n = MIN(c->n, MAX(room, 0));
        if (L.ntracks + n > L.cap) {
            L.cap = L.cap ? L.cap * 2 : 1024;
            while (L.cap < L.ntracks + n)
                L.cap *= 2;
            L.tracks = xrealloc(L.tracks, (size_t)L.cap * sizeof *L.tracks);
        }
        for (int i = 0; i < n; i++) {
            L.tracks[L.ntracks++] = c->batch[i];
            v->nvideos += c->batch[i]->is_video;
        }
        for (int i = n; i < c->n; i++)
            track_free(c->batch[i]);
        if (n < c->n)
            c->aborted = 1; /* library full */
        v->ntracks += n;
        L.gen++;
        pthread_cond_broadcast(&L.cv);
    }
    c->n = 0;
    lib_unlock();
}

static int skip_dir(const char *n)
{
    return n[0] == '.' || !strcmp(n, "System Volume Information") ||
           !strcmp(n, "$RECYCLE.BIN") || !strcmp(n, "lost+found") || !strcmp(n, "RECYCLER");
}

static void scan_dir(scan_ctx_t *c, char *path, size_t len, int depth)
{
    if (c->aborted || depth > MAX_DEPTH)
        return;
    DIR *d = opendir(path);
    if (!d)
        return;
    watch_dir(c->uid, path); /* before reading: nothing is missed in between */
    struct dirent *de;
    while (!c->aborted && (de = readdir(d))) {
        const char *n = de->d_name;
        if (n[0] == '.')
            continue;
        size_t nl = strlen(n);
        if (len + 1 + nl + 1 >= 4096)
            continue;
        path[len] = '/';
        memcpy(path + len + 1, n, nl + 1);
        int is_dir = de->d_type == DT_DIR, is_reg = de->d_type == DT_REG;
        if (de->d_type == DT_UNKNOWN || de->d_type == DT_LNK) {
            struct stat st;
            if (stat(path, &st) == 0) {
                is_dir = S_ISDIR(st.st_mode);
                is_reg = S_ISREG(st.st_mode);
            }
        }
        if (is_dir) {
            if (!skip_dir(n))
                scan_dir(c, path, len + 1 + nl, depth + 1);
        } else if (is_reg && (is_audio_file(n) || is_video_file(n))) {
            track_t *t = xcalloc(1, sizeof *t);
            t->path = xstrdup(path);
            t->name = title_from_filename(path);
            t->vol = c->uid;
            t->is_video = (unsigned char)is_video_file(n);
            c->batch[c->n++] = t;
            if (c->n == BATCH)
                scan_flush(c);
        }
        path[len] = 0;
    }
    closedir(d);
}

/* path itself, or everything below it */
static void forget_path(const char *path) /* main thread */
{
    size_t n = strlen(path);
    lib_lock();
    int j = 0;
    for (int i = 0; i < L.ntracks; i++) {
        track_t *t = L.tracks[i];
        if (strncmp(t->path, path, n) || (t->path[n] && t->path[n] != '/')) {
            L.tracks[j++] = t;
            continue;
        }
        volume_t *v = vol_by_uid(t->vol);
        if (v)
            v->ntracks--, v->nvideos -= t->is_video;
        track_free(t);
    }
    if (j != L.ntracks) {
        L.ntracks = j;
        L.remove_gen++;
        L.gen++;
        L.probe_cursor = L.thumb_cursor = 0;
        pthread_cond_broadcast(&L.cv);
    }
    lib_unlock();
}

void lib_watch_tick(void)
{
    static _Alignas(struct inotify_event) char b[16384];
    ssize_t got;
    while (watch_fd >= 0 && (got = read(watch_fd, b, sizeof b)) > 0) {
        for (char *p = b; p < b + got;) {
            struct inotify_event *e = (struct inotify_event *)p;
            p += sizeof *e + e->len;
            if (e->mask & IN_Q_OVERFLOW) {
                lib_rescan_all();
                continue;
            }
            char *path = xmalloc(4096);
            int uid = 0;
            lib_lock();
            for (int i = 0; i < nwatches; i++) {
                if (watches[i].wd != e->wd)
                    continue;
                if (e->mask & IN_IGNORED) { /* the folder is gone */
                    free(watches[i].dir);
                    watches[i] = watches[--nwatches];
                } else if (e->len && e->name[0] != '.' && (size_t)snprintf(path, 4096, "%s/%s", watches[i].dir, e->name) < 4096 &&
                           vol_by_uid(watches[i].uid))
                    uid = watches[i].uid;
                break;
            }
            lib_unlock();
            int dir = (e->mask & IN_ISDIR) != 0, gone = (e->mask & (IN_DELETE | IN_MOVED_FROM)) != 0;
            int media = !dir && uid && (is_audio_file(e->name) || is_video_file(e->name));
            if (uid && ((dir && !skip_dir(e->name)) || (media && (gone || (e->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)))))) {
                forget_path(path); /* also when it was replaced, or seen while it was being copied */
                scan_ctx_t *c = xcalloc(1, sizeof *c);
                c->uid = uid;
                if (!gone && dir)
                    scan_dir(c, path, strlen(path), 0);
                else if (!gone) {
                    track_t *t = c->batch[c->n++] = xcalloc(1, sizeof *t);
                    t->path = xstrdup(path);
                    t->name = title_from_filename(path);
                    t->vol = uid;
                    t->is_video = (unsigned char)is_video_file(path);
                }
                if (c->n)
                    scan_flush(c);
                free(c);
                LOG("library: %s %s", gone ? "gone:" : "new:", path_basename(path));
            }
            free(path);
        }
    }
}

static void *scan_main(void *arg)
{
    (void)arg;
    thread_nice(10);
    lib_lock();
    while (!L.quit) {
        volume_t *v = NULL;
        for (int i = 0; i < MAX_VOLUMES; i++)
            if (L.vols[i].used && L.vols[i].needs_scan) {
                v = &L.vols[i];
                break;
            }
        if (!v) {
            pthread_cond_wait(&L.cv, &L.lk);
            continue;
        }
        v->needs_scan = 0;
        v->scanning = 1;
        L.gen++;
        scan_ctx_t *c = xcalloc(1, sizeof *c);
        c->uid = v->uid;
        char *path = xmalloc(4096);
        str_copy(path, 4096, v->mnt);
        lib_unlock();

        int64_t t0 = now_ms();
        scan_dir(c, path, strlen(path), 0);
        if (c->n)
            scan_flush(c);

        lib_lock();
        if ((v = vol_by_uid(c->uid))) {
            v->scanning = 0;
            LOG("library: scanned %s: %d tracks in %lld ms", v->mnt, v->ntracks,
                (long long)(now_ms() - t0));
        }
        L.gen++;
        pthread_cond_broadcast(&L.cv);
        free(path);
        free(c);
    }
    lib_unlock();
    return NULL;
}

/* ---------------- video thumbnails ---------------- */

static char *thumb_dir; /* set once before lib_init */

typedef struct {
    char name[40];
    long size;
    time_t mtime;
} thumb_file_t;

static int cmp_thumb_age(const void *a, const void *b)
{
    const thumb_file_t *x = a, *y = b;
    return (x->mtime > y->mtime) - (x->mtime < y->mtime);
}

static int covers;

/* keeps the cache under THUMB_CACHE_MAX: the oldest thumbnails go first */
static void thumb_trim(void)
{
    DIR *d = opendir(thumb_dir);
    if (!d)
        return;
    thumb_file_t *f = NULL;
    int n = 0, cap = 0;
    long total = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!str_ends_with_ci(de->d_name, ".jpg") || strlen(de->d_name) >= sizeof f->name)
            continue;
        char *p = xasprintf("%s/%s", thumb_dir, de->d_name);
        struct stat st;
        if (stat(p, &st) == 0) {
            if (n == cap) {
                cap = cap ? cap * 2 : 128;
                f = xrealloc(f, (size_t)cap * sizeof *f);
            }
            str_copy(f[n].name, sizeof f[n].name, de->d_name);
            f[n].size = (long)st.st_size;
            f[n].mtime = st.st_mtime;
            total += f[n].size;
            n++;
        }
        free(p);
    }
    closedir(d);
    const long most = covers ? 24 * 1024 * 1024 : THUMB_CACHE_MAX; /* each song has one */
    if (total > most) {
        qsort(f, (size_t)n, sizeof *f, cmp_thumb_age);
        for (int i = 0; i < n && total > most * 9 / 10; i++) {
            char *p = xasprintf("%s/%s", thumb_dir, f[i].name);
            if (unlink(p) == 0)
                total -= f[i].size;
            free(p);
        }
    }
    free(f);
}

/* cached thumbnail for a video, made if needed (probe thread). malloc'd path or NULL. */
static char *thumb_make(const char *path, double dur, int video)
{
    struct stat st;
    if (!thumb_dir || stat(path, &st) < 0)
        return NULL;
    uint64_t h = hash64(path, strlen(path), 0);
    h = hash64(&st.st_size, sizeof st.st_size, h);
    h = hash64(&st.st_mtime, sizeof st.st_mtime, h);
    char *out = xasprintf("%s/%016llx.jpg", thumb_dir, (unsigned long long)h);
    if (access(out, R_OK) == 0) {
        utimes(out, NULL); /* recently used: evicted last */
        return out;
    }
    if (mkdir_p(thumb_dir) == 0) {
        int64_t t0 = now_ms();
        if ((video ? media_video_thumb(path, dur, THUMB_W, THUMB_H, out) : media_cover_thumb(path, COVER_SZ, out)) == 0) {
            LOG("library: thumbnail for %s in %lld ms", path_basename(path), (long long)(now_ms() - t0));
            thumb_trim();
            return out;
        }
    }
    if (video)
        LOG("library: no thumbnail for %s", path_basename(path));
    free(out);
    return NULL;
}

void lib_set_thumb_dir(const char *dir)
{
    free(thumb_dir);
    thumb_dir = dir ? xstrdup(dir) : NULL;
}

void lib_pause_thumbs(int paused)
{
    lib_lock();
    L.thumbs_paused = paused;
    pthread_cond_broadcast(&L.cv);
    lib_unlock();
}

void lib_set_covers(int on)
{
    lib_lock();
    if (on && !covers) {
        L.thumb_cursor = 0;
        pthread_cond_broadcast(&L.cv);
    }
    covers = on;
    lib_unlock();
}

static track_t *next_thumb_job(void) /* locked */
{
    if (!thumb_dir)
        return NULL;
    for (; L.thumb_cursor < L.ntracks; L.thumb_cursor++) {
        track_t *t = L.tracks[L.thumb_cursor];
        if ((t->is_video || covers) && t->probed && !t->failed && !t->thumb_tried)
            return t;
    }
    return NULL;
}

int lib_thumbs_pending(void)
{
    lib_lock();
    int saved = L.thumb_cursor, pending = next_thumb_job() != NULL;
    L.thumb_cursor = saved;
    lib_unlock();
    return pending;
}

/* ---------------- metadata prober ---------------- */

static void *probe_main(void *arg)
{
    (void)arg;
    thread_nice(15);
    lib_lock();
    while (!L.quit) {
        track_t *t = NULL;
        for (; L.probe_cursor < L.ntracks; L.probe_cursor++) {
            if (!L.tracks[L.probe_cursor]->probed) {
                t = L.tracks[L.probe_cursor];
                break;
            }
        }
        if (!t) { /* every file probed: make video thumbnails */
            track_t *v = L.thumbs_paused ? NULL : next_thumb_job();
            if (!v) {
                pthread_cond_wait(&L.cv, &L.lk);
                continue;
            }
            char *path = xstrdup(v->path);
            double dur = v->duration;
            int vid = v->is_video;
            unsigned rg = L.remove_gen;
            lib_unlock();
            char *thumb = thumb_make(path, dur, vid);
            free(path);
            lib_lock();
            if (rg != L.remove_gen) {
                free(thumb);
                continue;
            }
            v->thumb_tried = 1;
            v->thumb = thumb;
            L.meta_gen++;
            continue;
        }
        char *path = xstrdup(t->path);
        int video = t->is_video;
        unsigned rg = L.remove_gen;
        lib_unlock();

        media_info_t mi;
        int r = video ? media_probe_video(path, &mi) : media_probe(path, &mi);
        struct stat fs;
        long long mtime = stat(path, &fs) == 0 ? (long long)fs.st_mtime : 0;
        free(path);

        lib_lock();
        if (rg != L.remove_gen)
            continue; /* t may have been freed: retry from the start */
        t->probed = 1;
        t->mtime = mtime;
        if (r == 0) {
            if (mi.title[0])
                t->title = xstrdup(mi.title);
            if (mi.artist[0])
                t->artist = xstrdup(mi.artist);
            if (mi.album[0])
                t->album = xstrdup(mi.album);
            t->duration = mi.duration;
            if (video) {
                t->width = mi.width;
                t->height = mi.height;
                t->rotation = (short)mi.rotation;
                t->fps = (float)mi.fps;
                str_copy(t->vcodec, sizeof t->vcodec, mi.vcodec);
            }
        } else {
            t->failed = 1;
        }
        L.meta_gen++;
    }
    lib_unlock();
    return NULL;
}

/* ---------------- mounts ---------------- */

typedef struct {
    char dev[128], mnt[512], type[32];
} mount_ent_t;

static void unescape_mount(char *s)
{
    char *o = s;
    while (*s) {
        if (s[0] == '\\' && s[1] >= '0' && s[1] <= '7' && s[2] >= '0' && s[2] <= '7' &&
            s[3] >= '0' && s[3] <= '7') {
            *o++ = (char)(((s[1] - '0') << 6) | ((s[2] - '0') << 3) | (s[3] - '0'));
            s += 4;
        } else {
            *o++ = *s++;
        }
    }
    *o = 0;
}

static int read_mounts(mount_ent_t *out, int max)
{
    int n = 0;
    if (L.mounts_fd >= 0) {
        lseek(L.mounts_fd, 0, SEEK_SET);
        strbuf_t sb = { 0 };
        char buf[4096];
        ssize_t r;
        while ((r = read(L.mounts_fd, buf, sizeof buf)) > 0)
            sb_append(&sb, buf, (size_t)r);
        char *save = NULL;
        for (char *line = sb.data ? strtok_r(sb.data, "\n", &save) : NULL; line && n < max;
             line = strtok_r(NULL, "\n", &save)) {
            char dev[128], mnt[512], type[32];
            if (sscanf(line, "%127s %511s %31s", dev, mnt, type) != 3)
                continue;
            unescape_mount(mnt);
            if (!str_starts_with(mnt, "/media/") || !mnt[7])
                continue;
            str_copy(out[n].dev, sizeof out[n].dev, dev);
            str_copy(out[n].mnt, sizeof out[n].mnt, mnt);
            str_copy(out[n].type, sizeof out[n].type, type);
            n++;
        }
        sb_free(&sb);
    }
    for (int i = 0; i < nstatic && n < max; i++) {
        struct stat st;
        if (stat(static_roots[i], &st) == 0 && S_ISDIR(st.st_mode)) {
            str_copy(out[n].dev, sizeof out[n].dev, "(folder)");
            str_copy(out[n].mnt, sizeof out[n].mnt, static_roots[i]);
            str_copy(out[n].type, sizeof out[n].type, "dir");
            n++;
        }
    }
    return n;
}

static void pretty_name(const char *mnt, char *out, size_t n)
{
    str_copy(out, n, path_basename(mnt));
    for (char *p = out; *p; p++)
        if (*p == '_')
            *p = ' ';
}

int lib_refresh_mounts(char *msg, size_t msgn)
{
    mount_ent_t m[MAX_VOLUMES];
    int nm = read_mounts(m, MAX_VOLUMES);
    int changed = 0;
    if (msg && msgn)
        msg[0] = 0;

    lib_lock();
    for (int i = 0; i < MAX_VOLUMES; i++) {
        volume_t *v = &L.vols[i];
        if (!v->used)
            continue;
        int found = 0;
        for (int j = 0; j < nm; j++)
            if (!strcmp(m[j].mnt, v->mnt))
                found = 1;
        if (!found) {
            LOG("library: volume removed: %s", v->mnt);
            if (msg)
                snprintf(msg, msgn, "Storage removed: %s", v->name);
            remove_tracks_of(v->uid);
            v->used = 0;
            changed = 1;
        }
    }
    for (int j = 0; j < nm; j++) {
        int found = 0;
        for (int i = 0; i < MAX_VOLUMES; i++)
            if (L.vols[i].used && !strcmp(L.vols[i].mnt, m[j].mnt))
                found = 1;
        if (found)
            continue;
        volume_t *v = NULL;
        for (int i = 0; i < MAX_VOLUMES; i++)
            if (!L.vols[i].used) {
                v = &L.vols[i];
                break;
            }
        if (!v)
            break;
        memset(v, 0, sizeof *v);
        v->used = 1;
        v->uid = ++L.next_uid;
        v->needs_scan = 1;
        v->is_static = !strcmp(m[j].type, "dir");
        str_copy(v->mnt, sizeof v->mnt, m[j].mnt);
        str_copy(v->dev, sizeof v->dev, m[j].dev);
        str_copy(v->fstype, sizeof v->fstype, m[j].type);
        pretty_name(v->mnt, v->name, sizeof v->name);
        LOG("library: volume added: %s (%s, %s)", v->mnt, v->dev, v->fstype);
        if (msg)
            snprintf(msg, msgn, "Storage connected: %s", v->name);
        changed = 1;
    }
    if (changed) {
        L.gen++;
        pthread_cond_broadcast(&L.cv);
    }
    lib_unlock();
    return changed;
}

int lib_mounts_fd(void)
{
    return L.mounts_fd;
}

void lib_rescan_all(void)
{
    lib_lock();
    for (int i = 0; i < MAX_VOLUMES; i++) {
        volume_t *v = &L.vols[i];
        if (!v->used)
            continue;
        remove_tracks_of(v->uid);
        v->uid = ++L.next_uid; /* any scan in progress for the old uid aborts */
        v->ntracks = 0;
        v->nvideos = 0;
        v->needs_scan = 1;
    }
    L.gen++;
    pthread_cond_broadcast(&L.cv);
    lib_unlock();
}

int lib_busy(void)
{
    int busy = 0;
    lib_lock();
    for (int i = 0; i < MAX_VOLUMES; i++)
        if (L.vols[i].used && (L.vols[i].scanning || L.vols[i].needs_scan))
            busy = 1;
    if (L.probe_cursor < L.ntracks)
        busy = 1;
    lib_unlock();
    return busy;
}

void lib_add_static_root(const char *path)
{
    if (nstatic < MAX_STATIC) {
        char *p = xstrdup(path);
        size_t n = strlen(p);
        while (n > 1 && p[n - 1] == '/')
            p[--n] = 0;
        static_roots[nstatic++] = p;
    }
}

void lib_init(void)
{
    L.mounts_fd = open("/proc/self/mounts", O_RDONLY | O_CLOEXEC);
    watch_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    L.quit = 0;
    pthread_create(&L.scan_thr, NULL, scan_main, NULL);
    pthread_create(&L.probe_thr, NULL, probe_main, NULL);
    L.started = 1;
}

void lib_shutdown(void)
{
    if (!L.started)
        return;
    lib_lock();
    L.quit = 1;
    pthread_cond_broadcast(&L.cv);
    lib_unlock();
    /* a probe may be blocked on slow I/O; do not wait forever at shutdown */
    pthread_join(L.scan_thr, NULL);
    pthread_join(L.probe_thr, NULL);
    L.started = 0;
}

/* ---------------- test ---------------- */

static int lt_wait(int want, int videos)
{
    for (int i = 0; i < 300; i++) {
        lib_watch_tick();
        lib_lock();
        int n = L.ntracks, v = 0, busy = 0;
        for (int k = 0; k < n; k++)
            v += L.tracks[k]->is_video;
        for (int k = 0; k < MAX_VOLUMES; k++)
            busy |= L.vols[k].used && (L.vols[k].needs_scan || L.vols[k].scanning || L.vols[k].ntracks != n || L.vols[k].nvideos != v);
        lib_unlock();
        if (n == want && v == videos && !busy)
            return 1;
        usleep(10000);
    }
    return 0;
}

int lib_selftest(const char *dir)
{
    static const struct { const char *cmd; int n, v; const char *what; } k[] = {
        { "echo x > old.mp3", 1, 0, "first search" },
        { "echo x > clip.mp4", 2, 1, "a video copied in" },
        { "echo x > note.txt; echo x > .hidden.mp3", 2, 1, "other files do not count" },
        { "(echo a; sleep 0.3; echo b) > clip.mp4", 2, 1, "a file replaced is there once" },
        { "mkdir -p new/deep; echo x > new/deep/a.mp3; echo x > new/b.mp4", 4, 2, "new folders" },
        { "echo x > new/deep/c.mp3", 5, 2, "a file in a new folder" },
        { "mv new moved", 5, 2, "a folder with a new name" },
        { "echo x > moved/deep/d.mp3", 6, 2, "a file in it" },
        { "rm moved/deep/a.mp3 clip.mp4", 4, 1, "files deleted" },
        { "rm -r moved", 1, 0, "a folder deleted" } };
    int bad = 0;
    for (size_t i = 0; i < ARRAY_LEN(k); i++) {
        char *c = xasprintf("cd '%s' && %s", dir, k[i].cmd);
        int ok = system(c) == 0;
        free(c);
        if (!i) {
            lib_add_static_root(dir);
            lib_init();
            lib_refresh_mounts(NULL, 0);
        }
        ok = ok && lt_wait(k[i].n, k[i].v);
        printf("library: %s: %s\n", k[i].what, ok ? "ok" : "FAILED");
        bad |= !ok;
    }
    lib_shutdown();
    return bad;
}
