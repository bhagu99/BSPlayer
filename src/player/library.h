/* library.h - mounted volumes, background scanning and metadata probing */
#ifndef TM_LIBRARY_H
#define TM_LIBRARY_H

#include <pthread.h>

typedef struct track {
    char *path;
    char *name;   /* derived from the file name, always set */
    char *title;  /* from tags, NULL until probed */
    char *artist;
    char *album;
    int duration; /* seconds, 0 = unknown */
    int vol;      /* uid of the owning volume */
    unsigned char probed, failed;
    /* video files (Videos section; never in Library or the queue) */
    unsigned char is_video;
    unsigned char thumb_tried; /* thumbnail made or attempted */
    short rotation;
    int width, height;
    float fps;
    char vcodec[16];
    char *thumb; /* cached JPEG thumbnail, NULL = none (yet) */
    long long mtime; /* of the file, 0 until probed */
} track_t;

#define MAX_VOLUMES 16

typedef struct {
    int used;
    int uid; /* unique, never reused */
    int is_static;
    char mnt[512];
    char name[128];
    char dev[128];
    char fstype[32];
    int needs_scan, scanning, ntracks;
    int nvideos; /* how many of ntracks are videos */
} volume_t;

typedef struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    pthread_t scan_thr, probe_thr;
    int started, quit;
    track_t **tracks;
    int ntracks, cap;
    volume_t vols[MAX_VOLUMES];
    unsigned gen;        /* structure changed (tracks/volumes added or removed) */
    unsigned meta_gen;   /* tags of some track changed */
    unsigned remove_gen; /* tracks were freed */
    int next_uid;
    int probe_cursor;
    int thumb_cursor; /* video thumbnails are made after all files are probed */
    int thumbs_paused; /* while a video plays (CPU) */
    int mounts_fd;
} library_t;

extern library_t L;

void lib_init(void);
void lib_shutdown(void);
void lib_lock(void);
void lib_unlock(void);

/* A directory that is always treated as a volume (desktop testing). */
void lib_add_static_root(const char *path);
/* Re-reads /proc/self/mounts. Returns 1 if volumes changed; msg gets a
 * human-readable summary such as "USB drive connected: MUSIC". */
int lib_refresh_mounts(char *msg, size_t msgn);
int lib_mounts_fd(void);
void lib_rescan_all(void);
/* files that were copied, moved or deleted since the last call (main thread, often) */
void lib_watch_tick(void);
int lib_selftest(const char *dir); /* an empty folder */
int lib_busy(void); /* scanning or probing */
/* Video thumbnails are cached as JPEG files in dir (NULL: no thumbnails). */
void lib_set_thumb_dir(const char *dir);
void lib_pause_thumbs(int paused);
/* small pictures of the covers of songs as well (the Android layout shows them) */
void lib_set_covers(int on);
int lib_thumbs_pending(void);

#define THUMB_W 320
#define THUMB_H 180
#define THUMB_CACHE_MAX (4 * 1024 * 1024)

static inline const char *track_title(const track_t *t)
{
    return t->title ? t->title : t->name;
}

#endif
