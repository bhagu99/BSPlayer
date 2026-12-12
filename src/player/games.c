/* games.c - Retro Games: game list, downloader, emulator thread (see games.h) */
#include "games.h"
#include "audio.h"
#include "dc.h"
#include "gbapu.h"
#include "library.h"
#include "taxi.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- the emulator core: Peanut-GB with Game Boy Color support ---- */
#define ENABLE_SOUND 1
#define ENABLE_LCD 1
#define PEANUT_FULL_GBC_SUPPORT 1
#define audio_read(a) gbapu_read(a)
#define audio_write(a, v) gbapu_write(a, v)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#include "peanut_gb.h"
#pragma GCC diagnostic pop

#define HELPER     "/usr/lib/tinymusic/gamesync.py"
#define HELPER_LOG "/tmp/log/gamesync.log"
#define HUB_DIR    "Games/Homebrew Hub"
#define CATALOG    "catalog.tsv"
#define ROM_MAX    (8 * 1024 * 1024)
#define KEEP_STATES 12 /* "continue" states kept, for the most recent games */
#define STATE_MAGIC "BSPGBS1"

games_list_t GL;

static char data_games[600]; /* <data>/games, "" = nowhere to save */
static int evfd = -1;
static unsigned events;
static pthread_mutex_t ev_lk = PTHREAD_MUTEX_INITIALIZER;

static int screen_w = 1280, screen_h = 720; /* for the built-in game's picture */
static int dc_on;                            /* Flycast is installed: list Dreamcast files */
static int native;                           /* the built-in game runs, not the emulator */

static void notify(unsigned ev);

static void native_frame(void)
{
    notify(GE_FRAME);
}

static void notify(unsigned ev)
{
    pthread_mutex_lock(&ev_lk);
    events |= ev;
    pthread_mutex_unlock(&ev_lk);
    uint64_t one = 1;
    if (evfd >= 0 && write(evfd, &one, sizeof one) < 0) {
        /* the counter is already non-zero */
    }
}

int games_event_fd(void)
{
    return evfd;
}

unsigned games_take_events(void)
{
    uint64_t v;
    if (evfd >= 0 && read(evfd, &v, sizeof v) < 0) {
    }
    pthread_mutex_lock(&ev_lk);
    unsigned e = events;
    events = 0;
    pthread_mutex_unlock(&ev_lk);
    return e;
}

static int load_file(const char *path, uint8_t **data, size_t *size, size_t max)
{
    *data = NULL;
    *size = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size <= 0 || (size_t)st.st_size > max) {
        close(fd);
        return -1;
    }
    uint8_t *buf = xmalloc((size_t)st.st_size);
    size_t got = 0;
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
        if (r <= 0) {
            if (r < 0 && errno == EINTR)
                continue;
            break;
        }
        got += (size_t)r;
    }
    close(fd);
    if (got != (size_t)st.st_size) {
        free(buf);
        return -1;
    }
    *data = buf;
    *size = got;
    return 0;
}

/* a name usable as a file name on any file system */
static void safe_name(const char *id, char *out, size_t n)
{
    size_t j = 0;
    for (const char *p = id; *p && j + 1 < n && j < 80; p++) {
        unsigned char c = (unsigned char)*p;
        out[j++] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.'
                       ? (char)c
                       : '_';
    }
    if (n)
        out[j] = 0;
    if (!j && n > 5)
        str_copy(out, n, "game");
}

/* ------------------------------------------------------------------ */
/* the list                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    char id[160];
    int64_t t;
} recent_t;
static recent_t *recent;
static int nrecent;

static void recent_load(void)
{
    free(recent);
    recent = NULL;
    nrecent = 0;
    if (!data_games[0])
        return;
    char path[700];
    snprintf(path, sizeof path, "%s/recent.txt", data_games);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[400];
    int cap = 0;
    while (fgets(line, sizeof line, f)) {
        char *tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = 0;
        char *id = tab + 1;
        id[strcspn(id, "\r\n")] = 0;
        if (!*id)
            continue;
        if (nrecent == cap) {
            cap = cap ? cap * 2 : 32;
            recent = xrealloc(recent, (size_t)cap * sizeof *recent);
        }
        recent[nrecent].t = strtoll(line, NULL, 10);
        str_copy(recent[nrecent].id, sizeof recent[nrecent].id, id);
        nrecent++;
    }
    fclose(f);
}

static void recent_save(void)
{
    if (!data_games[0])
        return;
    strbuf_t sb = { 0 };
    for (int i = 0; i < nrecent && i < 500; i++)
        sb_printf(&sb, "%lld\t%s\n", (long long)recent[i].t, recent[i].id);
    char path[700];
    snprintf(path, sizeof path, "%s/recent.txt", data_games);
    if (write_file_atomic(path, sb.data ? sb.data : "", sb.len) < 0)
        LOG("games: cannot save %s: %s", path, strerror(errno));
    sb_free(&sb);
}

static int64_t recent_time(const char *id)
{
    for (int i = 0; i < nrecent; i++)
        if (!strcmp(recent[i].id, id))
            return recent[i].t;
    return 0;
}

static void game_free(game_t *g)
{
    free(g->id);
    free(g->title);
    free(g->dev);
    free(g->date);
    free(g->tags);
    free(g->rom);
    free(g->img);
}

static int cap_games;

static game_t *game_add(void)
{
    if (GL.n == cap_games) {
        cap_games = cap_games ? cap_games * 2 : 256;
        GL.v = xrealloc(GL.v, (size_t)cap_games * sizeof *GL.v);
    }
    game_t *g = &GL.v[GL.n++];
    memset(g, 0, sizeof *g);
    return g;
}

static int has_id(const char *id)
{
    for (int i = 0; i < GL.n; i++)
        if (!strcmp(GL.v[i].id, id))
            return 1;
    return 0;
}

static int kind_of(const char *t)
{
    if (!strcasecmp(t, "game"))
        return GK_GAME;
    if (!strcasecmp(t, "demo"))
        return GK_DEMO;
    return GK_OTHER;
}

/* splits a line at tabs in place; returns the number of fields */
static int split_tabs(char *s, char **f, int max)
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

