/* dc.c - runs Flycast for Dreamcast / NAOMI games (see dc.h) */
#include "dc.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define FLYCAST "/usr/bin/flycast"
#define RUNNER  "/usr/lib/tinymusic/dreamcast" /* loads the GPU driver, then runs Flycast */
#define DC_LOG  "/tmp/log/flycast.log"
#define KILL_AFTER_MS 2000

static struct {
    pid_t pid;
    int fd;              /* read end of its stdout/stderr pipe */
    int64_t term_at;     /* when SIGTERM was sent, 0 = not yet */
    int status;          /* exit code of the last run */
    char line[240];      /* the line being read */
    size_t len;
    char last[240];      /* the last complete non-empty line */
    FILE *log;
} D = { .fd = -1 };

const char *dc_program(void)
{
    const char *p = getenv("TM_FLYCAST");
    return p && *p ? p : FLYCAST;
}

int dc_available(void)
{
    return access(dc_program(), X_OK) == 0;
}

int dc_file_kind(const char *path)
{
    const char *name = path_basename(path);
    if (str_ends_with_ci(name, ".chd") || str_ends_with_ci(name, ".gdi") || str_ends_with_ci(name, ".cdi") ||
        str_ends_with_ci(name, ".cue"))
        return DC_DISC;
    if (str_ends_with_ci(name, ".zip") || str_ends_with_ci(name, ".7z")) {
        /* ROM sets only in a folder that says so: other zips are not games */
        size_t dl = (size_t)(name - path);
        char *dir = xmalloc(dl + 1);
        for (size_t i = 0; i < dl; i++)
            dir[i] = (char)tolower((unsigned char)path[i]);
        dir[dl] = 0;
        static const char *words[] = { "naomi", "atomiswave", "arcade", "dreamcast" };
        int ok = 0;
        for (size_t i = 0; i < ARRAY_LEN(words) && !ok; i++)
            ok = strstr(dir, words[i]) != NULL;
        free(dir);
        return ok ? DC_ARCADE : 0;
    }
    return 0;
}

static void log_line(const char *s)
{
    if (!D.log)
        return;
    fprintf(D.log, "%s\n", s);
    fflush(D.log);
}

