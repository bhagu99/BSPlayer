/* aa.c - Android Auto: the bsp-aa helper process and its pipes (see aa.h). */
#include "aa.h"
#include "util.h"
#include "video.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define HELPER     "/usr/bin/bsp-aa"
#define HELPER_LOG "/tmp/log/bsp-aa.log"
#define LOOP_OUT   "hw:Loopback,0,0"
#define MAX_FRAME  (8u * 1024 * 1024)
#define BACKLOG    300 /* pictures kept since the last key frame (for a late start) */

typedef struct {
    uint8_t *data;
    int size;
} pkt_t;

static struct {
    pthread_mutex_t lk;  /* status, backlog, showing */
    pthread_mutex_t wlk; /* writes to the helper */
    int evfd;
    unsigned events;
    aa_status_t st;
    pid_t pid;
    int wfd;
    int64_t restart_at, spawned_at;
    int restarts;
    int screen_w, screen_h;
    int showing;
    pkt_t config;          /* the stream's SPS/PPS */
    pkt_t backlog[BACKLOG]; /* from the last key frame on */
    int nback;
    int started;
} A = {
    .lk = PTHREAD_MUTEX_INITIALIZER,
    .wlk = PTHREAD_MUTEX_INITIALIZER,
    .evfd = -1,
    .pid = -1,
    .wfd = -1,
};

static void notify(unsigned ev) /* locked */
{
    A.events |= ev;
    uint64_t one = 1;
    if (A.evfd >= 0 && write(A.evfd, &one, sizeof one) < 0) {
        /* already readable */
    }
}

static void pkt_free(pkt_t *p)
{
    free(p->data);
    p->data = NULL;
    p->size = 0;
}

static void backlog_clear(void) /* locked */
{
    for (int i = 0; i < A.nback; i++)
        pkt_free(&A.backlog[i]);
    A.nback = 0;
}

/* NAL unit types in an Annex B access unit: bit n set = type n present */
static unsigned nal_types(const uint8_t *d, int n)
{
    unsigned m = 0;
    for (int i = 0; i + 3 < n; i++) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            m |= 1u << (d[i + 3] & 0x1f);
            i += 2;
        }
    }
    return m;
}

static int pkt_set(pkt_t *p, const uint8_t *d, int n)
{
    uint8_t *c = malloc((size_t)n);
    if (!c)
        return -1;
    memcpy(c, d, (size_t)n);
    free(p->data);
    p->data = c;
    p->size = n;
    return 0;
}

static void on_video(const uint8_t *d, int n)
{
    unsigned t = nal_types(d, n);
    pthread_mutex_lock(&A.lk);
    if (t & (1u << 7)) { /* SPS: a new stream */
        pkt_set(&A.config, d, n);
        backlog_clear();
        if (!(t & (1u << 5))) {
            if (A.showing)
                video_live_feed(d, n);
            pthread_mutex_unlock(&A.lk);
            return;
        }
    }
    if (t & (1u << 5)) /* key frame: older pictures are not needed to start */
        backlog_clear();
    if (A.nback < BACKLOG) {
        if (pkt_set(&A.backlog[A.nback], d, n) == 0)
            A.nback++;
    } else {
        backlog_clear(); /* too long without a key frame: wait for the next */
    }
    if (A.showing)
        video_live_feed(d, n);
    pthread_mutex_unlock(&A.lk);
}

static void on_status(const char *s) /* locked */
{
    aa_status_t *st = &A.st;
    if (!strcmp(s, "waiting") || !strcmp(s, "ended")) {
        st->state = AA_WAITING;
        st->phone[0] = 0;
        pkt_free(&A.config);
        backlog_clear();
    } else if (!strncmp(s, "connecting ", 11)) {
        st->state = AA_CONNECTING;
        str_copy(st->phone, sizeof st->phone, s + 11);
    } else if (!strncmp(s, "projecting ", 11)) {
        int w = 0, h = 0;
        if (sscanf(s + 11, "%d %d", &w, &h) == 2 && w > 0 && h > 0) {
            st->vw = w;
            st->vh = h;
        }
        st->state = AA_PROJECTING;
    } else if (!strncmp(s, "error ", 6)) {
        st->state = AA_ERROR;
        str_copy(st->error, sizeof st->error, s + 6);
    }
    notify(AAE_STATUS);
}

