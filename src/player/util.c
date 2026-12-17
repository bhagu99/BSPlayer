/* util.c - small helpers shared by all BSPlayer modules */
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define VLOG_N 6
static struct {
    pthread_mutex_t lk;
    char line[VLOG_N][200];
    long sec[VLOG_N];
    int head, n;
} VL = { .lk = PTHREAD_MUTEX_INITIALIZER };

void tm_log(const char *fmt, ...)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    char b[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[%6ld.%03ld] %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000L, b);
    if (!strncmp(b, "video: ", 7)) { /* kept for the statistics panel */
        pthread_mutex_lock(&VL.lk);
        int i = (VL.head + VL.n) % VLOG_N;
        if (VL.n == VLOG_N)
            VL.head = (VL.head + 1) % VLOG_N;
        else
            VL.n++;
        str_copy(VL.line[i], sizeof VL.line[i], b + 7);
        VL.sec[i] = (long)ts.tv_sec;
        pthread_mutex_unlock(&VL.lk);
    }
}

int tm_log_video(char (*out)[200], int *age, int max)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    pthread_mutex_lock(&VL.lk);
    int n = MIN(VL.n, max), skip = VL.n - n;
    for (int k = 0; k < n; k++) {
        int i = (VL.head + skip + k) % VLOG_N;
        str_copy(out[k], sizeof out[k], VL.line[i]);
        age[k] = (int)((long)ts.tv_sec - VL.sec[i]);
    }
    pthread_mutex_unlock(&VL.lk);
    return n;
}

int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) {
        LOG("fatal: out of memory (%zu bytes)", n);
        abort();
    }
    return p;
}

void *xcalloc(size_t n, size_t sz)
{
    void *p = calloc(n ? n : 1, sz ? sz : 1);
    if (!p) {
        LOG("fatal: out of memory");
        abort();
    }
    return p;
}

void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        LOG("fatal: out of memory (%zu bytes)", n);
        abort();
    }
    return q;
}

char *xstrdup(const char *s)
{
    if (!s)
        s = "";
    size_t n = strlen(s) + 1;
    char *d = xmalloc(n);
    memcpy(d, s, n);
    return d;
}

char *xasprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0)
        n = 0;
    char *s = xmalloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(s, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return s;
}

void str_copy(char *dst, size_t dstsz, const char *src)
{
    if (!dstsz)
        return;
    if (!src)
        src = "";
    size_t l = strlen(src);
    if (l >= dstsz) {
        l = dstsz - 1;
        while (l > 0 && ((unsigned char)src[l] & 0xC0) == 0x80)
            l--; /* do not cut a multi-byte character */
    }
    memcpy(dst, src, l);
    dst[l] = 0;
}

int str_ends_with_ci(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && strcasecmp(s + a - b, suffix) == 0;
}

int str_starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

int natcmp(const char *a, const char *b)
{
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0')
                a++;
            while (*b == '0')
                b++;
            const char *sa = a, *sb = b;
            while (isdigit((unsigned char)*a))
                a++;
            while (isdigit((unsigned char)*b))
                b++;
            size_t la = (size_t)(a - sa), lb = (size_t)(b - sb);
            if (la != lb)
                return la < lb ? -1 : 1;
            int c = strncmp(sa, sb, la);
            if (c)
                return c;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb)
            return ca < cb ? -1 : 1;
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

const char *path_basename(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

char *path_dirname_dup(const char *p)
{
    const char *s = strrchr(p, '/');
    if (!s)
        return xstrdup(".");
    if (s == p)
        return xstrdup("/");
    size_t n = (size_t)(s - p);
    char *d = xmalloc(n + 1);
    memcpy(d, p, n);
    d[n] = 0;
    return d;
}

int path_is_under(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && (path[n] == '/' || path[n] == 0);
}

void fmt_time(char *buf, size_t n, double sec)
{
    if (sec < 0 || sec != sec) {
        snprintf(buf, n, "--:--");
        return;
    }
    long t = (long)(sec + 0.5);
    long h = t / 3600, m = (t / 60) % 60, s = t % 60;
    if (h)
        snprintf(buf, n, "%ld:%02ld:%02ld", h, m, s);
    else
        snprintf(buf, n, "%ld:%02ld", m, s);
}

uint32_t utf8_next(const char **sp)
{
    const unsigned char *s = (const unsigned char *)*sp;
    uint32_t c = s[0];
    if (!c)
        return 0;
    int len = 1;
    uint32_t cp = 0xFFFD;
    if (c < 0x80) {
        cp = c;
    } else if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        cp = ((c & 0x1F) << 6) | (s[1] & 0x3F);
        len = 2;
    } else if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        cp = ((c & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        len = 3;
    } else if ((c & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 &&
               (s[3] & 0xC0) == 0x80) {
        cp = ((c & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
             ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        len = 4;
    }
    *sp += len;
    return cp ? cp : 0xFFFD;
}

int write_file_atomic(const char *path, const void *data, size_t len)
{
    char tmp[4200];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    const char *p = data;
    size_t left = len;
    while (left) {
        ssize_t w = write(fd, p, left);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            unlink(tmp);
            return -1;
        }
        p += w;
        left -= (size_t)w;
    }
    if (fsync(fd) < 0 || close(fd) < 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) < 0) {
        unlink(tmp);
        return -1;
    }
    /* make the rename itself durable */
    char *dir = path_dirname_dup(path);
    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        fsync(dfd);
        close(dfd);
    }
    free(dir);
    return 0;
}

int mkdir_p(const char *path)
{
    char buf[4096];
    str_copy(buf, sizeof buf, path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(buf, 0755) < 0 && errno != EEXIST)
                return -1;
            *p = '/';
        }
    }
    if (mkdir(buf, 0755) < 0 && errno != EEXIST)
        return -1;
    return 0;
}

