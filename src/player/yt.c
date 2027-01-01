/* yt.c - YouTube helper client (see yt.h and ythelper.py) */
#include "yt.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define HELPER     "/usr/lib/tinymusic/ythelper.py"
#define THUMB_DIR  "/tmp/tinymusic-yt/thumbs"
#define HELPER_LOG "/tmp/log/ythelper.log"
#define URL_MAX    4096

yt_state_t YT;

typedef struct {
    int req, used, done, ok;
    char vurl[URL_MAX], aurl[URL_MAX];
    char title[200];
    char err[200];
} pending_t;

static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    pid_t pid;
    int wfd;
    int evfd;
    int next_req;
    int search_req[YT_KINDS];
    int update_req;
    pending_t pend[6];
    pthread_mutex_t wlk; /* writes to the helper */
} H = {
    .lk = PTHREAD_MUTEX_INITIALIZER,
    .cv = PTHREAD_COND_INITIALIZER,
    .wlk = PTHREAD_MUTEX_INITIALIZER,
    .pid = -1,
    .wfd = -1,
    .evfd = -1,
    .next_req = 1,
};

int yt_installed(void)
{
    return access(HELPER, R_OK) == 0;
}

void yt_lock(void)
{
    pthread_mutex_lock(&H.lk);
}

void yt_unlock(void)
{
    pthread_mutex_unlock(&H.lk);
}

int yt_path_id(const char *path, char *id, size_t n, int *video)
{
    const char *p = NULL;
    int v = 0;
    if (!path)
        return 0;
    if (str_starts_with(path, YT_MUSIC_PREFIX))
        p = path + strlen(YT_MUSIC_PREFIX);
    else if (str_starts_with(path, YT_VIDEO_PREFIX)) {
        p = path + strlen(YT_VIDEO_PREFIX);
        v = 1;
    }
    if (!p || !*p || strlen(p) > 15)
        return 0;
    for (const char *c = p; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' ||
              *c == '_'))
            return 0;
    if (id)
        str_copy(id, n, p);
    if (video)
        *video = v;
    return 1;
}

static void wake(void) /* locked or not */
{
    if (H.evfd >= 0) {
        uint64_t one = 1;
        ssize_t r = write(H.evfd, &one, sizeof one);
        (void)r;
    }
}

int yt_event_fd(void)
{
    if (H.evfd < 0)
        H.evfd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    return H.evfd;
}

void yt_take_events(void)
{
    uint64_t v;
    if (H.evfd >= 0)
        while (read(H.evfd, &v, sizeof v) > 0) {
        }
}

/* splits a line at tabs in place */
static int split(char *s, char **f, int max)
{
    int n = 0;
    while (n < max) {
        f[n++] = s;
        char *t = strchr(s, '\t');
        if (!t)
            break;
        *t = 0;
        s = t + 1;
    }
    return n;
}

static pending_t *pend_find(int req) /* locked */
{
    for (int i = 0; i < (int)ARRAY_LEN(H.pend); i++)
        if (H.pend[i].used && H.pend[i].req == req)
            return &H.pend[i];
    return NULL;
}

