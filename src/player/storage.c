/* storage.c - see storage.h */
#include "storage.h"
#include "util.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

enum { MAX_DISKS = 8, MAX_MOUNTS = 16, MAX_DEEP = 24 };
int storage_changed;
static struct {
    pthread_mutex_t lk;
    int busy, n, nmnt;
    disk_t d[MAX_DISKS];
    char mnt[MAX_MOUNTS][512];
    char own[512];
} T = { .lk = PTHREAD_MUTEX_INITIALIZER };

static void parse_ram(char *t, ram_t *r)
{
    int64_t total = 0, fr = 0, buf = 0, cached = 0, shm = 0, slab = 0, st = 0, sf = 0;
    char *save = NULL;
    for (char *l = strtok_r(t, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        static const char *const key[] = { "MemTotal:", "MemFree:", "Buffers:", "Cached:", "Shmem:", "SReclaimable:", "SwapTotal:", "SwapFree:" };
        int64_t *const v[] = { &total, &fr, &buf, &cached, &shm, &slab, &st, &sf };
        for (size_t i = 0; i < ARRAY_LEN(key); i++)
            if (!strncmp(l, key[i], strlen(key[i])))
                *v[i] = strtoll(l + strlen(key[i]), NULL, 10) * 1024;
    }
    r->total = total;
    r->free = fr;
    r->cache = MAX(buf + cached + slab - shm, 0);
    r->used = MAX(total - fr - r->cache, 0);
    r->swap = st;
    r->swap_used = MAX(st - sf, 0);
}
void storage_ram(ram_t *r)
{
    static char t[8192];
    memset(r, 0, sizeof *r);
    if (read_small_file("/proc/meminfo", t, sizeof t) > 0)
        parse_ram(t, r);
    long a, b;
    if (read_small_file("/proc/self/statm", t, sizeof t) > 0 && sscanf(t, "%ld %ld", &a, &b) == 2)
        r->own = (int64_t)b * sysconf(_SC_PAGESIZE);
}

static int is_photo(const char *n)
{
    static const char *const e[] = { ".jpg", ".jpeg", ".png", ".gif", ".webp", ".bmp", ".heic", ".dng" };
    const char *p = strrchr(n, '.');
    for (size_t i = 0; p && i < ARRAY_LEN(e); i++)
        if (!strcasecmp(p, e[i]))
            return 1;
    return 0;
}

static void walk(int fd, int deep, dev_t dev, const struct stat *own, int kind, disk_t *d) /* takes fd */
{
    DIR *o = fdopendir(fd);
    if (!o) {
        close(fd);
        return;
    }
    for (struct dirent *e; (e = readdir(o));) {
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || fstatat(dirfd(o), e->d_name, &st, AT_SYMLINK_NOFOLLOW) || st.st_dev != dev)
            continue;
        int k = kind >= 0 ? kind : is_audio_file(e->d_name) ? ST_MUSIC : is_video_file(e->d_name) ? ST_VIDEOS : is_photo(e->d_name) ? ST_PHOTOS : ST_FILES;
        if (S_ISDIR(st.st_mode)) {
            if (kind < 0 && own && st.st_dev == own->st_dev && st.st_ino == own->st_ino)
                continue; /* counted by itself */
            int f = deep < MAX_DEEP ? openat(dirfd(o), e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
            if (f >= 0)
                walk(f, deep + 1, dev, own, kind, d);
        } else if (S_ISREG(st.st_mode)) {
            d->kind[k] += (int64_t)st.st_blocks * 512; /* what it takes on the disk */
            d->files[k]++;
        }
    }
    closedir(o);
}
static void start_walk(const char *dir, dev_t dev, const struct stat *own, int kind, disk_t *d)
{
    int f = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (f >= 0)
        walk(f, 0, dev, own, kind, d);
}

static void *count(void *u)
{
    (void)u;
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 15); /* this thread alone: music and pictures go first */
    static disk_t l[MAX_DISKS]; /* one of these threads runs at a time */
    dev_t dev[MAX_DISKS];
    struct stat own;
    int n = 0, have = T.own[0] && stat(T.own, &own) == 0;
    /* here and not in the main thread: the first question to a large FAT disk reads its whole table */
    for (int i = 0; i <= T.nmnt && n < MAX_DISKS; i++) { /* the names do not change while busy */
        const char *m = i < T.nmnt ? T.mnt[i] : "/system"; /* a phone's second partition */
        struct stat st;
        struct statvfs v;
        int twice = 0;
        if (stat(m, &st) || statvfs(m, &v) || !v.f_blocks || (i == T.nmnt && (access("/system/build.prop", F_OK) || !i)))
            continue;
        for (int k = 0; k < n; k++)
            twice |= dev[k] == st.st_dev;
        if (twice)
            continue;
        disk_t *d = &l[n];
        memset(d, 0, sizeof *d);
        for (int k = 0; k < T.n; k++) /* the last numbers stay until the new ones are there */
            if (!strcmp(T.d[k].mnt, m))
                *d = T.d[k];
        str_copy(d->mnt, sizeof d->mnt, m);
        d->system = i == T.nmnt;
        d->total = (int64_t)v.f_blocks * (int64_t)v.f_frsize;
        d->free = (int64_t)v.f_bavail * (int64_t)v.f_frsize;
        d->used = (int64_t)(v.f_blocks - v.f_bfree) * (int64_t)v.f_frsize;
        dev[n++] = st.st_dev;
    }
    pthread_mutex_lock(&T.lk);
    memcpy(T.d, l, sizeof T.d);
    T.n = n;
    pthread_mutex_unlock(&T.lk);
    for (int i = 0; i < n; i++) {
        disk_t d = { 0 };
        if (!l[i].system) {
            start_walk(l[i].mnt, dev[i], have ? &own : NULL, -1, &d);
            if (have && own.st_dev == dev[i])
                start_walk(T.own, own.st_dev, NULL, ST_OWN, &d);
        }
        pthread_mutex_lock(&T.lk);
        memcpy(T.d[i].kind, d.kind, sizeof d.kind);
        memcpy(T.d[i].files, d.files, sizeof d.files);
        T.d[i].ready = 1;
        pthread_mutex_unlock(&T.lk);
    }
    pthread_mutex_lock(&T.lk);
    T.busy = 0;
    pthread_mutex_unlock(&T.lk);
    return NULL;
}