int read_small_file(const char *path, char *buf, size_t n)
{
    if (!n)
        return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    ssize_t r = read(fd, buf, n - 1);
    close(fd);
    if (r < 0)
        return -1;
    buf[r] = 0;
    return (int)r;
}

static const char *audio_exts[] = { ".mp3", ".flac", ".ogg", ".oga", ".opus", ".wav",
                                    ".m4a", ".m4b", ".aac", ".mp2" };

int is_audio_file(const char *name)
{
    for (size_t i = 0; i < ARRAY_LEN(audio_exts); i++)
        if (str_ends_with_ci(name, audio_exts[i]))
            return 1;
    return 0;
}

/* containers the video player handles (Videos section) */
static const char *video_exts[] = { ".mp4", ".m4v", ".mov", ".mkv", ".webm", ".avi",
                                    ".ts",  ".m2ts", ".mts", ".mpg", ".mpeg", ".3gp" };

int is_video_file(const char *name)
{
    for (size_t i = 0; i < ARRAY_LEN(video_exts); i++)
        if (str_ends_with_ci(name, video_exts[i]))
            return 1;
    return 0;
}

const char *lang_name(const char *code)
{
    static const char *const map[][3] = {
        { "eng", "en", "English" },  { "hin", "hi", "Hindi" },     { "spa", "es", "Spanish" },
        { "fra", "fr", "French" },   { "fre", "", "French" },      { "deu", "de", "German" },
        { "ger", "", "German" },     { "ita", "it", "Italian" },   { "por", "pt", "Portuguese" },
        { "rus", "ru", "Russian" },  { "jpn", "ja", "Japanese" },  { "kor", "ko", "Korean" },
        { "zho", "zh", "Chinese" },  { "chi", "", "Chinese" },     { "ara", "ar", "Arabic" },
        { "ben", "bn", "Bengali" },  { "tam", "ta", "Tamil" },     { "tel", "te", "Telugu" },
        { "mar", "mr", "Marathi" },  { "guj", "gu", "Gujarati" },  { "kan", "kn", "Kannada" },
        { "mal", "ml", "Malayalam" }, { "pan", "pa", "Punjabi" },  { "urd", "ur", "Urdu" },
        { "nld", "nl", "Dutch" },    { "dut", "", "Dutch" },       { "swe", "sv", "Swedish" },
        { "nor", "no", "Norwegian" }, { "dan", "da", "Danish" },   { "fin", "fi", "Finnish" },
        { "pol", "pl", "Polish" },   { "tur", "tr", "Turkish" },   { "ell", "el", "Greek" },
        { "gre", "", "Greek" },      { "heb", "he", "Hebrew" },    { "tha", "th", "Thai" },
        { "vie", "vi", "Vietnamese" }, { "ind", "id", "Indonesian" }, { "ukr", "uk", "Ukrainian" },
        { "ces", "cs", "Czech" },    { "cze", "", "Czech" },       { "hun", "hu", "Hungarian" },
        { "ron", "ro", "Romanian" }, { "rum", "", "Romanian" },    { "nep", "ne", "Nepali" },
    };
    if (!code || !*code)
        return "";
    for (size_t i = 0; i < ARRAY_LEN(map); i++)
        if (!strcasecmp(code, map[i][0]) || (map[i][1][0] && !strcasecmp(code, map[i][1])))
            return map[i][2];
    return code;
}

uint64_t hash64(const void *data, size_t n, uint64_t seed)
{
    const unsigned char *p = data;
    uint64_t h = 1469598103934665603ULL ^ seed;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

int is_playlist_file(const char *name)
{
    return str_ends_with_ci(name, ".m3u") || str_ends_with_ci(name, ".m3u8");
}

char *title_from_filename(const char *path)
{
    char *t = xstrdup(path_basename(path));
    char *dot = strrchr(t, '.');
    if (dot && dot != t)
        *dot = 0;
    for (char *p = t; *p; p++)
        if (*p == '_')
            *p = ' ';
    return t;
}

void sb_append(strbuf_t *sb, const char *s, size_t n)
{
    if (sb->len + n + 1 > sb->cap) {
        size_t cap = sb->cap ? sb->cap : 256;
        while (cap < sb->len + n + 1)
            cap *= 2;
        sb->data = xrealloc(sb->data, cap);
        sb->cap = cap;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = 0;
}

void sb_printf(strbuf_t *sb, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;
    char *tmp = xmalloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(tmp, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb_append(sb, tmp, (size_t)n);
    free(tmp);
}

void sb_free(strbuf_t *sb)
{
    free(sb->data);
    sb->data = NULL;
    sb->len = sb->cap = 0;
}