static void read_catalog(const char *dir)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/" CATALOG, dir);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[2048];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#' || !line[0])
            continue;
        char *fl[9] = { 0 };
        if (split_tabs(line, fl, 9) < 7 ||!fl[0][0] || !fl[6][0] || strstr(fl[6], ".."))
            continue;
        if (has_id(fl[0]))
            continue; /* the same library on two drives */
        game_t *g = game_add();
        g->id = xstrdup(fl[0]);
        g->platform = !strcasecmp(fl[1], "GBC") ? GP_GBC : GP_GB;
        g->kind = kind_of(fl[2]);
        g->title = xstrdup(fl[3][0] ? fl[3] : fl[0]);
        g->dev = xstrdup(fl[4]);
        g->date = xstrdup(fl[5]);
        g->rom = xasprintf("%s/%s", dir, fl[6]);
        if (fl[7] && fl[7][0] && !strstr(fl[7], ".."))
            g->img = xasprintf("%s/%s", dir, fl[7]);
        g->tags = xstrdup(fl[8] ? fl[8] : "");
        g->played = recent_time(g->id);
        n++;
    }
    fclose(f);
    LOG("games: %d from %s", n, path);
}

static int is_rom(const char *name)
{
    return str_ends_with_ci(name, ".gb") || str_ends_with_ci(name, ".gbc") || str_ends_with_ci(name, ".cgb");
}

/* the picture next to a ROM: same name, .png or .jpg */
static char *own_image(const char *rom)
{
    const char *dot = strrchr(rom, '.');
    size_t base = dot ? (size_t)(dot - rom) : strlen(rom);
    static const char *ext[] = { ".png", ".jpg", ".jpeg", ".PNG", ".JPG" };
    for (size_t i = 0; i < ARRAY_LEN(ext); i++) {
        char *p = xasprintf("%.*s%s", (int)base, rom, ext[i]);
        if (access(p, R_OK) == 0)
            return p;
        free(p);
    }
    return NULL;
}

static void scan_own(const char *dir, int depth, int *budget)
{
    if (depth > 4 || *budget <= 0)
        return;
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *de;
    while ((de = readdir(d)) && --*budget > 0) {
        const char *n = de->d_name;
        if (n[0] == '.')
            continue;
        char *p = xasprintf("%s/%s", dir, n);
        struct stat st;
        if (stat(p, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                if (strcmp(n, "Homebrew Hub") != 0)
                    scan_own(p, depth + 1, budget);
            } else if (S_ISREG(st.st_mode) && dc_on && st.st_size > 0 && dc_file_kind(p)) {
                char *id = xasprintf("file:%s", n);
                if (!has_id(id)) {
                    game_t *g = game_add();
                    g->id = id;
                    id = NULL;
                    g->title = title_from_filename(p);
                    g->dev = xstrdup("");
                    g->date = xstrdup("");
                    g->tags = xstrdup(dc_file_kind(p) == DC_ARCADE ? "NAOMI, Arcade, Flycast" : "Dreamcast, Flycast");
                    g->rom = xstrdup(p);
                    g->img = own_image(p);
                    g->platform = GP_DC;
                    g->kind = GK_GAME;
                    g->own = 1;
                    g->played = recent_time(g->id);
                }
                free(id);
            } else if (S_ISREG(st.st_mode) && is_rom(n) && st.st_size >= 0x150 && st.st_size <= ROM_MAX) {
                char *id = xasprintf("file:%s", n);
                if (!has_id(id)) {
                    game_t *g = game_add();
                    g->id = id;
                    id = NULL;
                    g->title = title_from_filename(p);
                    g->dev = xstrdup("");
                    g->date = xstrdup("");
                    g->tags = xstrdup("");
                    g->rom = xstrdup(p);
                    g->img = own_image(p);
                    g->platform = str_ends_with_ci(n, ".gb") ? GP_GB : GP_GBC;
                    g->kind = GK_GAME;
                    g->own = 1;
                    g->played = recent_time(g->id);
                }
                free(id);
            }
        }
        free(p);
    }
    closedir(d);
}