int dc_launch(const char *file, const char *data_dir, const char *pcm, int card, char *err, size_t n)
{
    if (D.pid > 0) {
        snprintf(err, n, "Flycast is already running");
        return -1;
    }
    if (!dc_available()) {
        snprintf(err, n, "Flycast is not in this image");
        return -1;
    }
    struct stat st;
    if (stat(file, &st) < 0 || !S_ISREG(st.st_mode)) {
        snprintf(err, n, "cannot read %s", path_basename(file));
        return -1;
    }
    /* Flycast's own files: settings, VMU saves, save states, an optional BIOS */
    char home[700], cfg[720], data[720];
    home[0] = 0;
    if (data_dir && data_dir[0]) {
        snprintf(home, sizeof home, "%s/games/dreamcast", data_dir);
        snprintf(cfg, sizeof cfg, "%s/config", home);
        snprintf(data, sizeof data, "%s/data", home);
        mkdir_p(cfg);
        mkdir_p(data);
    }
    /* the game's folder (and a "bios" folder in it) are searched for BIOS files */
    const char *base = path_basename(file);
    char dir[1024], bios[2100];
    snprintf(dir, sizeof dir, "%.*s", (int)(base - file), file);
    if (dir[0] && dir[strlen(dir) - 1] == '/' && strlen(dir) > 1)
        dir[strlen(dir) - 1] = 0;
    if (!dir[0])
        str_copy(dir, sizeof dir, ".");
    snprintf(bios, sizeof bios, "%s:%s/bios", dir, dir);
    char conf[200];
    snprintf(conf, sizeof conf, "audio:backend=alsa,alsa:device=%s,window:fullscreen=yes",
             pcm && pcm[0] ? pcm : "auto");
    char cardidx[16];
    snprintf(cardidx, sizeof cardidx, "%d", card < 0 ? 0 : card);

    int p[2];
    if (pipe2(p, O_CLOEXEC) < 0) {
        snprintf(err, n, "%s", strerror(errno));
        return -1;
    }
    const char *prog = dc_program();
    const char *runner = strcmp(prog, FLYCAST) == 0 && access(RUNNER, X_OK) == 0 ? RUNNER : prog;
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0)
            dup2(nul, 0);
        dup2(p[1], 1);
        dup2(p[1], 2);
        if (home[0]) {
            setenv("HOME", home, 1);
            setenv("XDG_CONFIG_HOME", cfg, 1);
            setenv("XDG_DATA_HOME", data, 1);
        }
        setenv("FLYCAST_BIOS_PATH", bios, 1);
        setenv("SDL_VIDEODRIVER", "KMSDRM", 1);
        setenv("SDL_KMSDRM_DEVICE_INDEX", cardidx, 1);
        setenv("SDL_AUDIODRIVER", "alsa", 1);
        if (chdir(dir) < 0) {
        }
        execl(runner, runner, "-config", conf, file, (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    if (pid < 0) {
        close(p[0]);
        snprintf(err, n, "%s", strerror(errno));
        return -1;
    }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    D.pid = pid;
    D.fd = p[0];
    D.term_at = 0;
    D.len = 0;
    D.last[0] = 0;
    D.status = -1; /* until it ends */
    mkdir_p("/tmp/log");
    if (!D.log)
        D.log = fopen(DC_LOG, "a");
    char head[1400];
    snprintf(head, sizeof head, "--- %s %s (pid %d, display card %s, sound %s)", runner, file, (int)pid, cardidx,
             pcm && pcm[0] ? pcm : "auto");
    log_line(head);
    LOG("dc: started %s on %s (pid %d)", runner, base, (int)pid);
    return 0;
}

int dc_running(void)
{
    return D.pid > 0;
}

int dc_fd(void)
{
    return D.pid > 0 ? D.fd : -1;
}

static void take_line(void)
{
    D.line[D.len] = 0;
    D.len = 0;
    if (!D.line[0])
        return;
    log_line(D.line);
    str_copy(D.last, sizeof D.last, D.line);
}

static int reap(void)
{
    int st = 0;
    pid_t r = waitpid(D.pid, &st, 0);
    if (r < 0 && errno == EINTR)
        return 0;
    if (WIFEXITED(st))
        D.status = WEXITSTATUS(st);
    else if (WIFSIGNALED(st))
        D.status = 128 + WTERMSIG(st);
    else
        D.status = 1;
    LOG("dc: Flycast ended (%d)%s%s", D.status, D.last[0] ? ": " : "", D.last);
    char tail[300];
    snprintf(tail, sizeof tail, "--- ended with %d", D.status);
    log_line(tail);
    close(D.fd);
    D.fd = -1;
    D.pid = 0;
    return 1;
}

int dc_poll(void)
{
    if (D.pid <= 0)
        return 0;
    for (;;) {
        char buf[512];
        ssize_t r = read(D.fd, buf, sizeof buf);
        if (r > 0) {
            for (ssize_t i = 0; i < r; i++) {
                if (buf[i] == '\n' || buf[i] == '\r') {
                    take_line();
                } else if (D.len + 1 < sizeof D.line) {
                    D.line[D.len++] = buf[i];
                }
            }
            continue;
        }
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            break;
        /* EOF (or an error): it ended */
        if (D.len)
            take_line();
        return reap();
    }
    if (D.term_at && now_ms() - D.term_at > KILL_AFTER_MS) {
        LOG("dc: Flycast did not end, killing it");
        kill(D.pid, SIGKILL);
        D.term_at = now_ms() + 1000000; /* once */
    }
    return 0;
}

void dc_stop(void)
{
    if (D.pid <= 0)
        return;
    if (!D.term_at) {
        LOG("dc: stopping Flycast");
        kill(D.pid, SIGTERM);
        D.term_at = now_ms();
    }
}

void dc_shutdown(void)
{
    if (D.pid <= 0)
        return;
    kill(D.pid, SIGTERM);
    for (int i = 0; i < 20; i++) {
        int st;
        if (waitpid(D.pid, &st, WNOHANG) != 0)
            break;
        usleep(50000);
    }
    kill(D.pid, SIGKILL);
    waitpid(D.pid, NULL, WNOHANG);
    close(D.fd);
    D.fd = -1;
    D.pid = 0;
}

int dc_result(const char **last_line)
{
    if (last_line)
        *last_line = D.last;
    return D.status;
}
