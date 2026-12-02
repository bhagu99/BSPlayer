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
int lib_busy(void); /* scanning or probing */

static inline const char *track_title(const track_t *t)
{
    return t->title ? t->title : t->name;
}

#endif
