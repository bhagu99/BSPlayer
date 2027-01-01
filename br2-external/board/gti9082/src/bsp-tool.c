/* bsp-tool: small jobs on the Galaxy Grand Duos that need no library.
 *   bsp-tool setprop NAME VALUE     asks Android's init (sys.powerctl = restart or power off)
 *   bsp-tool mix                    lists the sound card's controls and values
 *   bsp-tool mix NAME VALUE...      sets one (all controls of that name)
 *   bsp-tool route                  sends the sound to the headphones while they are plugged in
 *   bsp-tool rescue                 both volume keys held for 8 seconds: restart. Held until BSPlayer
 *                                   starts again (bsp-start asks with "held"): Android.
 *                                   The phone this was made for has no working power button.
 *                                   It keeps the phone awake for that, whatever the player does.
 *   bsp-tool held                   ends with 0 when both volume keys are down
 *   bsp-tool android                restarts into Android, wherever it is */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/netlink.h>
#include <poll.h>
#include <sound/asound.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static int setprop(const char *name, const char *value)
{
    struct { uint32_t cmd; char name[32]; char value[92]; } m; /* bionic's prop_msg */
    if (strlen(name) >= sizeof m.name || strlen(value) >= sizeof m.value)
        return 2;
    memset(&m, 0, sizeof m);
    m.cmd = 1; /* PROP_MSG_SETPROP */
    strcpy(m.name, name);
    strcpy(m.value, value);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    strcpy(a.sun_path, "/dev/socket/property_service");
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) < 0 || send(fd, &m, sizeof m, 0) != (ssize_t)sizeof m) {
        fprintf(stderr, "setprop: %s\n", strerror(errno));
        return 1;
    }
    struct pollfd p = { fd, POLLIN, 0 }; /* init closes it when the value is set */
    poll(&p, 1, 2000);
    return 0;
}

static int mix(int n, char **v)
{
    int fd = open("/dev/snd/controlC0", O_RDWR | O_CLOEXEC), done = 0;
    struct snd_ctl_elem_list l;
    memset(&l, 0, sizeof l);
    if (fd < 0 || ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l) < 0) {
        fprintf(stderr, "mix: %s\n", strerror(errno));
        return 1;
    }
    l.space = l.count;
    l.pids = calloc(l.count, sizeof *l.pids);
    if (!l.pids || ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l) < 0)
        return 1;
    for (unsigned i = 0; i < l.used; i++) {
        struct snd_ctl_elem_info e;
        struct snd_ctl_elem_value w;
        memset(&e, 0, sizeof e);
        memset(&w, 0, sizeof w);
        e.id = w.id = l.pids[i];
        if (n && strcmp((char *)l.pids[i].name, v[0]))
            continue;
        if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &e) < 0 || e.count > 128 ||
            (e.type != SNDRV_CTL_ELEM_TYPE_INTEGER && e.type != SNDRV_CTL_ELEM_TYPE_BOOLEAN) ||
            ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &w) < 0)
            continue;
        for (int j = 1; j < n && (unsigned)j <= e.count; j++)
            w.value.integer.value[j - 1] = atol(v[j]);
        if (n > 1 && ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &w) < 0)
            fprintf(stderr, "mix: %s: %s\n", v[0], strerror(errno));
        else
            done = 1;
        printf("%s", l.pids[i].name);
        for (unsigned j = 0; j < e.count; j++)
            printf(" %ld", w.value.integer.value[j]);
        printf("\n");
    }
    return n && !done;
}

/* The kernel reports the headphone jack; choosing the output was Android's work.
 * 1 = headphones, 4 = speaker, 15 = no second output. */
static int route(void)
{
    struct sockaddr_nl a = { .nl_family = AF_NETLINK, .nl_groups = 1 };
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT), was = -1;
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) < 0) {
        fprintf(stderr, "route: %s\n", strerror(errno));
        return 1;
    }
    for (;;) {
        char b[16] = "";
        int f = open("/sys/class/switch/h2w/state", O_RDONLY | O_CLOEXEC);
        if (f >= 0) {
            if (read(f, b, sizeof b - 1) < 0)
                b[0] = 0;
            close(f);
        }
        int in = atoi(b) != 0; /* 1 = with a microphone, 2 = without */
        char *sel[] = { "P1-SEL", in ? "1" : "4", "15" };
        if (in != was && mix(3, sel) == 0)
            was = in;
        char msg[4096];
        do { /* until something happens to the jack; looks again every 10 s all the same */
            struct pollfd p = { fd, POLLIN, 0 };
            if (poll(&p, 1, 10000) <= 0)
                break;
            ssize_t n = recv(fd, msg, sizeof msg - 1, 0);
            msg[n > 0 ? n : 0] = 0;
        } while (!strstr(msg, "/switch/"));
        fflush(stdout);
    }
}