static int read_full(int fd, void *buf, size_t n)
{
    uint8_t *p = buf;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static void *reader(void *arg)
{
    int fd = (int)(intptr_t)arg;
    uint8_t *buf = NULL;
    size_t cap = 0;
    for (;;) {
        uint8_t hdr[5];
        if (read_full(fd, hdr, 5) < 0)
            break;
        uint32_t len = hdr[1] | (uint32_t)hdr[2] << 8 | (uint32_t)hdr[3] << 16 | (uint32_t)hdr[4] << 24;
        if (len > MAX_FRAME) {
            LOG("aa: bad frame from the helper (%u bytes)", len);
            break;
        }
        if (len + 1 > cap) {
            uint8_t *nb = realloc(buf, len + 1);
            if (!nb)
                break;
            buf = nb;
            cap = len + 1;
        }
        if (len && read_full(fd, buf, len) < 0)
            break;
        buf[len] = 0;
        if (hdr[0] == 'V') {
            on_video(buf, (int)len);
        } else if (hdr[0] == 'S') {
            pthread_mutex_lock(&A.lk);
            on_status((const char *)buf);
            pthread_mutex_unlock(&A.lk);
        } else if (hdr[0] == 'F') {
            pthread_mutex_lock(&A.lk);
            notify(AAE_NATIVE);
            pthread_mutex_unlock(&A.lk);
        }
    }
    free(buf);
    close(fd);
    return NULL;
}

static void send_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void send_line(const char *fmt, ...)
{
    char line[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n <= 0 || n >= (int)sizeof line - 1)
        return;
    line[n++] = '\n';
    pthread_mutex_lock(&A.wlk);
    if (A.wfd >= 0 && write(A.wfd, line, (size_t)n) != n) {
        close(A.wfd); /* the helper went away: restarted by aa_tick() */
        A.wfd = -1;
    }
    pthread_mutex_unlock(&A.wlk);
}

static void spawn(void)
{
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) < 0)
        return;
    if (pipe2(out, O_CLOEXEC) < 0) {
        close(in[0]);
        close(in[1]);
        return;
    }
    const char *helper = getenv("TM_AAHELPER");
    if (!helper || !*helper)
        helper = HELPER;
    char size[32];
    snprintf(size, sizeof size, "%dx%d", A.screen_w, A.screen_h);
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t none; /* the player blocks SIGTERM etc. (signalfd): not the helper */
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGPIPE, SIG_DFL);
        dup2(in[0], 0);
        dup2(out[1], 1);
        mkdir_p("/tmp/log");
        int e = open(HELPER_LOG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (e >= 0)
            dup2(e, 2);
        execl(helper, helper, "-s", size, "-a", LOOP_OUT, "-n", "BSPlayer", (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (pid < 0) {
        close(in[1]);
        close(out[0]);
        return;
    }
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, reader, (void *)(intptr_t)out[0]) != 0) {
        close(out[0]);
        close(in[1]);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        pthread_attr_destroy(&a);
        return;
    }
    pthread_attr_destroy(&a);
    A.pid = pid;
    A.spawned_at = now_ms();
    pthread_mutex_lock(&A.wlk);
    A.wfd = in[1];
    pthread_mutex_unlock(&A.wlk);
    pthread_mutex_lock(&A.lk);
    A.st.state = AA_WAITING;
    A.st.error[0] = 0;
    notify(AAE_STATUS);
    pthread_mutex_unlock(&A.lk);
    LOG("aa: helper started (pid %d, %s)", (int)pid, size);
}

void aa_init(int screen_w, int screen_h)
{
    A.screen_w = screen_w > 0 ? screen_w : 1280;
    A.screen_h = screen_h > 0 ? screen_h : 720;
    if (A.evfd < 0)
        A.evfd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    const char *helper = getenv("TM_AAHELPER");
    A.st.available = access(helper && *helper ? helper : HELPER, X_OK) == 0;
    A.started = 1;
    if (!A.st.available) {
        LOG("aa: %s not installed: Android Auto unavailable", helper && *helper ? helper : HELPER);
        return;
    }
    /* the sound comes in through the ALSA loopback card */
    if (system("modprobe -q snd-aloop 2>/dev/null") != 0) {
        /* built in, or missing: the helper reports it */
    }
    spawn();
}

