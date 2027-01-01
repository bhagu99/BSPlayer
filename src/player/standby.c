/* standby.c - see standby.h
 *
 * Android's kernels sleep in two steps. "mem" in /sys/power/state switches the screen and the touch
 * panel off; then, as soon as no program and no driver holds a wake lock, the whole phone stops until
 * a key, the modem, Wi-Fi or a charger wakes it. "on" brings the screen back. The start script takes
 * the wake lock "bsplayer"; this player gives it back only while it has nothing to do. */
#include "standby.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PW "/sys/power/"
#define LOCK "bsplayer"
enum { DARK_MS = 5000, IDLE_MS = 3000 }; /* double taps still wake it for a moment */

static struct {
    int ok, asked, free_;
    int64_t dark_at, stay, deep0, t0;
    pthread_mutex_t lk;
    pthread_cond_t cv;
    int off; /* the display sleeps, as the kernel says */
} S = { .lk = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

static int put(const char *file, const char *t)
{
    char p[64] = PW;
    strcat(p, file);
    int fd = open(p, O_WRONLY | O_CLOEXEC), r = fd >= 0 && write(fd, t, strlen(t)) > 0 ? 0 : -1, e = errno;
    if (fd >= 0)
        close(fd);
    if (r < 0)
        LOG("standby: %s in %s: %s", t, p, strerror(e));
    return r;
}

/* the kernel asks whoever draws to stop, and waits until somebody reads the second file */
static void *watch(void *u)
{
    (void)u;
    for (;;) {
        char b[32];
        for (int k = 0; k < 2; k++) {
            int fd = open(k ? PW "wait_for_fb_wake" : PW "wait_for_fb_sleep", O_RDONLY | O_CLOEXEC);
            if (fd < 0)
                return NULL;
            ssize_t r;
            while ((r = read(fd, b, sizeof b)) < 0 && errno == EINTR) {}
            close(fd);
            if (r < 0)
                usleep(200000);
            pthread_mutex_lock(&S.lk);
            S.off = !k;
            pthread_cond_broadcast(&S.cv);
            pthread_mutex_unlock(&S.lk);
        }
    }
    return NULL;
}

void standby_init(void)
{
    if (access(PW "wait_for_fb_sleep", R_OK) || access(PW "wake_lock", W_OK))
        return;
    pthread_t t;
    if (pthread_create(&t, NULL, watch, NULL))
        return;
    pthread_detach(t);
    S.ok = 1;
    put("wake_lock", LOCK);
}

static int64_t slept(void) /* ms the whole phone was stopped since it started */
{
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    clock_gettime(7 /* CLOCK_BOOTTIME */, &b);
    return (int64_t)(b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
}

static int wait_off(int want, int ms) /* the state of the display after at most ms */
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    int64_t n = ts.tv_nsec + ms * 1000000LL;
    ts.tv_sec += n / 1000000000;
    ts.tv_nsec = n % 1000000000;
    pthread_mutex_lock(&S.lk);
    while (S.off != want && pthread_cond_timedwait(&S.cv, &S.lk, &ts) == 0) {}
    int off = S.off;
    pthread_mutex_unlock(&S.lk);
    return off;
}

void standby_wake(void)
{
    S.dark_at = 0;
    if (!S.ok)
        return;
    if (S.free_) {
        put("wake_lock", LOCK);
        S.free_ = 0;
    }
    if (!S.asked)
        return;
    S.asked = 0;
    int64_t t0 = now_ms();
    wait_off(1, 500); /* still going to sleep */
    put("state", "on");
    int off = wait_off(0, 2000);
    int64_t deep = slept() - S.deep0;
    LOG("standby: screen %s after %d ms; it was off for %d s, %d s of that in deep sleep", off ? "does NOT come back" : "ready",
        (int)(now_ms() - t0), (int)((now_ms() - S.t0 + deep) / 1000), (int)(deep / 1000));
}

void standby_stay(int ms)
{
    int64_t t = now_ms() + ms;
    S.stay = t > S.stay ? t : S.stay;
}

int standby_tick(int dark, int busy)
{
    enum { LATER = 60000 };
    int64_t now = now_ms();
    if (!S.ok)
        return LATER;
    if (!dark) {
        S.dark_at = 0;
        return LATER;
    }
    if (!S.dark_at)
        S.dark_at = now;
    if (!S.asked && now < S.dark_at + DARK_MS)
        return (int)(S.dark_at + DARK_MS - now);
    if (!S.asked) {
        char b[32] = "";
        static int told;
        if (read_small_file(PW "state", b, sizeof b) < 0 || !strstr(b, "mem")) { /* switched on a while after the start */
            if (!told++)
                LOG("standby: this kernel does not sleep now");
            S.dark_at = now + 5000;
            return 10000;
        }
        S.t0 = now;
        S.deep0 = slept();
        if (put("state", "mem") < 0) {
            S.dark_at = now + LATER;
            return LATER;
        }
        S.asked = 1;
        standby_stay(IDLE_MS);
    }
    if (busy)
        standby_stay(IDLE_MS);
    int awake = now < S.stay;
    if (awake == S.free_) {
        put(awake ? "wake_lock" : "wake_unlock", LOCK);
        S.free_ = !awake;
    }
    return awake ? (int)(S.stay - now) : LATER;
}
