/* storage.h - what fills the memory: each disk by kind of file, and the working memory */
#ifndef TM_STORAGE_H
#define TM_STORAGE_H

#include <stdint.h>

enum { ST_MUSIC, ST_VIDEOS, ST_PHOTOS, ST_OWN, ST_FILES, ST_KINDS }; /* ST_OWN: the player's data */
typedef struct {
    char mnt[512];
    int64_t total, used, free; /* bytes; free: what can be written */
    int64_t kind[ST_KINDS];
    int files[ST_KINDS];
    int system; /* Android's own partition: nothing is counted */
    int ready;  /* the kinds are counted */
} disk_t;
typedef struct {
    int64_t total, used, cache, free, own; /* cache: given back when a program needs it */
    int64_t swap, swap_used;
} ram_t;

void storage_ram(ram_t *r);
/* The disks of these folders, each only once. Counting goes on in the background: storage_busy() until then. */
void storage_scan(const char *const *mnt, int n, const char *own);
int storage_disks(disk_t *d, int max);
int storage_busy(void);
extern int storage_changed; /* a disk came or went: count again */
int storage_selftest(const char *dir);

#endif