/* Android is in the other one of the two partitions the phone can start from: the boot
 * loader says bootmode=2 when it took this system from the recovery partition. */
static int android(void)
{
    char b[4096] = "";
    int f = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
    if (f >= 0) {
        ssize_t n = read(f, b, sizeof b - 1);
        b[n > 0 ? n : 0] = 0;
        close(f);
    }
    return setprop("sys.powerctl", strstr(b, " bootmode=2 ") ? "reboot" : "reboot,recovery");
}

/* Asks the key driver itself: how many of the volume keys are down, -1 = no driver. */
static int volumes(int *fd)
{
    unsigned char keys[KEY_MAX / 8 + 1] = { 0 };
    for (int i = 0; *fd < 0 && i < 16; i++) {
        char dev[32], name[32] = "";
        snprintf(dev, sizeof dev, "/dev/input/event%d", i);
        if ((*fd = open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
            continue;
        if (ioctl(*fd, EVIOCGNAME(sizeof name), name) < 0 || strcmp(name, "gpio-keys")) {
            close(*fd);
            *fd = -1;
        }
    }
    if (*fd < 0)
        return -1;
    if (ioctl(*fd, EVIOCGKEY(sizeof keys), keys) < 0) {
        close(*fd);
        *fd = -1;
        return -1;
    }
    return (keys[KEY_VOLUMEUP / 8] >> KEY_VOLUMEUP % 8 & 1) + (keys[KEY_VOLUMEDOWN / 8] >> KEY_VOLUMEDOWN % 8 & 1);
}

static void awake(void) /* for 10 s: long enough to hold the keys */
{
    int fd = open("/sys/power/wake_lock", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (write(fd, "bsprescue 10000000000", 21) < 0) {}
        close(fd);
    }
}

/* Independent of the player, four times a second, and at once at a key when no player has the
 * keys for itself (a player that hangs still has them). Keys that are down since
 * the start count only after they were let go: they ask for Android (bsp-start). A player that
 * hangs with the screen dark has given its wake lock back, and a key wakes the phone only for a
 * moment: from the first volume key on it is kept awake here. Once for each press, so that a
 * stuck key does not empty the battery. */
static int rescue(void)
{
    int fd = -1, ready = 0, was = 0;
    int64_t since = 0;
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        if (fd < 0)
            usleep(250000);
        else if (poll(&p, 1, 250) > 0) { /* only a reason to look: what the keys do is asked below */
            struct input_event e[32];
            if (read(fd, e, sizeof e) <= 0)
                usleep(250000);
        }
        int n = volumes(&fd);
        if (n < 0)
            continue;
        if (n > was)
            awake();
        was = n;
        ready |= n < 2;
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t); /* stands still while the phone sleeps */
        int64_t now = t.tv_sec * 1000LL + t.tv_nsec / 1000000;
        if (n < 2 || !ready || !since)
            since = n == 2 && ready ? now : 0;
        else if (now - since >= 8000) {
            setprop("sys.powerctl", "reboot");
            sleep(8); /* init did not do it */
            sync();
            reboot(RB_AUTOBOOT);
        }
    }
}

int main(int c, char **v)
{
    if (c == 2 && !strcmp(v[1], "rescue"))
        return rescue();
    if (c == 2 && !strcmp(v[1], "held")) {
        int fd = -1;
        return volumes(&fd) != 2;
    }
    if (c == 2 && !strcmp(v[1], "android"))
        return android();
    if (c == 2 && !strcmp(v[1], "route"))
        return route();
    if (c == 4 && !strcmp(v[1], "setprop"))
        return setprop(v[2], v[3]);
    if (c >= 2 && !strcmp(v[1], "mix"))
        return mix(c - 2, v + 2);
    fprintf(stderr, "bsp-tool setprop NAME VALUE | bsp-tool mix [NAME [VALUE...]] | bsp-tool route|rescue|held|android\n");
    return 2;
}