void games_rescan(void)
{
    for (int i = 0; i < GL.n; i++)
        game_free(&GL.v[i]);
    GL.n = 0;
    dc_on = dc_available();
    /* the built-in game comes first and needs no download */
    game_t *b = game_add();
    b->id = xstrdup("builtin:cab-rush");
    b->title = xstrdup(TAXI_TITLE);
    b->dev = xstrdup("BSPlayer");
    b->date = xstrdup("2026");
    b->tags = xstrdup("Driving, Arcade, Built in");
    b->platform = GP_NATIVE;
    b->kind = GK_GAME;
    b->played = recent_time(b->id);
    char mnts[MAX_VOLUMES][512];
    int nm = 0;
    lib_lock();
    for (int i = 0; i < MAX_VOLUMES; i++)
        if (L.vols[i].used)
            str_copy(mnts[nm++], sizeof mnts[0], L.vols[i].mnt);
    lib_unlock();
    for (int i = 0; i < nm; i++) {
        char dir[700];
        snprintf(dir, sizeof dir, "%s/" HUB_DIR, mnts[i]);
        read_catalog(dir);
    }
    for (int i = 0; i < nm; i++) {
        static const char *own[] = { "Games", "ROMs", "roms", "games" };
        for (size_t k = 0; k < ARRAY_LEN(own); k++) {
            char dir[700];
            snprintf(dir, sizeof dir, "%s/%s", mnts[i], own[k]);
            int budget = 20000;
            scan_own(dir, 0, &budget);
        }
    }
    GL.gen++;
    LOG("games: %d in the list", GL.n);
}

int games_library_count(void)
{
    int n = 0;
    for (int i = 0; i < GL.n; i++)
        n += GL.v[i].platform != GP_NATIVE;
    return n;
}

void games_set_screen(int w, int h)
{
    if (w > 0 && h > 0) {
        screen_w = w;
        screen_h = h;
    }
}

void games_mark_played(int idx)
{
    if (idx < 0 || idx >= GL.n)
        return;
    game_t *g = &GL.v[idx];
    g->played = (int64_t)time(NULL);
    int at = -1;
    for (int i = 0; i < nrecent; i++)
        if (!strcmp(recent[i].id, g->id))
            at = i;
    if (at < 0) {
        recent = xrealloc(recent, (size_t)(nrecent + 1) * sizeof *recent);
        at = nrecent++;
    }
    /* move to the front */
    recent_t r;
    str_copy(r.id, sizeof r.id, g->id);
    r.t = g->played;
    memmove(recent + 1, recent, (size_t)at * sizeof *recent);
    recent[0] = r;
    recent_save();
    GL.gen++;
}

/* ------------------------------------------------------------------ */
/* the downloader                                                       */
/* ------------------------------------------------------------------ */

static struct {
    pthread_mutex_t lk;
    gsync_t st;
    pid_t pid;
} SY = { .lk = PTHREAD_MUTEX_INITIALIZER, .pid = -1 };

int games_sync_dest(char *out, size_t n)
{
    int best = -1, best_rank = 99;
    lib_lock();
    for (int i = 0; i < MAX_VOLUMES; i++) {
        volume_t *v = &L.vols[i];
        if (!v->used)
            continue;
        /* the SD card's MUSIC partition first, then a drive that has the library */
        int rank = !strcmp(v->name, "SD_Card") ? 0 : 2;
        char cat[700];
        snprintf(cat, sizeof cat, "%s/" HUB_DIR "/" CATALOG, v->mnt);
        if (rank && access(cat, R_OK) == 0)
            rank = 1;
        if (rank < best_rank) {
            best = i;
            best_rank = rank;
        }
    }
    if (best >= 0)
        snprintf(out, n, "%s/" HUB_DIR, L.vols[best].mnt);
    lib_unlock();
    return best >= 0;
}

static void sync_line(char *line)
{
    char *f[5] = { 0 };
    int nf = split_tabs(line, f, 5);
    pthread_mutex_lock(&SY.lk);
    if (!strcmp(f[0], "status") && nf > 1) {
        str_copy(SY.st.msg, sizeof SY.st.msg, f[1]);
    } else if (!strcmp(f[0], "total") && nf > 1) {
        SY.st.total = atoi(f[1]);
        str_copy(SY.st.msg, sizeof SY.st.msg, "Downloading games");
    } else if (!strcmp(f[0], "progress") && nf > 4) {
        SY.st.done = atoi(f[1]);
        SY.st.total = atoi(f[2]);
        SY.st.ok = atoi(f[3]);
        SY.st.failed = atoi(f[4]);
    } else if (!strcmp(f[0], "done") && nf > 3) {
        SY.st.ok = atoi(f[1]);
        SY.st.failed = atoi(f[2]);
        SY.st.total = atoi(f[3]);
        SY.st.done = SY.st.total;
        SY.st.finished = 1;
        snprintf(SY.st.msg, sizeof SY.st.msg, "%d downloaded", SY.st.ok);
    } else if (!strcmp(f[0], "error") && nf > 1) {
        SY.st.finished = -1;
        str_copy(SY.st.msg, sizeof SY.st.msg, f[1]);
    }
    SY.st.gen++;
    pthread_mutex_unlock(&SY.lk);
    notify(GE_SYNC);
}

