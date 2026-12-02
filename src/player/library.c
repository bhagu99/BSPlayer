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
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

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
        for (int i = 0; i < n; i++)
            L.tracks[L.ntracks++] = c->batch[i];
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
        } else if (is_reg && is_audio_file(n)) {
            track_t *t = xcalloc(1, sizeof *t);
            t->path = xstrdup(path);
            t->name = title_from_filename(path);
            t->vol = c->uid;
            c->batch[c->n++] = t;
            if (c->n == BATCH)
                scan_flush(c);
        }
        path[len] = 0;
    }
    closedir(d);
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
        if (!t) {
            pthread_cond_wait(&L.cv, &L.lk);
            continue;
        }
        char *path = xstrdup(t->path);
        unsigned rg = L.remove_gen;
        lib_unlock();

        media_info_t mi;
        int r = media_probe(path, &mi);
        free(path);

        lib_lock();
        if (rg != L.remove_gen)
            continue; /* t may have been freed: retry from the start */
        t->probed = 1;
        if (r == 0) {
            if (mi.title[0])
                t->title = xstrdup(mi.title);
            if (mi.artist[0])
                t->artist = xstrdup(mi.artist);
            if (mi.album[0])
                t->album = xstrdup(mi.album);
            t->duration = mi.duration;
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