static void handle_line(char *line)
{
    char *f[8];
    int n = split(line, f, 8);
    int req = n > 1 ? atoi(f[1]) : 0;
    pthread_mutex_lock(&H.lk);
    if (!strcmp(f[0], "ready") && n >= 3) {
        str_copy(YT.version, sizeof YT.version, f[2]);
        LOG("yt: helper ready (yt-dlp %s)", YT.version);
    } else if (!strcmp(f[0], "item") && n >= 6) {
        for (int k = 0; k < YT_KINDS; k++) {
            yt_results_t *r = &YT.res[k];
            if (H.search_req[k] != req)
                continue;
            if (r->n == r->cap) {
                r->cap = r->cap ? r->cap * 2 : 32;
                r->v = xrealloc(r->v, (size_t)r->cap * sizeof *r->v);
            }
            yt_item_t *it = &r->v[r->n++];
            memset(it, 0, sizeof *it);
            str_copy(it->id, sizeof it->id, f[2]);
            str_copy(it->title, sizeof it->title, f[3]);
            str_copy(it->channel, sizeof it->channel, f[4]);
            it->dur = atoi(f[5]);
            r->gen++;
        }
    } else if (!strcmp(f[0], "thumb")) {
        YT.thumb_gen++;
    } else if (!strcmp(f[0], "url") && n >= 6) {
        pending_t *p = pend_find(req);
        if (p) {
            str_copy(p->vurl, sizeof p->vurl, strcmp(f[2], "-") ? f[2] : "");
            str_copy(p->aurl, sizeof p->aurl, strcmp(f[3], "-") ? f[3] : "");
            str_copy(p->title, sizeof p->title, f[4]);
            p->ok = 1;
            p->done = 1;
        }
    } else if (!strcmp(f[0], "end") && n >= 3) {
        int ok = !strcmp(f[2], "ok");
        const char *msg = n >= 4 ? f[3] : "";
        for (int k = 0; k < YT_KINDS; k++)
            if (H.search_req[k] == req) {
                YT.res[k].busy = 0;
                if (!ok)
                    str_copy(YT.res[k].error, sizeof YT.res[k].error, msg);
                YT.res[k].gen++;
            }
        if (H.update_req == req) {
            YT.updating = 0;
            snprintf(YT.update_msg, sizeof YT.update_msg, "%s%s", ok ? "Updated: " : "Update failed: ", msg);
            if (ok && strstr(msg, "already"))
                snprintf(YT.update_msg, sizeof YT.update_msg, "Up to date: %s", msg);
        }
        pending_t *p = pend_find(req);
        if (p) {
            str_copy(p->err, sizeof p->err, ok ? "no stream" : msg);
            p->ok = 0;
            p->done = 1;
        }
    }
    pthread_cond_broadcast(&H.cv);
    pthread_mutex_unlock(&H.lk);
    wake();
}

static void *reader(void *arg)
{
    int fd = (int)(intptr_t)arg;
    FILE *in = fdopen(fd, "r");
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    while (in && (len = getline(&line, &cap, in)) > 0) {
        if (line[len - 1] == '\n')
            line[len - 1] = 0;
        handle_line(line);
    }
    free(line);
    if (in)
        fclose(in);
    else
        close(fd);
    /* the helper is gone: fail everything that waits for it */
    pthread_mutex_lock(&H.lk);
    LOG("yt: helper stopped");
    if (H.pid > 0)
        waitpid(H.pid, NULL, 0);
    H.pid = -1;
    YT.running = 0;
    YT.version[0] = 0;
    for (int k = 0; k < YT_KINDS; k++)
        if (YT.res[k].busy) {
            YT.res[k].busy = 0;
            str_copy(YT.res[k].error, sizeof YT.res[k].error, "the YouTube helper stopped");
            YT.res[k].gen++;
        }
    if (YT.updating) {
        YT.updating = 0;
        str_copy(YT.update_msg, sizeof YT.update_msg, "Update failed: the YouTube helper stopped");
    }
    for (int i = 0; i < (int)ARRAY_LEN(H.pend); i++)
        if (H.pend[i].used && !H.pend[i].done) {
            str_copy(H.pend[i].err, sizeof H.pend[i].err, "the YouTube helper stopped");
            H.pend[i].done = 1;
        }
    pthread_mutex_lock(&H.wlk);
    if (H.wfd >= 0)
        close(H.wfd);
    H.wfd = -1;
    pthread_mutex_unlock(&H.wlk);
    pthread_cond_broadcast(&H.cv);
    pthread_mutex_unlock(&H.lk);
    wake();
    return NULL;
}