static void *sync_reader(void *arg)
{
    int fd = (int)(intptr_t)arg;
    FILE *f = fdopen(fd, "r");
    if (!f) {
        close(fd);
        return NULL;
    }
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0])
            sync_line(line);
    }
    fclose(f);
    pthread_mutex_lock(&SY.lk);
    pid_t pid = SY.pid;
    pthread_mutex_unlock(&SY.lk);
    int status = 0;
    if (pid > 0)
        waitpid(pid, &status, 0);
    pthread_mutex_lock(&SY.lk);
    SY.pid = -1;
    SY.st.running = 0;
    if (!SY.st.finished) {
        SY.st.finished = -1;
        if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
            str_copy(SY.st.msg, sizeof SY.st.msg, "the downloader is not installed");
        else if (!SY.st.msg[0] || SY.st.total == 0)
            str_copy(SY.st.msg, sizeof SY.st.msg, "the download stopped");
    }
    SY.st.gen++;
    LOG("games: downloader finished (%s: %s)", SY.st.finished > 0 ? "ok" : "failed", SY.st.msg);
    pthread_mutex_unlock(&SY.lk);
    notify(GE_SYNC);
    return NULL;
}

int games_sync_start(char *err, size_t n)
{
    char dest[600];
    if (!games_sync_dest(dest, sizeof dest)) {
        snprintf(err, n, "No storage: insert the SD card's MUSIC partition or a USB drive");
        return -1;
    }
    pthread_mutex_lock(&SY.lk);
    if (SY.st.running) {
        pthread_mutex_unlock(&SY.lk);
        return 0;
    }
    int out[2];
    if (pipe2(out, O_CLOEXEC) < 0) {
        pthread_mutex_unlock(&SY.lk);
        snprintf(err, n, "%s", strerror(errno));
        return -1;
    }
    const char *helper = getenv("TM_GAMESYNC");
    if (!helper || !*helper)
        helper = HELPER;
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGPIPE, SIG_DFL);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0)
            dup2(nul, 0);
        dup2(out[1], 1);
        mkdir_p("/tmp/log");
        int e = open(HELPER_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (e >= 0)
            dup2(e, 2);
        if (nice(10) < 0) {
        }
        execlp("python3", "python3", "-u", helper, dest, (char *)NULL);
        _exit(127);
    }
    close(out[1]);
    if (pid < 0) {
        close(out[0]);
        pthread_mutex_unlock(&SY.lk);
        snprintf(err, n, "%s", strerror(errno));
        return -1;
    }
    SY.pid = pid;
    memset(&SY.st, 0, sizeof SY.st);
    SY.st.running = 1;
    str_copy(SY.st.dest, sizeof SY.st.dest, dest);
    str_copy(SY.st.msg, sizeof SY.st.msg, "Connecting to Homebrew Hub");
    SY.st.gen++;
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, sync_reader, (void *)(intptr_t)out[0]) != 0) {
        close(out[0]);
        kill(pid, SIGTERM);
        SY.st.running = 0;
    }
    pthread_attr_destroy(&a);
    LOG("games: downloader started (pid %d) into %s", (int)pid, dest);
    pthread_mutex_unlock(&SY.lk);
    notify(GE_SYNC);
    return 0;
}

void games_sync_stop(void)
{
    pthread_mutex_lock(&SY.lk);
    if (SY.pid > 0)
        kill(SY.pid, SIGTERM); /* it remounts the drive read-only and exits */
    pthread_mutex_unlock(&SY.lk);
}

void games_sync_status(gsync_t *st)
{
    pthread_mutex_lock(&SY.lk);
    *st = SY.st;
    pthread_mutex_unlock(&SY.lk);
}

/* ------------------------------------------------------------------ */
/* the emulator                                                         */
/* ------------------------------------------------------------------ */

static const uint32_t dmg_palette[4] = { 0xE3EEC0, 0xAEBA89, 0x5E6745, 0x202020 };

