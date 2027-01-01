/* media.h - metadata probing and album-art decoding (FFmpeg) */
#ifndef TM_MEDIA_H
#define TM_MEDIA_H

#include <stddef.h>
#include <stdint.h>

struct AVFormatContext;
struct AVStream;

typedef struct {
    char title[256];
    char artist[256];
    char album[256];
    int duration; /* seconds, 0 = unknown */
    /* video files (media_probe_video) */
    int is_video;
    int width, height; /* coded picture size */
    int rotation;      /* clockwise degrees needed to show it upright: 0/90/180/270 */
    double fps;        /* 0 = unknown */
    char vcodec[24];   /* "h264", "hevc", ... */
} media_info_t;

#define ART_MAX_DIM 600

void media_init(void);

/* Reads tags + duration without decoding audio. Thread-safe. */
int media_probe(const char *path, media_info_t *mi);
/* Video file: title, duration, picture size, codec, frame rate. Thread-safe. */
int media_probe_video(const char *path, media_info_t *mi);

/* Fills tags from an opened format context (format tags, then stream tags). */
void media_fill_tags(struct AVFormatContext *fmt, int stream, media_info_t *mi);
double media_duration(struct AVFormatContext *fmt, int stream);
/* The main picture stream (cover images are skipped), -1 = none. */
int media_video_stream(struct AVFormatContext *fmt);
/* Clockwise rotation from the stream's display matrix (phone videos). */
int media_stream_rotation(struct AVStream *st);

/* Decodes an in-memory JPEG/PNG into 0xFFRRGGBB pixels, scaled to fit maxdim. */
int media_decode_image(const uint8_t *data, size_t size, int maxdim, uint32_t **px, int *w,
                       int *h);
int media_load_image_file(const char *path, int maxdim, uint32_t **px, int *w, int *h);
/* A photo the right way up, its shorter side at least ATLEAST pixels where it has them, none longer
 * than MAXDIM. thumb: the small picture inside the file will do when it is large enough. */
int media_load_photo(const char *path, int atleast, int maxdim, int thumb, uint32_t **px, int *w, int *h);

/* Embedded picture first, then cover.jpg / folder.jpg / ... next to the file. */
int media_load_art(struct AVFormatContext *fmt, const char *path, int maxdim, uint32_t **px,
                   int *w, int *h);

/* Writes a tw x th JPEG of a frame about 10 % into the video (cropped to
 * fill, skips black frames). Needs FFmpeg's MJPEG encoder. */
int media_video_thumb(const char *path, double dur, int tw, int th, const char *out);
/* The cover of a song as a JPEG of sz x sz. -1 = it has none. */
int media_cover_thumb(const char *path, int sz, const char *out);
/* The words of a song: SONG.lrc next to it, else its own tag. malloc'd, NULL = none. */
char *media_lyrics(const char *path);

#endif
