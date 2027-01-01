/* yt.h - YouTube: client of the helper process (ythelper.py, yt-dlp).
 *
 * The helper is started on first use and kept running. A reader thread takes
 * its replies: search results and thumbnails are stored here (the UI thread
 * is woken through yt_event_fd), stream URLs go back to the blocked caller of
 * yt_resolve (the audio engine's decoder thread). */
#ifndef TM_YT_H
#define TM_YT_H

#include <stddef.h>

/* queue / video paths: "ytm:ID" plays the sound of a video, "yt:ID" the video */
#define YT_MUSIC_PREFIX "ytm:"
#define YT_VIDEO_PREFIX "yt:"

enum { YT_VIDEO, YT_MUSIC, YT_KINDS }; /* the YouTube and YouTube Music views */

typedef struct {
    char id[16];
    char title[200];
    char channel[120];
    int dur; /* seconds, 0 = unknown (live) */
} yt_item_t;

typedef struct {
    yt_item_t *v;
    int n, cap;
    int busy;          /* search running */
    char error[200];   /* last search failed: why */
    char query[256];   /* what was searched */
    unsigned gen;      /* changes with every result (UI redraw) */
} yt_results_t;

/* lock while reading YT.res / YT.version */
int yt_installed(void); /* the helper program is there */
void yt_lock(void);
void yt_unlock(void);

typedef struct {
    yt_results_t res[YT_KINDS];
    char version[64];    /* yt-dlp version, "" = helper not started yet */
    int running;
    unsigned thumb_gen;  /* a thumbnail arrived */
    int updating;
    char update_msg[200];
} yt_state_t;
extern yt_state_t YT;

/* "ytm:ID" / "yt:ID" -> 1 and the id, else 0 */
int yt_path_id(const char *path, char *id, size_t n, int *video);

void yt_start(void); /* starts the helper if it is not running */
void yt_shutdown(void);
int yt_event_fd(void);  /* readable: results or thumbnails changed */
void yt_take_events(void);

void yt_search(int kind, const char *query);

/* Blocking (seconds; used from the decoder thread). video: picture + sound
 * URLs (*vurl may be "" if the stream has both), else the sound only.
 * cancel() != 0 aborts. Returns 0 or -1 with err set. */
int yt_resolve(const char *id, int video, int maxh, char *vurl, char *aurl, size_t urln, char *title,
               size_t titlen, char *err, size_t errn, int (*cancel)(void));

/* sound quality of YouTube Music (sound-only) streams, the setting */
enum { YT_AQ_NORMAL, YT_AQ_HIGH, YT_AQ_LOW, YT_AQ_COUNT };
void yt_set_audio_quality(int q);
const char *yt_audio_quality_name(int q); /* for Settings: "standard (AAC 128 kbit/s)" */

/* the downloaded thumbnail (JPEG file) of a video, NULL = not (yet) there */
const char *yt_thumb(const char *id, char *buf, size_t n);

/* download the newest yt-dlp (Settings); result in YT.update_msg */
void yt_update(void);

#endif