static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    pthread_t thr;
    int thr_on, quit, paused, hold, held;
    int active;
    struct gb_s gb;
    uint8_t *rom;
    size_t rom_size;
    uint64_t rom_hash;
    uint8_t *ram;
    size_t ram_size;
    int ram_dirty;
    uint32_t fb[2][GAME_W * GAME_H];
    int back;
    unsigned serial, taken;
    unsigned buttons;
    int color;
    char title[256];
    char save_path[700], state_path[700];
    char error[160];
} E = { .lk = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

static uint8_t rom_read(struct gb_s *gb, const uint_fast32_t addr)
{
    (void)gb;
    return addr < E.rom_size ? E.rom[addr] : 0xFF;
}

static uint8_t cart_ram_read(struct gb_s *gb, const uint_fast32_t addr)
{
    (void)gb;
    return addr < E.ram_size ? E.ram[addr] : 0xFF;
}

static void cart_ram_write(struct gb_s *gb, const uint_fast32_t addr, const uint8_t val)
{
    (void)gb;
    if (addr < E.ram_size && E.ram[addr] != val) {
        E.ram[addr] = val;
        E.ram_dirty = 1;
    }
}

static void gb_err(struct gb_s *gb, const enum gb_error_e e, const uint16_t addr)
{
    static const char *names[] = { "unknown error", "invalid instruction", "invalid memory read",
                                   "invalid memory write", "the game stopped (halt)" };
    if (!E.error[0])
        snprintf(E.error, sizeof E.error, "%s at %04X", (unsigned)e < ARRAY_LEN(names) ? names[e] : "error", addr);
    (void)gb;
}

static void draw_line(struct gb_s *gb, const uint8_t *pixels, const uint_fast8_t line)
{
    if (line >= GAME_H)
        return;
    uint32_t *d = E.fb[E.back] + (size_t)line * GAME_W;
    if (gb->cgb.cgbMode) {
        for (int x = 0; x < GAME_W; x++) {
            uint16_t c = gb->cgb.fixPalette[pixels[x] & 0x3F]; /* 0RRRRRGGGGGBBBBB */
            uint32_t r = (c >> 10) & 31, g = (c >> 5) & 31, b = c & 31;
            d[x] = 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
        }
    } else {
        for (int x = 0; x < GAME_W; x++)
            d[x] = 0xFF000000u | dmg_palette[pixels[x] & 3];
    }
}

/* the core around a loaded ROM: callbacks, LCD, clock */
static void core_attach(void)
{
    E.gb.gb_rom_read = rom_read;
    E.gb.gb_cart_ram_read = cart_ram_read;
    E.gb.gb_cart_ram_write = cart_ram_write;
    E.gb.gb_error = gb_err;
    E.gb.gb_serial_tx = NULL;
    E.gb.gb_serial_rx = NULL;
    E.gb.gb_bootrom_read = NULL;
    E.gb.display.lcd_draw_line = draw_line;
    E.gb.direct.priv = NULL;
}

static int core_init(char *err, size_t n)
{
    memset(&E.gb, 0, sizeof E.gb);
    enum gb_init_error_e r = gb_init(&E.gb, rom_read, cart_ram_read, cart_ram_write, gb_err, NULL);
    if (r == GB_INIT_INVALID_CHECKSUM) {
        snprintf(err, n, "not a valid Game Boy ROM (header checksum)");
        return -1;
    }
    if (r != GB_INIT_NO_ERROR) {
        snprintf(err, n, "this cartridge type is not supported");
        return -1;
    }
    gb_init_lcd(&E.gb, draw_line);
    gbapu_init();
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    gb_set_rtc(&E.gb, &tm);
    E.color = E.gb.cgb.cgbMode;
    return 0;
}

static void save_battery(void)
{
    if (!E.ram || !E.ram_size || !E.save_path[0])
        return;
    if (write_file_atomic(E.save_path, E.ram, E.ram_size) < 0)
        LOG("games: cannot save %s: %s", E.save_path, strerror(errno));
    else
        E.ram_dirty = 0;
}

/* state file: magic, ROM hash, the sizes, then the core, cart RAM and APU */
typedef struct {
    char magic[8];
    uint64_t rom_hash;
    uint32_t gb_size, ram_size, apu_size, pad;
} state_hdr_t;

static int save_state(void)
{
    if (!E.state_path[0])
        return -1;
    state_hdr_t h;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, STATE_MAGIC, sizeof h.magic);
    h.rom_hash = E.rom_hash;
    h.gb_size = (uint32_t)sizeof E.gb;
    h.ram_size = (uint32_t)E.ram_size;
    h.apu_size = (uint32_t)gbapu_state_size();
    size_t total = sizeof h + h.gb_size + h.ram_size + h.apu_size;
    uint8_t *buf = xmalloc(total), *p = buf;
    memcpy(p, &h, sizeof h);
    p += sizeof h;
    memcpy(p, &E.gb, sizeof E.gb);
    p += sizeof E.gb;
    if (E.ram_size)
        memcpy(p, E.ram, E.ram_size);
    p += E.ram_size;
    memcpy(p, gbapu_state(), h.apu_size);
    int r = write_file_atomic(E.state_path, buf, total);
    free(buf);
    if (r < 0)
        LOG("games: cannot save %s: %s", E.state_path, strerror(errno));
    return r;
}

