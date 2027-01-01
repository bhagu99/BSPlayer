/* photos.h - the pictures on the phone and its cards: a list, newest first, and their small and
 * large pixels, which a thread of its own loads */
#ifndef TM_PHOTOS_H
#define TM_PHOTOS_H

#include <stdint.h>

typedef struct {
    char *path;
    int64_t t; /* of the file */
} photo_t;

/* main thread */
void photos_look(const char *const *roots, int n); /* reads the folders again, in the background */
int photos_list(const photo_t **v);                /* valid until photos_take() */
int photos_ready(void);                            /* the folders were read at least once */
int photos_delete(const char *path);
/* a square of sz pixels, NULL = not loaded yet: it comes later. Ask only for what is on the screen */
const uint32_t *photos_small(const char *path, int sz);
/* the whole photo; near1/near2 (may be NULL) are loaded next. NULL = not yet, *bad = cannot be read */
const uint32_t *photos_large(const char *path, const char *near1, const char *near2, int atleast, int *w, int *h, int *bad);
const uint32_t *photos_have(const char *path, int atleast, int *w, int *h); /* only if it is loaded */
void photos_forget(void); /* the large ones: the view is closed */
int photos_fd(void);
int photos_take(void); /* 1 = something to draw */
int photos_selftest(const char *dir);

#endif