void storage_scan(const char *const *mnt, int n, const char *own)
{
    pthread_mutex_lock(&T.lk);
    if (!T.busy) {
        T.nmnt = MIN(n, MAX_MOUNTS);
        for (int i = 0; i < T.nmnt; i++)
            str_copy(T.mnt[i], sizeof T.mnt[i], mnt[i]);
        str_copy(T.own, sizeof T.own, own ? own : "");
        pthread_t t;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&at, 256 * 1024);
        T.busy = pthread_create(&t, &at, count, NULL) == 0;
        pthread_attr_destroy(&at);
    }
    pthread_mutex_unlock(&T.lk);
}
int storage_disks(disk_t *d, int max)
{
    pthread_mutex_lock(&T.lk);
    int n = MIN(T.n, max);
    memcpy(d, T.d, (size_t)n * sizeof *d);
    pthread_mutex_unlock(&T.lk);
    return n;
}
int storage_busy(void)
{
    pthread_mutex_lock(&T.lk);
    int b = T.busy;
    pthread_mutex_unlock(&T.lk);
    return b;
}

static int put(const char *dir, const char *name, int kb)
{
    char p[1200], b[1024] = "x";
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "w");
    for (int i = 0; f && i < kb; i++)
        fwrite(b, 1, sizeof b, f);
    return f ? fclose(f) : -1;
}
int storage_selftest(const char *dir)
{
    char t[] = "MemTotal:  800000 kB\nMemFree:  100000 kB\nBuffers:  10000 kB\nCached:  300000 kB\nSwapCached: 5 kB\nShmem:  20000 kB\nSwapTotal: 50 kB\nSwapFree: 20 kB\n";
    ram_t r = { 0 };
    parse_ram(t, &r);
    int ok = r.total == 800000LL << 10 && r.cache == 290000LL << 10 && r.used == 410000LL << 10 && r.swap_used == 30 << 10;
    printf("storage: working memory: %s\n", ok ? "ok" : "WRONG");
    char own[1100], sub[1100];
    snprintf(sub, sizeof sub, "%s/st/a", dir);
    snprintf(own, sizeof own, "%s/st/own", dir);
    mkdir_p(sub);
    mkdir_p(own);
    put(sub, "one.MP3", 64);
    put(sub, "two.mp4", 128);
    put(sub, "three.jpg", 32);
    put(sub, "four.txt", 16);
    put(own, "five.jpg", 256);
    snprintf(sub, sizeof sub, "%s/st/loop", dir);
    if (symlink("..", sub)) {}
    snprintf(sub, sizeof sub, "%s/st", dir);
    const char *m[] = { sub, own }; /* the same disk twice */
    storage_scan(m, 2, own);
    for (int i = 0; i < 500 && storage_busy(); i++)
        usleep(10000);
    disk_t d[MAX_DISKS];
    int n = storage_disks(d, MAX_DISKS), k = 1;
    static const int kb[ST_KINDS] = { 64, 128, 32, 256, 16 };
    for (int i = 0; i < ST_KINDS; i++)
        k &= n >= 1 && d[0].files[i] == 1 && d[0].kind[i] >= (int64_t)kb[i] * 1024 && d[0].kind[i] < (int64_t)(kb[i] + 16) * 1024;
    k &= n >= 1 && (n == 1 || d[1].system) && d[0].ready && d[0].total > d[0].used && d[0].used > 0;
    printf("storage: kinds of files: %s\n", k ? "ok" : "WRONG");
    return !ok + !k;
}