static int load_state(void)
{
    uint8_t *d;
    size_t n;
    if (!E.state_path[0] || load_file(E.state_path, &d, &n, 4 * 1024 * 1024) < 0)
        return -1;
    state_hdr_t h;
    int ok = n >= sizeof h;
    if (ok) {
        memcpy(&h, d, sizeof h);
        ok = !memcmp(h.magic, STATE_MAGIC, sizeof h.magic) && h.rom_hash == E.rom_hash &&
             h.gb_size == sizeof E.gb && h.ram_size == E.ram_size && h.apu_size == gbapu_state_size() &&
             n == sizeof h + h.gb_size + h.ram_size + h.apu_size;
    }
    if (ok) {
        const uint8_t *p = d + sizeof h;
        memcpy(&E.gb, p, sizeof E.gb);
        p += sizeof E.gb;
        if (E.ram_size)
            memcpy(E.ram, p, E.ram_size);
        p += E.ram_size;
        gbapu_set_state(p);
        core_attach();
        E.color = E.gb.cgb.cgbMode;
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        gb_set_rtc(&E.gb, &tm);
    }
    free(d);
    if (!ok)
        LOG("games: %s does not fit this game, starting fresh", E.state_path);
    return ok ? 0 : -1;
}

/* keeps the "continue" states of the KEEP_STATES most recent games */
static void prune_states(void)
{
    char dir[700];
    snprintf(dir, sizeof dir, "%s/states", data_games);
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct {
        char name[256];
        time_t t;
    } *v = NULL;
    int n = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.')
            continue;
        char p[1000];
        snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        struct stat st;
        if (stat(p, &st) < 0 || !S_ISREG(st.st_mode))
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 16;
            v = xrealloc(v, (size_t)cap * sizeof *v);
        }
        str_copy(v[n].name, sizeof v[n].name, de->d_name);
        v[n].t = st.st_mtime;
        n++;
    }
    closedir(d);
    while (n > KEEP_STATES) {
        int old = 0;
        for (int i = 1; i < n; i++)
            if (v[i].t < v[old].t)
                old = i;
        char p[1000];
        snprintf(p, sizeof p, "%s/%s", dir, v[old].name);
        unlink(p);
        v[old] = v[--n];
    }
    free(v);
}

static int64_t mono_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void *emu_main(void *arg)
{
    (void)arg;
    int16_t samples[GBAPU_FRAMES * 2];
    const double frame_us = 1e6 / GBAPU_FPS;
    int64_t next = mono_us(), last_save = next;
    int rtc_frames = 0;
    pthread_mutex_lock(&E.lk);
    while (!E.quit) {
        if (E.hold) { /* the main thread changes the core */
            E.held = 1;
            pthread_cond_broadcast(&E.cv);
            while (E.hold && !E.quit)
                pthread_cond_wait(&E.cv, &E.lk);
            E.held = 0;
            next = mono_us();
            continue;
        }
        if (E.paused || E.error[0]) {
            pthread_cond_wait(&E.cv, &E.lk);
            next = mono_us();
            continue;
        }
        E.gb.direct.joypad = (uint8_t)~E.buttons;
        pthread_mutex_unlock(&E.lk);

        gb_run_frame(&E.gb);
        gbapu_render(samples);
        int ms = audio_push(samples, GBAPU_FRAMES, 150);
        if (++rtc_frames >= 60) {
            rtc_frames = 0;
            gb_tick_rtc(&E.gb);
        }

        pthread_mutex_lock(&E.lk);
        E.back ^= 1; /* the finished picture becomes the front one */
        E.serial++;
        int failed = E.error[0] != 0;
        pthread_mutex_unlock(&E.lk);
        notify(failed ? GE_FRAME | GE_STOPPED : GE_FRAME);
        if (failed)
            LOG("games: emulation stopped: %s", E.error);

        /* pace: 59.73 frames a second, nudged by the sound buffer so the
         * sound neither runs dry nor builds up (the clocks differ a little) */
        double us = frame_us;
        if (ms >= 0)
            us *= ms > 90 ? 1.01 : ms < 40 ? 0.99 : 1.0;
        next += (int64_t)us;
        int64_t now = mono_us();
        if (next < now - 100000) /* far behind (slow screen, busy CPU): no catching up */
            next = now;
        if (next > now)
            usleep((useconds_t)(next - now));
        if (E.ram_dirty && mono_us() - last_save > 10 * 1000000) { /* battery save while playing */
            last_save = mono_us();
            save_battery();
        }
        pthread_mutex_lock(&E.lk);
    }
    pthread_mutex_unlock(&E.lk);
    return NULL;
}

/* stops the emulator thread at a frame boundary (main thread) */
static void emu_hold(void)
{
    pthread_mutex_lock(&E.lk);
    if (!E.thr_on) {
        pthread_mutex_unlock(&E.lk);
        return;
    }
    E.hold = 1;
    pthread_cond_broadcast(&E.cv);
    while (!E.held && !E.quit) /* paused or stopped by an error: it wakes up for this too */
        pthread_cond_wait(&E.cv, &E.lk);
    pthread_mutex_unlock(&E.lk);
}