void yt_start(void)
{
    pthread_mutex_lock(&H.lk);
    if (YT.running) {
        pthread_mutex_unlock(&H.lk);
        return;
    }
    signal(SIGPIPE, SIG_IGN); /* writes to a helper that just died */
    yt_event_fd();
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) < 0) {
        pthread_mutex_unlock(&H.lk);
        return;
    }
    if (pipe2(out, O_CLOEXEC) < 0) {
        close(in[0]);
        close(in[1]);
        pthread_mutex_unlock(&H.lk);
        return;
    }
    const char *helper = getenv("TM_YTHELPER");
    if (!helper || !*helper)
        helper = HELPER;
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t none; /* the player blocks SIGTERM etc. (signalfd): not the helper */
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGPIPE, SIG_DFL);
        dup2(in[0], 0);
        dup2(out[1], 1);
        mkdir_p("/tmp/log");
        int e = open(HELPER_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (e >= 0)
            dup2(e, 2);
        /* below the player: the UI and sound come first */
        if (nice(5) < 0) {
        }
        execlp("python3", "python3", "-u", helper, (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (pid < 0) {
        close(in[1]);
        close(out[0]);
        pthread_mutex_unlock(&H.lk);
        return;
    }
    H.pid = pid;
    pthread_mutex_lock(&H.wlk);
    H.wfd = in[1];
    pthread_mutex_unlock(&H.wlk);
    YT.running = 1;
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, reader, (void *)(intptr_t)out[0]) != 0) {
        close(out[0]);
        kill(pid, SIGTERM);
    }
    pthread_attr_destroy(&a);
    LOG("yt: helper started (pid %d)", (int)pid);
    pthread_mutex_unlock(&H.lk);
}

void yt_shutdown(void)
{
    pthread_mutex_lock(&H.wlk);
    if (H.wfd >= 0) {
        ssize_t r = write(H.wfd, "quit\t0\n", 7);
        (void)r;
    }
    pthread_mutex_unlock(&H.wlk);
    pthread_mutex_lock(&H.lk);
    if (H.pid > 0)
        kill(H.pid, SIGTERM);
    pthread_mutex_unlock(&H.lk);
}

static int new_req(void) /* locked */
{
    return H.next_req++;
}

/* sends a request line (fields cleaned of tabs/newlines): 0 or -1 */
static int send_req(int req, const char *cmd, const char *a, const char *b, const char *c,
                    const char *d)
{
    yt_start();
    char buf[1024];
    const char *args[4] = { a, b, c, d };
    int n = snprintf(buf, sizeof buf, "%s\t%d", cmd, req);
    for (int i = 0; i < 4 && args[i]; i++) {
        buf[n++] = '\t';
        for (const char *s = args[i]; *s && n < (int)sizeof buf - 3; s++)
            buf[n++] = (*s == '\t' || *s == '\n' || *s == '\r') ? ' ' : *s;
    }
    buf[n++] = '\n';
    int ok = 0;
    pthread_mutex_lock(&H.wlk);
    if (H.wfd >= 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(H.wfd, buf + off, (size_t)(n - off));
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0)
                break;
            off += w;
        }
        ok = off == n;
    }
    pthread_mutex_unlock(&H.wlk);
    return ok ? 0 : -1;
}

void yt_search(int kind, const char *query)
{
    if (kind < 0 || kind >= YT_KINDS || !query || !*query)
        return;
    pthread_mutex_lock(&H.lk);
    yt_results_t *r = &YT.res[kind];
    r->n = 0;
    r->busy = 1;
    r->error[0] = 0;
    str_copy(r->query, sizeof r->query, query);
    r->gen++;
    int req = new_req();
    H.search_req[kind] = req; /* items of an older search are ignored */
    pthread_mutex_unlock(&H.lk);
    if (send_req(req, "search", kind == YT_MUSIC ? "music" : "video", query, NULL, NULL) < 0) {
        pthread_mutex_lock(&H.lk);
        if (H.search_req[kind] == req) {
            r->busy = 0;
            str_copy(r->error, sizeof r->error, "the YouTube helper could not be started");
            r->gen++;
        }
        pthread_mutex_unlock(&H.lk);
    }
    wake();
}

