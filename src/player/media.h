/* media.h - metadata probing and album-art decoding (FFmpeg) */
#ifndef TM_MEDIA_H
#define TM_MEDIA_H

#include <stddef.h>
#include <stdint.h>

struct AVFormatContext;

typedef struct {
    char title[256];
    char artist[256];
    char album[256];
    int duration; /* seconds, 0 = unknown */
} media_info_t;

#define ART_MAX_DIM 600

void media_init(void);

/* Reads tags + duration without decoding audio. Thread-safe. */
int media_probe(const char *path, media_info_t *mi);

/* Fills tags from an opened format context (format tags, then stream tags). */
void media_fill_tags(struct AVFormatContext *fmt, int stream, media_info_t *mi);
double media_duration(struct AVFormatContext *fmt, int stream);

/* Decodes an in-memory JPEG/PNG into 0xFFRRGGBB pixels, scaled to fit maxdim. */
int media_decode_image(const uint8_t *data, size_t size, int maxdim, uint32_t **px, int *w,
                       int *h);

/* Embedded picture first, then cover.jpg / folder.jpg / ... next to the file. */
int media_load_art(struct AVFormatContext *fmt, const char *path, int maxdim, uint32_t **px,
                   int *w, int *h);

#endif