static void emu_release(void)
{
    pthread_mutex_lock(&E.lk);
    E.hold = 0;
    pthread_cond_broadcast(&E.cv);
    pthread_mutex_unlock(&E.lk);
}

int game_start(const game_t *g, char *err, size_t n)
{
    game_stop();
    if (g->platform == GP_DC) { /* main.c starts Flycast instead (dc.h) */
        snprintf(err, n, "%s runs in Flycast", g->title);
        return -1;
    }
    if (g->platform == GP_NATIVE) {
        str_copy(E.title, sizeof E.title, g->title);
        E.error[0] = 0;
        E.color = 0;
        E.paused = 0;
        if (taxi_start(screen_w, screen_h, data_games, native_frame, err, n) < 0)
            return -1;
        native = 1;
        E.active = 1;
        LOG("games: started %s (built in)", g->title);
        return 0;
    }
    uint8_t *rom;
    size_t sz;
    if (load_file(g->rom, &rom, &sz, ROM_MAX) < 0 || sz < 0x150) {
        snprintf(err, n, "cannot read %s", path_basename(g->rom));
        free(rom);
        return -1;
    }
    E.rom = rom;
    E.rom_size = sz;
    E.rom_hash = hash64(rom, sz, 0);
    E.error[0] = 0;
    memset(E.fb, 0, sizeof E.fb);
    if (core_init(err, n) < 0) {
        free(E.rom);
        E.rom = NULL;
        E.rom_size = 0;
        return -1;
    }
    E.ram_size = gb_get_save_size(&E.gb);
    E.ram = E.ram_size ? xcalloc(1, E.ram_size) : NULL;
    E.ram_dirty = 0;
    char safe[100];
    safe_name(g->id, safe, sizeof safe);
    E.save_path[0] = E.state_path[0] = 0;
    if (data_games[0]) {
        char d[700];
        snprintf(d, sizeof d, "%s/saves", data_games);
        mkdir_p(d);
        snprintf(E.save_path, sizeof E.save_path, "%s/%s.sav", d, safe);
        snprintf(d, sizeof d, "%s/states", data_games);
        mkdir_p(d);
        snprintf(E.state_path, sizeof E.state_path, "%s/%s.state", d, safe);
    }
    if (E.ram) {
        uint8_t *s;
        size_t ssz;
        if (E.save_path[0] && load_file(E.save_path, &s, &ssz, 1 << 20) == 0) {
            memcpy(E.ram, s, MIN(ssz, E.ram_size));
            free(s);
        }
    }
    int cont = load_state() == 0;
    str_copy(E.title, sizeof E.title, g->title);
    E.buttons = 0;
    E.paused = 0;
    E.quit = 0;
    E.hold = E.held = 0;
    E.serial = E.taken = 0;
    E.back = 0;
    audio_play_push(GBAPU_RATE, g->title);
    if (pthread_create(&E.thr, NULL, emu_main, NULL) != 0) {
        snprintf(err, n, "cannot start the emulator");
        audio_stop();
        free(E.rom);
        free(E.ram);
        E.rom = E.ram = NULL;
        return -1;
    }
    E.thr_on = 1;
    E.active = 1;
    LOG("games: started %s (%s, %zu KB ROM, %zu B save%s)", g->title, E.color ? "Game Boy Color" : "Game Boy",
        sz / 1024, E.ram_size, cont ? ", continuing" : "");
    return 0;
}

void game_stop(void)
{
    if (!E.active)
        return;
    if (native) {
        taxi_stop();
        native = 0;
        E.active = 0;
        LOG("games: stopped %s", E.title);
        return;
    }
    pthread_mutex_lock(&E.lk);
    E.quit = 1;
    pthread_cond_broadcast(&E.cv);
    pthread_mutex_unlock(&E.lk);
    if (E.thr_on)
        pthread_join(E.thr, NULL);
    E.thr_on = 0;
    save_battery();
    if (!E.error[0] && save_state() == 0)
        prune_states();
    audio_stop();
    free(E.rom);
    free(E.ram);
    E.rom = E.ram = NULL;
    E.rom_size = E.ram_size = 0;
    E.active = 0;
    LOG("games: stopped %s", E.title);
}

int game_active(void)
{
    return E.active;
}

const char *game_title(void)
{
    return E.title;
}

int game_is_color(void)
{
    return E.color;
}

int game_is_native(void)
{
    return E.active && native;
}

void game_frame_size(int *w, int *h, int *k)
{
    if (E.active && native) {
        taxi_size(w, h, k);
        return;
    }
    *w = GAME_W;
    *h = GAME_H;
    *k = 0;
}