static int audio_quality; /* YT_AQ_*, set by the main thread */

void yt_set_audio_quality(int q)
{
    __atomic_store_n(&audio_quality, q, __ATOMIC_RELAXED);
}

const char *yt_audio_quality_name(int q)
{
    switch (q) {
    case YT_AQ_HIGH:
        return "high (Opus, about 160 kbit/s)";
    case YT_AQ_LOW:
        return "data saver (about 50 kbit/s)";
    default:
        return "standard (AAC, 128 kbit/s)";
    }
}

int yt_resolve(const char *id, int video, int maxh, char *vurl, char *aurl, size_t urln, char *title,
               size_t titlen, char *err, size_t errn, int (*cancel)(void))
{
    vurl[0] = aurl[0] = 0;
    if (title && titlen)
        title[0] = 0;
    char h[16];
    snprintf(h, sizeof h, "%d", maxh);
    pthread_mutex_lock(&H.lk);
    pending_t *p = NULL;
    for (int i = 0; i < (int)ARRAY_LEN(H.pend) && !p; i++)
        if (!H.pend[i].used)
            p = &H.pend[i];
    if (!p) {
        pthread_mutex_unlock(&H.lk);
        snprintf(err, errn, "busy");
        return -1;
    }
    memset(p, 0, sizeof *p);
    p->used = 1;
    p->req = new_req();
    int req = p->req;
    pthread_mutex_unlock(&H.lk);
    static const char *aq[] = { "normal", "high", "low" };
    int q = __atomic_load_n(&audio_quality, __ATOMIC_RELAXED);
    int sent = send_req(req, "resolve", id, video ? "video" : "audio", h,
                        aq[q >= 0 && q < (int)ARRAY_LEN(aq) ? q : 0]);
    pthread_mutex_lock(&H.lk);
    int64_t until = now_ms() + 150000; /* QuickJS on a Pi 3 can take a while */
    int rc = -1;
    if (sent < 0) {
        snprintf(err, errn, "the YouTube helper could not be started");
    } else {
        while (!p->done) {
            if (now_ms() > until) {
                snprintf(err, errn, "YouTube did not answer");
                break;
            }
            if (cancel && cancel()) {
                snprintf(err, errn, "cancelled");
                break;
            }
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 200 * 1000000L;
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            pthread_cond_timedwait(&H.cv, &H.lk, &ts);
        }
        if (p->done) {
            if (p->ok) {
                str_copy(vurl, urln, p->vurl);
                str_copy(aurl, urln, p->aurl);
                if (title && titlen)
                    str_copy(title, titlen, p->title);
                rc = 0;
            } else {
                snprintf(err, errn, "%s", p->err[0] ? p->err : "failed");
            }
        }
    }
    p->used = 0;
    pthread_mutex_unlock(&H.lk);
    return rc;
}

const char *yt_thumb(const char *id, char *buf, size_t n)
{
    if (!id || !*id)
        return NULL;
    snprintf(buf, n, THUMB_DIR "/%s.jpg", id);
    return access(buf, R_OK) == 0 ? buf : NULL;
}

void yt_update(void)
{
    pthread_mutex_lock(&H.lk);
    if (YT.updating) {
        pthread_mutex_unlock(&H.lk);
        return;
    }
    YT.updating = 1;
    str_copy(YT.update_msg, sizeof YT.update_msg, "Downloading the newest yt-dlp\xE2\x80\xA6");
    pthread_mutex_unlock(&H.lk);
    pthread_mutex_lock(&H.lk);
    int req = new_req();
    H.update_req = req;
    pthread_mutex_unlock(&H.lk);
    int sent = send_req(req, "update", NULL, NULL, NULL, NULL);
    pthread_mutex_lock(&H.lk);
    if (sent < 0) {
        YT.updating = 0;
        str_copy(YT.update_msg, sizeof YT.update_msg, "Update failed: the YouTube helper could not be started");
    }
    pthread_mutex_unlock(&H.lk);
    wake();
}