void aa_tick(void)
{
    if (!A.started || !A.st.available)
        return;
    if (A.pid > 0) {
        int status;
        pid_t r = waitpid(A.pid, &status, WNOHANG);
        if (r == 0)
            return;
        LOG("aa: helper exited (%s %d)", WIFEXITED(status) ? "status" : "signal",
            WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        A.pid = -1;
        if (now_ms() - A.spawned_at > 60000)
            A.restarts = 0; /* it ran for a while: not a crash loop */
        pthread_mutex_lock(&A.wlk);
        if (A.wfd >= 0)
            close(A.wfd);
        A.wfd = -1;
        pthread_mutex_unlock(&A.wlk);
        pthread_mutex_lock(&A.lk);
        if (A.st.state != AA_ERROR) {
            A.st.state = AA_ERROR;
            str_copy(A.st.error, sizeof A.st.error, "the Android Auto helper stopped; restarting");
        }
        A.st.phone[0] = 0;
        pkt_free(&A.config);
        backlog_clear();
        notify(AAE_STATUS);
        pthread_mutex_unlock(&A.lk);
        /* back off when it keeps failing */
        A.restarts = A.restarts < 6 ? A.restarts + 1 : 6;
        A.restart_at = now_ms() + 1000LL * (1 << (A.restarts - 1));
        return;
    }
    if (now_ms() >= A.restart_at)
        spawn();
}

void aa_shutdown(void)
{
    if (!A.started)
        return;
    pthread_mutex_lock(&A.wlk);
    if (A.wfd >= 0)
        close(A.wfd);
    A.wfd = -1;
    pthread_mutex_unlock(&A.wlk);
    if (A.pid > 0) {
        /* the helper exits when its input closes; then ask harder */
        for (int i = 0; i < 20 && A.pid > 0; i++) {
            if (waitpid(A.pid, NULL, WNOHANG) == A.pid)
                A.pid = -1;
            else
                usleep(50000);
        }
    }
    if (A.pid > 0) {
        kill(A.pid, SIGTERM);
        for (int i = 0; i < 20; i++) {
            if (waitpid(A.pid, NULL, WNOHANG) == A.pid) {
                A.pid = -1;
                break;
            }
            usleep(50000);
        }
        if (A.pid > 0) {
            kill(A.pid, SIGKILL);
            waitpid(A.pid, NULL, 0);
        }
        A.pid = -1;
    }
    A.started = 0;
}

int aa_event_fd(void)
{
    return A.evfd;
}

unsigned aa_take_events(void)
{
    uint64_t v;
    if (A.evfd >= 0 && read(A.evfd, &v, sizeof v) < 0) {
        /* nothing new */
    }
    pthread_mutex_lock(&A.lk);
    unsigned ev = A.events;
    A.events = 0;
    if ((ev & AAE_STATUS) && A.st.state == AA_PROJECTING)
        A.restarts = 0; /* working: a later failure restarts at once */
    pthread_mutex_unlock(&A.lk);
    return ev;
}

void aa_get_status(aa_status_t *st)
{
    pthread_mutex_lock(&A.lk);
    *st = A.st;
    pthread_mutex_unlock(&A.lk);
}

void aa_set_showing(int on)
{
    pthread_mutex_lock(&A.lk);
    if (on && !A.showing) {
        /* the stream started before the screen opened: the decoder needs
         * its SPS/PPS and the pictures since the last key frame */
        if (A.config.data)
            video_live_feed(A.config.data, A.config.size);
        for (int i = 0; i < A.nback; i++)
            video_live_feed(A.backlog[i].data, A.backlog[i].size);
    }
    A.showing = on;
    pthread_mutex_unlock(&A.lk);
}

void aa_focus(int projected)
{
    send_line("focus %s", projected ? "projected" : "native");
}

void aa_touch(int action, int x, int y)
{
    send_line("touch %d %d %d", action, x, y);
}

void aa_key(int code, int down)
{
    send_line("key %d %d", code, down ? 1 : 0);
}

void aa_night(int on)
{
    send_line("night %d", on ? 1 : 0);
}