void game_pause(int on)
{
    if (!E.active)
        return;
    if (native) {
        E.paused = on;
        taxi_pause(on);
        audio_set_paused(on);
        return;
    }
    pthread_mutex_lock(&E.lk);
    E.paused = on;
    pthread_cond_broadcast(&E.cv);
    pthread_mutex_unlock(&E.lk);
    audio_set_paused(on);
    if (on) { /* at a frame boundary: the RAM is not being written */
        emu_hold();
        save_battery();
        emu_release();
    }
}

int game_paused(void)
{
    return E.active && E.paused;
}

void game_set_buttons(unsigned mask)
{
    if (native) {
        taxi_set_buttons(mask);
        return;
    }
    pthread_mutex_lock(&E.lk);
    E.buttons = mask & 0xFF;
    pthread_mutex_unlock(&E.lk);
}

void game_restart(void)
{
    if (!E.active)
        return;
    if (native) {
        taxi_restart();
        return;
    }
    emu_hold();
    pthread_mutex_lock(&E.lk);
    gb_reset(&E.gb);
    gbapu_init();
    E.error[0] = 0;
    if (E.state_path[0])
        unlink(E.state_path);
    pthread_mutex_unlock(&E.lk);
    emu_release();
    LOG("games: restarted %s", E.title);
}

int game_take_frame(uint32_t *dst)
{
    if (native)
        return taxi_take_frame(dst);
    pthread_mutex_lock(&E.lk);
    int fresh = E.serial != E.taken;
    E.taken = E.serial;
    memcpy(dst, E.fb[E.back ^ 1], sizeof E.fb[0]);
    pthread_mutex_unlock(&E.lk);
    return fresh;
}

const char *game_error(void)
{
    return E.error;
}

/* ------------------------------------------------------------------ */

void games_init(const char *data_dir)
{
    evfd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    data_games[0] = 0;
    if (data_dir && *data_dir) {
        snprintf(data_games, sizeof data_games, "%s/games", data_dir);
        if (mkdir_p(data_games) < 0 || access(data_games, W_OK) < 0)
            data_games[0] = 0;
    }
    recent_load();
}

void games_shutdown(void)
{
    game_stop();
    games_sync_stop();
}

int game_selftest(const char *rom, int frames, const char *ppm)
{
    char err[160];
    if (load_file(rom, &E.rom, &E.rom_size, ROM_MAX) < 0) {
        printf("game: cannot read %s\n", rom);
        return 1;
    }
    if (core_init(err, sizeof err) < 0) {
        printf("game: %s: %s\n", rom, err);
        return 1;
    }
    E.ram_size = gb_get_save_size(&E.gb);
    E.ram = E.ram_size ? xcalloc(1, E.ram_size) : NULL;
    int16_t samples[GBAPU_FRAMES * 2];
    int64_t t0 = mono_us();
    int64_t energy = 0;
    for (int i = 0; i < frames; i++) {
        E.gb.direct.joypad = (uint8_t)(i % 120 < 10 ? ~GB_START : 0xFF); /* press Start now and then */
        gb_run_frame(&E.gb);
        gbapu_render(samples);
        for (unsigned k = 0; k < GBAPU_FRAMES * 2; k++)
            energy += samples[k] < 0 ? -samples[k] : samples[k];
        E.back ^= 1;
        if (E.error[0])
            break;
    }
    double sec = (mono_us() - t0) / 1e6;
    const uint32_t *fb = E.fb[E.back ^ 1];
    uint64_t h = hash64(fb, sizeof E.fb[0], 0);
    int colours = 0;
    uint32_t seen[8];
    for (int i = 0; i < GAME_W * GAME_H && colours < 8; i++) {
        int k = 0;
        while (k < colours && seen[k] != fb[i])
            k++;
        if (k == colours)
            seen[colours++] = fb[i];
    }
    char name[17];
    gb_get_rom_name(&E.gb, name);
    printf("game: %s \"%s\" %s, %d frames in %.2f s (%.0f fps), picture %016llx with %d%s colours, sound %s%s%s\n",
           path_basename(rom), name, E.color ? "Game Boy Color" : "Game Boy", frames, sec, frames / MAX(sec, 1e-6),
           (unsigned long long)h, colours, colours >= 8 ? "+" : "", energy ? "yes" : "silent",
           E.error[0] ? ", stopped: " : "", E.error);
    if (ppm) {
        FILE *f = fopen(ppm, "wb");
        if (f) {
            fprintf(f, "P6\n%d %d\n255\n", GAME_W, GAME_H);
            for (int i = 0; i < GAME_W * GAME_H; i++) {
                unsigned char px[3] = { (unsigned char)(fb[i] >> 16), (unsigned char)(fb[i] >> 8), (unsigned char)fb[i] };
                fwrite(px, 1, 3, f);
            }
            fclose(f);
        }
    }
    free(E.rom);
    free(E.ram);
    E.rom = E.ram = NULL;
    return E.error[0] && strncmp(E.error, "the game stopped", 16) ? 1 : 0;
}
