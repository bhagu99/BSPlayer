/* util.h - small helpers shared by all BSPlayer modules */
#ifndef TM_UTIL_H
#define TM_UTIL_H

#include <stddef.h>
#include <stdint.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

void tm_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) tm_log(__VA_ARGS__)
/* the newest log lines that begin with "video:" (without that word), oldest
 * first, for the statistics panel; age[] = seconds since each was written.
 * Returns how many (at most max, at most 6). Any thread. */
int tm_log_video(char (*out)[200], int *age, int max);

int64_t now_ms(void);

void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t sz);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Copies at most dstsz-1 bytes and never splits a UTF-8 sequence. */
void str_copy(char *dst, size_t dstsz, const char *src);
int str_ends_with_ci(const char *s, const char *suffix);
int str_starts_with(const char *s, const char *prefix);
/* Case-insensitive "natural" compare: "2 song" < "10 song". */
int natcmp(const char *a, const char *b);

const char *path_basename(const char *p);
char *path_dirname_dup(const char *p);
int path_is_under(const char *path, const char *dir);

/* "3:07" or "1:02:33"; negative -> "--:--" */
void fmt_time(char *buf, size_t n, double sec);

/* Decodes one UTF-8 code point and advances *s. Returns 0 at end of string. */
uint32_t utf8_next(const char **s);

int write_file_atomic(const char *path, const void *data, size_t len);
int mkdir_p(const char *path);
int read_small_file(const char *path, char *buf, size_t n);

int is_audio_file(const char *name);
int is_video_file(const char *name);
int is_playlist_file(const char *name);
/* "eng" / "en" -> "English"; unknown codes are returned as given (NULL/"" -> "") */
const char *lang_name(const char *code);
/* 64-bit FNV-1a hash (cache file names) */
uint64_t hash64(const void *data, size_t n, uint64_t seed);
/* "/m/01_My_Song.flac" -> "01 My Song" (malloc'd) */
char *title_from_filename(const char *path);

typedef struct {
    char *data;
    size_t len, cap;
} strbuf_t;
void sb_append(strbuf_t *sb, const char *s, size_t n);
void sb_printf(strbuf_t *sb, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void sb_free(strbuf_t *sb);

#endif
