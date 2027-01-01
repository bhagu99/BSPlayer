/* main.c - BSPlayer: player logic, persistence and the event loop.
 *
 * Single-threaded UI/event loop (poll on input devices, the mount table, the
 * audio engine's eventfd and a signalfd). Decoding, output, scanning and
 * metadata probing run in their own threads (audio.c, library.c). */
#include "app.h"
#include "standby.h"
#include "dc.h"
#include "taxi.h"
#include "input.h"
#include "loud.h"
#include "media.h"
#include "net.h"
#include "osk.h"
#include "util.h"
#include "video.h"
#include "videopos.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include "oldkernel.h" /* <linux/input.h> */
#include <linux/kd.h>
#include <math.h>
#include <pthread.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

app_t G;

static int no_display;
static int tty_fd = -1;
static int64_t last_lib_rebuild, last_meta_redraw, display_retry_at, last_info_redraw;
static int last_state = -1, last_sec = -1, toast_visible;
static uint32_t last_serial;
static int cursor_dirty;
static int key_from_pad; /* the key being handled comes from a game pad */

/* ---------------- small helpers ---------------- */

static void toast(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void toast(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(G.toast, sizeof G.toast, fmt, ap);
    va_end(ap);
    G.toast_until = now_ms() + 3500;
    toast_visible = 1;
    G.dirty |= DIRTY_FULL;
    LOG("ui: %s", G.toast);
}

static void mark_settings(void)
{
    if (!G.settings_due)
        G.settings_due = now_ms() + 2000;
}

static void mark_queue(void)
{
    if (!G.queue_due)
        G.queue_due = now_ms() + 3000;
    mark_settings();
}

int cur_qi(void)
{
    return (G.opos >= 0 && G.opos < G.qn) ? G.order[G.opos] : -1;
}

static int is_yt(const char *p)
{
    return yt_path_id(p, NULL, 0, NULL);
}

/* the file is on connected storage (YouTube items: always "present") */
static int path_on_volume(const char *p)
{
    if (is_yt(p))
        return 1;
    int on = 0;
    lib_lock();
    for (int i = 0; i < MAX_VOLUMES; i++)
        if (L.vols[i].used && path_is_under(p, L.vols[i].mnt))
            on = 1;
    lib_unlock();
    return on;
}

int list_count(int v)
{
    switch (v) {
    case V_LIBRARY: return G.libn;
    case V_VIDEOS: return G.vfn;
    case V_GAMES: return G.gfn;
    case V_FOLDERS: return G.fen;
    case V_QUEUE: return G.qn;
    case V_PLAYLISTS: return G.pln;
    case V_DEVICES: {
        int n = 0;
        lib_lock();
        for (int i = 0; i < MAX_VOLUMES; i++)
            n += L.vols[i].used;
        lib_unlock();
        return n;
    }
    case V_BT: return G.bt_n;
    case V_NETWORK: return NET.naps;
    case V_YOUTUBE:
    case V_YTMUSIC: {
        yt_lock();
        int n = YT.res[v == V_YOUTUBE ? YT_VIDEO : YT_MUSIC].n;
        yt_unlock();
        return n;
    }
    case V_SETTINGS: return G.nouts + set_count();
    }
    return 0;
}

/* ---------------- queue ---------------- */

static void queue_clear(void)
{
    for (int i = 0; i < G.qn; i++) {
        free(G.q[i].path);
        free(G.q[i].title);
        free(G.q[i].artist);
    }
    G.qn = 0;
    G.opos = -1;
}

static void queue_push(const char *path, const char *title, const char *artist, int dur)
{
    if (G.qn == G.qcap) {
        G.qcap = G.qcap ? G.qcap * 2 : 64;
        G.q = xrealloc(G.q, (size_t)G.qcap * sizeof *G.q);
        G.order = xrealloc(G.order, (size_t)G.qcap * sizeof *G.order);
    }
    qitem_t *q = &G.q[G.qn];
    q->path = xstrdup(path);
    q->title = title && *title ? xstrdup(title) : title_from_filename(path);
    q->artist = artist && *artist ? xstrdup(artist) : NULL;
    q->dur = dur;
    G.order[G.qn] = G.qn;
    G.qn++;
}

/* metadata for a path from the library snapshot (title etc. may be NULL) */
static const track_t *lookup_track(const char *path)
{
    for (int i = 0; i < G.libn; i++)
        if (!strcmp(G.libv[i]->path, path))
            return G.libv[i];
    return NULL;
}

static void queue_push_path(const char *path)
{
    const track_t *t = lookup_track(path);
    queue_push(path, t ? t->title : NULL, t ? t->artist : NULL, t ? t->duration : 0);
}

/* order[] is the play order; with shuffle, keep_qi (if any) is placed first */
static void rebuild_order(int keep_qi)
{
    for (int i = 0; i < G.qn; i++)
        G.order[i] = i;
    if (keep_qi >= G.qn)
        keep_qi = -1;
    if (G.set.shuffle && G.qn > 1) {
        int start = 0;
        if (keep_qi >= 0) {
            G.order[0] = keep_qi;
            G.order[keep_qi] = 0;
            start = 1;
        }
        for (int i = G.qn - 1; i > start; i--) {
            int j = start + rand() % (i - start + 1);
            int t = G.order[i];
            G.order[i] = G.order[j];
            G.order[j] = t;
        }
        G.opos = keep_qi >= 0 ? 0 : -1;
    } else {
        G.opos = keep_qi;
    }
}

static void reset_art(void)
{
    free(G.art);
    G.art = NULL;
    ui_invalidate_art();
}

/* a phone is streaming to us over Bluetooth: transport keys control the phone */
static int live_now(void)
{
    audio_get_status(&G.as);
    return G.as.live == LIVE_BT && G.as.state != AS_STOPPED;
}

static void play_pos(int opos, double start, int paused)
{
    if (opos < 0 || opos >= G.qn)
        return;
    if (live_now())
        bt_player("Pause"); /* the library takes over from the phone */
    G.opos = opos;
    int qi = G.order[opos];
    audio_play(G.q[qi].path, start, paused);
    audio_get_status(&G.as);
    G.resume_pending = 0;
    str_copy(G.set.resume_path, sizeof G.set.resume_path, G.q[qi].path);
    G.set.resume_pos = start;
    G.set.resume_playing = !paused;
    G.set.queue_index = qi;
    mark_settings();
    reset_art();
    G.dirty |= DIRTY_FULL;
}

static void start_queue(int qi)
{
    rebuild_order(qi);
    play_pos(G.opos >= 0 ? G.opos : 0, 0, 0);
    mark_queue();
}

static void play_qi(int qi)
{
    if (G.set.shuffle)
        rebuild_order(qi);
    else
        G.opos = qi;
    play_pos(G.opos, 0, 0);
}

enum { NEXT_AUTO, NEXT_USER, NEXT_SKIP };

static void next_track(int mode)
{
    if (mode == NEXT_USER && live_now()) {
        bt_player("Next");
        return;
    }
    if (!G.qn)
        return;
    if (mode == NEXT_AUTO && G.set.repeat == REPEAT_ONE && G.opos >= 0) {
        play_pos(G.opos, 0, 0);
        return;
    }
    int n = G.opos + 1;
    if (n >= G.qn) {
        if (G.set.repeat != REPEAT_OFF) {
            if (G.set.shuffle)
                rebuild_order(-1); /* new random order for the next round */
            n = 0;
        } else if (mode == NEXT_USER) {
            toast("This is the last track in the queue");
            return;
        } else {
            audio_stop();
            G.set.resume_pos = 0;
            G.set.resume_playing = 0;
            mark_settings();
            toast("End of queue");
            return;
        }
    }
    play_pos(n, 0, 0);
}

static void prev_track(void)
{
    if (live_now()) {
        bt_player("Previous");
        return;
    }
    if (!G.qn)
        return;
    int n = G.opos - 1;
    if (n < 0)
        n = G.set.repeat == REPEAT_ALL ? G.qn - 1 : 0;
    play_pos(n, 0, 0);
}

static void library_play_all(int start)
{
    queue_clear();
    for (int j = 0; j < G.libn; j++)
        queue_push(G.libv[j]->path, G.libv[j]->title, G.libv[j]->artist, G.libv[j]->duration);
    start_queue(start);
}

static void try_resume(void);
static void gfilter_rebuild(void);
static void games_refresh(void);
static void game_close(void);

static void toggle_play(void)
{
    if (live_now()) {
        bt_player(strcmp(BT.status, "playing") ? "Play" : "Pause");
        return;
    }
    switch (G.as.state) {
    case AS_PLAYING:
    case AS_LOADING:
        audio_set_paused(1);
        G.set.resume_playing = 0;
        G.set.resume_pos = G.as.pos;
        break;
    case AS_PAUSED:
        audio_set_paused(0);
        G.set.resume_playing = 1;
        break;
    default:
        if (G.resume_pending) {
            G.set.resume_playing = 1;
            try_resume();
            if (!G.resume_pending)
                break;
        }
        if (G.qn > 0)
            play_pos(G.opos >= 0 ? G.opos : 0, 0, 0);
        else if (G.libn > 0)
            library_play_all(0);
        else
            toast("No music found \xE2\x80\x94 connect a USB drive");
    }
    mark_settings();
    G.dirty |= DIRTY_FULL;
}

static void stop_play(void)
{
    if (live_now())
        bt_player("Pause");
    audio_stop();
    G.set.resume_pos = 0;
    G.set.resume_playing = 0;
    mark_settings();
    G.dirty |= DIRTY_FULL;
}

static void seek_rel(double d)
{
    audio_get_status(&G.as);
    if (G.as.state == AS_PLAYING || G.as.state == AS_PAUSED) {
        audio_seek(G.as.pos + d);
        G.dirty |= DIRTY_BAR;
    }
}

static void set_volume(int v)
{
    G.set.volume = CLAMP(v, 0, 100);
    G.set.muted = 0;
    audio_set_volume(G.set.volume, G.set.muted);
    mark_settings();
    G.dirty |= DIRTY_BAR;
}

static void toggle_mute(void)
{
    G.set.muted = !G.set.muted;
    audio_set_volume(G.set.volume, G.set.muted);
    mark_settings();
    G.dirty |= DIRTY_BAR;
}

static void toggle_shuffle(void)
{
    G.set.shuffle = !G.set.shuffle;
    rebuild_order(cur_qi());
    toast("Shuffle %s", G.set.shuffle ? "on" : "off");
    mark_settings();
}

static void cycle_repeat(void)
{
    G.set.repeat = (G.set.repeat + 1) % 3;
    toast("Repeat: %s", G.set.repeat == REPEAT_ALL ? "all tracks" : G.set.repeat == REPEAT_ONE ? "this track" : "off");
    mark_settings();
}

/* ---------------- equalizer ---------------- */

static void eq_apply(void)
{
    audio_set_eq(G.set.eq_on, G.set.eq_gains);
    mark_settings();
    G.dirty |= DIRTY_FULL;
}

static void eq_toggle(void)
{
    G.set.eq_on = !G.set.eq_on;
    eq_apply();
    toast("Equalizer %s%s%s", G.set.eq_on ? "on" : "off", G.set.eq_on ? ": " : "",
          G.set.eq_on ? (G.set.eq_preset >= 0 ? eq_presets[G.set.eq_preset].name : "custom") : "");
}

static void eq_select_preset(int p)
{
    if (p < 0 || p >= eq_npresets)
        return;
    for (int b = 0; b < EQ_BANDS; b++)
        G.set.eq_gains[b] = eq_presets[p].g[b];
    G.set.eq_preset = p;
    G.set.eq_on = 1;
    eq_apply();
}

static void eq_set_band(int b, int db)
{
    if (b < 0 || b >= EQ_BANDS)
        return;
    db = CLAMP(db, -EQ_MAX_DB, EQ_MAX_DB);
    if (db == G.set.eq_gains[b] && G.set.eq_on)
        return;
    G.set.eq_gains[b] = db;
    G.set.eq_preset = eq_match_preset(G.set.eq_gains);
    G.set.eq_on = 1; /* adjusting a band implies wanting to hear it */
    eq_apply();
}

/* gain for a pointer position on the slider tracks drawn by ui.c */
static int eq_gain_at(int y)
{
    if (G.eq_track_h <= 0)
        return 0;
    double f = (double)(y - G.eq_track_y) / G.eq_track_h;
    f = CLAMP(f, 0.0, 1.0);
    return (int)lround(EQ_MAX_DB - f * 2 * EQ_MAX_DB);
}

/* ---------------- themes ---------------- */

static void theme_set(int idx, int announce)
{
    idx = ((idx % nthemes) + nthemes) % nthemes;
    G.theme_idx = idx;
    str_copy(G.set.theme, sizeof G.set.theme, themes[idx].id);
    mark_settings();
    G.dirty |= DIRTY_FULL;
    if (announce)
        toast("Theme: %s", themes[idx].name);
}

/* ---------------- audio outputs ---------------- */

/* ALSA cards plus connected Bluetooth speakers/headphones (via bluez-alsa) */
static void list_outputs(void)
{
    G.nouts = audio_list_outputs(G.outs, (int)ARRAY_LEN(G.outs));
    for (int i = 0; i < BT.ndev && G.nouts < (int)ARRAY_LEN(G.outs); i++) {
        const bt_dev_t *d = &BT.dev[i];
        if (!d->audio_sink || !d->connected)
            continue;
        audio_output_t *o = &G.outs[G.nouts++];
        memset(o, 0, sizeof *o);
        snprintf(o->id, sizeof o->id, "bt:%s", d->addr);
        snprintf(o->label, sizeof o->label, "Bluetooth: %s", d->name[0] ? d->name : d->addr);
        if (G.phone) {
            str_copy(o->pcm[0], sizeof o->pcm[0], "bspbt");
            continue;
        }
        snprintf(o->pcm[0], sizeof o->pcm[0], "bluealsa:DEV=%s,PROFILE=a2dp", d->addr);
        snprintf(o->pcm[1], sizeof o->pcm[1], "bluealsa:DEV=%s", d->addr);
    }
}

static const audio_output_t *find_output(const char *id)
{
    for (int i = 0; i < G.nouts; i++)
        if (!strcmp(G.outs[i].id, id))
            return &G.outs[i];
    return NULL;
}

/* applies the saved output; falls back to the system default while the saved
 * one (e.g. Bluetooth headphones) is not connected */
static void apply_output(void)
{
    list_outputs();
    const audio_output_t *o = find_output(G.set.output);
    if (!o)
        o = find_output("default");
    audio_set_output(o);
}

static void select_output(int idx)
{
    if (idx < 0 || idx >= G.nouts)
        return;
    str_copy(G.set.output, sizeof G.set.output, G.outs[idx].id);
    audio_set_output(&G.outs[idx]);
    toast("Audio output: %s", G.outs[idx].label);
    mark_settings();
}

static void cycle_output(void)
{
    list_outputs();
    int cur = -1;
    for (int i = 0; i < G.nouts; i++)
        if (!strcmp(G.outs[i].id, G.set.output))
            cur = i;
    select_output((cur + 1) % MAX(G.nouts, 1));
}

/* ---------------- library view ---------------- */

static int cmp_track(const void *a, const void *b)
{
    return natcmp((*(track_t *const *)a)->path, (*(track_t *const *)b)->path);
}

static int vid_find(const char *path)
{
    for (int i = 0; i < G.vidn; i++)
        if (!strcmp(G.vidv[i]->path, path))
            return i;
    return -1;
}

/* the videos shown for the selected chip (All, a folder, Continue watching) */
static void vfilter_rebuild(void)
{
    list_t *l = &G.lists[V_VIDEOS];
    int selv = l->sel >= 0 && l->sel < G.vfn ? G.vf[l->sel] : -1;
    G.vf = xrealloc(G.vf, (size_t)(G.vidn + 1) * sizeof *G.vf);
    G.vfn = 0;
    if (G.vchip < 0 || G.vchip > G.nchips + 1)
        G.vchip = 0;
    if (G.vchip == G.nchips + 1) { /* Continue watching: most recent first */
        for (int k = 0; k < vpos_count() && G.vfn < G.vidn; k++) {
            int i = vid_find(vpos_path(k));
            if (i >= 0)
                G.vf[G.vfn++] = i;
        }
    } else {
        for (int i = 0; i < G.vidn; i++)
            if (G.vchip == 0 || !strcmp(G.vtop[i], G.chips[G.vchip - 1]))
                G.vf[G.vfn++] = i;
    }
    l->sel = 0;
    for (int k = 0; k < G.vfn; k++)
        if (G.vf[k] == selv)
            l->sel = k;
    if (l->top >= G.vfn)
        l->top = 0;
    G.vpos_seen = vpos_serial();
    G.dirty |= DIRTY_FULL;
}

typedef struct {
    const char *name;
    int n;
} chipcount_t;

static int cmp_chip_n(const void *a, const void *b)
{
    const chipcount_t *x = a, *y = b;
    return x->n != y->n ? y->n - x->n : natcmp(x->name, y->name);
}

static int cmp_chip_name(const void *a, const void *b)
{
    return natcmp(((const chipcount_t *)a)->name, ((const chipcount_t *)b)->name);
}

static void libview_rebuild(void)
{
    list_t *l = &G.lists[V_LIBRARY];
    char *selpath = (l->sel >= 0 && l->sel < G.libn) ? xstrdup(G.libv[l->sel]->path) : NULL;
    char *chipname = G.vchip > 0 && G.vchip <= G.nchips ? xstrdup(G.chips[G.vchip - 1]) : NULL;
    int chip_cont = G.vchip > 0 && G.vchip == G.nchips + 1;
    for (int i = 0; i < G.vidn; i++)
        free(G.vtop[i]);
    lib_lock();
    G.libv = xrealloc(G.libv, (size_t)(L.ntracks + 1) * sizeof *G.libv);
    G.vidv = xrealloc(G.vidv, (size_t)(L.ntracks + 1) * sizeof *G.vidv);
    G.libn = G.vidn = 0;
    for (int i = 0; i < L.ntracks; i++) {
        track_t *t = L.tracks[i];
        if (t->is_video)
            G.vidv[G.vidn++] = t;
        else
            G.libv[G.libn++] = t;
    }
    G.lib_gen_seen = L.gen;
    G.libv_gen++;
    qsort(G.vidv, (size_t)G.vidn, sizeof *G.vidv, cmp_track);
    /* top-level folder of each video on its drive: the folder chips */
    G.vtop = xrealloc(G.vtop, (size_t)(G.vidn + 1) * sizeof *G.vtop);
    for (int i = 0; i < G.vidn; i++) {
        const track_t *t = G.vidv[i];
        const char *rel = NULL;
        for (int k = 0; k < MAX_VOLUMES && !rel; k++)
            if (L.vols[k].used && L.vols[k].uid == t->vol && path_is_under(t->path, L.vols[k].mnt))
                rel = t->path + strlen(L.vols[k].mnt);
        while (rel && *rel == '/')
            rel++;
        const char *slash = rel ? strchr(rel, '/') : NULL;
        G.vtop[i] = slash ? strndup(rel, (size_t)(slash - rel)) : xstrdup("");
    }
    lib_unlock();
    qsort(G.libv, (size_t)G.libn, sizeof *G.libv, cmp_track);
    if (selpath) {
        for (int i = 0; i < G.libn; i++)
            if (!strcmp(G.libv[i]->path, selpath)) {
                l->sel = i;
                break;
            }
        free(selpath);
    }

    /* chips: the 10 folders with the most videos, by name */
    chipcount_t cc[64];
    int ncc = 0;
    for (int i = 0; i < G.vidn; i++) {
        if (!G.vtop[i][0])
            continue;
        int k;
        for (k = 0; k < ncc; k++)
            if (!strcmp(cc[k].name, G.vtop[i]))
                break;
        if (k < ncc)
            cc[k].n++;
        else if (ncc < (int)ARRAY_LEN(cc))
            cc[ncc++] = (chipcount_t){ G.vtop[i], 1 };
    }
    qsort(cc, (size_t)ncc, sizeof cc[0], cmp_chip_n);
    ncc = MIN(ncc, 10);
    qsort(cc, (size_t)ncc, sizeof cc[0], cmp_chip_name);
    if (ncc == 1 && cc[0].n == G.vidn) /* one folder holds everything: All says it */
        ncc = 0;
    for (int i = 0; i < G.nchips; i++)
        free(G.chips[i]);
    G.nchips = ncc;
    for (int i = 0; i < ncc; i++)
        G.chips[i] = xstrdup(cc[i].name);
    G.vchip = 0;
    if (chip_cont)
        G.vchip = G.nchips + 1;
    for (int i = 0; chipname && i < G.nchips; i++)
        if (!strcmp(G.chips[i], chipname))
            G.vchip = i + 1;
    free(chipname);
    vfilter_rebuild();
    if (G.vp.upnext >= 0) /* the countdown keeps pointing at the same video */
        G.vp.upnext = vid_find(G.vp.pending);
    last_lib_rebuild = now_ms();
    G.dirty |= DIRTY_FULL;
}

/* ---------------- folders ---------------- */

static void fe_clear(void)
{
    for (int i = 0; i < G.fen; i++) {
        free(G.fe[i].name);
        free(G.fe[i].path);
    }
    free(G.fe);
    G.fe = NULL;
    G.fen = 0;
}

static void fe_push(const char *name, const char *path, int kind, int *cap)
{
    if (G.fen == *cap) {
        *cap = *cap ? *cap * 2 : 64;
        G.fe = xrealloc(G.fe, (size_t)*cap * sizeof *G.fe);
    }
    G.fe[G.fen].name = xstrdup(name);
    G.fe[G.fen].path = xstrdup(path);
    G.fe[G.fen].kind = kind;
    G.fen++;
}

static int cmp_fe(const void *a, const void *b)
{
    const fentry_t *x = a, *y = b;
    int dx = x->kind == FE_DIR, dy = y->kind == FE_DIR;
    if (dx != dy)
        return dy - dx;
    return natcmp(x->name, y->name);
}

static void folder_open(const char *dir, const char *select_name)
{
    char *d = dir ? xstrdup(dir) : NULL;
    fe_clear();
    free(G.cwd);
    G.cwd = d;
    int cap = 0;
    if (!d) {
        lib_lock();
        for (int i = 0; i < MAX_VOLUMES; i++)
            if (L.vols[i].used)
                fe_push(L.vols[i].name, L.vols[i].mnt, FE_VOLUME, &cap);
        lib_unlock();
    } else {
        DIR *dp = opendir(d);
        if (dp) {
            struct dirent *de;
            while ((de = readdir(dp))) {
                const char *n = de->d_name;
                if (n[0] == '.')
                    continue;
                char *full = xasprintf("%s/%s", d, n);
                struct stat st;
                if (stat(full, &st) == 0) {
                    if (S_ISDIR(st.st_mode)) {
                        if (strcmp(n, "System Volume Information") && strcmp(n, "$RECYCLE.BIN") &&
                            strcmp(n, "lost+found"))
                            fe_push(n, full, FE_DIR, &cap);
                    } else if (S_ISREG(st.st_mode) && is_audio_file(n)) {
                        fe_push(n, full, FE_AUDIO, &cap);
                    } else if (S_ISREG(st.st_mode) && is_playlist_file(n)) {
                        fe_push(n, full, FE_PLAYLIST, &cap);
                    }
                }
                free(full);
            }
            closedir(dp);
        }
        qsort(G.fe, (size_t)G.fen, sizeof *G.fe, cmp_fe);
    }
    list_t *l = &G.lists[V_FOLDERS];
    l->sel = l->top = 0;
    if (select_name)
        for (int i = 0; i < G.fen; i++)
            if (!strcmp(G.fe[i].name, select_name))
                l->sel = i;
    G.dirty |= DIRTY_FULL;
}

static void folder_up(void)
{
    if (!G.cwd)
        return;
    char vname[128] = "";
    int is_root = 0;
    lib_lock();
    for (int i = 0; i < MAX_VOLUMES; i++)
        if (L.vols[i].used && !strcmp(L.vols[i].mnt, G.cwd)) {
            is_root = 1;
            str_copy(vname, sizeof vname, L.vols[i].name);
        }
    lib_unlock();
    if (is_root || !path_on_volume(G.cwd)) {
        folder_open(NULL, vname);
        return;
    }
    char *child = xstrdup(path_basename(G.cwd));
    char *parent = path_dirname_dup(G.cwd);
    folder_open(parent, child);
    free(parent);
    free(child);
}

/* ---------------- playlists (M3U) ---------------- */

static int m3u_load(const char *file, int append)
{
    FILE *f = fopen(file, "r");
    if (!f)
        return -1;
    char *dir = path_dirname_dup(file);
    if (!append)
        queue_clear();
    char line[4200], title[512] = "";
    int dur = 0, n = 0, first = 1;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *p = line;
        if (first && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
            p += 3;
        first = 0;
        if (!*p)
            continue;
        if (!strncmp(p, "#EXTINF:", 8)) {
            dur = atoi(p + 8);
            char *c = strchr(p, ',');
            str_copy(title, sizeof title, c ? c + 1 : "");
            continue;
        }
        if (p[0] == '#')
            continue;
        for (char *c = p; *c; c++)
            if (*c == '\\')
                *c = '/';
        char *full = p[0] == '/' || is_yt(p) ? xstrdup(p) : xasprintf("%s/%s", dir, p);
        char *artist = NULL;
        const char *t = title;
        char *sep = strstr(title, " - ");
        if (sep) {
            artist = strndup(title, (size_t)(sep - title));
            t = sep + 3;
        }
        const track_t *tr = lookup_track(full);
        if (tr && tr->title)
            queue_push(full, tr->title, tr->artist, tr->duration);
        else
            queue_push(full, title[0] ? t : NULL, artist, dur > 0 ? dur : 0);
        free(full);
        free(artist);
        title[0] = 0;
        dur = 0;
        n++;
    }
    fclose(f);
    free(dir);
    return n;
}

static int m3u_save(const char *file)
{
    strbuf_t sb = { 0 };
    sb_printf(&sb, "#EXTM3U\n");
    for (int i = 0; i < G.qn; i++) {
        qitem_t *q = &G.q[i];
        sb_printf(&sb, "#EXTINF:%d,%s%s%s\n%s\n", q->dur > 0 ? q->dur : -1, q->artist ? q->artist : "",
                  q->artist ? " - " : "", q->title ? q->title : "", q->path);
    }
    int r = write_file_atomic(file, sb.data ? sb.data : "", sb.len);
    sb_free(&sb);
    return r;
}

static int cmp_str(const void *a, const void *b)
{
    return natcmp(*(char *const *)a, *(char *const *)b);
}

static int m3u_count(const char *name)
{
    char *p = xasprintf("%s/%s", G.playlist_dir, name), line[4200];
    FILE *f = fopen(p, "r");
    int n = 0;
    free(p);
    while (f && fgets(line, sizeof line, f))
        n += line[0] != '#' && line[strspn(line, " \r\n\t")] != 0;
    if (f)
        fclose(f);
    return n;
}

static void playlists_reload(void)
{
    for (int i = 0; i < G.pln; i++)
        free(G.pl[i]);
    free(G.pl);
    G.pl = NULL;
    G.pln = 0;
    DIR *d = opendir(G.playlist_dir);
    if (!d)
        return;
    int cap = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.' || !is_playlist_file(de->d_name))
            continue;
        if (G.pln == cap) {
            cap = cap ? cap * 2 : 16;
            G.pl = xrealloc(G.pl, (size_t)cap * sizeof *G.pl);
        }
        G.pl[G.pln++] = xstrdup(de->d_name);
    }
    closedir(d);
    if (G.pln)
        qsort(G.pl, (size_t)G.pln, sizeof *G.pl, cmp_str);
    G.pl_songs = xrealloc(G.pl_songs, (size_t)(G.pln + 1) * sizeof *G.pl_songs);
    for (int i = 0; i < G.pln; i++)
        G.pl_songs[i] = m3u_count(G.pl[i]);
}

/* ---------------- the heart: a playlist of its own ---------------- */

static char fav_path[4096]; /* the song asked for last, and the answer */
static int fav_is;

static char *fav_file(void)
{
    return xasprintf("%s/" FAV_NAME ".m3u", G.playlist_dir);
}

int fav_has(const char *path)
{
    if (!strcmp(path, fav_path))
        return fav_is;
    str_copy(fav_path, sizeof fav_path, path);
    fav_is = 0;
    char *p = fav_file(), line[4200];
    FILE *f = fopen(p, "r");
    free(p);
    while (f && !fav_is && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        fav_is = !strcmp(line, path);
    }
    if (f)
        fclose(f);
    return fav_is;
}

/* puts a song into Favourites, or takes it out */
static void fav_toggle(const char *path, const char *title, const char *artist, int dur)
{
    if (!G.data_ok) {
        toast("Cannot save: settings storage unavailable");
        return;
    }
    int had = fav_has(path);
    char *p = fav_file(), line[4200], info[1100] = "";
    strbuf_t sb = { 0 };
    sb_printf(&sb, "#EXTM3U\n");
    FILE *f = fopen(p, "r");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "#EXTINF:", 8))
            str_copy(info, sizeof info, line);
        else if (line[0] && line[0] != '#') {
            if (strcmp(line, path))
                sb_printf(&sb, "%s%s%s\n", info, info[0] ? "\n" : "", line);
            info[0] = 0;
        }
    }
    if (f)
        fclose(f);
    if (!had)
        sb_printf(&sb, "#EXTINF:%d,%s%s%s\n%s\n", dur > 0 ? dur : -1, artist, artist[0] ? " - " : "", title, path);
    if (write_file_atomic(p, sb.data, sb.len) == 0) {
        toast(had ? "Removed from " FAV_NAME : "Added to " FAV_NAME);
        fav_path[0] = 0;
        playlists_reload();
    } else
        toast("Could not save the playlist");
    sb_free(&sb);
    free(p);
}

static void playlist_save_queue(void)
{
    if (!G.qn) {
        toast("The queue is empty");
        return;
    }
    if (!G.data_ok) {
        toast("Cannot save: settings storage unavailable");
        return;
    }
    char path[700];
    int n;
    for (n = 1; n < 10000; n++) {
        snprintf(path, sizeof path, "%s/Playlist %d.m3u", G.playlist_dir, n);
        if (access(path, F_OK) != 0)
            break;
    }
    if (m3u_save(path) == 0) {
        toast("Saved queue as \xE2\x80\x9CPlaylist %d\xE2\x80\x9D", n);
        playlists_reload();
    } else {
        toast("Could not save the playlist");
    }
}

/* ---------------- persistence ---------------- */

static void capture_position(void)
{
    audio_get_status(&G.as);
    if (G.as.path[0] && !G.as.live && !G.as.video && (G.as.state == AS_PLAYING || G.as.state == AS_PAUSED)) {
        str_copy(G.set.resume_path, sizeof G.set.resume_path, G.as.path);
        G.set.resume_pos = G.as.pos;
        G.set.resume_playing = G.as.state == AS_PLAYING;
        G.set.queue_index = cur_qi();
    }
}

static void save_state_now(void)
{
    capture_position();
    if (!G.data_ok)
        return;
    if (G.queue_due) {
        if (m3u_save(G.queue_file) < 0)
            LOG("main: cannot save queue: %s", strerror(errno));
        G.queue_due = 0;
    }
    if (settings_save(&G.set, G.settings_file) < 0)
        LOG("main: cannot save settings: %s", strerror(errno));
    G.settings_due = 0;
    G.last_pos_save = now_ms();
}

/* ---------------- videos ----------------
 * A video takes over the whole screen. The music is paused when it starts and
 * stays paused afterwards (restored at the same position). */

static char board[32]; /* "rpi3b", "opi5plus", "h96maxplus", "ubislate7dcstar", "gti9082", "" = desktop */
static void open_dialog(int d, const char *arg);

static void read_board(void)
{
    FILE *f = fopen("/etc/bsplayer-board", "r");
    if (f) {
        if (fgets(board, sizeof board, f))
            board[strcspn(board, "\r\n \t")] = 0;
        fclose(f);
    }
    if (getenv("TINYMUSIC_BOARD")) /* tests */
        str_copy(board, sizeof board, getenv("TINYMUSIC_BOARD"));
    G.box = !strcmp(board, "h96maxplus");
    G.phone = !strcmp(board, "gti9082");
    G.no_aa = G.phone || !strcmp(board, "ubislate7dcstar");
}

static void video_screen(int *w, int *h)
{
    surface_t *s = gfx_surface();
    *w = s ? s->w : 1280;
    *h = s ? s->h : 720;
}

static void vpos_mark(void)
{
    if (!G.vpos_due)
        G.vpos_due = now_ms() + 2000;
}

static void video_show_controls(int ms)
{
    G.vp.controls = 1;
    G.vp.controls_until = now_ms() + ms;
    G.dirty |= DIRTY_FULL;
}

static void video_bubble(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void video_bubble(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(G.vp.bubble, sizeof G.vp.bubble, fmt, ap);
    va_end(ap);
    G.vp.bubble_until = now_ms() + 1200;
    G.dirty |= DIRTY_FULL;
}

/* extra audio delay: Bluetooth speakers play late, the picture waits for them */
static void video_apply_delay(void)
{
    int ms = G.vp.delay_ms;
    if (ms < 0)
        ms = str_starts_with(G.set.output, "bt:") ? 150 : 0;
    video_set_delay(ms / 1000.0);
}

static const char *codec_label(const char *c)
{
    static const char *const map[][2] = { { "h264", "H.264" },       { "hevc", "HEVC" },  { "vp9", "VP9" },
                                          { "vp8", "VP8" },          { "av1", "AV1" },    { "mpeg4", "MPEG-4" },
                                          { "mpeg2video", "MPEG-2" }, { "mpeg1video", "MPEG-1" },
                                          { "msmpeg4v3", "DivX 3" } };
    for (size_t i = 0; i < ARRAY_LEN(map); i++)
        if (!strcmp(c, map[i][0]))
            return map[i][1];
    return c;
}

/* "Too demanding": the video will probably stutter on this board */
static int video_too_heavy(const track_t *t, char *why, size_t n)
{
    int lo = MIN(t->width, t->height), hi = MAX(t->width, t->height);
    if (lo <= 0)
        return 0;
    const char *c = t->vcodec, *cl = codec_label(t->vcodec);
    char res[16];
    snprintf(res, sizeof res, "%dp", lo);
    /* four Cortex-A53 cores: the Raspberry Pi 3B (H.264 in hardware) and
     * the RK3328 TV boxes (H.264, HEVC, VP9, VP8 and MPEG-2 in hardware where
     * the kernel's decoders run, otherwise everything in software) */
    int box = !strcmp(board, "h96maxplus");
    if (!strcmp(board, "rpi3b") || box) {
        int hw = G.set.v_hw && video_hw_h264_available();
        int st = G.set.v_hw && video_hw_stateless() &&
                 (!strcmp(c, "h264") || !strcmp(c, "hevc") || !strcmp(c, "vp9") || !strcmp(c, "vp8") ||
                  !strcmp(c, "mpeg2video"));
        int heavy;
        if (lo > 1088 || hi > 1920)
            heavy = 1;
        else if (st)
            heavy = 0;
        else if (!strcmp(c, "h264"))
            heavy = hw ? (lo > 720 && t->fps > 31) : lo > 720;
        else if (!strcmp(c, "hevc") || !strcmp(c, "av1"))
            heavy = lo > 720;
        else if (!strcmp(c, "vp9"))
            heavy = lo > 480;
        else
            heavy = lo > 720;
        if (heavy)
            snprintf(why, n, "This %s %s video is more than the %s can decode smoothly. It may stutter.", res, cl,
                     box ? "TV box" : "Raspberry Pi 3B");
        return heavy;
    }
    if (!strcmp(board, "opi5plus") && (lo > 1440 || hi > 2560)) {
        snprintf(why, n, "This %s %s video is decoded without hardware help and may stutter.", res, cl);
        return 1;
    }
    return 0;
}

static void video_save_pos(void)
{
    vplay_t *v = &G.vp;
    audio_get_status(&G.as);
    if (!v->active || !G.as.video || strcmp(G.as.path, v->path))
        return;
    double pos = G.as.pos, dur = G.as.dur > 0 ? G.as.dur : v->dur;
    if (dur > 0 && pos >= dur * 0.95)
        vpos_remove(v->path); /* watched to the end */
    else if (pos > 30)
        vpos_set(v->path, pos, dur);
    else
        return;
    vpos_mark();
}

/* highest YouTube picture: the setting, else what the board plays smoothly */
static int yt_quality(void)
{
    if (G.set.yt_maxh > 0)
        return G.set.yt_maxh;
    if (!strcmp(board, "opi5plus") || !board[0])
        return 1080;
    if (G.phone)
        return 480; /* as many rows as its screen has */
    return G.set.v_hw && video_hw_h264_available() ? 720 : 480;
}

/* a YouTube search result (title etc.) for an id, 0 = not found */
static int yt_find(const char *id, yt_item_t *out)
{
    int found = 0;
    yt_lock();
    for (int k = 0; k < YT_KINDS && !found; k++)
        for (int i = 0; i < YT.res[k].n && !found; i++)
            if (!strcmp(YT.res[k].v[i].id, id)) {
                *out = YT.res[k].v[i];
                found = 1;
            }
    yt_unlock();
    return found;
}

static void video_start(const char *path, double pos)
{
    vplay_t *v = &G.vp;
    audio_get_status(&G.as);
    if (!v->active) {
        v->had_music = 0;
        if (G.as.live == LIVE_BT && G.as.state != AS_STOPPED) {
            bt_player("Pause"); /* the phone keeps its place */
        } else if (G.as.path[0] && !G.as.video &&
                   (G.as.state == AS_PLAYING || G.as.state == AS_PAUSED || G.as.state == AS_LOADING)) {
            capture_position();
            v->had_music = 1;
            str_copy(v->music_path, sizeof v->music_path, G.as.path);
            v->music_pos = G.as.pos;
            G.set.resume_pos = G.as.pos;
            G.set.resume_playing = 0; /* stays paused afterwards */
            mark_settings();
        }
    } else {
        video_save_pos();
    }
    const track_t *t = NULL;
    int vi = vid_find(path);
    if (vi >= 0)
        t = G.vidv[vi];
    str_copy(v->path, sizeof v->path, path);
    char ytid[16];
    yt_item_t yi;
    int from_yt = yt_path_id(path, ytid, sizeof ytid, NULL);
    if (from_yt && yt_find(ytid, &yi))
        str_copy(v->title, sizeof v->title, yi.title);
    else if (from_yt)
        str_copy(v->title, sizeof v->title, "YouTube");
    else if (t && t->title)
        str_copy(v->title, sizeof v->title, t->title);
    else {
        char *tt = title_from_filename(path);
        str_copy(v->title, sizeof v->title, tt);
        free(tt);
    }
    v->active = 1;
    v->ended = 0;
    v->upnext = -1;
    v->sheet = 0;
    v->sheet_sel = 0;
    v->bubble[0] = 0;
    v->dur = t ? t->duration : from_yt && yt_find(ytid, &yi) ? yi.dur : 0;
    v->from_view = from_yt ? V_YOUTUBE : V_VIDEOS;
    v->fit = CLAMP(G.set.v_fit, 0, VFIT_COUNT - 1);
    v->delay_ms = G.set.v_delay_ms;
    v->astream = -1;
    v->last_save = now_ms();
    memset(&v->tracks, 0, sizeof v->tracks);
    v->tracks.cur_audio = v->tracks.cur_sub = -1;

    /* subtitles: Off, the .srt files next to the video, then the file's own */
    sub_clear();
    char paths[8][1024], labels[8][48];
    int nf = from_yt ? 0 : sub_find_files(path, paths, labels, 8);
    v->nsubch = 1;
    str_copy(v->subch_label[0], sizeof v->subch_label[0], "Off");
    v->subch_src[0] = v->subch_stream[0] = -1;
    for (int k = 0; k < nf && v->nsubch < SUBCH_MAX; k++) {
        if (sub_load_srt(paths[k], SUB_SRC_FILE + k) <= 0)
            continue;
        int c = v->nsubch++;
        str_copy(v->subch_label[c], sizeof v->subch_label[c], labels[k]);
        v->subch_src[c] = SUB_SRC_FILE + k;
        v->subch_stream[c] = -1;
    }
    v->subch = 0;
    v->sstream = -1;
    if (G.set.v_subs) {
        if (v->nsubch > 1)
            v->subch = 1;
        else
            v->sstream = -2; /* the file's default subtitles, if it has any */
    }

    int sw, sh;
    gfx_set_turn(G.set.v_turn);
    video_screen(&sw, &sh);
    video_set_screen(sw, sh, v->fit);
    video_set_planes(!gfx_turn()); /* the display scales the picture, where it can */
    video_apply_delay();
    video_opts_t o = { -1, v->sstream, G.set.v_hw, yt_quality() };
    audio_take_events(); /* not yet handled events of what played before are not the video's */
    audio_play_video(path, pos, 0, &o);
    audio_get_status(&G.as);
    lib_pause_thumbs(1);
    reset_art();
    video_show_controls(3000);
    if (pos > 0) {
        char ts[32];
        fmt_time(ts, sizeof ts, pos);
        video_bubble("From %s", ts);
    }
    LOG("video: %s from %.1f s", path, pos);
}

/* checks: 1 = warn about too demanding videos, 2 = ask before resuming */
static void video_open(const char *path, int checks)
{
    int vi = vid_find(path);
    const track_t *t = vi >= 0 ? G.vidv[vi] : NULL;
    char why[300];
    if ((checks & 1) && t && video_too_heavy(t, why, sizeof why)) {
        str_copy(G.vp.pending, sizeof G.vp.pending, path);
        open_dialog(DLG_HEAVY, why);
        return;
    }
    double dur = 0, pos = vpos_get(path, &dur);
    if (dur <= 0 && t)
        dur = t->duration;
    if (pos > 60 && (dur <= 0 || pos < dur * 0.95)) {
        if (G.set.v_resume == VRESUME_RESTART) {
            pos = 0;
        } else if (G.set.v_resume == VRESUME_ASK && (checks & 2)) {
            str_copy(G.vp.pending, sizeof G.vp.pending, path);
            G.vp.pending_pos = pos;
            open_dialog(DLG_RESUME, t ? track_title(t) : path_basename(path));
            return;
        }
        pos = MAX(0, pos - 3); /* a little context */
    } else {
        pos = 0;
    }
    video_start(path, pos);
}

static void video_exit(void)
{
    vplay_t *v = &G.vp;
    if (!v->active)
        return;
    video_save_pos();
    v->active = 0;
    gfx_set_turn(0);
    v->sheet = 0;
    v->upnext = -1;
    audio_stop();
    sub_clear();
    lib_pause_thumbs(0);
    if (v->had_music && (is_yt(v->music_path) || (path_on_volume(v->music_path) && access(v->music_path, R_OK) == 0))) {
        audio_play(v->music_path, v->music_pos, 1);
        reset_art();
    }
    v->had_music = 0;
    if (G.data_ok && G.vpos_due) {
        vpos_save();
        G.vpos_due = 0;
    }
    if (v->from_view == V_YOUTUBE) {
        G.view = V_YOUTUBE;
        G.dirty |= DIRTY_FULL;
        return;
    }
    vfilter_rebuild();
    for (int k = 0; k < G.vfn; k++) /* keep the video just watched selected */
        if (!strcmp(G.vidv[G.vf[k]]->path, v->path))
            G.lists[V_VIDEOS].sel = k;
    G.lists[V_VIDEOS].free_scroll = 0;
    G.view = V_VIDEOS;
    G.dirty |= DIRTY_FULL;
}

/* the video before/after the current one in the same folder, -1 = none */
static int video_neighbor(int dir)
{
    int i = vid_find(G.vp.path);
    if (i < 0)
        return -1;
    int j = i + dir;
    if (j < 0 || j >= G.vidn)
        return -1;
    char *a = path_dirname_dup(G.vidv[i]->path), *b = path_dirname_dup(G.vidv[j]->path);
    int same = !strcmp(a, b);
    free(a);
    free(b);
    return same ? j : -1;
}

static void video_skip(int dir)
{
    int j = video_neighbor(dir);
    if (j < 0) {
        video_bubble(dir > 0 ? "Last video in this folder" : "First video in this folder");
        return;
    }
    char *p = xstrdup(G.vidv[j]->path);
    video_open(p, 0);
    free(p);
}

static void video_ended(void)
{
    vplay_t *v = &G.vp;
    vpos_remove(v->path);
    vpos_mark();
    v->ended = 1;
    int j = G.set.v_next ? video_neighbor(1) : -1;
    if (j < 0) {
        video_exit();
        return;
    }
    v->upnext = j;
    str_copy(v->pending, sizeof v->pending, G.vidv[j]->path);
    v->upnext_at = now_ms() + 5000;
    v->sheet = 0;
    v->controls = 1;
    G.dirty |= DIRTY_FULL;
}

static void video_upnext_go(int play)
{
    vplay_t *v = &G.vp;
    if (v->upnext < 0)
        return;
    v->upnext = -1;
    if (play) {
        char *p = xstrdup(v->pending);
        video_open(p, 0);
        free(p);
    } else {
        video_exit();
    }
}

static void video_toggle_pause(void)
{
    audio_get_status(&G.as);
    if (G.vp.ended)
        return;
    int pause = G.as.state == AS_PLAYING || G.as.state == AS_LOADING;
    audio_set_paused(pause);
    video_show_controls(pause ? 0 : 2500);
}

static void video_seek_rel(double d)
{
    audio_get_status(&G.as);
    if (G.vp.ended || (G.as.state != AS_PLAYING && G.as.state != AS_PAUSED))
        return;
    double dur = G.as.dur > 0 ? G.as.dur : G.vp.dur;
    double to = G.as.pos + d;
    if (dur > 0)
        to = MIN(to, dur - 1);
    to = MAX(to, 0);
    audio_seek(to);
    char ts[32];
    fmt_time(ts, sizeof ts, to);
    video_bubble("%s%d s  \xC2\xB7  %s", d < 0 ? "\xE2\x88\x92" : "+", (int)fabs(d), ts);
}

/* the decoder reads other streams: reopen at the same position */
static void video_restart(void)
{
    vplay_t *v = &G.vp;
    audio_get_status(&G.as);
    int paused = G.as.state == AS_PAUSED;
    double pos = G.as.pos;
    video_opts_t o = { v->astream, v->sstream, G.set.v_hw, yt_quality() };
    audio_play_video(v->path, pos, paused, &o);
}

static void video_set_audio(int k)
{
    vplay_t *v = &G.vp;
    if (k < 0 || k >= v->tracks.n_audio)
        return;
    video_bubble("Audio: %s", v->tracks.audio_lang[k]);
    if (v->tracks.audio_idx[k] == v->tracks.cur_audio)
        return;
    v->astream = v->tracks.audio_idx[k];
    video_restart();
}

static void video_cycle_audio(void)
{
    vplay_t *v = &G.vp;
    if (v->tracks.n_audio < 2) {
        video_bubble(v->tracks.n_audio ? "Only one audio track" : "No sound");
        return;
    }
    int k = 0;
    for (int i = 0; i < v->tracks.n_audio; i++)
        if (v->tracks.audio_idx[i] == v->tracks.cur_audio)
            k = i;
    video_set_audio((k + 1) % v->tracks.n_audio);
}

static void video_set_sub(int c)
{
    vplay_t *v = &G.vp;
    if (c < 0 || c >= v->nsubch)
        return;
    v->subch = c;
    video_bubble("Subtitles: %s", v->subch_label[c]);
    int st = v->subch_stream[c];
    if (st >= 0 && st != v->tracks.cur_sub) { /* the decoder reads this stream from now on */
        v->sstream = st;
        video_restart();
    }
    G.dirty |= DIRTY_FULL;
}

static void video_set_fit(int f)
{
    static const char *const names[VFIT_COUNT] = { "Fit", "Fill", "Stretch" };
    int sw, sh;
    G.vp.fit = (f % VFIT_COUNT + VFIT_COUNT) % VFIT_COUNT;
    video_screen(&sw, &sh);
    video_set_screen(sw, sh, G.vp.fit);
    video_bubble("%s", names[G.vp.fit]);
}

/* the whole video screen on its side, with its buttons; -1 = the next way */
static void video_set_turn(int deg)
{
    if (deg < 0) /* upside down is only in the Options */
        deg = G.set.v_turn == 0 ? 90 : G.set.v_turn == 90 ? 270 : 0;
    int sw, sh;
    G.set.v_turn = deg;
    mark_settings();
    gfx_set_turn(deg);
    video_screen(&sw, &sh);
    video_set_screen(sw, sh, G.vp.fit);
    video_set_planes(!gfx_turn());
    G.mouse_x = sw / 2, G.mouse_y = sh / 2;
    if (G.vp.controls)
        video_show_controls(3000);
    video_bubble("%s", deg == 90 ? "Turned right" : deg == 270 ? "Turned left" : deg ? "Upside down" : "Not turned");
}

static void video_set_delay_ms(int ms)
{
    G.vp.delay_ms = ms < 0 ? -1 : CLAMP(ms, 0, 500);
    G.set.v_delay_ms = G.vp.delay_ms; /* a property of the speaker: kept for the next videos */
    mark_settings();
    video_apply_delay();
    if (G.vp.delay_ms < 0)
        video_bubble("Audio delay: auto");
    else
        video_bubble("Audio delay: %d ms", G.vp.delay_ms);
}

static void video_open_sheet(int open)
{
    G.vp.sheet = open;
    G.vp.sheet_sel = 0;
    video_show_controls(open ? 0 : 2500);
}

/* the file's own subtitle streams join the choices once it is open */
static void video_tracks_changed(void)
{
    vplay_t *v = &G.vp;
    audio_get_tracks(&v->tracks);
    audio_get_status(&G.as);
    if (G.as.dur > 0)
        v->dur = G.as.dur;
    int keep = 1;
    while (keep < v->nsubch && v->subch_stream[keep] < 0)
        keep++;
    int cur_stream = v->subch < v->nsubch ? v->subch_stream[v->subch] : -1;
    v->nsubch = keep;
    for (int k = 0; k < v->tracks.n_sub && v->nsubch < SUBCH_MAX; k++) {
        int c = v->nsubch++;
        str_copy(v->subch_label[c], sizeof v->subch_label[c], v->tracks.sub_label[k]);
        v->subch_src[c] = v->tracks.sub_idx[k];
        v->subch_stream[c] = v->tracks.sub_idx[k];
        if (cur_stream == v->tracks.sub_idx[k])
            v->subch = c;
    }
    if (v->subch >= v->nsubch)
        v->subch = 0;
    /* subtitles on by default and no .srt file: show the stream the decoder picked */
    if (v->sstream == -2 && v->subch == 0 && v->tracks.cur_sub >= 0)
        for (int c = keep; c < v->nsubch; c++)
            if (v->subch_stream[c] == v->tracks.cur_sub)
                v->subch = c;
    if (v->sstream == -2)
        v->sstream = v->tracks.cur_sub;
    G.dirty |= DIRTY_FULL;
}

static void video_action(int action, int arg)
{
    switch (action) {
    case A_V_BACK: video_exit(); break;
    case A_V_PLAY: video_toggle_pause(); break;
    case A_V_REW: video_seek_rel(-10); break;
    case A_V_FWD: video_seek_rel(30); break;
    case A_V_PREV: video_skip(-1); break;
    case A_V_NEXT: video_skip(1); break;
    case A_V_ATRACK: video_cycle_audio(); break;
    case A_V_SUBS: video_set_sub((G.vp.subch + 1) % MAX(G.vp.nsubch, 1)); break;
    case A_V_OPTIONS: video_open_sheet(!G.vp.sheet); break;
    case A_V_SHEET_AUDIO: video_set_audio(arg); break;
    case A_V_SHEET_SUB: video_set_sub(arg); break;
    case A_V_SHEET_FIT: video_set_fit(arg); break;
    case A_V_TURN: video_set_turn(arg); break;
    case A_V_DELAY: video_set_delay_ms((G.vp.delay_ms < 0 ? 0 : G.vp.delay_ms) + arg * 25); break;
    case A_V_DELAY_AUTO: video_set_delay_ms(-1); break;
    case A_V_SHEET_CLOSE: video_open_sheet(0); break;
    case A_V_UPNEXT: video_upnext_go(arg); break;
    }
    G.dirty |= DIRTY_FULL;
}

static void video_key(int code, int rep)
{
    vplay_t *v = &G.vp;
    if (v->sheet) {
        switch (code) {
        case KEY_UP: v->sheet_sel = MAX(0, v->sheet_sel - 1); G.dirty |= DIRTY_FULL; return;
        case KEY_DOWN: v->sheet_sel = MIN(MAX(v->sheet_n - 1, 0), v->sheet_sel + 1); G.dirty |= DIRTY_FULL; return;
        case KEY_LEFT: case KEY_RIGHT:
            if (v->sheet_sel < v->sheet_n && v->sheet_item[v->sheet_sel].action == A_V_DELAY) {
                video_action(A_V_DELAY, code == KEY_LEFT ? -1 : 1);
                return;
            }
            break;
        case KEY_ENTER: case KEY_KPENTER: case KEY_SPACE:
            if (!rep && v->sheet_sel < v->sheet_n)
                video_action(v->sheet_item[v->sheet_sel].action, v->sheet_item[v->sheet_sel].arg);
            return;
        case KEY_ESC: case KEY_BACKSPACE: case KEY_O: case KEY_TAB:
            if (!rep)
                video_open_sheet(0);
            return;
        }
    }
    if (v->upnext >= 0) {
        if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_SPACE || code == KEY_N || code == KEY_NEXTSONG) {
            if (!rep)
                video_upnext_go(1);
            return;
        }
        if (code == KEY_ESC || code == KEY_BACKSPACE || code == KEY_X || code == KEY_STOPCD) {
            if (!rep)
                video_upnext_go(0);
            return;
        }
    }
    switch (code) {
    case KEY_SPACE: case KEY_PLAYPAUSE: case KEY_PLAYCD: case KEY_PAUSECD:
        if (!rep)
            video_toggle_pause();
        return;
    case KEY_LEFT: case KEY_COMMA: case KEY_LEFTBRACE: case KEY_REWIND: video_seek_rel(-10); break;
    case KEY_RIGHT: case KEY_DOT: case KEY_RIGHTBRACE: case KEY_FASTFORWARD: video_seek_rel(30); break;
    case KEY_UP: case KEY_EQUAL: case KEY_KPPLUS: case KEY_VOLUMEUP: set_volume(G.set.volume + 5); break;
    case KEY_DOWN: case KEY_MINUS: case KEY_KPMINUS: case KEY_VOLUMEDOWN: set_volume(G.set.volume - 5); break;
    case KEY_M: case KEY_MUTE:
        if (!rep)
            toggle_mute();
        break;
    case KEY_P: case KEY_B: case KEY_PREVIOUSSONG:
        if (!rep)
            video_skip(-1);
        return;
    case KEY_N: case KEY_NEXTSONG:
        if (!rep)
            video_skip(1);
        return;
    case KEY_A:
        if (!rep)
            video_cycle_audio();
        break;
    case KEY_S:
        if (!rep)
            video_action(A_V_SUBS, 0);
        break;
    case KEY_F:
        if (!rep)
            video_set_fit(v->fit + 1);
        break;
    case KEY_R:
        if (!rep)
            video_set_turn(-1);
        break;
    case KEY_O: case KEY_TAB:
        if (!rep)
            video_open_sheet(1);
        return;
    case KEY_ENTER: case KEY_KPENTER:
        if (!rep) {
            if (v->controls)
                v->controls_until = 0; /* hidden at the next tick */
            else
                video_show_controls(3000);
        }
        return;
    case KEY_ESC: case KEY_BACKSPACE: case KEY_X: case KEY_STOPCD:
        if (!rep)
            video_exit();
        return;
    default:
        return;
    }
    video_show_controls(2500);
}

/* a tap on the picture: show/hide the controls; double tap left/right seeks */
static void video_tap(int x)
{
    vplay_t *v = &G.vp;
    int sw, sh;
    video_screen(&sw, &sh);
    int zone = x < sw / 3 ? 0 : x >= sw * 2 / 3 ? 2 : 1;
    int64_t now = now_ms();
    if (zone != 1 && zone == v->last_tap_zone && now - v->last_tap < 400) {
        v->controls = v->ctl_before_tap;
        v->controls_until = now + 2500;
        video_seek_rel(zone == 0 ? -10 : 30);
        v->last_tap = now; /* keep tapping to seek further */
        return;
    }
    v->ctl_before_tap = v->controls;
    v->last_tap = now;
    v->last_tap_zone = zone;
    if (v->sheet)
        video_open_sheet(0);
    else if (v->controls)
        v->controls_until = 0;
    else
        video_show_controls(3000);
    G.dirty |= DIRTY_FULL;
}

/* periodic video work; returns the longest wait until it needs to run again */
static int video_tick(int64_t now)
{
    vplay_t *v = &G.vp;
    int t = 1000;
    audio_get_status(&G.as);
    if (v->upnext >= 0) {
        if (now >= v->upnext_at) {
            video_upnext_go(1);
            return 50;
        }
        G.dirty |= DIRTY_FULL; /* the countdown */
        t = 250;
    } else if (v->controls && !v->sheet && G.as.state == AS_PLAYING && now >= v->controls_until) {
        v->controls = 0;
        G.dirty |= DIRTY_FULL;
    }
    if (v->controls && !v->sheet && G.as.state == AS_PLAYING)
        t = (int)MIN((int64_t)t, MAX(v->controls_until - now, 20));
    if (v->bubble[0]) {
        if (now >= v->bubble_until) {
            v->bubble[0] = 0;
            G.dirty |= DIRTY_FULL;
        } else {
            t = (int)MIN((int64_t)t, MAX(v->bubble_until - now, 20));
        }
    }
    if (G.as.state == AS_PLAYING && now - v->last_save > 10000) {
        v->last_save = now;
        video_save_pos();
    }
    return t;
}

/* ---------------- storage hotplug + resume ---------------- */

static void try_resume(void)
{
    if (!G.resume_pending || !G.set.resume_path[0] || G.vp.active)
        return;
    if (!path_on_volume(G.set.resume_path) || access(G.set.resume_path, R_OK) != 0)
        return;
    int qi = -1;
    if (G.set.queue_index >= 0 && G.set.queue_index < G.qn &&
        !strcmp(G.q[G.set.queue_index].path, G.set.resume_path))
        qi = G.set.queue_index;
    for (int i = 0; i < G.qn && qi < 0; i++)
        if (!strcmp(G.q[i].path, G.set.resume_path))
            qi = i;
    if (qi < 0) {
        queue_push_path(G.set.resume_path);
        qi = G.qn - 1;
    }
    if (G.set.shuffle)
        rebuild_order(qi);
    else
        G.opos = qi;
    double pos = G.set.resume_pos > 3 ? G.set.resume_pos - 2 : 0; /* a little context */
    int playing = G.set.resume_playing;
    play_pos(G.opos, pos, !playing);
    char t[32];
    fmt_time(t, sizeof t, pos);
    toast("%s %s at %s", playing ? "Resuming" : "Ready:", G.q[qi].title, t);
}

static void handle_mounts(int force)
{
    char msg[256];
    if (lib_refresh_mounts(msg, sizeof msg) || force) {
        libview_rebuild();
        storage_changed = 1;
        if (msg[0])
            toast("%s", msg);
        if (!G.cwd || !path_on_volume(G.cwd))
            folder_open(NULL, NULL);
        if (G.vp.active && !path_on_volume(G.vp.path)) {
            video_exit();
            toast("Video stopped: storage removed");
        }
        audio_get_status(&G.as);
        if (G.as.path[0] && !G.as.live && G.as.state != AS_STOPPED && G.as.state != AS_ERROR &&
            !path_on_volume(G.as.path)) {
            capture_position();
            G.resume_pending = 1; /* resume when the drive comes back */
            audio_stop();
            toast("Playback stopped: storage removed");
        }
        try_resume();
        games_refresh();
        G.dirty |= DIRTY_FULL;
    }
}

/* ---------------- audio events ---------------- */

static void handle_video_audio(unsigned ev)
{
    if (!G.as.video) /* a late event of the music played before */
        return;
    if (ev & AEV_META)
        video_tracks_changed();
    if ((ev & AEV_TRACK_END) && G.as.state == AS_STOPPED)
        video_ended();
    if (ev & AEV_ERROR) {
        char msg[400];
        if (is_yt(G.vp.path))
            snprintf(msg, sizeof msg, "Cannot play this video: %s", G.as.error);
        else
            snprintf(msg, sizeof msg, "Cannot play %s (%s)", path_basename(G.vp.path), G.as.error);
        video_exit();
        toast("%s", msg);
    }
    if ((ev & AEV_DEVICE) && !G.as.device_ok)
        video_bubble("Audio output unavailable");
    G.dirty |= DIRTY_FULL;
}

static void handle_audio(void)
{
    unsigned ev = audio_take_events();
    audio_get_status(&G.as);
    if (G.vp.active) {
        handle_video_audio(ev);
        return;
    }
    if (G.as.video) /* the video just left: its last events */
        return;
    if (ev & AEV_META) {
        G.fail_count = 0;
        reset_art();
        uint32_t *px;
        int w, h;
        if (audio_take_art(G.as.serial, &px, &w, &h)) {
            G.art = px;
            G.art_w = w;
            G.art_h = h;
        }
        G.art_serial = G.as.serial;
        int qi = cur_qi();
        if (qi >= 0 && !strcmp(G.q[qi].path, G.as.path)) {
            qitem_t *q = &G.q[qi];
            if (G.as.title[0]) {
                free(q->title);
                q->title = xstrdup(G.as.title);
            }
            if (G.as.artist[0]) {
                free(q->artist);
                q->artist = xstrdup(G.as.artist);
            }
            if (G.as.dur > 0)
                q->dur = (int)(G.as.dur + 0.5);
        }
        G.dirty |= DIRTY_FULL;
    }
    if (ev & AEV_LIVE_END) {
        toast(G.as.live == LIVE_AA ? "Android Auto sound stopped" : "Bluetooth stream ended");
        G.dirty |= DIRTY_FULL;
    }
    if ((ev & AEV_ERROR) && G.as.live) {
        if (G.as.live == LIVE_GAME)
            toast("Game sound unavailable (%s)", G.as.error);
        else if (G.as.live == LIVE_AA)
            toast("Android Auto sound unavailable (%s)", G.as.error);
        else
            toast("Could not receive Bluetooth audio (%s)", G.as.error);
        ev &= ~(unsigned)AEV_ERROR;
    }
    if ((ev & AEV_TRACK_END) && G.as.state == AS_STOPPED)
        next_track(NEXT_AUTO);
    if (ev & AEV_ERROR) {
        const char *base = path_basename(G.as.path);
        G.fail_count++;
        if (is_yt(G.as.path)) {
            if (G.fail_count < MIN(G.qn, 3)) {
                toast("YouTube: %s \xE2\x80\x94 skipping", G.as.error);
                next_track(NEXT_SKIP);
            } else {
                toast("YouTube: %s", G.as.error);
                G.fail_count = 0;
            }
        } else if (!path_on_volume(G.as.path)) {
            toast("Storage removed");
        } else if (G.fail_count < MIN(G.qn, 10)) {
            toast("Skipping unplayable file: %s", base);
            next_track(NEXT_SKIP);
        } else {
            toast("Cannot play %s (%s)", base, G.as.error);
            G.fail_count = 0;
        }
    }
    if (ev & AEV_DEVICE) {
        if (!G.as.device_ok && (G.as.state == AS_PLAYING || G.as.state == AS_PAUSED))
            toast("Audio output unavailable \xE2\x80\x94 check the cable or Settings");
        G.dirty |= DIRTY_FULL;
    }
}

/* ---------------- Bluetooth ---------------- */

static int bt_listed(const bt_dev_t *d)
{
    return d->paired || d->connected || d->audio_sink || d->audio_source || strstr(d->icon, "audio") ||
           strstr(d->icon, "phone");
}

static int bt_cmp(const void *a, const void *b)
{
    const bt_dev_t *x = &BT.dev[*(const int *)a], *y = &BT.dev[*(const int *)b];
    if (x->connected != y->connected)
        return y->connected - x->connected;
    if (x->paired != y->paired)
        return y->paired - x->paired;
    if (x->has_rssi != y->has_rssi)
        return y->has_rssi - x->has_rssi;
    if (x->has_rssi && x->rssi != y->rssi)
        return y->rssi - x->rssi;
    return natcmp(x->name[0] ? x->name : x->addr, y->name[0] ? y->name : y->addr);
}

static void bt_rebuild_order(void)
{
    char seladdr[18] = "";
    list_t *l = &G.lists[V_BT];
    if (l->sel >= 0 && l->sel < G.bt_n && G.bt_order[l->sel] < BT.ndev)
        str_copy(seladdr, sizeof seladdr, BT.dev[G.bt_order[l->sel]].addr);
    G.bt_n = 0;
    for (int i = 0; i < BT.ndev; i++)
        if (bt_listed(&BT.dev[i]))
            G.bt_order[G.bt_n++] = i;
    qsort(G.bt_order, (size_t)G.bt_n, sizeof G.bt_order[0], bt_cmp);
    for (int i = 0; i < G.bt_n && seladdr[0]; i++)
        if (!strcmp(BT.dev[G.bt_order[i]].addr, seladdr))
            l->sel = i;
}

static const bt_dev_t *bt_selected(void)
{
    int i = G.lists[V_BT].sel;
    return (i >= 0 && i < G.bt_n && G.bt_order[i] < BT.ndev) ? &BT.dev[G.bt_order[i]] : NULL;
}

static void bt_stream_start(void)
{
    if (G.vp.active)
        video_exit(); /* the phone takes over */
    if (!live_now()) {
        capture_position(); /* the library resumes from here later */
        if (G.set.resume_path[0])
            G.resume_pending = 1;
    }
    char pcm[96];
    snprintf(pcm, sizeof pcm, "bluealsa:DEV=%s,PROFILE=a2dp", BT.stream_addr);
    audio_play_capture(pcm, BT.stream_name, "Bluetooth SBC", LIVE_BT);
    reset_art();
    toast("Playing from %s over Bluetooth", BT.stream_name);
}

static void bt_stream_stop(void)
{
    if (live_now()) {
        audio_stop();
        toast("%s stopped streaming \xE2\x80\x94 press Space to resume your music", BT.stream_name[0] ? BT.stream_name : "The phone");
    }
}

/* ---------------- Android Auto ----------------
 * The phone's screen fills the display; touch and a few keys go to the phone.
 * Its sound (music, navigation voice) plays through the loopback like a
 * Bluetooth stream, and keeps playing after leaving the full screen. */

#define AA_CAPTURE "hw:Loopback,1,0"

static void aa_sound_start(void)
{
    audio_get_status(&G.as);
    if (G.as.live == LIVE_AA && G.as.state != AS_STOPPED && G.as.state != AS_ERROR)
        return;
    if (G.as.live == LIVE_BT && G.as.state != AS_STOPPED) {
        bt_player("Pause"); /* the phone keeps its place */
    } else if (!G.as.live) {
        capture_position(); /* the library resumes from here later */
        if (G.set.resume_path[0])
            G.resume_pending = 1;
    }
    audio_play_capture(AA_CAPTURE, "Android Auto", "Android Auto", LIVE_AA);
    reset_art();
}

/* screen -> picture pixels (the picture is fitted and centred) */
static int aa_map(int sx, int sy, int *x, int *y)
{
    int sw, sh;
    video_screen(&sw, &sh);
    int vw = G.aa.vw, vh = G.aa.vh;
    if (vw <= 0 || vh <= 0)
        return 0;
    double k = MIN((double)sw / vw, (double)sh / vh);
    double dx = (sw - vw * k) / 2, dy = (sh - vh * k) / 2;
    *x = CLAMP((int)((sx - dx) / k), 0, vw - 1);
    *y = CLAMP((int)((sy - dy) / k), 0, vh - 1);
    return sx >= dx && sx < dx + vw * k && sy >= dy && sy < dy + vh * k;
}

static void aa_enter(void)
{
    aa_get_status(&G.aa);
    if (G.aa.state != AA_PROJECTING) {
        G.view = V_AAUTO;
        G.dirty |= DIRTY_FULL;
        return;
    }
    if (G.vp.active)
        video_exit();
    if (G.game_full)
        game_close();
    if (G.dialog)
        G.dialog = DLG_NONE;
    aa_sound_start(); /* before the picture: starting the sound closes any video */
    int sw, sh;
    video_screen(&sw, &sh);
    video_set_screen(sw, sh, VFIT_FIT);
    video_set_planes(1);
    video_live_begin(G.aa.vw, G.aa.vh, G.set.v_hw);
    aa_set_showing(1);
    aa_focus(1);
    G.aa_full = 1;
    G.aa_touching = 0;
    G.osk_want = 0;
    G.view = V_AAUTO;
    lib_pause_thumbs(1);
    G.dirty |= DIRTY_FULL;
    LOG("aa: showing Android Auto (%dx%d)", G.aa.vw, G.aa.vh);
}

static void aa_leave(void)
{
    if (!G.aa_full)
        return;
    if (G.aa_touching) {
        aa_touch(AA_TOUCH_UP, 0, 0);
        G.aa_touching = 0;
    }
    G.aa_full = 0;
    aa_set_showing(0);
    aa_focus(0);
    video_close();
    lib_pause_thumbs(0);
    G.view = V_AAUTO;
    G.dirty |= DIRTY_FULL;
    LOG("aa: back to the player");
}

static void handle_aa(void)
{
    unsigned ev = aa_take_events();
    aa_get_status(&G.aa);
    if (ev & AAE_NATIVE) /* "Exit" in Android Auto */
        aa_leave();
    if (ev & AAE_STATUS) {
        int st = G.aa.state, prev = G.aa_prev_state;
        G.aa_prev_state = st;
        if (st == AA_PROJECTING && prev != AA_PROJECTING) {
            toast("Android Auto: %s connected", G.aa.phone[0] ? G.aa.phone : "phone");
            aa_enter();
        } else if (st != AA_PROJECTING && prev == AA_PROJECTING) {
            aa_leave();
            audio_get_status(&G.as);
            if (G.as.live == LIVE_AA)
                audio_stop();
            toast("Android Auto disconnected");
        } else if (st == AA_CONNECTING && prev != AA_CONNECTING) {
            toast("Android Auto: connecting to %s\xE2\x80\xA6", G.aa.phone[0] ? G.aa.phone : "the phone");
        } else if (st == AA_ERROR && prev != AA_ERROR && G.aa.error[0]) {
            toast("Android Auto: %s", G.aa.error);
        }
        G.dirty |= DIRTY_FULL;
    }
}

/* keys while Android Auto is on the screen */
static void aa_on_key(int code, int val)
{
    int k = 0;
    switch (code) {
    case KEY_BACKSPACE: case KEY_BACK: k = AA_KEY_BACK; break;
    case KEY_ENTER: case KEY_KPENTER: k = AA_KEY_ENTER; break;
    case KEY_HOME: case KEY_H: case KEY_HOMEPAGE: k = AA_KEY_HOME; break;
    case KEY_SPACE: case KEY_PLAYPAUSE: k = AA_KEY_PLAY_PAUSE; break;
    case KEY_N: case KEY_NEXTSONG: k = AA_KEY_NEXT; break;
    case KEY_B: case KEY_PREVIOUSSONG: k = AA_KEY_PREVIOUS; break;
    case KEY_SEARCH: case KEY_S: k = AA_KEY_SEARCH; break;
    }
    if (k) {
        if (val != 2)
            aa_key(k, val != 0);
        return;
    }
    if (val == 0)
        return;
    switch (code) {
    case KEY_ESC: case KEY_F1:
        if (val == 1)
            aa_leave();
        break;
    case KEY_EQUAL: case KEY_KPPLUS: case KEY_VOLUMEUP: case KEY_UP: set_volume(G.set.volume + 5); break;
    case KEY_MINUS: case KEY_KPMINUS: case KEY_VOLUMEDOWN: case KEY_DOWN: set_volume(G.set.volume - 5); break;
    case KEY_M: case KEY_MUTE:
        if (val == 1)
            toggle_mute();
        break;
    }
}

/* pointer while Android Auto is on the screen: a finger or the mouse button
 * is a touch on the phone's screen */
static void aa_pointer(int action)
{
    int x, y;
    int inside = aa_map(G.mouse_x, G.mouse_y, &x, &y);
    if (action == AA_TOUCH_DOWN) {
        if (!inside || G.aa_touching)
            return;
        G.aa_touching = 1;
    } else if (!G.aa_touching) {
        return;
    } else if (action == AA_TOUCH_UP) {
        G.aa_touching = 0;
    }
    aa_touch(action, x, y);
}

/* speakers/headphones: switch to them when they connect, back when they go */
static void bt_sinks_changed(void)
{
    static char prev[BT_MAX_DEV][18];
    static int nprev;
    char now[BT_MAX_DEV][18];
    int nnow = 0;
    for (int i = 0; i < BT.ndev; i++)
        if (BT.dev[i].audio_sink && BT.dev[i].connected)
            str_copy(now[nnow++], 18, BT.dev[i].addr);
    list_outputs();
    for (int i = 0; i < nnow; i++) {
        int known = 0;
        for (int j = 0; j < nprev; j++)
            if (!strcmp(now[i], prev[j]))
                known = 1;
        if (!known) { /* newly connected: play through it */
            char id[32];
            snprintf(id, sizeof id, "bt:%s", now[i]);
            for (int k = 0; k < G.nouts; k++)
                if (!strcmp(G.outs[k].id, id))
                    select_output(k);
        }
    }
    if (str_starts_with(G.set.output, "bt:") && !find_output(G.set.output)) {
        apply_output(); /* falls back to the default output until it reconnects */
        audio_get_status(&G.as);
        if (G.phone && !PHN.ncalls && G.as.state == AS_PLAYING)
            toggle_play(); /* not suddenly out loud */
        toast("Bluetooth audio device disconnected \xE2\x80\x94 using the default output");
    }
    memcpy(prev, now, sizeof now);
    nprev = nnow;
}

static void on_key(int code, int val);
static void bt_switch(void);

static void handle_bt(void)
{
    static int reconnect_tried;
    unsigned ev = bt_take_events();
    if (!ev)
        return;
    if (ev & BTEV_MESSAGE)
        toast("%s", bt_take_message());
    if (ev & BTEV_DEVICES) {
        bt_rebuild_order();
        /* after boot, reconnect the speaker/headphones used last time */
        if (!reconnect_tried && BT.available && BT.powered && str_starts_with(G.set.output, "bt:")) {
            reconnect_tried = 1;
            bt_connect(G.set.output + 3);
        }
    }
    if (ev & BTEV_KEY) {
        int k[ARRAY_LEN(BT.keys)], n = BT.nkeys;
        memcpy(k, BT.keys, sizeof k);
        BT.nkeys = 0;
        for (int i = 0; i < n; i++)
            on_key(k[i], 1), on_key(k[i], 0);
    }
    if (ev & BTEV_SINK_CHANGED)
        bt_sinks_changed();
    if (ev & BTEV_STREAM_START)
        bt_stream_start();
    if (ev & BTEV_STREAM_STOP)
        bt_stream_stop();
    if (ev & BTEV_PROMPT) { /* pairing code / confirmation on screen */
        if (BT.prompt.kind != BT_PROMPT_NONE) {
            G.dialog = DLG_BT_PAIR;
            if (gfx_ready() == 0)
                LOG("main: Bluetooth pairing request but no display: code %s", BT.prompt.code);
        } else if (G.dialog == DLG_BT_PAIR) {
            G.dialog = DLG_NONE;
        }
    }
    G.dirty |= DIRTY_FULL;
}

/* ---------------- start-up and shut-down animation ---------------- */

#define SPLASH_MIN_MS 1400 /* the start-up animation is shown at least this long */
#define SPLASH_FADE_MS 300
static pthread_t splash_th;
static int splash_on;
static volatile int splash_stop;
static int powering; /* the power goes off or the box restarts: nothing is drawn any more */

/* While the player gets ready (sound, library, input devices, Bluetooth:
 * about 2 s on a TV box) its own thread moves the logo. Nothing else draws
 * until splash_end(). */
static void *splash_main(void *arg)
{
    (void)arg;
    int64_t t0 = now_ms(), out0 = 0;
    for (;;) {
        int64_t now = now_ms();
        if (splash_stop && !out0 && now - t0 >= SPLASH_MIN_MS)
            out0 = now;
        double out = out0 ? (double)(now - out0) / SPLASH_FADE_MS : 0;
        ui_render_splash(SPLASH_START, (double)(now - t0) / 1000.0, MIN(out, 1.0));
        if (out >= 1)
            break;
        usleep(25000);
    }
    return NULL;
}

static void splash_begin(void)
{
    if (!G.appliance || !gfx_ready() || getenv("TINYMUSIC_NO_SPLASH"))
        return;
    splash_stop = 0;
    splash_on = pthread_create(&splash_th, NULL, splash_main, NULL) == 0;
}

static void splash_end(void)
{
    if (!splash_on)
        return;
    splash_stop = 1;
    pthread_join(splash_th, NULL);
    splash_on = 0;
}

/* shutting down or restarting: the logo comes to rest and fades to black */
static void splash_leave(int mode, int ms)
{
    if (!gfx_ready() || G.dc_full)
        return;
    if (gfx_vlayer_active())
        ui_render(1); /* back from the video layer */
    gfx_set_cursor(0, 0, 0);
    int64_t t0 = now_ms();
    for (;;) {
        int64_t el = now_ms() - t0;
        double out = el > ms - 450 ? (double)(el - (ms - 450)) / 450.0 : 0;
        ui_render_splash(mode, (double)el / 1000.0, MIN(out, 1.0));
        if (el >= ms)
            break;
        usleep(25000);
    }
}

/* ---------------- power ---------------- */

#define POWER_HOOK "/usr/lib/tinymusic/power"

/* 0 = off, 1 = restart, 2 = restart into Android (the phone) */
static void power_action(int reboot)
{
    save_state_now();
    if (!G.appliance) {
        toast("%s is only available on the appliance (TINYMUSIC_APPLIANCE=1)", reboot ? "Restart" : "Shut down");
        return;
    }
    audio_stop();
    powering = 1;
    splash_leave(reboot ? SPLASH_RESTART : SPLASH_OFF, 2000);
    sync();
    /* a board whose first program is not BusyBox init (the phone: Android's init) brings its own way */
    if (access(POWER_HOOK, X_OK) == 0) {
        if (system(reboot == 2 ? POWER_HOOK " android" : reboot ? POWER_HOOK " reboot" : POWER_HOOK " off") == 0)
            return;
        LOG("main: " POWER_HOOK " failed");
    }
    /* BusyBox init: SIGTERM = reboot, SIGUSR2 = power off */
    kill(1, reboot ? SIGTERM : SIGUSR2);
}

/* ---------------- the phone: updates over the air, Wi-Fi switch ---------------- */

#define SYSUP_TOOL "/usr/lib/tinymusic/sysupdate"
#define SYSUP_STATUS "/run/tinymusic/sysupdate"
#define WIFI_OFF "/data/tinymusic/wifi-off" /* read by usr/lib/tinymusic/network */
static int64_t sysup_next; /* the next look for a new version */
static int sysup_asked;    /* the user wants to know, not only the clock */

static void sysup_init(void)
{
    G.sysup = access(SYSUP_TOOL, X_OK) == 0;
    G.wifi_off = net_wifi_off = access(WIFI_OFF, F_OK) == 0;
    G.sysup_pct = -1;
    sysup_next = now_ms() + 90000;
}

static void sysup_line(const char *line)
{
    const char *text = strchr(line, ' ');
    text = text ? text + 1 : "";
    int was = G.sysup_state, mb = 0;
    G.sysup_pct = -1;
    if (!strncmp(line, "new ", 4) && sscanf(text, "%39s %d", G.sysup_ver, &mb) >= 1) {
        G.sysup_state = SU_NEW;
        G.sysup_mb = (mb + 524288) / 1048576;
        text = "";
    } else if (!strncmp(line, "none", 4)) {
        G.sysup_state = SU_NONE;
    } else if (!strncmp(line, "ok", 2)) {
        G.sysup_state = SU_READY;
        str_copy(G.sysup_ver, sizeof G.sysup_ver, text);
        text = "";
    } else if (!strncmp(line, "err", 3)) {
        G.sysup_state = SU_FAILED;
    } else {
        G.sysup_state = SU_RUNNING;
        if (!strncmp(text, "Downloading ", 12))
            G.sysup_pct = CLAMP(atoi(text + 12), 0, 100);
    }
    if (strcmp(text, G.sysup_text) || was != G.sysup_state) {
        str_copy(G.sysup_text, sizeof G.sysup_text, text);
        G.dirty |= DIRTY_FULL;
    }
}

static void sysup_start(int install)
{
    if (!G.sysup || G.sysup_state == SU_RUNNING)
        return;
    sysup_asked = 1;
    unlink(SYSUP_STATUS);
    if (system(install ? SYSUP_TOOL " install >> /tmp/log/sysupdate.log 2>&1 &" : SYSUP_TOOL " check >> /tmp/log/sysupdate.log 2>&1 &") != 0) {
        sysup_line("err The update program did not start");
        return;
    }
    sysup_line(install ? "run Starting" : "run Looking for a new version");
}

static void sysup_tick(void)
{
    static int64_t last;
    int64_t now = now_ms();
    if (!G.sysup || now - last < 500)
        return;
    last = now;
    if (G.sysup_state == SU_RUNNING) {
        char line[300] = "";
        if (read_small_file(SYSUP_STATUS, line, sizeof line) <= 0)
            return;
        line[strcspn(line, "\r\n")] = 0;
        sysup_line(line);
        if (G.sysup_state == SU_NEW && !sysup_asked)
            toast(TM_PLAYER_NAME " %s is available: Settings, System update", G.sysup_ver);
        if (G.sysup_state == SU_FAILED && !sysup_asked) /* nobody asked: not worth an error */
            G.sysup_state = SU_IDLE;
        if (G.sysup_state == SU_READY)
            toast(TM_PLAYER_NAME " %s is ready: restart to use it", G.sysup_ver);
    } else if (!G.vp.active && now > sysup_next && NET.online && !NET.mobile && G.sysup_state != SU_READY && G.sysup_state != SU_NEW) {
        sysup_next = now + 24 * 3600 * 1000LL;
        sysup_start(0);
        sysup_asked = 0;
    }
}

static void wifi_switch(int on)
{
    G.wifi_off = net_wifi_off = !on;
    if (on)
        unlink(WIFI_OFF);
    else {
        int fd = open(WIFI_OFF, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0)
            toast("Wi-Fi: %s", strerror(errno));
        else
            close(fd);
    }
    G.dirty |= DIRTY_FULL;
}

/* troubleshooting report for a PC: USB drives, MUSIC and boot partitions */
#define DIAG_RESULT "/run/tinymusic/diag-result"
static int64_t diag_waiting; /* when the report was started, 0 = idle */

static void diag_check(void)
{
    if (!diag_waiting)
        return;
    FILE *f = fopen(DIAG_RESULT, "r");
    if (!f) {
        if (now_ms() - diag_waiting > 120000) {
            diag_waiting = 0;
            str_copy(G.diag_status, sizeof G.diag_status, "no result after 2 minutes (see the player log)");
            toast("Diagnostics report: no result after 2 minutes");
            G.dirty |= DIRTY_FULL;
        }
        return;
    }
    char line[300] = "";
    if (fgets(line, sizeof line, f))
        line[strcspn(line, "\r\n")] = 0;
    fclose(f);
    unlink(DIAG_RESULT);
    diag_waiting = 0;
    str_copy(G.diag_status, sizeof G.diag_status, line[0] ? line : "finished");
    toast("%s", G.diag_status);
    G.toast_until = now_ms() + 20000; /* long enough to read; also stays in Settings */
    G.dirty |= DIRTY_FULL;
}

static void save_diagnostics(void)
{
    char touch[400];
    int nt = input_describe(touch, sizeof touch);
    LOG("diag: %d input devices, %d touch: %s", input_device_count(), nt, touch);
    LOG("diag: bluetooth enabled=%d available=%d powered=%d visible=%d pairable=%d agent=%d receiver=%d "
        "devices=%d streaming=%d",
        bt_enabled(), BT.available, BT.powered, BT.discoverable, BT.pairable, BT.agent_ok, BT.receiver_ok, BT.ndev,
        BT.streaming);
    for (int i = 0; i < BT.ndev; i++)
        LOG("diag: bt %s '%s' icon=%s paired=%d trusted=%d connected=%d sink=%d source=%d", BT.dev[i].addr,
            BT.dev[i].name, BT.dev[i].icon, BT.dev[i].paired, BT.dev[i].trusted, BT.dev[i].connected,
            BT.dev[i].audio_sink, BT.dev[i].audio_source);
    if (!G.appliance) {
        toast("Diagnostics report: only on the appliance");
        return;
    }
    if (diag_waiting) {
        toast("The diagnostics report is still being written, please wait");
        return;
    }
    unlink(DIAG_RESULT);
    if (system("/usr/lib/tinymusic/diagnostics >>/tmp/log/diagnostics.log 2>&1 &") != 0) {
        str_copy(G.diag_status, sizeof G.diag_status, "could not start the report script");
        toast("Could not start the diagnostics report");
        return;
    }
    diag_waiting = now_ms();
    str_copy(G.diag_status, sizeof G.diag_status, "recording: tap the touch screen now, then wait");
    toast("Tap the touch screen several times now (10 s), then wait for the result");
    G.toast_until = now_ms() + 10000;
}

/* ---------------- RK3328 TV box: the internal memory ----------------
 * Backup, install and restore are done by /usr/lib/tinymusic/boxtool, which
 * takes minutes; it reports through one line in BOX_STATUS: "run TEXT",
 * "ok TEXT" or "err TEXT". */
#define BOX_STATUS "/run/tinymusic/box-status"
static int64_t box_started;

static void box_ask(int dlg)
{
    if (G.box_state == BOX_RUNNING)
        toast("%s", G.box_status[0] ? G.box_status : "Still working on the internal memory, please wait");
    else
        open_dialog(dlg, NULL);
}

static void box_start(int op)
{
    static const char *const cmd[] = { "backup", "install", "restore" };
    if (!G.appliance) {
        toast("The internal memory is only available on the appliance");
        return;
    }
    if (G.box_state == BOX_RUNNING)
        return;
    save_state_now(); /* install copies the settings as they are now */
    unlink(BOX_STATUS);
    char line[160];
    snprintf(line, sizeof line, "/usr/lib/tinymusic/boxtool %s >>/tmp/log/boxtool.log 2>&1 &", cmd[op - SET_BOX_BACKUP]);
    G.box_op = op;
    G.dirty |= DIRTY_FULL;
    if (system(line) != 0) {
        G.box_state = BOX_FAILED;
        str_copy(G.box_status, sizeof G.box_status, "Could not start the tool");
        toast("%s", G.box_status);
        return;
    }
    G.box_state = BOX_RUNNING;
    box_started = now_ms();
    str_copy(G.box_status, sizeof G.box_status, "Starting");
    toast("Starting\xE2\x80\xA6");
}

static void box_check(void)
{
    static int64_t last;
    int64_t now = now_ms();
    if (G.box_state != BOX_RUNNING || now - last < 500)
        return;
    last = now;
    char line[400] = "";
    if (read_small_file(BOX_STATUS, line, sizeof line) <= 0) {
        if (now - box_started > 20000) {
            G.box_state = BOX_FAILED;
            str_copy(G.box_status, sizeof G.box_status, "No answer from the tool (see /tmp/log/boxtool.log)");
            toast("%s", G.box_status);
            G.dirty |= DIRTY_FULL;
        }
        return;
    }
    line[strcspn(line, "\r\n")] = 0;
    const char *text = strchr(line, ' ');
    text = text ? text + 1 : "";
    int state = !strncmp(line, "ok ", 3) ? BOX_OK : !strncmp(line, "err ", 4) ? BOX_FAILED : BOX_RUNNING;
    if (state == BOX_RUNNING && !strcmp(text, G.box_status)) {
        G.toast_until = MAX(G.toast_until, now + 3000); /* the progress stays on screen */
        return;
    }
    str_copy(G.box_status, sizeof G.box_status, text);
    G.box_state = state;
    toast("%s", text);
    G.toast_until = now + (state == BOX_RUNNING ? 5000 : 60000);
    if (state != BOX_RUNNING)
        unlink(BOX_STATUS);
    G.dirty |= DIRTY_FULL;
}

/* ---------------- RK3328 TV box: "Connect to a computer" ----------------
 * /usr/lib/tinymusic/usbpc makes the USB 2 socket a USB device (network +
 * serial port for a PC) and back; its status line is shown in the row. */
#define USBPC_STATUS "/run/tinymusic/usbpc-status"

static void usbpc_check(void)
{
    static int64_t last;
    int64_t now = now_ms();
    if (!G.box || now - last < 1000)
        return;
    last = now;
    char line[160] = "";
    if (read_small_file(USBPC_STATUS, line, sizeof line) <= 0)
        return;
    line[strcspn(line, "\r\n")] = 0;
    if (strcmp(line, G.usbpc)) {
        str_copy(G.usbpc, sizeof G.usbpc, line);
        if (G.view == V_SETTINGS)
            G.dirty |= DIRTY_FULL;
    }
}

static void usbpc_toggle(void)
{
    if (!G.appliance) {
        toast("Connect to a computer: only on the appliance");
        return;
    }
    /* the switch takes a few seconds: a second press meanwhile is not a new wish
     * (1.14.7: four presses in four seconds started four tools at once) */
    static int64_t pressed;
    if (pressed && now_ms() - pressed < 8000) {
        toast("Still switching the USB 2 socket, please wait");
        return;
    }
    pressed = now_ms();
    int on = G.usbpc[0] && strncmp(G.usbpc, "off", 3) && strncmp(G.usbpc, "failed", 6);
    if (system(on ? "/usr/lib/tinymusic/usbpc off >>/tmp/log/usbpc.log 2>&1 &" : "/usr/lib/tinymusic/usbpc on >>/tmp/log/usbpc.log 2>&1 &") != 0) {
        toast("Could not start the tool");
        return;
    }
    if (on)
        toast("The USB 2 socket is for sticks and controllers again");
    else
        toast("The USB 2 socket now waits for a computer (A-to-A cable). Sticks work in the other socket.");
    G.toast_until = now_ms() + 6000;
}

static void open_dialog(int d, const char *arg)
{
    G.dialog = d;
    str_copy(G.dialog_arg, sizeof G.dialog_arg, arg ? arg : "");
    G.dirty |= DIRTY_FULL;
}

/* ---------------- game pad buttons: the user presses each in turn ---------------- */

#define PADMAP_FIRST_MS 30000 /* waiting for the first button */
#define PADMAP_STEP_MS 8000   /* then: a button the pad does not have is skipped */

static void padmap_open(void)
{
    G.padmap_step = 0;
    G.padmap_have = 0;
    memset(G.padmap_codes, 0, sizeof G.padmap_codes);
    G.padmap_name[0] = 0;
    G.padmap_until = now_ms() + PADMAP_FIRST_MS;
    G.padmap_on = 1;
    input_pad_capture(1);
    open_dialog(DLG_PADMAP, "");
}

static void padmap_finish(void)
{
    int n = 0;
    for (int r = 0; r < PAD_ROLES; r++)
        n += G.padmap_codes[r] != 0;
    G.dialog = DLG_NONE;
    G.dirty |= DIRTY_FULL;
    if (!G.padmap_have || !n) {
        toast("Game controller buttons: nothing changed");
        return;
    }
    input_pad_set_map(G.padmap_vid, G.padmap_pid, G.padmap_name, G.padmap_codes);
    LOG("input: button layout for '%s' %04x:%04x: %d %d %d %d %d %d %d %d", G.padmap_name, G.padmap_vid, G.padmap_pid,
        G.padmap_codes[0], G.padmap_codes[1], G.padmap_codes[2], G.padmap_codes[3], G.padmap_codes[4],
        G.padmap_codes[5], G.padmap_codes[6], G.padmap_codes[7]);
    toast("Buttons saved for %s", G.padmap_name[0] ? G.padmap_name : "this controller");
}

static void padmap_next(void)
{
    if (++G.padmap_step >= PAD_ROLES)
        padmap_finish();
    G.padmap_until = now_ms() + PADMAP_STEP_MS;
    G.dirty |= DIRTY_FULL;
}

/* a button of a pad, as the pad sends it */
static void padmap_button(int code)
{
    int idx = input_pad_last();
    unsigned vid = 0, pid = 0;
    char name[64] = "";
    if (idx < 0 || input_pad_info(idx, name, sizeof name, &vid, &pid, NULL) < 0)
        return;
    if (!G.padmap_have) {
        G.padmap_have = 1;
        G.padmap_vid = vid;
        G.padmap_pid = pid;
        str_copy(G.padmap_name, sizeof G.padmap_name, name);
    } else if (vid != G.padmap_vid || pid != G.padmap_pid) {
        return; /* another pad */
    }
    for (int r = 0; r < G.padmap_step; r++)
        if (G.padmap_codes[r] == code)
            return; /* already given to an earlier button */
    G.padmap_codes[G.padmap_step] = code;
    padmap_next();
}

/* back to what the buttons normally send, for the pad being set up (or the
 * first one connected) */
static void padmap_reset(void)
{
    unsigned vid = G.padmap_vid, pid = G.padmap_pid;
    char name[64];
    str_copy(name, sizeof name, G.padmap_name);
    if (!G.padmap_have && input_pad_info(0, name, sizeof name, &vid, &pid, NULL) < 0) {
        toast("Connect a game controller first");
        return;
    }
    input_pad_set_map(vid, pid, name, NULL);
    toast("Standard buttons for %s", name[0] ? name : "this controller");
}

static void padmap_tick(int64_t now)
{
    if (G.dialog != DLG_PADMAP) {
        if (G.padmap_on) { /* closed, whichever way */
            G.padmap_on = 0;
            input_pad_capture(0);
        }
        return;
    }
    static int64_t shown;
    if (now / 1000 != shown) { /* the countdown */
        shown = now / 1000;
        G.dirty |= DIRTY_FULL;
    }
    if (now < G.padmap_until)
        return;
    if (!G.padmap_have) {
        G.dialog = DLG_NONE;
        G.dirty |= DIRTY_FULL;
        toast("No game controller button was pressed");
    } else {
        padmap_next(); /* the pad has no such button */
    }
}

static void dialog_cancel(void)
{
    int d = G.dialog;
    if (d == DLG_WIFI_PASS)
        memset(G.wifi_pass, 0, sizeof G.wifi_pass);
    if (d == DLG_BT_PAIR)
        bt_prompt_answer(BT.prompt.kind == BT_PROMPT_SHOW); /* Hide keeps a shown code valid */
    G.dialog = DLG_NONE;
    G.dirty |= DIRTY_FULL;
    if (d == DLG_RESUME) { /* "Start over" */
        char *p = xstrdup(G.vp.pending);
        video_start(p, 0);
        free(p);
    }
}

static int droid_confirm(int d);
static void dialog_confirm(void)
{
    int d = G.dialog;
    G.dialog = DLG_NONE;
    G.dirty |= DIRTY_FULL;
    if (droid_confirm(d))
        return;
    switch (d) {
    case DLG_SHUTDOWN: case DLG_POWER: power_action(0); break;
    case DLG_REBOOT: power_action(1); break;
    case DLG_PADMAP: padmap_reset(); break;
    case DLG_BOX_BACKUP: box_start(SET_BOX_BACKUP); break;
    case DLG_BOX_INSTALL: box_start(SET_BOX_INSTALL); break;
    case DLG_BOX_RESTORE: box_start(SET_BOX_RESTORE); break;
    case DLG_DELETE_PLAYLIST: {
        char *p = xasprintf("%s/%s", G.playlist_dir, G.dialog_arg);
        if (unlink(p) == 0)
            toast("Playlist deleted");
        free(p);
        playlists_reload();
        break;
    }
    case DLG_BT_FORGET:
        bt_remove(G.dialog_arg);
        break;
    case DLG_BT_RESET:
        bt_forget_all();
        break;
    case DLG_BT_PAIR:
        bt_prompt_answer(1);
        break;
    case DLG_RESUME: {
        char *p = xstrdup(G.vp.pending);
        video_start(p, MAX(0, G.vp.pending_pos - 3));
        free(p);
        break;
    }
    case DLG_HEAVY: {
        char *p = xstrdup(G.vp.pending);
        video_open(p, 2); /* play anyway (still asks about resuming) */
        free(p);
        break;
    }
    case DLG_WIFI_PASS:
        if (strlen(G.wifi_pass) < 8 && !G.wifi_sae) {
            G.dialog = DLG_WIFI_PASS; /* stays open */
            toast("Wi-Fi passwords have at least 8 characters");
            break;
        }
        if (net_connect(G.wifi_ssid, G.wifi_pass, G.wifi_sae) == 0)
            toast("Connecting to %s\xE2\x80\xA6", G.wifi_ssid);
        else
            toast("Could not use this password for %s", G.wifi_ssid);
        memset(G.wifi_pass, 0, sizeof G.wifi_pass);
        break;
    case DLG_WIFI_FORGET:
        if (net_forget(G.dialog_arg) == 0)
            toast("Forgot %s", G.dialog_arg);
        break;
    case DLG_CLEAR_QUEUE:
        audio_stop();
        queue_clear();
        G.set.resume_path[0] = 0;
        mark_queue();
        toast("Queue cleared");
        break;
    }
}

/* ---------------- view actions ---------------- */

static void set_view(int v)
{
    if (v < 0 || v >= V_COUNT || view_hidden(v))
        return;
    G.view = v;
    if (v == V_PLAYLISTS)
        playlists_reload();
    if (v == V_SETTINGS)
        list_outputs();
    if (v == V_FOLDERS && !G.cwd)
        folder_open(NULL, NULL);
    if (v == V_GAMES && G.games_gen_seen != GL.gen)
        gfilter_rebuild();
    if (v == V_YOUTUBE || v == V_YTMUSIC) {
        int k = v == V_YOUTUBE ? YT_VIDEO : YT_MUSIC;
        yt_start(); /* warm up: yt-dlp takes seconds to load */
        if (!list_count(v))
            G.search_focus[k] = 1;
    }
    if (v == V_NETWORK) {
        net_tick();
        net_scan();
    }
    G.dirty |= DIRTY_FULL;
}

/* ---------------- YouTube ---------------- */

static int yt_kind(int view)
{
    return view == V_YOUTUBE ? YT_VIDEO : view == V_YTMUSIC ? YT_MUSIC : -1;
}

static int yt_item_at(int kind, int i, yt_item_t *out)
{
    int ok = 0;
    yt_lock();
    if (i >= 0 && i < YT.res[kind].n) {
        *out = YT.res[kind].v[i];
        ok = 1;
    }
    yt_unlock();
    return ok;
}

static void yt_submit(int kind)
{
    char *q = G.search[kind];
    while (*q == ' ')
        q++;
    if (!*q)
        return;
    if (!NET.online)
        toast("Not connected to the internet \xE2\x80\x94 see Network");
    yt_search(kind, q);
    G.search_focus[kind] = 0;
    G.lists[kind == YT_VIDEO ? V_YOUTUBE : V_YTMUSIC].sel = 0;
    G.lists[kind == YT_VIDEO ? V_YOUTUBE : V_YTMUSIC].top = 0;
    G.dirty |= DIRTY_FULL;
}

/* ---------------- Retro Games ---------------- */

static int game_cmp_title(const void *a, const void *b)
{
    return natcmp(GL.v[*(const int *)a].title, GL.v[*(const int *)b].title);
}

static int game_cmp_played(const void *a, const void *b)
{
    int64_t x = GL.v[*(const int *)a].played, y = GL.v[*(const int *)b].played;
    return x < y ? 1 : x > y ? -1 : 0;
}

/* the search words all appear in the title, maker or tags */
static int game_matches(const game_t *g, const char *q)
{
    char word[64];
    while (*q) {
        while (*q == ' ')
            q++;
        size_t n = 0;
        while (q[n] && q[n] != ' ' && n + 1 < sizeof word) {
            word[n] = q[n];
            n++;
        }
        word[n] = 0;
        q += n;
        while (*q && *q != ' ')
            q++;
        if (!n)
            continue;
        if (!strcasestr(g->title, word) && !(g->dev && strcasestr(g->dev, word)) &&
            !(g->tags && strcasestr(g->tags, word)))
            return 0;
    }
    return 1;
}

/* the games shown for the chip and the search, keeping the selection */
static void gfilter_rebuild(void)
{
    G.gf = xrealloc(G.gf, (size_t)MAX(GL.n, 1) * sizeof *G.gf);
    G.gfn = 0;
    const char *q = G.search[SEARCH_GAMES];
    for (int i = 0; i < GL.n; i++) {
        const game_t *g = &GL.v[i];
        int ok = 1;
        switch (G.gchip) {
        case GCHIP_RECENT: ok = g->played != 0; break;
        case GCHIP_GB: ok = g->platform == GP_GB; break;
        case GCHIP_GBC: ok = g->platform == GP_GBC; break;
        case GCHIP_DC: ok = g->platform == GP_DC; break;
        case GCHIP_GAMES: ok = g->kind == GK_GAME; break;
        case GCHIP_DEMOS: ok = g->kind != GK_GAME; break;
        case GCHIP_OWN: ok = g->own; break;
        }
        if (ok && q[0])
            ok = game_matches(g, q);
        if (ok)
            G.gf[G.gfn++] = i;
    }
    qsort(G.gf, (size_t)G.gfn, sizeof *G.gf, G.gchip == GCHIP_RECENT ? game_cmp_played : game_cmp_title);
    list_t *l = &G.lists[V_GAMES];
    l->sel = CLAMP(l->sel, 0, MAX(0, G.gfn - 1));
    G.games_gen_seen = GL.gen;
    G.dirty |= DIRTY_FULL;
}

static void games_refresh(void)
{
    games_rescan();
    gfilter_rebuild();
}

static void game_buttons_apply(void)
{
    game_set_buttons(G.game_menu ? 0 : (G.game_keys | G.game_touch));
}

/* Dreamcast / NAOMI: Flycast takes the display, the keys and the sound card
 * until it ends (Tab opens its menu with Exit; holding Esc or Home ends it) */
static void dc_open(int idx)
{
    const game_t *g = &GL.v[idx];
    if (G.aa_full || G.dc_full)
        return;
    if (!dc_available()) {
        toast("%s needs Flycast, which is only in the Orange Pi 5 Plus image", g->title);
        return;
    }
    if (G.vp.active)
        video_exit();
    if (G.game_full)
        game_close();
    audio_get_status(&G.as);
    if (G.as.live == LIVE_BT && G.as.state != AS_STOPPED) {
        bt_player("Pause");
    } else if (!G.as.live) {
        capture_position(); /* the music continues from here afterwards (paused) */
        if (G.set.resume_path[0])
            G.resume_pending = 1;
        G.set.resume_playing = 0;
    }
    audio_stop();
    G.osk_want = 0;
    G.dialog = DLG_NONE;
    toast("Starting %s in Flycast \xE2\x80\xA6 hold Esc or Home to come back", g->title);
    ui_render(1); /* the last picture before the hand-over */
    G.dirty = 0;
    audio_release_device(1);
    input_set_grab(0);
    gfx_release();
    char err[200];
    if (dc_launch(g->rom, G.data_ok ? G.data_dir : "", G.as.device, gfx_card(), err, sizeof err) < 0) {
        gfx_reacquire();
        input_set_grab(1);
        audio_release_device(0);
        toast("Cannot start Flycast: %s", err);
        try_resume();
        G.dirty |= DIRTY_FULL;
        return;
    }
    games_mark_played(idx);
    G.dc_full = 1;
    G.dc_hold = 0;
    lib_pause_thumbs(1);
}

/* Flycast ended: take everything back */
static void dc_finish(void)
{
    const char *last;
    int code = dc_result(&last);
    gfx_reacquire();
    input_set_grab(1);
    audio_release_device(0);
    G.dc_full = 0;
    G.dc_hold = 0;
    lib_pause_thumbs(0);
    G.view = V_GAMES;
    gfilter_rebuild(); /* Recent changed */
    try_resume();
    if (code != 0)
        toast("Flycast stopped (%d)%s%.120s", code, last[0] ? ": " : "", last);
    G.dirty |= DIRTY_FULL;
}

static void game_open(int idx)
{
    if (idx < 0 || idx >= GL.n)
        return;
    if (GL.v[idx].platform == GP_DC) {
        dc_open(idx);
        return;
    }
    if (G.vp.active)
        video_exit();
    if (G.aa_full)
        return;
    audio_get_status(&G.as);
    if (G.as.live == LIVE_BT && G.as.state != AS_STOPPED) {
        bt_player("Pause");
    } else if (!G.as.live) {
        capture_position(); /* the music continues from here afterwards (paused) */
        if (G.set.resume_path[0])
            G.resume_pending = 1;
        G.set.resume_playing = 0;
    }
    char err[200];
    surface_t *sf = gfx_surface();
    if (sf)
        games_set_screen(sf->w, sf->h); /* the built-in game picks its picture size */
    if (game_start(&GL.v[idx], err, sizeof err) < 0) {
        toast("Cannot start %s: %s", GL.v[idx].title, err);
        return;
    }
    int fw, fh, fk;
    game_frame_size(&fw, &fh, &fk);
    if (G.game_px_cap < (size_t)fw * (size_t)fh) {
        G.game_px_cap = (size_t)fw * (size_t)fh;
        G.game_px = xrealloc(G.game_px, G.game_px_cap * 4);
    }
    games_mark_played(idx);
    G.game_full = 1;
    G.game_menu = 0;
    G.game_menu_sel = 0;
    G.game_keys = G.game_touch = 0;
    G.game_px_ok = 0;
    G.osk_want = 0;
    G.dialog = DLG_NONE;
    lib_pause_thumbs(1);
    game_buttons_apply();
    G.dirty |= DIRTY_FULL;
}

static void game_close(void)
{
    if (!G.game_full)
        return;
    game_stop();
    G.game_full = 0;
    G.game_menu = 0;
    G.game_keys = G.game_touch = 0;
    lib_pause_thumbs(0);
    G.view = V_GAMES;
    gfilter_rebuild(); /* Recent changed */
    try_resume();
    G.dirty |= DIRTY_FULL;
}

static void game_menu_open(int open)
{
    G.game_menu = open;
    G.game_menu_sel = 0;
    game_pause(open);
    game_buttons_apply();
    G.dirty |= DIRTY_FULL;
}

static void game_menu_choose(int i)
{
    switch (i) {
    case GMENU_RESUME:
        if (game_error()[0]) { /* nothing to resume: start again */
            game_restart();
        }
        game_menu_open(0);
        break;
    case GMENU_RESTART:
        game_restart();
        game_menu_open(0);
        toast(game_is_native() ? "Back to the title screen" : "Restarted from the beginning");
        break;
    case GMENU_QUIT: game_close(); break;
    }
}

/* Game Boy button for a key or a game pad button, 0 = none */
static unsigned game_button_of(int code)
{
    switch (code) {
    case KEY_LEFT: return GB_LEFT;
    case KEY_RIGHT: return GB_RIGHT;
    case KEY_UP: return GB_UP;
    case KEY_DOWN: return GB_DOWN;
    case KEY_X: case KEY_K: case KEY_SPACE:
    case BTN_EAST: case BTN_NORTH: case BTN_THUMB: /* positions as on a Game Boy: A on the right */
        /* a pad with the user's layout: by what the buttons are marked */
        return G.pad_labels && code != BTN_THUMB ? (code == BTN_EAST ? GB_B : GB_A) : GB_A;
    case KEY_Z: case KEY_J: case KEY_LEFTALT:
    case BTN_SOUTH: case BTN_WEST: case BTN_THUMB2:
        return G.pad_labels && code != BTN_THUMB2 ? (code == BTN_SOUTH ? GB_A : GB_B) : GB_B;
    case KEY_ENTER: case KEY_KPENTER: case BTN_START: case BTN_BASE4: return GB_START;
    case KEY_BACKSPACE: case KEY_RIGHTSHIFT: case KEY_TAB: case BTN_SELECT: case BTN_BASE3: return GB_SELECT;
    }
    return 0;
}

/* keys while a game is on the screen (releases matter: buttons are held) */
static void game_on_key(int code, int val)
{
    if (G.game_menu) {
        if (val == 0)
            return;
        switch (code) {
        case KEY_UP: G.game_menu_sel = (G.game_menu_sel + GMENU_COUNT - 1) % GMENU_COUNT; break;
        case KEY_DOWN: G.game_menu_sel = (G.game_menu_sel + 1) % GMENU_COUNT; break;
        case KEY_ENTER: case KEY_KPENTER: case KEY_SPACE: case BTN_SOUTH: case BTN_EAST: case BTN_START:
        case BTN_THUMB: case BTN_BASE4:
            if (val == 1)
                game_menu_choose(G.game_menu_sel);
            return;
        case KEY_ESC: case KEY_F1: case BTN_MODE: case BTN_SELECT:
            if (val == 1)
                game_menu_open(0);
            return;
        case KEY_Q:
            if (val == 1)
                game_close();
            return;
        case KEY_EQUAL: case KEY_KPPLUS: case KEY_VOLUMEUP: set_volume(G.set.volume + 5); return;
        case KEY_MINUS: case KEY_KPMINUS: case KEY_VOLUMEDOWN: set_volume(G.set.volume - 5); return;
        }
        G.dirty |= DIRTY_FULL;
        return;
    }
    if ((code == KEY_ESC || code == KEY_F1 || code == BTN_MODE) && val == 1) {
        game_menu_open(1);
        return;
    }
    if (val != 2) {
        switch (code) {
        case KEY_EQUAL: case KEY_KPPLUS: case KEY_VOLUMEUP:
            if (val)
                set_volume(G.set.volume + 5);
            return;
        case KEY_MINUS: case KEY_KPMINUS: case KEY_VOLUMEDOWN:
            if (val)
                set_volume(G.set.volume - 5);
            return;
        case KEY_M: case KEY_MUTE:
            if (val)
                toggle_mute();
            return;
        }
    }
    unsigned b = game_button_of(code);
    if (!b || val == 2)
        return;
    unsigned before = G.game_keys;
    if (val)
        G.game_keys |= b;
    else
        G.game_keys &= ~b;
    /* both directions of an axis at once confuse some games */
    if (val && (b & (GB_LEFT | GB_RIGHT)))
        G.game_keys &= ~((GB_LEFT | GB_RIGHT) & ~b);
    if (val && (b & (GB_UP | GB_DOWN)))
        G.game_keys &= ~((GB_UP | GB_DOWN) & ~b);
    game_buttons_apply();
    if (before != G.game_keys && G.touch_mode)
        G.dirty |= DIRTY_FULL; /* the on-screen buttons show it */
}

/* pointer on the game screen: on-screen buttons, the menu */
static void game_pointer(int down)
{
    if (!down) {
        if (G.game_touch) {
            G.game_touch = 0;
            game_buttons_apply();
            G.dirty |= DIRTY_FULL;
        }
        return;
    }
    const hit_t *hp = ui_hit_test(G.mouse_x, G.mouse_y);
    if (!hp)
        return;
    hit_t h = *hp;
    if (h.action == A_G_MENU) {
        G.game_menu_sel = h.arg;
        game_menu_choose(h.arg);
    } else if (h.action == A_G_OPEN_MENU) {
        game_menu_open(!G.game_menu);
    } else if (h.action == A_G_PAD && !G.game_menu && h.arg) {
        G.game_touch = (unsigned)h.arg;
        game_buttons_apply();
        G.dirty |= DIRTY_FULL;
    }
}

/* a finger sliding over the D-pad changes direction */
static void game_pointer_moved(void)
{
    if (!G.game_touch || G.game_menu)
        return;
    const hit_t *hp = ui_hit_test(G.mouse_x, G.mouse_y);
    unsigned b = hp && hp->action == A_G_PAD ? (unsigned)hp->arg : 0;
    if (b && b != G.game_touch) {
        G.game_touch = b;
        game_buttons_apply();
        G.dirty |= DIRTY_FULL;
    }
}

static void games_sync_toggle(void)
{
    gsync_t st;
    games_sync_status(&st);
    if (st.running) {
        games_sync_stop();
        toast("Stopping the download\xE2\x80\xA6");
        return;
    }
    if (!NET.online) {
        toast("Not connected to the internet \xE2\x80\x94 see Network");
        return;
    }
    char err[200];
    if (games_sync_start(err, sizeof err) < 0)
        toast("%s", err);
    G.dirty |= DIRTY_FULL;
}

static void handle_games(void)
{
    unsigned ev = games_take_events();
    if (ev & GE_FRAME)
        G.dirty |= DIRTY_VIDEO;
    if ((ev & GE_STOPPED) && G.game_full && !G.game_menu)
        game_menu_open(1); /* shows why */
    if (ev & GE_SYNC) {
        gsync_t st;
        games_sync_status(&st);
        static int was_running, last_ok;
        /* new games appear while it downloads (the catalogue is written as it goes) */
        if ((!st.running && was_running) || (st.running && st.ok >= last_ok + 100)) {
            last_ok = st.ok;
            games_refresh();
        }
        if (!st.running && was_running) {
            if (st.finished > 0)
                toast("Retro Games: %d games ready to play offline", GL.n);
            else
                toast("Game download: %s", st.msg);
            last_ok = 0;
        }
        was_running = st.running;
        if (G.view == V_GAMES || G.view == V_HOME)
            G.dirty |= DIRTY_FULL;
    }
}

/* the view a search box belongs to: YouTube kinds, then Retro Games */
static int search_kind(int view)
{
    return view == V_GAMES ? SEARCH_GAMES : yt_kind(view);
}

static void search_submit(int kind)
{
    if (kind == SEARCH_GAMES) {
        G.search_focus[kind] = 0;
        G.osk_want = 0;
        G.lists[V_GAMES].sel = G.lists[V_GAMES].top = 0;
        gfilter_rebuild();
        return;
    }
    yt_submit(kind);
}

/* YouTube Music: the results become the queue, from the chosen song on */
static void ytm_play(int i)
{
    int n = list_count(V_YTMUSIC);
    queue_clear();
    for (int j = 0; j < n; j++) {
        yt_item_t it;
        if (!yt_item_at(YT_MUSIC, j, &it))
            break;
        char path[32];
        snprintf(path, sizeof path, YT_MUSIC_PREFIX "%s", it.id);
        queue_push(path, it.title, it.channel[0] ? it.channel : NULL, it.dur);
    }
    start_queue(CLAMP(i, 0, MAX(G.qn - 1, 0)));
}

/* ---------------- Wi-Fi ---------------- */

static void wifi_choose(int i)
{
    if (i < 0 || i >= NET.naps)
        return;
    net_ap_t a = NET.aps[i];
    if (a.current) {
        toast("Connected to %s%s%s", a.ssid, NET.online_ip[0] ? " \xC2\xB7 " : "", NET.online_ip);
    } else if (a.saved || !a.secure) {
        if (net_connect(a.ssid, a.secure ? NULL : "", 0) == 0)
            toast("Connecting to %s\xE2\x80\xA6", a.ssid);
        else
            toast("Could not connect to %s", a.ssid);
    } else {
        str_copy(G.wifi_ssid, sizeof G.wifi_ssid, a.ssid);
        G.osk_page = G.osk_shift = 0;
        memset(G.wifi_pass, 0, sizeof G.wifi_pass);
        G.wifi_sae = a.sae_only;
        G.wifi_show = 0;
        open_dialog(DLG_WIFI_PASS, a.ssid);
    }
}

static void list_move(int d)
{
    int n = list_count(G.view);
    if (n <= 0)
        return;
    list_t *l = &G.lists[G.view];
    l->sel = CLAMP(l->sel + d, 0, n - 1);
    l->free_scroll = 0; /* keyboard navigation: keep the selection in view again */
    G.dirty |= DIRTY_FULL;
}

static int nth_volume(int idx, volume_t *out)
{
    int k = 0, ok = 0;
    lib_lock();
    for (int i = 0; i < MAX_VOLUMES && !ok; i++)
        if (L.vols[i].used && k++ == idx) {
            *out = L.vols[i];
            ok = 1;
        }
    lib_unlock();
    return ok;
}

static void folder_activate(int i)
{
    fentry_t *e = &G.fe[i];
    if (e->kind == FE_DIR || e->kind == FE_VOLUME) {
        char *p = xstrdup(e->path);
        folder_open(p, NULL);
        free(p);
    } else if (e->kind == FE_AUDIO) {
        queue_clear();
        int start = 0;
        for (int j = 0; j < G.fen; j++)
            if (G.fe[j].kind == FE_AUDIO) {
                if (j == i)
                    start = G.qn;
                queue_push_path(G.fe[j].path);
            }
        start_queue(start);
    } else if (e->kind == FE_PLAYLIST) {
        if (m3u_load(e->path, 0) > 0)
            start_queue(0);
        else
            toast("Playlist is empty or unreadable");
    }
}

static void rescan(void)
{
    lib_rescan_all();
    libview_rebuild();
    games_refresh();
    toast("Rescanning music library\xE2\x80\xA6");
}

static void activate(void)
{
    if (G.view == V_NOW) {
        toggle_play();
        return;
    }
    if (G.view == V_AAUTO) {
        aa_enter();
        return;
    }
    if (G.view == V_HOME) {
        set_view(home_view(G.home_sel));
        return;
    }
    if (G.view == V_GAMES) {
        int i = G.lists[V_GAMES].sel;
        if (i >= 0 && i < G.gfn)
            game_open(G.gf[i]);
        return;
    }
    int i = G.lists[G.view].sel, n = list_count(G.view);
    if (i < 0 || i >= n)
        return;
    switch (G.view) {
    case V_LIBRARY:
        library_play_all(i);
        break;
    case V_FOLDERS:
        folder_activate(i);
        break;
    case V_VIDEOS: {
        char *p = xstrdup(G.vidv[G.vf[i]]->path);
        video_open(p, 3);
        free(p);
        break;
    }
    case V_QUEUE:
        play_qi(i);
        break;
    case V_PLAYLISTS: {
        char *p = xasprintf("%s/%s", G.playlist_dir, G.pl[i]);
        if (m3u_load(p, 0) > 0)
            start_queue(0);
        else
            toast("Playlist is empty or unreadable");
        free(p);
        break;
    }
    case V_BT: {
        const bt_dev_t *d = bt_selected();
        if (d)
            bt_activate(d->addr);
        break;
    }
    case V_YOUTUBE: {
        yt_item_t it;
        if (yt_item_at(YT_VIDEO, i, &it)) {
            char path[32];
            snprintf(path, sizeof path, YT_VIDEO_PREFIX "%s", it.id);
            video_open(path, 2);
        }
        break;
    }
    case V_YTMUSIC:
        ytm_play(i);
        break;
    case V_NETWORK:
        wifi_choose(i);
        break;
    case V_DEVICES: {
        volume_t v;
        if (nth_volume(i, &v)) {
            G.view = V_FOLDERS;
            folder_open(v.mnt, NULL);
        }
        break;
    }
    case V_SETTINGS:
        if (i < G.nouts) {
            select_output(i);
        } else {
            switch (set_kind(i - G.nouts)) {
            case SET_LAYOUT:
                G.set.layout = (G.set.layout + 1) % LAYOUT_COUNT;
                mark_settings();
                ui_invalidate_art(); /* the cover is drawn at another size */
                toast(G.set.layout == LAYOUT_CAR  ? "Car layout: large buttons, five menus at the left"
                      : G.set.layout == LAYOUT_ANDROID ? "Android layout"
                      : G.set.layout == LAYOUT_TV ? "TV box layout: arrows move, OK opens, Back goes Home"
                                                  : "Standard layout");
                break;
            case SET_ARROWS:
                G.set.arrow_nav = !G.set.arrow_nav;
                mark_settings();
                toast(G.set.arrow_nav ? "Up/Down now move the list selection (+/- for volume)"
                                      : "Up/Down now change the volume (Shift+Up/Down move the list)");
                break;
            case SET_TOUCH:
                if (!G.phone)
                    G.set.touch_orient = (G.set.touch_orient + 1) % 8;
                mark_settings();
                toast("Touch orientation: %s", touch_orient_names[G.set.touch_orient]);
                break;
            case SET_V_RESUME: {
                static const char *const n[3] = { "ask", "continue where you stopped", "start from the beginning" };
                G.set.v_resume = (G.set.v_resume + 1) % 3;
                mark_settings();
                toast("Videos: %s", n[G.set.v_resume]);
                break;
            }
            case SET_V_NEXT:
                G.set.v_next = !G.set.v_next;
                mark_settings();
                toast(G.set.v_next ? "The next video in the folder plays after 5 seconds"
                                   : "Videos stop at the end");
                break;
            case SET_BRIGHT:
                /* down in steps, then back to full: one row, no keyboard needed */
                G.set.brightness = G.set.brightness <= GFX_BRIGHT_MIN ? 100 : MAX(GFX_BRIGHT_MIN, G.set.brightness - 10);
                mark_settings();
                toast(gfx_set_brightness(G.set.brightness) ? "Screen brightness: %d %% (backlight)"
                                                           : "Screen brightness: %d %%",
                      G.set.brightness);
                break;
            case SET_V_SUBS: {
                static const char *const n[4] = { "off", "small", "medium", "large" };
                G.set.v_subs = (G.set.v_subs + 1) % 4;
                mark_settings();
                toast("Subtitles: %s", n[G.set.v_subs]);
                break;
            }
            case SET_V_FIT: {
                static const char *const n[VFIT_COUNT] = { "fit (black bars)", "fill (crop)", "stretch" };
                G.set.v_fit = (G.set.v_fit + 1) % VFIT_COUNT;
                mark_settings();
                toast("Video picture: %s", n[G.set.v_fit]);
                break;
            }
            case SET_V_HW:
                G.set.v_hw = !G.set.v_hw;
                mark_settings();
                if (!G.set.v_hw)
                    toast("Hardware video decoding off");
                else if (video_hw_stateless())
                    toast("Hardware video decoding on");
                else if (video_hw_h264_available())
                    toast("Hardware video decoding on (H.264)");
                else
                    toast("Hardware video decoding on, but no hardware decoder was found");
                break;
            case SET_V_DELAY: {
                static const int steps[] = { -1, 0, 50, 100, 150, 200, 250, 300, 400, 500 };
                int k = 0;
                for (int j = 0; j < (int)ARRAY_LEN(steps); j++)
                    if (steps[j] == G.set.v_delay_ms)
                        k = j;
                G.set.v_delay_ms = steps[(k + 1) % (int)ARRAY_LEN(steps)];
                mark_settings();
                if (G.set.v_delay_ms < 0)
                    toast("Bluetooth audio delay: automatic");
                else
                    toast("Bluetooth audio delay: %d ms", G.set.v_delay_ms);
                break;
            }
            case SET_YT_QUALITY: {
                static const int q[] = { 0, 360, 480, 720, 1080 };
                int k = 0;
                for (int j = 0; j < (int)ARRAY_LEN(q); j++)
                    if (q[j] == G.set.yt_maxh)
                        k = j;
                G.set.yt_maxh = q[(k + 1) % (int)ARRAY_LEN(q)];
                mark_settings();
                if (G.set.yt_maxh)
                    toast("YouTube videos: up to %dp", G.set.yt_maxh);
                else
                    toast("YouTube videos: automatic (%dp on this board)", yt_quality());
                break;
            }
            case SET_YT_AUDIO:
                G.set.yt_aq = (G.set.yt_aq + 1) % YT_AQ_COUNT;
                yt_set_audio_quality(G.set.yt_aq);
                mark_settings();
                toast("YouTube Music: %s (from the next song)", yt_audio_quality_name(G.set.yt_aq));
                break;
            case SET_YT_UPDATE:
                if (!NET.online)
                    toast("Not connected to the internet \xE2\x80\x94 see Network");
                else
                    yt_update();
                break;
            case SET_RESCAN: rescan(); break;
            case SET_STATS:
                G.set.stats = !G.set.stats;
                mark_settings();
                break;
            case SET_DIAG: save_diagnostics(); break;
            case SET_PADMAP: padmap_open(); break;
            case SET_ABOUT: open_dialog(DLG_ABOUT, ""); break;
            case SET_BOX_BACKUP: box_ask(DLG_BOX_BACKUP); break;
            case SET_BOX_INSTALL: box_ask(DLG_BOX_INSTALL); break;
            case SET_BOX_RESTORE: box_ask(DLG_BOX_RESTORE); break;
            case SET_BOX_USBPC: usbpc_toggle(); break;
            case SET_REBOOT: open_dialog(DLG_REBOOT, NULL); break;
            case SET_SHUTDOWN: open_dialog(DLG_SHUTDOWN, NULL); break;
            }
        }
        break;
    }
    G.dirty |= DIRTY_FULL;
}

static void add_selected(void)
{
    int i = G.lists[G.view].sel, n = list_count(G.view);
    if (i < 0 || i >= n)
        return;
    int before = G.qn;
    if (G.view == V_LIBRARY) {
        track_t *t = G.libv[i];
        queue_push(t->path, t->title, t->artist, t->duration);
    } else if (G.view == V_FOLDERS) {
        fentry_t *e = &G.fe[i];
        if (e->kind == FE_AUDIO) {
            queue_push_path(e->path);
        } else if (e->kind == FE_PLAYLIST) {
            m3u_load(e->path, 1);
        } else {
            char *dir = xstrdup(e->path);
            char *cwd = G.cwd ? xstrdup(G.cwd) : NULL;
            char *selname = xstrdup(e->name);
            folder_open(dir, NULL); /* list the directory, add its songs, come back */
            for (int j = 0; j < G.fen; j++)
                if (G.fe[j].kind == FE_AUDIO)
                    queue_push_path(G.fe[j].path);
            folder_open(cwd, selname);
            free(dir);
            free(cwd);
            free(selname);
        }
    } else if (G.view == V_PLAYLISTS) {
        char *p = xasprintf("%s/%s", G.playlist_dir, G.pl[i]);
        m3u_load(p, 1);
        free(p);
    } else if (G.view == V_YTMUSIC || G.view == V_YOUTUBE) { /* the sound, to the music queue */
        yt_item_t it;
        if (!yt_item_at(yt_kind(G.view), i, &it))
            return;
        char path[32];
        snprintf(path, sizeof path, YT_MUSIC_PREFIX "%s", it.id);
        queue_push(path, it.title, it.channel[0] ? it.channel : NULL, it.dur);
    } else {
        return;
    }
    int added = G.qn - before;
    rebuild_order(cur_qi());
    mark_queue();
    if (added == 1)
        toast("Added to queue: %s", G.q[G.qn - 1].title);
    else
        toast("Added %d tracks to the queue", added);
}

static void delete_selected(void)
{
    int i = G.lists[G.view].sel;
    if (G.view == V_QUEUE && i >= 0 && i < G.qn) {
        int cur = cur_qi();
        if (cur == i) {
            audio_stop();
            cur = -1;
        } else if (cur > i) {
            cur--;
        }
        free(G.q[i].path);
        free(G.q[i].title);
        free(G.q[i].artist);
        memmove(&G.q[i], &G.q[i + 1], (size_t)(G.qn - i - 1) * sizeof *G.q);
        G.qn--;
        rebuild_order(cur);
        mark_queue();
        G.dirty |= DIRTY_FULL;
    } else if (G.view == V_PLAYLISTS && i >= 0 && i < G.pln) {
        open_dialog(DLG_DELETE_PLAYLIST, G.pl[i]);
    } else if (G.view == V_BT) {
        const bt_dev_t *d = bt_selected();
        if (d && (d->paired || d->connected))
            open_dialog(DLG_BT_FORGET, d->addr);
    } else if (G.view == V_NETWORK && i >= 0 && i < NET.naps && NET.aps[i].saved) {
        open_dialog(DLG_WIFI_FORGET, NET.aps[i].ssid);
    }
}

/* ---------------- keyboard ---------------- */

/* US keyboard layout: evdev key code -> character (0 = none) */
static int key_char(int code, int shift)
{
    static const struct {
        int first;
        const char *lo, *hi;
    } rows[] = {
        { KEY_1, "1234567890-=", "!@#$%^&*()_+" },
        { KEY_Q, "qwertyuiop[]", "QWERTYUIOP{}" },
        { KEY_A, "asdfghjkl;'`", "ASDFGHJKL:\"~" },
        { KEY_BACKSLASH, "\\zxcvbnm,./", "|ZXCVBNM<>?" },
    };
    if (code == KEY_SPACE)
        return ' ';
    for (size_t r = 0; r < ARRAY_LEN(rows); r++) {
        int k = code - rows[r].first;
        if (k >= 0 && k < (int)strlen(rows[r].lo))
            return (unsigned char)(shift ? rows[r].hi : rows[r].lo)[k];
    }
    return 0;
}

/* removes the last (UTF-8) character */
static void text_backspace(char *buf)
{
    size_t len = strlen(buf);
    while (len > 0 && ((unsigned char)buf[len - 1] & 0xC0) == 0x80)
        len--;
    if (len > 0)
        len--;
    buf[len] = 0;
}

static void text_append(char *buf, size_t n, const char *t)
{
    size_t len = strlen(buf), tl = strlen(t);
    if (len + tl < n)
        memcpy(buf + len, t, tl + 1);
}

/* typing into buf: characters, Backspace. Returns 1 if the key was used. */
static int text_key(char *buf, size_t n, int code)
{
    size_t len = strlen(buf);
    if (code == KEY_BACKSPACE) {
        text_backspace(buf);
        return 1;
    }
    int c = G.ctrl ? 0 : key_char(code, G.shift);
    if (!c)
        return 0;
    if (len + 1 < n) {
        buf[len] = (char)c;
        buf[len + 1] = 0;
    }
    return 1;
}

/* ---------------- on-screen keyboard ---------------- */

/* what the on-screen keyboard types into: the Wi-Fi password, or the search
 * box of the YouTube view that has the focus. *kind: -1 password, else YT_* */
static char *droid_field(size_t *n);
static void droid_enter(void);
static void droid_unfocus(void);
#define OSK_FIELD -2 /* a field of the Android layout */

static char *osk_target(size_t *n, int *kind)
{
    char *f = G.dialog == DLG_WIFI_PASS || G.vp.active ? NULL : droid_field(n);
    if (f) {
        *kind = OSK_FIELD;
        return f;
    }
    if (G.dialog == DLG_WIFI_PASS) {
        *n = sizeof G.wifi_pass;
        *kind = -1;
        return G.wifi_pass;
    }
    if (G.dialog || G.vp.active)
        return NULL;
    int k = search_kind(G.view);
    if (k < 0 || !G.search_focus[k])
        return NULL;
    *n = sizeof G.search[k];
    *kind = k;
    return G.search[k];
}

int osk_visible(void)
{
    size_t n;
    int kind;
    return G.osk_want && osk_target(&n, &kind) != NULL;
}

static void osk_press(int arg)
{
    const osk_key_t *k = osk_key(G.osk_page, arg / 32, arg % 32);
    size_t n;
    int kind;
    char *buf = osk_target(&n, &kind);
    if (!k || !buf)
        return;
    int64_t now = now_ms();
    switch (k->code) {
    case OSK_CHAR:
        text_append(buf, n, G.osk_shift && k->hi ? k->hi : k->lo);
        if (kind == SEARCH_GAMES)
            gfilter_rebuild();
        if (G.osk_shift == 1 && k->hi)
            G.osk_shift = 0;
        break;
    case OSK_SPACE: text_append(buf, n, " "); break;
    case OSK_BKSP:
        text_backspace(buf);
        if (kind == SEARCH_GAMES)
            gfilter_rebuild();
        break;
    case OSK_SHIFT: /* tap: next letter; double tap: caps lock; tap again: off */
        if (G.osk_shift == 1 && now - G.osk_shift_t < 400)
            G.osk_shift = 2;
        else
            G.osk_shift = G.osk_shift ? 0 : 1;
        G.osk_shift_t = now;
        break;
    case OSK_PAGE: G.osk_page = !G.osk_page; break;
    case OSK_HIDE:
        G.osk_want = 0;
        if (kind >= 0)
            G.search_focus[kind] = 0;
        if (droid_on() && kind == OSK_FIELD)
            droid_unfocus();
        break;
    case OSK_ENTER:
        G.osk_down = 0;
        if (kind == OSK_FIELD)
            droid_enter();
        else if (kind < 0)
            dialog_confirm();
        else
            search_submit(kind);
        G.osk_shift = 0;
        break;
    }
    G.dirty |= DIRTY_FULL;
}

static int droid_key(int code, int rep);
static void on_key(int code, int val)
{
    if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) {
        G.shift = val != 0;
        return;
    }
    if (code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL) {
        G.ctrl = val != 0;
        return;
    }
    if (G.aa_full) { /* releases matter too: the phone sees key down and up */
        aa_on_key(code, val);
        return;
    }
    if (G.game_full) { /* releases matter too: buttons are held */
        game_on_key(code, val);
        return;
    }
    if (val == 0)
        return;
    /* game pad buttons in the menus: A/B select and go back, shoulders change the view */
    switch (code) {
    case BTN_SOUTH: case BTN_THUMB: case BTN_START: case BTN_BASE4: code = KEY_ENTER; break;
    case BTN_EAST: case BTN_THUMB2: code = KEY_ESC; break;
    case BTN_TL: case BTN_TOP2:
        set_view(view_step(G.view, -1));
        return;
    case BTN_TR: case BTN_PINKIE:
        set_view(view_step(G.view, 1));
        return;
    case BTN_SELECT: case BTN_BASE3: code = KEY_TAB; break;
    case BTN_MODE: code = KEY_ESC; break;
    }
    if (G.osk_want) { /* a real keyboard: the on-screen one is not needed */
        G.osk_want = 0;
        G.dirty |= DIRTY_FULL;
    }
    int rep = val == 2;
    if (droid_key(code, rep))
        return;
    if (G.dialog == DLG_WIFI_PASS) { /* typing the password */
        if (code == KEY_ENTER || code == KEY_KPENTER) {
            if (!rep)
                dialog_confirm();
        } else if (code == KEY_ESC) {
            dialog_cancel();
        } else if (code == KEY_TAB) {
            G.wifi_show = !G.wifi_show;
        } else {
            text_key(G.wifi_pass, sizeof G.wifi_pass, code);
        }
        G.dirty |= DIRTY_FULL;
        return;
    }
    if (G.dialog == DLG_PADMAP) { /* Enter does nothing here: it would undo the layout */
        if (rep)
            return;
        if (code == KEY_ESC || code == KEY_BACKSPACE)
            dialog_cancel();
        else if (code == KEY_SPACE && G.padmap_have)
            padmap_next();
        else if (code == KEY_DELETE)
            dialog_confirm();
        return;
    }
    if (G.dialog) {
        if (rep)
            return;
        if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_Y)
            dialog_confirm();
        else if (code == KEY_ESC && G.dialog == DLG_RESUME) { /* neither: back to the grid */
            G.dialog = DLG_NONE;
            G.dirty |= DIRTY_FULL;
        } else if (code == KEY_ESC || code == KEY_N || code == KEY_BACKSPACE)
            dialog_cancel();
        return;
    }
    if (G.vp.active) {
        video_key(code, rep);
        return;
    }
    /* YouTube and Retro Games: the search box takes the typing while it has the focus */
    int yk = search_kind(G.view);
    if (yk >= 0 && G.search_focus[yk] && code != KEY_TAB) {
        switch (code) {
        case KEY_ENTER: case KEY_KPENTER:
            if (!rep)
                search_submit(yk);
            break;
        case KEY_ESC:
            G.search_focus[yk] = 0;
            break;
        case KEY_DOWN:
            if (list_count(G.view) > 0)
                G.search_focus[yk] = 0;
            break;
        default:
            text_key(G.search[yk], sizeof G.search[yk], code);
            if (yk == SEARCH_GAMES)
                gfilter_rebuild(); /* filters as you type */
        }
        G.dirty |= DIRTY_FULL;
        return;
    }
    if (yk >= 0 && code == KEY_SLASH && !rep) {
        G.search_focus[yk] = 1;
        G.dirty |= DIRTY_FULL;
        return;
    }
    if (yk >= 0 && (code == KEY_ENTER || code == KEY_KPENTER) && list_count(G.view) == 0) {
        G.search_focus[yk] = 1;
        G.dirty |= DIRTY_FULL;
        return;
    }
    /* YouTube: the arrows move through the grid; up from the top row: search */
    if (G.view == V_YOUTUBE && !G.shift) {
        int cols = MAX(G.yt_cols, 1), sel = G.lists[V_YOUTUBE].sel;
        switch (code) {
        case KEY_LEFT: list_move(-1); return;
        case KEY_RIGHT: list_move(1); return;
        case KEY_UP:
            if (sel < cols) {
                G.search_focus[YT_VIDEO] = 1;
                G.dirty |= DIRTY_FULL;
            } else {
                list_move(-cols);
            }
            return;
        case KEY_DOWN: list_move(cols); return;
        }
    }
    if (G.view == V_YTMUSIC && code == KEY_UP && (G.shift || G.ctrl || G.set.arrow_nav) &&
        G.lists[V_YTMUSIC].sel == 0) {
        G.search_focus[YT_MUSIC] = 1;
        G.dirty |= DIRTY_FULL;
        return;
    }
    if (G.view == V_NETWORK && code == KEY_F5 && !rep) {
        net_scan();
        return;
    }
    /* Home: the arrows move between the tiles */
    if (G.view == V_HOME && !G.shift) {
        int cols = MAX(G.home_cols, 1), n = home_tiles(), i = G.home_sel;
        switch (code) {
        case KEY_LEFT: i--; break;
        case KEY_RIGHT: i++; break;
        case KEY_UP: i -= cols; break;
        case KEY_DOWN: i += cols; break;
        default: i = -100;
        }
        if (i != -100) {
            if (i >= 0 && i < n)
                G.home_sel = i;
            G.dirty |= DIRTY_FULL;
            return;
        }
    }
    /* Retro Games: the arrows move through the grid, F changes the filter, D downloads */
    if (G.view == V_GAMES && !G.shift) {
        int cols = MAX(G.game_cols, 1), sel = G.lists[V_GAMES].sel;
        switch (code) {
        case KEY_LEFT: list_move(-1); return;
        case KEY_RIGHT: list_move(1); return;
        case KEY_UP:
            if (sel < cols) {
                G.search_focus[SEARCH_GAMES] = 1;
                G.dirty |= DIRTY_FULL;
            } else {
                list_move(-cols);
            }
            return;
        case KEY_DOWN: list_move(cols); return;
        case KEY_F:
            if (!rep) {
                G.gchip = (G.gchip + 1) % GCHIP_COUNT;
                G.lists[V_GAMES].sel = G.lists[V_GAMES].top = 0;
                gfilter_rebuild();
            }
            return;
        case KEY_D:
            if (!rep)
                games_sync_toggle();
            return;
        }
    }
    /* Videos view: the arrows move through the grid, F changes the folder */
    if (G.view == V_VIDEOS && !G.shift) {
        int cols = MAX(G.vid_cols, 1);
        switch (code) {
        case KEY_LEFT: list_move(-1); return;
        case KEY_RIGHT: list_move(1); return;
        case KEY_UP: list_move(-cols); return;
        case KEY_DOWN: list_move(cols); return;
        case KEY_F:
            if (!rep) {
                G.vchip = (G.vchip + (G.shift ? G.nchips + 1 : 1)) % (G.nchips + 2);
                G.lists[V_VIDEOS].top = 0;
                vfilter_rebuild();
                G.lists[V_VIDEOS].sel = 0;
            }
            return;
        }
    }
    /* Equalizer view: the arrows edit the sliders (Shift+arrows still seek) */
    if (G.view == V_EQ && !G.shift) {
        switch (code) {
        case KEY_LEFT:
            G.eq_band = (G.eq_band + EQ_BANDS - 1) % EQ_BANDS;
            G.dirty |= DIRTY_FULL;
            return;
        case KEY_RIGHT:
            G.eq_band = (G.eq_band + 1) % EQ_BANDS;
            G.dirty |= DIRTY_FULL;
            return;
        case KEY_UP: eq_set_band(G.eq_band, G.set.eq_gains[G.eq_band] + 1); return;
        case KEY_DOWN: eq_set_band(G.eq_band, G.set.eq_gains[G.eq_band] - 1); return;
        case KEY_ENTER: case KEY_KPENTER:
            if (!rep)
                eq_toggle();
            return;
        case KEY_P:
            if (!rep)
                eq_select_preset(G.set.eq_preset < 0 ? 0 : (G.set.eq_preset + 1) % eq_npresets);
            return;
        case KEY_0: case KEY_KP0:
            if (!rep)
                eq_select_preset(0);
            return;
        }
    }

    /* Themes view: the arrows move through the grid and apply immediately */
    if (G.view == V_THEMES && !G.shift) {
        int cols = MAX(G.theme_cols, 1), i = G.theme_idx;
        switch (code) {
        case KEY_LEFT: theme_set(i - 1, 0); return;
        case KEY_RIGHT: theme_set(i + 1, 0); return;
        case KEY_UP:
            if (i - cols >= 0)
                theme_set(i - cols, 0);
            return;
        case KEY_DOWN:
            if (i + cols < nthemes)
                theme_set(i + cols, 0);
            return;
        case KEY_ENTER: case KEY_KPENTER:
            if (!rep)
                toast("Theme: %s", themes[i].name);
            return;
        }
    }

    int in_list = G.view != V_NOW && G.view != V_EQ && G.view != V_THEMES;
    int page = MAX(1, G.lists[G.view].visible - 1);
    switch (code) {
    case KEY_SPACE: case KEY_PLAYPAUSE: case KEY_PLAYCD: case KEY_PAUSECD:
        if (!rep)
            toggle_play();
        break;
    case KEY_RIGHT:
        if (G.shift)
            seek_rel(10);
        else if (!rep)
            next_track(NEXT_USER);
        break;
    case KEY_LEFT:
        if (G.shift)
            seek_rel(-10);
        else if (!rep)
            prev_track();
        break;
    case KEY_UP:
        if (in_list && (G.shift || G.ctrl || G.set.arrow_nav || G.set.layout == LAYOUT_TV || key_from_pad))
            list_move(-1);
        else
            set_volume(G.set.volume + 5);
        break;
    case KEY_DOWN:
        if (in_list && (G.shift || G.ctrl || G.set.arrow_nav || G.set.layout == LAYOUT_TV || key_from_pad))
            list_move(1);
        else
            set_volume(G.set.volume - 5);
        break;
    case KEY_PAGEUP: list_move(-page); break;
    case KEY_PAGEDOWN: list_move(page); break;
    case KEY_HOME: list_move(-1000000); break;
    case KEY_END: list_move(1000000); break;
    case KEY_ENTER: case KEY_KPENTER: case KEY_SELECT: case KEY_OK: /* OK of a remote control */
        if (!rep)
            activate();
        break;
    case KEY_BACKSPACE:
        if (G.view == V_FOLDERS)
            folder_up();
        break;
    case KEY_ESC: case KEY_BACK: case KEY_HOMEPAGE: /* Back and Home of a remote control */
        if (!rep)
            set_view(V_HOME);
        break;
    case KEY_S:
        if (!rep)
            toggle_shuffle();
        break;
    case KEY_R:
        if (!rep)
            cycle_repeat();
        break;
    case KEY_X: case KEY_STOPCD:
        if (!rep)
            stop_play();
        break;
    case KEY_COMMA: case KEY_LEFTBRACE: case KEY_REWIND: seek_rel(-10); break;
    case KEY_DOT: case KEY_RIGHTBRACE: case KEY_FASTFORWARD: seek_rel(10); break;
    case KEY_EQUAL: case KEY_KPPLUS: case KEY_VOLUMEUP: set_volume(G.set.volume + 5); break;
    case KEY_MINUS: case KEY_KPMINUS: case KEY_VOLUMEDOWN: set_volume(G.set.volume - 5); break;
    case KEY_M: case KEY_MUTE:
        if (!rep)
            toggle_mute();
        break;
    case KEY_N: case KEY_NEXTSONG:
        if (!rep)
            next_track(NEXT_USER);
        break;
    case KEY_B: case KEY_PREVIOUSSONG:
        if (!rep)
            prev_track();
        break;
    case KEY_TAB:
        if (!rep)
            set_view(view_step(G.view, G.shift ? -1 : 1));
        break;
    case KEY_1: case KEY_2: case KEY_3: case KEY_4: case KEY_5: case KEY_6: case KEY_7: case KEY_8:
    case KEY_9:
        if (!rep)
            set_view(code - KEY_1);
        break;
    case KEY_0:
        if (!rep)
            set_view(V_SETTINGS);
        break;
    case KEY_T:
        if (!rep)
            theme_set(G.theme_idx + (G.shift ? -1 : 1), 1);
        break;
    case KEY_E:
        if (!rep)
            eq_toggle();
        break;
    case KEY_A:
        if (!rep)
            add_selected();
        break;
    case KEY_DELETE:
        if (!rep)
            delete_selected();
        break;
    case KEY_C:
        if (!rep && G.view == V_QUEUE && G.qn)
            open_dialog(DLG_CLEAR_QUEUE, NULL);
        break;
    case KEY_P:
        if (!rep && G.view == V_QUEUE)
            playlist_save_queue();
        break;
    case KEY_O:
        if (!rep)
            cycle_output();
        break;
    case KEY_F5:
        if (!rep)
            rescan();
        break;
    case KEY_POWER:
        if (!rep)
            open_dialog(DLG_SHUTDOWN, NULL);
        break;
    }
}

/* ---------------- mouse / touch ---------------- */

static void touch_transform(int *x, int *y);
static void touch_begin(void);
static void touch_move(void);
static void touch_end(void);

static float hit_frac(const hit_t *h)
{
    float f = (G.mouse_x - h->x) / (float)MAX(h->w, 1);
    return CLAMP(f, 0.0f, 1.0f);
}

static void mouse_down(void)
{
    G.osk_want = 1; /* typing after a tap or click: on-screen keyboard */
    const hit_t *hp = ui_hit_test(G.mouse_x, G.mouse_y);
    if (!hp)
        return;
    hit_t h = *hp; /* actions below may re-render and rebuild the hit list */
    int64_t now = now_ms();
    switch (h.action) {
    case A_SEEKBAR:
        if (G.as.dur > 0) {
            G.drag = A_SEEKBAR;
            G.drag_hit = h;
            G.drag_frac = hit_frac(&h);
            G.dirty |= DIRTY_BAR;
        }
        break;
    case A_VOLBAR:
        G.drag = A_VOLBAR;
        G.drag_hit = h;
        G.drag_frac = hit_frac(&h);
        set_volume((int)(G.drag_frac * 100 + 0.5f));
        if (G.vp.active)
            video_show_controls(60000); /* the slider stays while it is dragged */
        break;
    case A_VIEW: set_view(h.arg); break;
    case A_AA_OPEN: aa_enter(); break;
    case A_HOME_TILE:
        if (h.arg >= 1000) { /* the game to continue */
            game_open(h.arg - 1000);
        } else {
            G.home_sel = h.arg;
            set_view(home_view(h.arg));
        }
        break;
    case A_G_CHIP:
        G.gchip = h.arg;
        G.lists[V_GAMES].sel = G.lists[V_GAMES].top = 0;
        gfilter_rebuild();
        break;
    case A_G_SYNC: games_sync_toggle(); break;
    case A_G_MENU: game_menu_choose(h.arg); break;
    case A_G_OPEN_MENU: game_menu_open(!G.game_menu); break;
    case A_G_PAD: break;
    case A_LIST:
        if (h.arg < 0) /* the space behind the rows (Settings) */
            break;
        if (search_kind(G.view) >= 0)
            G.search_focus[search_kind(G.view)] = 0;
        if (G.lists[G.view].sel == h.arg && G.last_click_idx == h.arg && now - G.last_click < 450) {
            activate();
            G.last_click = 0;
        } else {
            G.lists[G.view].sel = h.arg;
            G.last_click = now;
            G.last_click_idx = h.arg;
            G.dirty |= DIRTY_FULL;
        }
        break;
    case A_PLAY: toggle_play(); break;
    case A_PREV: prev_track(); break;
    case A_NEXT: next_track(NEXT_USER); break;
    case A_STOP: stop_play(); break;
    case A_SHUFFLE: toggle_shuffle(); break;
    case A_REPEAT: cycle_repeat(); break;
    case A_OUTPUT: cycle_output(); break;
    case A_VOL_STEP: /* the - and + buttons of car mode */
        set_volume(G.set.volume + h.arg);
        break;
    case A_MUTE:
        toggle_mute();
        if (G.vp.active)
            video_show_controls(2500);
        break;
    case A_THEME: theme_set(h.arg, 0); break;
    case A_BT_POWER: bt_switch(); break;
    case A_BT_VISIBLE: bt_set_visible(!BT.discoverable); break;
    case A_BT_SCAN:
        if (G.phone && !BT.powered) /* switches it on: remembered, or the next start switches it off */
            bt_switch();
        bt_scan(!BT.discovering);
        break;
    case A_BT_FORGET:
        if (h.arg >= 0 && h.arg < G.bt_n) {
            G.lists[V_BT].sel = h.arg;
            open_dialog(DLG_BT_FORGET, BT.dev[G.bt_order[h.arg]].addr);
        }
        break;
    case A_BT_RESET: open_dialog(DLG_BT_RESET, NULL); break;
    case A_SEARCH: /* the Search button */
        if (h.arg >= 0 && h.arg < SEARCH_KINDS) {
            if (G.search[h.arg][0])
                search_submit(h.arg);
            else
                G.search_focus[h.arg] = 1;
            G.dirty |= DIRTY_FULL;
        }
        break;
    case A_SEARCH_BOX: /* the box: type (on-screen keyboard) */
        if (h.arg >= 0 && h.arg < SEARCH_KINDS) {
            if (!G.search_focus[h.arg])
                G.osk_page = G.osk_shift = 0;
            G.search_focus[h.arg] = 1;
            G.dirty |= DIRTY_FULL;
        }
        break;
    case A_OSK:
        G.osk_down = h.arg + 1;
        osk_press(h.arg);
        break;
    case A_NET_SCAN: net_scan(); break;
    case A_NET_FORGET:
        if (h.arg >= 0 && h.arg < NET.naps) {
            G.lists[V_NETWORK].sel = h.arg;
            open_dialog(DLG_WIFI_FORGET, NET.aps[h.arg].ssid);
        }
        break;
    case A_WIFI_SHOW:
        G.wifi_show = !G.wifi_show;
        G.dirty |= DIRTY_FULL;
        break;
    case A_EQ_TOGGLE: eq_toggle(); break;
    case A_EQ_PRESET: eq_select_preset(h.arg); break;
    case A_EQ_BAND:
        G.eq_band = h.arg;
        G.drag = A_EQ_BAND;
        G.drag_hit = h;
        eq_set_band(h.arg, eq_gain_at(G.mouse_y));
        G.dirty |= DIRTY_FULL;
        break;
    case A_DLG_YES: dialog_confirm(); break;
    case A_DLG_CLOSE: dialog_cancel(); break;
    case A_DLG_NO:
        if (G.dialog == DLG_POWER) { /* its second button is Restart */
            dialog_cancel();
            power_action(1);
            break;
        }
        dialog_cancel();
        break;
    case A_V_CHIP:
        G.vchip = h.arg;
        G.lists[V_VIDEOS].top = 0;
        vfilter_rebuild();
        G.lists[V_VIDEOS].sel = 0;
        break;
    case A_V_PICTURE: video_tap(G.mouse_x); break;
    case A_V_STRIP:
        if (G.as.dur > 0) {
            G.drag = A_V_STRIP;
            G.drag_hit = h;
            G.drag_frac = hit_frac(&h);
            video_show_controls(60000);
        }
        break;
    default:
        if (h.action >= A_V_BACK) {
            if (G.vp.sheet)
                for (int k = 0; k < G.vp.sheet_n; k++)
                    if (G.vp.sheet_item[k].action == h.action && G.vp.sheet_item[k].arg == h.arg)
                        G.vp.sheet_sel = k;
            video_action(h.action, h.arg);
            if (G.vp.active && !G.vp.sheet && h.action != A_V_PLAY)
                video_show_controls(2500);
        }
        break;
    }
}

static void mouse_up(void)
{
    if (G.osk_down) {
        G.osk_down = 0;
        G.dirty |= DIRTY_FULL;
    }
    if (G.drag == A_SEEKBAR && G.as.dur > 0)
        audio_seek(G.drag_frac * G.as.dur);
    else if (G.drag == A_V_STRIP && G.as.dur > 0) {
        audio_seek(MIN(G.drag_frac * G.as.dur, G.as.dur - 1));
        video_show_controls(2500);
    }
    else if (G.drag == A_VOLBAR) {
        set_volume((int)(G.drag_frac * 100 + 0.5f));
        if (G.vp.active)
            video_show_controls(2500);
    }
    G.drag = 0;
    G.dirty |= DIRTY_BAR;
}

static void pointer_moved(int touch)
{
    G.mouse_seen = now_ms();
    G.touch_mode = touch;
    G.cursor_vis = !touch; /* no arrow cursor on touch screens */
    cursor_dirty = 1;
    if (G.vp.active && !touch && !G.drag && !G.vp.sheet) {
        if (!G.vp.controls)
            video_show_controls(2500);
        else if (G.vp.controls_until < G.mouse_seen + 2500)
            G.vp.controls_until = G.mouse_seen + 2500;
    }
    if (G.drag == A_EQ_BAND) {
        eq_set_band(G.drag_hit.arg, eq_gain_at(G.mouse_y));
    } else if (G.drag) {
        G.drag_frac = hit_frac(&G.drag_hit);
        if (G.drag == A_VOLBAR)
            set_volume((int)(G.drag_frac * 100 + 0.5f));
        G.dirty |= DIRTY_BAR;
    }
}

/* ---------------- the keys of a phone ----------------
 * The Galaxy Grand Duos this was made for has a broken power button, so Home
 * does its work: short = Home, held = restart / shut down, twice = screen off.
 * Home or a volume key switches the screen on again. */
#define PHONE_HOLD_MS 700
#define PHONE_TWICE_MS 400
#define PHONE_VOL_STEP 10   /* smaller steps are hardly heard on the small speaker */
#define PHONE_VOL_WAIT 450  /* a volume key that is held goes on after this ... */
#define PHONE_VOL_EVERY 150 /* ... in this pace (the kernel does not repeat keys) */

static struct {
    int dark;       /* the screen is off */
    int eat;        /* key that switched it on: ignored until it is let go */
    int64_t down;   /* Home went down at, 0 = is up or was handled */
    int64_t last;   /* the last short press */
    int vol;        /* volume key that is held: -1, 1, or 0 */
    int64_t vol_at; /* its next step */
} PH;

#include "droid_logic.h"

static void phone_volume(int dir)
{
    if (phone_ringing()) { /* somebody calls: quiet, please */
        phone_ring_stop();
        return;
    }
    if (PHN.ncalls) {
        G.dr.call_vol = CLAMP(G.dr.call_vol + dir, 0, 5);
        phone_call_volume(G.dr.call_vol);
        G.dr.vol_until = now_ms() + 1600;
        G.dirty |= DIRTY_FULL;
        return;
    }
    int v = (G.set.muted ? 0 : G.set.volume) + dir * PHONE_VOL_STEP;
    set_volume(v - v % PHONE_VOL_STEP);
    if (droid_on() && !G.vp.active && !G.game_full) { /* the panel at the side says it */
        G.dr.vol_until = now_ms() + 1600;
        G.dirty |= DIRTY_FULL;
        return;
    }
    toast(G.set.volume == 100 ? "Volume 100 %% (loudest)" : G.set.volume ? "Volume %d %%" : "Volume 0 %% (silent)",
          G.set.volume);
}

static void phone_screen(int on)
{
    if (PH.dark == !on)
        return;
    PH.dark = !on;
    PH.vol = PH.down = 0; /* in the dark nobody sees that a key is let go */
    if (!on) {            /* nor a finger */
        G.dr.down = G.dr.pressed = 0;
        G.dr.mode = DM_NONE;
        G.touch_down = G.touch_scrolling = 0;
        G.touch_hit.action = A_NONE;
        G.drag = 0;
        apps_pinch(0, 0, 0, 0, 0);
    }
    phone_screen_state(on);
    if (on) { /* draw first: the old picture is not seen */
        standby_wake();
        G.dr.idle = now_ms();
        G.dirty |= DIRTY_FULL;
        if (gfx_ready() && !G.vp.active && !G.game_full && !G.dc_full)
            ui_render(1);
    }
    gfx_backlight(on);
    LOG("main: screen %s", on ? "on" : "off");
}

/* 1 = the event was for the phone's own keys */
static int phone_input(const in_event_t *e)
{
    G.dr.idle = now_ms();
    if (!G.phone || e->pad)
        return 0;
    if (e->type != IE_KEY) {
        static int64_t tapped;
        if (!PH.dark)
            return 0;
        if (e->type == IE_BUTTON && e->value == 1 && !DP.near_) { /* two taps switch the screen on, as on Android */
            int64_t now = now_ms();
            if (now - tapped < 500) {
                tapped = 0;
                phone_screen(1);
            } else
                tapped = now;
        }
        return 1;
    }
    if (e->code == PH.eat) {
        if (e->value == 0)
            PH.eat = 0;
        return 1;
    }
    if (PH.dark) {
        if (e->value == 1 && (e->code == KEY_HOME || e->code == KEY_VOLUMEUP || e->code == KEY_VOLUMEDOWN ||
                              e->code == KEY_POWER)) {
            PH.eat = e->code;
            DP.near_ = 0;
            phone_screen(1);
        }
        return 1;
    }
    if (e->code == KEY_BACK && (G.dialog || G.vp.active || G.game_full)) {
        on_key(KEY_ESC, e->value);
        return 1;
    }
    if (droid_on() && !G.vp.active && !G.game_full && (e->code == KEY_BACK || e->code == KEY_MENU)) {
        if (e->value == 1)
            e->code == KEY_BACK ? droid_back() : droid_recents();
        return 1;
    }
    if (e->code == KEY_VOLUMEUP || e->code == KEY_VOLUMEDOWN) {
        PH.vol = 0;
        if (e->value == 1 && (PHN.ncalls || !camera_key())) { /* one photo for a press, however long it is */
            PH.vol = e->code == KEY_VOLUMEUP ? 1 : -1;
            PH.vol_at = now_ms() + PHONE_VOL_WAIT;
            phone_volume(PH.vol);
        }
        return 1;
    }
    if (e->code != KEY_HOME)
        return 0;
    if (e->value == 1) {
        PH.down = now_ms();
    } else if (e->value == 0 && PH.down) {
        int64_t now = now_ms();
        PH.down = 0;
        if (now - PH.last < PHONE_TWICE_MS) {
            PH.last = 0;
            droid_screen_off();
        } else {
            PH.last = now;
            /* out of a video, a game or a question first */
            int k = G.dialog || G.vp.active || G.game_full ? KEY_ESC : KEY_HOMEPAGE;
            if (droid_on() && !G.vp.active && !G.game_full) {
                droid_home();
                return 1;
            }
            on_key(k, 1);
            on_key(k, 0);
        }
    }
    return 1;
}

/* called before every wait; returns how long that may be, in ms */
static int phone_keys_tick(int timeout)
{
    if (PH.vol) {
        int64_t now = now_ms();
        if (now >= PH.vol_at) {
            PH.vol_at = now + PHONE_VOL_EVERY;
            phone_volume(PH.vol);
        }
        timeout = MIN(timeout, (int)(PH.vol_at - now));
    }
    if (!PH.down)
        return timeout;
    int64_t left = PH.down + PHONE_HOLD_MS - now_ms();
    if (left > 0)
        return MIN(timeout, (int)left);
    PH.down = 0;
    if (G.game_full)
        game_close();
    for (int i = 0; i < 3 && G.vp.active; i++)
        video_key(KEY_ESC, 0);
    open_dialog(DLG_POWER, NULL);
    return 0;
}

static void on_input(const in_event_t *e, void *ud)
{
    (void)ud;
    if (phone_input(e))
        return;
    if (G.dc_full) { /* Flycast has the screen and the keys: a long press of Esc / Home ends it */
        if (e->type == IE_KEY &&
            (e->code == KEY_ESC || e->code == BTN_MODE || e->code == KEY_HOMEPAGE || e->code == KEY_HOME)) {
            if (e->value == 1 && !G.dc_hold)
                G.dc_hold = now_ms();
            else if (e->value == 0)
                G.dc_hold = 0;
        }
        return;
    }
    if (e->type == IE_KEY && e->pad) {
        if (G.dialog == DLG_PADMAP && G.padmap_on) { /* the pad's buttons are being asked for */
            if (e->code >= BTN_MISC && e->value == 1)
                padmap_button(e->code);
            return;
        }
        if (e->code >= BTN_MISC)
            G.pad_labels = e->pad == 2;
    }
    surface_t *s = gfx_surface();
    int sw = s ? s->w : 1280, sh = s ? s->h : 720;
    if (G.aa_full && e->type != IE_KEY) {
        switch (e->type) {
        case IE_MOVE:
            G.mouse_x = CLAMP(G.mouse_x + e->dx, 0, sw - 1);
            G.mouse_y = CLAMP(G.mouse_y + e->dy, 0, sh - 1);
            G.mouse_seen = now_ms();
            G.cursor_vis = 1;
            cursor_dirty = 1;
            aa_pointer(AA_TOUCH_MOVE);
            break;
        case IE_ABS: {
            int ax = e->ax, ay = e->ay;
            if (e->touch)
                touch_transform(&ax, &ay);
            G.mouse_x = (int)((int64_t)ax * (sw - 1) / 65535);
            G.mouse_y = (int)((int64_t)ay * (sh - 1) / 65535);
            aa_pointer(AA_TOUCH_MOVE);
            break;
        }
        case IE_BUTTON:
            if (e->code == BTN_LEFT)
                aa_pointer(e->value ? AA_TOUCH_DOWN : AA_TOUCH_UP);
            else if (e->code == BTN_RIGHT && e->value)
                aa_leave();
            break;
        case IE_WHEEL:
            set_volume(G.set.volume + e->value * 5);
            break;
        }
        return;
    }
    if (G.game_full && e->type != IE_KEY) { /* game screen: on-screen buttons and the menu */
        switch (e->type) {
        case IE_MOVE:
            G.mouse_x = CLAMP(G.mouse_x + e->dx, 0, sw - 1);
            G.mouse_y = CLAMP(G.mouse_y + e->dy, 0, sh - 1);
            G.mouse_seen = now_ms();
            G.cursor_vis = 1;
            G.touch_mode = 0;
            cursor_dirty = 1;
            game_pointer_moved();
            break;
        case IE_ABS: {
            int ax = e->ax, ay = e->ay;
            if (e->touch)
                touch_transform(&ax, &ay);
            G.mouse_x = (int)((int64_t)ax * (sw - 1) / 65535);
            G.mouse_y = (int)((int64_t)ay * (sh - 1) / 65535);
            if (e->touch && !G.touch_mode) {
                G.touch_mode = 1; /* show the on-screen buttons */
                G.cursor_vis = 0;
                cursor_dirty = 1;
                G.dirty |= DIRTY_FULL;
            }
            game_pointer_moved();
            break;
        }
        case IE_BUTTON:
            if (e->code == BTN_LEFT)
                game_pointer(e->value);
            else if (e->code == BTN_RIGHT && e->value)
                game_menu_open(!G.game_menu);
            break;
        case IE_WHEEL:
            set_volume(G.set.volume + e->value * 5);
            break;
        }
        return;
    }
    switch (e->type) {
    case IE_KEY:
        key_from_pad = e->pad;
        on_key(e->code, e->value);
        key_from_pad = 0;
        break;
    case IE_MOVE: {
        int dx = e->dx, dy = e->dy;
        if (abs(dx) > 4) /* simple acceleration */
            dx *= 2;
        if (abs(dy) > 4)
            dy *= 2;
        G.mouse_x = CLAMP(G.mouse_x + dx, 0, sw - 1);
        G.mouse_y = CLAMP(G.mouse_y + dy, 0, sh - 1);
        pointer_moved(0);
        if (G.dr.down)
            droid_move();
        break;
    }
    case IE_ABS: {
        int ax = e->ax, ay = e->ay;
        if (e->touch)
            touch_transform(&ax, &ay);
        gfx_turn_point(&ax, &ay);
        G.mouse_x = (int)((int64_t)ax * (sw - 1) / 65535);
        G.mouse_y = (int)((int64_t)ay * (sh - 1) / 65535);
        if ((e->touch && G.touch_down) || G.dr.down)
            touch_move();
        else
            pointer_moved(e->touch);
        break;
    }
    case IE_PINCH: {
        int p[4] = { e->ax, e->ay, e->bx, e->by };
        for (int i = 0; i < 4; i += 2) {
            touch_transform(&p[i], &p[i + 1]);
            gfx_turn_point(&p[i], &p[i + 1]);
            p[i] = (int)((int64_t)p[i] * (sw - 1) / 65535);
            p[i + 1] = (int)((int64_t)p[i + 1] * (sh - 1) / 65535);
        }
        apps_pinch(e->value, p[0], p[1], p[2], p[3]);
        break;
    }
    case IE_BUTTON:
        G.mouse_seen = now_ms();
        if (G.view == V_SETTINGS) /* live tap counter in the info panel */
            G.dirty |= DIRTY_FULL;
        if (e->code == BTN_LEFT && e->touch) {
            if (e->value && !G.touch_down)
                touch_begin();
            else if (!e->value && G.touch_down)
                touch_end();
        } else if (e->code == BTN_LEFT) {
            if (e->value) {
                if (!droid_begin())
                    mouse_down();
            } else if (G.dr.down)
                droid_end();
            else
                mouse_up();
        } else if (e->code == BTN_RIGHT && e->value && G.vp.active) {
            video_exit();
        } else if (e->code == BTN_RIGHT && e->value && G.view == V_FOLDERS) {
            folder_up();
        }
        break;
    case IE_WHEEL:
        if (droid_on() && !G.vp.active) {
            G.dr.fling = 0;
            droid_scroll_to(*droid_scroll() - e->value * droid_dp(60) * (G.dr.supside ? -1 : 1));
        } else if (G.vp.active || G.mouse_y >= ui_bar_top())
            set_volume(G.set.volume + e->value * 5);
        else if (G.view == V_EQ)
            eq_set_band(G.eq_band, G.set.eq_gains[G.eq_band] + e->value);
        else if (G.view == V_THEMES)
            theme_set(G.theme_idx - e->value, 0);
        else if (G.view == V_VIDEOS)
            list_move(-e->value * MAX(G.vid_cols, 1));
        else if (G.view == V_GAMES)
            list_move(-e->value * MAX(G.game_cols, 1));
        else if (G.view == V_HOME)
            break;
        else if (G.view == V_SETTINGS) { /* the wheel scrolls the page; the selection stays */
            list_t *l = &G.lists[V_SETTINGS];
            l->free_scroll = 1;
            l->top = MAX(0, l->top - e->value * 2);
            G.dirty |= DIRTY_FULL;
        }
        else if (G.view == V_YOUTUBE)
            list_move(-e->value * MAX(G.yt_cols, 1));
        else
            list_move(-e->value * 3);
        break;
    }
}

/* ---------------- touch gestures ----------------
 * tap on a list row = play/open it (no double tap needed)
 * drag on a list    = scroll it
 * sliders, buttons  = same as the mouse (drag works on seek/volume/EQ) */

static void touch_transform(int *x, int *y)
{
    const int M = 65535;
    int ax = *x, ay = *y;
    switch (G.set.touch_orient) {
    case 1: *x = M - ay; *y = ax; break;     /* rotated 90 */
    case 2: *x = M - ax; *y = M - ay; break; /* rotated 180 */
    case 3: *x = ay; *y = M - ax; break;     /* rotated 270 */
    case 4: *x = M - ax; break;              /* mirrored left-right */
    case 5: *y = M - ay; break;              /* mirrored up-down */
    case 6: *x = ay; *y = ax; break;         /* swapped axes */
    case 7: *x = M - ay; *y = M - ax; break; /* swapped + mirrored */
    }
}

static void touch_begin(void)
{
    if (droid_begin()) {
        G.touch_down = G.touch_mode = 1;
        G.touch_hit.action = A_NONE;
        return;
    }
    G.osk_want = 1;
    G.touch_down = 1;
    G.touch_scrolling = 0;
    G.touch_start_x = G.mouse_x;
    G.touch_start_y = G.mouse_y;
    const hit_t *hp = ui_hit_test(G.mouse_x, G.mouse_y);
    if (hp && hp->action == A_LIST && !G.dialog) {
        G.touch_hit = *hp; /* tap or scroll: decided when the finger moves or lifts */
        G.touch_start_top = G.lists[G.view].top;
        return;
    }
    G.touch_hit.action = A_NONE;
    mouse_down();
}

static void touch_move(void)
{
    if (G.dr.down) {
        droid_move();
        return;
    }
    if (G.touch_hit.action != A_LIST) {
        pointer_moved(1); /* dragging a slider */
        return;
    }
    int dy = G.mouse_y - G.touch_start_y;
    int rh = G.view == V_VIDEOS    ? MAX(G.vid_row_h, 1)
             : G.view == V_YOUTUBE ? MAX(G.yt_row_h, 1)
             : G.view == V_GAMES   ? MAX(G.game_row_h, 1)
                                   : ui_row_h();
    if (!G.touch_scrolling && abs(dy) > rh / 3)
        G.touch_scrolling = 1;
    if (G.touch_scrolling) {
        list_t *l = &G.lists[G.view];
        l->free_scroll = 1;
        l->top = MAX(0, G.touch_start_top - dy / rh);
        G.dirty |= DIRTY_FULL;
    }
}

static void touch_end(void)
{
    G.touch_down = 0;
    if (G.dr.down) {
        droid_end();
        return;
    }
    if (G.touch_hit.action == A_LIST) {
        if (!G.touch_scrolling && G.touch_hit.arg >= 0) {
            G.lists[G.view].sel = G.touch_hit.arg;
            activate();
        }
    } else {
        mouse_up();
    }
    G.touch_hit.action = A_NONE;
    G.dirty |= DIRTY_FULL;
}

/* ---------------- console ---------------- */

static void console_graphics(int on)
{
    if (tty_fd < 0)
        tty_fd = open("/dev/tty1", O_RDWR | O_CLOEXEC);
    if (tty_fd >= 0)
        ioctl(tty_fd, KDSETMODE, on ? KD_GRAPHICS : KD_TEXT);
}

/* ---------------- periodic work ---------------- */

/* While a video plays, the pictures are shown by this thread: a step that
 * takes long makes them late. Each step is timed and the longest one is
 * named in the video log line (video.c). */
#define STEP(name, code)                                         \
    do {                                                         \
        int64_t step0_ = now_ms();                               \
        code;                                                    \
        if (G.vp.active && G.as.state == AS_PLAYING)             \
            video_note_step(name, (double)(now_ms() - step0_)); \
    } while (0)

static int periodic(void)
{
    int64_t now = now_ms();
    int busy = lib_busy();
    static int64_t last_bt_tick;
    STEP("input", input_tick());
    STEP("box", diag_check(); box_check(); usbpc_check(); sysup_tick());
    padmap_tick(now_ms());
    static int64_t last_touchdrv;
    if (now - last_touchdrv >= 3000) { /* kept drivers, also after a replug */
        last_touchdrv = now;
        STEP("touch", touchdrv_tick());
    }
    static int64_t last_aa_tick;
    if (now - last_aa_tick >= 1000) {
        last_aa_tick = now;
        STEP("android-auto", aa_tick());
    }
    if (G.bt_ok && now - last_bt_tick >= 1000) {
        last_bt_tick = now;
        STEP("bluetooth", bt_tick(); handle_bt(); bt_tell());
        if (live_now()) /* AVRCP position moves every second */
            G.dirty |= DIRTY_BAR;
    }

    unsigned removed = L.remove_gen; /* only this thread changes it */
    lib_watch_tick();
    if (removed != L.remove_gen) { /* the lists still have files that are gone */
        libview_rebuild();
        if (!G.cwd)
            folder_open(NULL, NULL);
        G.dirty |= DIRTY_FULL;
    }
    lib_lock();
    unsigned gen = L.gen, mgen = L.meta_gen;
    lib_unlock();
    if (gen != G.lib_gen_seen && (now - last_lib_rebuild > 700 || !busy)) {
        libview_rebuild();
        if (!G.cwd)
            folder_open(NULL, NULL);
    }
    if (mgen != G.meta_gen_seen && now - last_meta_redraw > 1000) {
        G.meta_gen_seen = mgen;
        last_meta_redraw = now;
        if (G.view == V_LIBRARY || G.view == V_VIDEOS || (droid_on() && (G.view == V_QUEUE || G.view == V_PLAYLISTS)))
            G.dirty |= DIRTY_FULL;
    }
    /* network: every 2 s, every second while joining a Wi-Fi network */
    if (now >= G.net_next) {
        G.net_next = now + (NET.connecting[0] || NET.scanning ? 1000 : 2000);
        int was_online = NET.online;
        STEP("network", net_tick());
        if (NET.connecting[0] && now - NET.connect_since > 40000) {
            char why[96];
            net_fail_reason(why, sizeof why);
            LOG("net: could not join %s: %s", NET.connecting, why);
            toast("Could not join %s: %s", NET.connecting, why);
            NET.connecting[0] = 0;
        }
        if (NET.online != was_online && G.net_gen_seen) /* not at start-up */
            toast(NET.online ? "Connected to the internet (%s)" : "Network connection lost%s",
                  NET.online ? NET.online_ip : "");
        if (NET.gen != G.net_gen_seen) {
            G.net_gen_seen = NET.gen ? NET.gen : 1;
            if (G.view == V_NETWORK || G.view == V_YOUTUBE || G.view == V_YTMUSIC || G.view == V_SETTINGS)
                G.dirty |= DIRTY_FULL;
        }
    }
    /* YouTube: new results or thumbnails */
    yt_lock();
    unsigned yg0 = YT.res[YT_VIDEO].gen, yg1 = YT.res[YT_MUSIC].gen, tg = YT.thumb_gen;
    yt_unlock();
    if (yg0 != G.yt_gen_seen[YT_VIDEO] || yg1 != G.yt_gen_seen[YT_MUSIC] || tg != G.yt_thumb_seen) {
        G.yt_gen_seen[YT_VIDEO] = yg0;
        G.yt_gen_seen[YT_MUSIC] = yg1;
        G.yt_thumb_seen = tg;
        if (G.view == V_YOUTUBE || G.view == V_YTMUSIC || G.view == V_SETTINGS)
            G.dirty |= DIRTY_FULL;
    }
    if (G.vpos_seen != vpos_serial() && !G.vp.active && G.vchip == G.nchips + 1)
        vfilter_rebuild(); /* Continue watching changed */
    if (G.vpos_due && now >= G.vpos_due) {
        int64_t s0 = now_ms();
        if (G.data_ok && vpos_save() < 0)
            LOG("main: cannot save video positions: %s", strerror(errno));
        G.vpos_due = 0;
        if (G.vp.active)
            video_note_step("save", (double)(now_ms() - s0));
    }

    audio_get_status(&G.as);
    if (G.as.state != last_state || G.as.serial != last_serial) {
        last_state = G.as.state;
        last_serial = G.as.serial;
        G.dirty |= DIRTY_FULL;
    }
    int sec = (int)G.as.pos;
    if (sec != last_sec) {
        last_sec = sec;
        G.dirty |= DIRTY_BAR;
        if (G.view == V_HOME && G.as.state == AS_PLAYING && !G.game_full)
            G.dirty |= DIRTY_FULL; /* the progress on the Now Playing card */
    }
    static int last_min = -1;
    if (G.view == V_HOME && (int)(time(NULL) / 60) != last_min) { /* the clock */
        last_min = (int)(time(NULL) / 60);
        G.dirty |= DIRTY_FULL;
    }
    if (G.games_gen_seen != GL.gen && G.view == V_GAMES)
        gfilter_rebuild();
    if (toast_visible && now > G.toast_until) {
        toast_visible = 0;
        G.dirty |= DIRTY_FULL;
    }
    if (G.view == V_SETTINGS && now - last_info_redraw > 2000) {
        last_info_redraw = now;
        G.dirty |= DIRTY_FULL;
    }
    static int64_t last_stats_redraw;
    if (G.set.stats && now - last_stats_redraw >= 1000) { /* the statistics panel: once a second */
        last_stats_redraw = now;
        G.dirty |= DIRTY_FULL;
    }
    /* persistence: debounced settings/queue, playback position every 60 s */
    if (G.as.state == AS_PLAYING && now - G.last_pos_save > 60000)
        G.settings_due = now;
    if ((G.settings_due && now >= G.settings_due) || (G.queue_due && now >= G.queue_due))
        STEP("save", save_state_now());
    /* display hotplug: retry when no screen was connected at boot */
    if (!gfx_ready() && !no_display && now >= display_retry_at) {
        display_retry_at = now + 5000;
        if (gfx_init(0, 0) == 0) {
            LOG("main: display found (%s)", gfx_backend());
            G.dirty |= DIRTY_FULL;
        }
    }
    if (G.cursor_vis && now - G.mouse_seen > 4000 && !G.drag) {
        G.cursor_vis = 0;
        cursor_dirty = 1;
    }

    int timeout = G.as.state == AS_PLAYING || G.as.state == AS_LOADING ? 250 : busy ? 500 : 1000;
    if (G.vp.active)
        STEP("video", timeout = MIN(timeout, video_tick(now)));
    if (toast_visible)
        timeout = (int)MIN((int64_t)timeout, MAX(G.toast_until - now, 10));
    if (G.cursor_vis)
        timeout = MIN(timeout, 1000);
    return timeout;
}

/* ---------------- render test (CI screenshots) ---------------- */

/* the video screen turned to both sides: pictures of it, and taps land on its buttons */
static int video_turn_test(const char *prefix)
{
    char path[1024];
    int rc = 0, pw = gfx_surface()->w, ph = gfx_surface()->h;
    char *vp = xstrdup(G.vidv[0]->path);
    for (int i = 0; i < 3; i++) {
        static const struct { int deg; const char *name; } k[3] = { { 0, "0" }, { 90, "right" }, { 270, "left" } };
        G.set.v_turn = i == 2 ? 90 : k[i].deg;
        video_start(vp, 0);
        if (i == 2) /* turned while it plays */
            video_action(A_V_TURN, -1);
        vframe_t f;
        int w = k[i].deg ? ph : pw, h = k[i].deg ? pw : ph, got = 0;
        for (int64_t t1 = now_ms(); now_ms() - t1 < 8000 && !got && G.vp.active; usleep(20000)) {
            handle_audio();
            video_take(NULL, NULL);
            got = video_current(&f) && f.px && f.w <= w && f.h <= h && (f.w == w || f.h == h);
        }
        video_show_controls(600000);
        G.vp.bubble[0] = 0;
        ui_render_video(DIRTY_FULL);
        snprintf(path, sizeof path, "%s-video-turn-%s.ppm", prefix, k[i].name);
        rc |= gfx_save_ppm(path) < 0;
        printf("wrote %s\n", path);
        int tap = 0;
        for (int n = 0; n < G.nhits; n++)
            if (G.hits[n].action == A_V_FWD) { /* its middle on the screen, and back */
                int x = (G.hits[n].x + G.hits[n].w / 2) * 65535 / (w - 1), y = (G.hits[n].y + G.hits[n].h / 2) * 65535 / (h - 1);
                int sx = k[i].deg == 90 ? 65535 - y : k[i].deg == 270 ? y : x, sy = k[i].deg == 90 ? x : k[i].deg == 270 ? 65535 - x : y;
                gfx_turn_point(&sx, &sy);
                const hit_t *q = ui_hit_test(sx * (w - 1) / 65535, sy * (h - 1) / 65535);
                tap = q && q->action == A_V_FWD;
            }
        int size = gfx_surface()->w == w && gfx_surface()->h == h;
        printf("video turned (%s): picture %s, size %s, taps %s\n", k[i].name, got ? "ok" : "MISSING", size ? "ok" : "WRONG", tap ? "ok" : "WRONG");
        rc |= !got || !size || !tap;
        video_exit();
    }
    G.set.v_turn = 0;
    int bad = gfx_turn_test();
    printf("video turned: %d pixels in the wrong place\n", bad);
    rc |= bad != 0;
    rc |= gfx_turn() != 0 || gfx_surface()->w != pw;
    G.view = V_HOME;
    free(vp);
    return rc;
}

static int run_render_test(const char *prefix)
{
    int64_t t0 = now_ms();
    while ((lib_busy() || lib_thumbs_pending()) && now_ms() - t0 < 60000)
        usleep(100000);
    libview_rebuild();
    folder_open(NULL, NULL);
    playlists_reload();
    list_outputs();
    games_refresh();
    if (G.libn > 0) {
        library_play_all(G.libn > 1 ? 1 : 0);
        int64_t t1 = now_ms();
        while (now_ms() - t1 < 5000) {
            handle_audio();
            if (G.as.state == AS_PLAYING || G.as.state == AS_ERROR)
                break;
            usleep(50000);
        }
        usleep(1500000); /* let the position advance where an ALSA device exists */
        handle_audio();
    }
    G.toast[0] = 0;
    toast_visible = 0;
    G.toast_until = 0;
    if (getenv("TM_ANDROID_SHOTS")) { /* only these: quick to look at while drawing */
        const char *what = getenv("TM_ANDROID_SHOTS"); /* "video" = only the video screen */
        if (!strcmp(what, "video")) {
            G.set.layout = LAYOUT_ANDROID;
            return G.vidn > 0 ? video_turn_test(prefix) : 1;
        }
        int bad = droid_shots(prefix);
        if (G.vidn > 0)
            bad |= video_turn_test(prefix);
        audio_stop();
        return bad;
    }
    static const struct {
        int view;
        const char *name;
    } shots[] = { { V_HOME, "home" },       { V_GAMES, "retro-games" },
                  { V_NOW, "now-playing" }, { V_LIBRARY, "library" }, { V_VIDEOS, "videos" }, { V_FOLDERS, "folders" },
                  { V_QUEUE, "queue" },     { V_DEVICES, "devices" }, { V_EQ, "equalizer" },
                  { V_THEMES, "themes" },   { V_SETTINGS, "settings" },
                  { V_BT, "bluetooth" },    { V_YOUTUBE, "youtube" }, { V_YTMUSIC, "youtube-music" },
                  { V_NETWORK, "network" } };
    int rc = 0;
    char path[1024];
    for (size_t i = 0; i < ARRAY_LEN(shots); i++) {
        G.view = shots[i].view;
        if (G.view == V_FOLDERS && G.fen > 0 && G.fe[0].kind == FE_VOLUME) {
            char *p = xstrdup(G.fe[0].path);
            folder_open(p, NULL);
            free(p);
        }
        ui_render(1);
        snprintf(path, sizeof path, "%s-%s.ppm", prefix, shots[i].name);
        if (gfx_save_ppm(path) < 0)
            rc = 1;
        printf("wrote %s\n", path);
    }
    /* the start-up and shut-down animation, each at one moment */
    {
        static const struct {
            int mode;
            double t;
            const char *name;
        } sp[] = { { SPLASH_START, 1.3, "startup" }, { SPLASH_OFF, 0.5, "shutdown" }, { SPLASH_RESTART, 0.5, "restart" } };
        for (size_t i = 0; i < ARRAY_LEN(sp); i++) {
            ui_render_splash(sp[i].mode, sp[i].t, 0);
            snprintf(path, sizeof path, "%s-%s.ppm", prefix, sp[i].name);
            if (gfx_save_ppm(path) < 0)
                rc = 1;
            printf("wrote %s\n", path);
        }
    }
    /* the car and TV box layouts, in the views they change most */
    {
        static const struct {
            int view;
            const char *name;
        } cs[] = { { V_HOME, "home" }, { V_NOW, "now-playing" }, { V_LIBRARY, "library" },
                   { V_VIDEOS, "videos" }, { V_QUEUE, "queue" }, { V_BT, "bluetooth" }, { V_SETTINGS, "settings" } };
        for (int l = LAYOUT_CAR; l <= LAYOUT_TV; l++) {
            G.set.layout = l;
            ui_invalidate_art();
            for (size_t i = 0; i < ARRAY_LEN(cs); i++) {
                G.view = cs[i].view;
                ui_render(1);
                snprintf(path, sizeof path, "%s-%s-%s.ppm", prefix, l == LAYOUT_CAR ? "car" : "tv", cs[i].name);
                if (gfx_save_ppm(path) < 0)
                    rc = 1;
                printf("wrote %s\n", path);
            }
        }
        G.set.layout = LAYOUT_STD;
        ui_invalidate_art();
    }
    rc |= droid_shots(prefix);
    /* Home, Library and Now Playing in every theme */
    for (int t = 0; t < nthemes; t++) {
        G.theme_idx = t;
        static const int tv[3] = { V_LIBRARY, V_NOW, V_HOME };
        static const char *tn[3] = { "library", "now-playing", "home" };
        for (int k = 0; k < 3; k++) {
            G.view = tv[k];
            ui_render(1);
            snprintf(path, sizeof path, "%s-theme-%02d-%s-%s.ppm", prefix, t + 1, themes[t].id, tn[k]);
            if (gfx_save_ppm(path) < 0)
                rc = 1;
        }
    }
    printf("wrote %d theme screenshots\n", nthemes * 3);

    /* Retro Games: the search, then a game on the screen, its touch buttons and its menu */
    G.view = V_GAMES;
    str_copy(G.search[SEARCH_GAMES], sizeof G.search[SEARCH_GAMES], "test");
    gfilter_rebuild();
    ui_render(1);
    snprintf(path, sizeof path, "%s-retro-games-search.ppm", prefix);
    if (gfx_save_ppm(path) < 0)
        rc = 1;
    printf("wrote %s (%d of %d games match)\n", path, G.gfn, GL.n);
    G.search[SEARCH_GAMES][0] = 0;
    gfilter_rebuild();
    int gi = -1, ni = -1; /* the first Game Boy game, and the built-in one */
    for (int i = 0; i < G.gfn; i++) {
        if (GL.v[G.gf[i]].platform == GP_NATIVE)
            ni = ni < 0 ? G.gf[i] : ni;
        else
            gi = gi < 0 ? G.gf[i] : gi;
    }
    if (gi >= 0) {
        printf("game: starting %s\n", GL.v[gi].title);
        game_open(gi);
        int frames = 0;
        int64_t t1 = now_ms();
        while (G.game_full && now_ms() - t1 < 3000) {
            handle_games();
            if (game_take_frame(G.game_px)) {
                G.game_px_ok = 1;
                frames++;
            }
            usleep(10000);
        }
        printf("game: %s, %d pictures in 3 s\n", G.game_full ? "running" : "NOT RUNNING", frames);
        if (!G.game_full || frames < 30)
            rc = 1;
        static const struct {
            int touch, menu;
            const char *name;
        } gs[] = { { 0, 0, "game" }, { 1, 0, "game-touch" }, { 0, 1, "game-menu" } };
        for (size_t i = 0; i < ARRAY_LEN(gs) && G.game_full; i++) {
            G.touch_mode = gs[i].touch;
            if (gs[i].menu)
                game_menu_open(1);
            ui_render_game(DIRTY_FULL);
            snprintf(path, sizeof path, "%s-%s.ppm", prefix, gs[i].name);
            if (gfx_save_ppm(path) < 0)
                rc = 1;
            printf("wrote %s\n", path);
        }
        G.touch_mode = 0;
        game_close();
        printf("game: %s after Quit\n", G.game_full ? "STILL FULL SCREEN" : "closed");
        if (G.game_full)
            rc = 1;
    }
    if (ni >= 0) { /* Cab Rush: start a game, drive a little, then its screen and touch controls */
        printf("cab rush: starting\n");
        game_open(ni);
        int frames = 0;
        int64_t t1 = now_ms();
        while (G.game_full && now_ms() - t1 < 3500) {
            int64_t el = now_ms() - t1;
            unsigned keys = el < 400 ? GB_START : el < 600 ? 0 : el < 2200 ? GB_UP : GB_UP | GB_RIGHT;
            if (keys != G.game_keys) {
                G.game_keys = keys;
                game_buttons_apply();
            }
            handle_games();
            if (game_take_frame(G.game_px)) {
                G.game_px_ok = 1;
                frames++;
            }
            usleep(10000);
        }
        G.game_keys = 0;
        game_buttons_apply();
        int fw, fh, fk;
        game_frame_size(&fw, &fh, &fk);
        printf("cab rush: %s, %d pictures in 3.5 s, %dx%d picture x%d\n", G.game_full ? "running" : "NOT RUNNING",
               frames, fw, fh, fk);
        if (!G.game_full || frames < 60)
            rc = 1;
        for (int t = 0; t < 2 && G.game_full; t++) {
            G.touch_mode = t;
            ui_render_game(DIRTY_FULL);
            snprintf(path, sizeof path, "%s-cab-rush%s.ppm", prefix, t ? "-touch" : "");
            if (gfx_save_ppm(path) < 0)
                rc = 1;
            printf("wrote %s\n", path);
        }
        G.touch_mode = 0;
        game_close();
        printf("cab rush: %s after Quit\n", G.game_full ? "STILL FULL SCREEN" : "closed");
        if (G.game_full)
            rc = 1;
        G.view = V_HOME;
        ui_render(1);
        snprintf(path, sizeof path, "%s-home-continue.ppm", prefix);
        if (gfx_save_ppm(path) < 0)
            rc = 1;
        printf("wrote %s\n", path);
    }
    /* Dreamcast: the file is listed, Flycast (a stand-in script here) runs
     * with the display handed over, and the player comes back when it ends */
    {
        int di = -1;
        for (int i = 0; i < GL.n && di < 0; i++)
            if (GL.v[i].platform == GP_DC)
                di = i;
        if (di < 0) {
            printf("dreamcast: NO ENTRY (TM_FLYCAST and a .chd file in Games are needed)\n");
            rc = 1;
        } else {
            printf("dreamcast: starting %s\n", GL.v[di].title);
            G.view = V_GAMES;
            game_open(di);
            int was = G.dc_full;
            int64_t t1 = now_ms();
            while (G.dc_full && now_ms() - t1 < 5000) {
                if (dc_poll())
                    dc_finish();
                usleep(20000);
            }
            const char *last;
            int code = dc_result(&last);
            printf("dreamcast: %s, %s, Flycast ended with %d (%s)\n", was ? "handed over" : "NOT HANDED OVER",
                   G.dc_full ? "STILL AWAY" : "back in the player", code, last);
            if (!was || G.dc_full || code != 0)
                rc = 1;
        }
    }
    G.theme_idx = 0;
    /* Settings scrolled to the end: the last row and the system information */
    G.view = V_SETTINGS;
    G.lists[V_SETTINGS].sel = list_count(V_SETTINGS) - 1;
    G.lists[V_SETTINGS].free_scroll = 0;
    ui_render(1);
    snprintf(path, sizeof path, "%s-settings-end.ppm", prefix);
    if (gfx_save_ppm(path) < 0)
        rc = 1;
    printf("wrote %s\n", path);
    G.lists[V_SETTINGS].sel = G.lists[V_SETTINGS].top = 0;

    G.view = V_LIBRARY;
    G.dialog = DLG_SHUTDOWN;
    ui_render(1);
    snprintf(path, sizeof path, "%s-dialog.ppm", prefix);
    if (gfx_save_ppm(path) < 0)
        rc = 1;
    printf("wrote %s\n", path);
    G.dialog = DLG_NONE;

    /* Settings: screen brightness goes down in steps and back to full */
    {
        int seen[16], n = 0, was = G.set.brightness;
        G.set.brightness = 100;
        for (int i = 0; i < 9; i++) {
            G.set.brightness = G.set.brightness <= GFX_BRIGHT_MIN ? 100 : MAX(GFX_BRIGHT_MIN, G.set.brightness - 10);
            seen[n++] = G.set.brightness;
        }
        int ok = seen[0] == 90 && seen[7] == GFX_BRIGHT_MIN && seen[8] == 100 && gfx_dim_check() == 0;
        printf("brightness: steps %d .. %d then %d, darker colours %s\n", seen[0], seen[7], seen[8],
               gfx_dim_check() == 0 ? "right" : "WRONG");
        if (!ok)
            rc = 1;
        G.set.brightness = was;
    }

    /* RK3328 TV box: the internal memory rows in Settings and their dialogs */
    {
        int was = G.box, n0 = list_count(V_SETTINGS);
        G.box = 1;
        printf("box: %d settings rows, %d with the box rows\n", n0 - (was ? SET_BOX_ROWS : 0), list_count(V_SETTINGS));
        if (list_count(V_SETTINGS) != G.nouts + SET_FIXED_COUNT || set_kind(SET_BOX_BACKUP) != SET_BOX_BACKUP)
            rc = 1;
        G.box = 0;
        if (list_count(V_SETTINGS) != G.nouts + SET_FIXED_COUNT - SET_BOX_ROWS || set_kind(SET_BOX_BACKUP) != SET_REBOOT ||
            set_kind(SET_DIAG) != SET_DIAG) {
            printf("box: FAILED: wrong rows without the box\n");
            rc = 1;
        }
        G.box = 1;
        G.view = V_SETTINGS;
        G.lists[V_SETTINGS].sel = G.nouts + SET_BOX_INSTALL;
        G.lists[V_SETTINGS].free_scroll = 0;
        G.box_state = BOX_RUNNING;
        G.box_op = SET_BOX_BACKUP;
        G.set.stats = 1;
        toast("Backing up the internal memory to USB DRIVE: 37%% (10.7 GB of 29.1 GB). Do not unplug.");
        ui_render(1);
        snprintf(path, sizeof path, "%s-box-settings.ppm", prefix);
        if (gfx_save_ppm(path) < 0)
            rc = 1;
        printf("wrote %s\n", path);
        G.toast[0] = 0;
        G.toast_until = 0;
        G.box_state = BOX_IDLE;
        static const int dlg[] = { DLG_BOX_BACKUP, DLG_BOX_INSTALL, DLG_BOX_RESTORE, DLG_ABOUT, DLG_PADMAP };
        static const char *const dn[] = { "backup", "install", "restore", "about", "padmap" };
        /* the game pad buttons dialog, two buttons in */
        G.padmap_have = 1;
        G.padmap_step = 2;
        G.padmap_codes[0] = BTN_EAST;
        G.padmap_codes[1] = BTN_SOUTH;
        G.padmap_vid = 0x057e;
        G.padmap_pid = 0x2009;
        G.padmap_until = now_ms() + 6000;
        str_copy(G.padmap_name, sizeof G.padmap_name, "Wireless Gamepad");
        for (int k = 0; k < 5; k++) {
            G.dialog = dlg[k];
            ui_render(1);
            snprintf(path, sizeof path, "%s-box-dialog-%s.ppm", prefix, dn[k]);
            if (gfx_save_ppm(path) < 0)
                rc = 1;
            printf("wrote %s\n", path);
        }
        G.dialog = DLG_NONE;
        G.set.stats = 0;
        G.box = was;
        G.lists[V_SETTINGS].sel = G.lists[V_SETTINGS].top = 0;
    }

    /* the on-screen keyboard: YouTube search (letters), Wi-Fi password (symbols) */
    G.view = V_YOUTUBE;
    G.search_focus[YT_VIDEO] = 1;
    str_copy(G.search[YT_VIDEO], sizeof G.search[YT_VIDEO], "lofi hip");
    G.osk_want = 1;
    G.osk_shift = 1;
    ui_render(1);
    snprintf(path, sizeof path, "%s-keyboard.ppm", prefix);
    if (gfx_save_ppm(path) < 0)
        rc = 1;
    printf("wrote %s\n", path);
    G.view = V_NETWORK;
    str_copy(G.wifi_ssid, sizeof G.wifi_ssid, "HomeWiFi");
    str_copy(G.wifi_pass, sizeof G.wifi_pass, "secret");
    G.osk_page = 1;
    G.osk_shift = 0;
    G.dialog = DLG_WIFI_PASS;
    ui_render(1);
    snprintf(path, sizeof path, "%s-keyboard-wifi.ppm", prefix);
    if (gfx_save_ppm(path) < 0)
        rc = 1;
    printf("wrote %s\n", path);
    G.dialog = DLG_NONE;
    G.osk_want = G.osk_page = 0;
    G.search_focus[YT_VIDEO] = 0;
    G.search[YT_VIDEO][0] = 0;
    memset(G.wifi_pass, 0, sizeof G.wifi_pass);
    {
        /* a TV box whose built-in Wi-Fi chip has no driver: the view names the chip */
        net_state_t keep = NET;
        NET.nifs = 0;
        NET.wifi_if[0] = 0;
        str_copy(NET.chip, sizeof NET.chip, "South Silicon Valley SSV6051P, 3030:3030, no driver for it in this version");
        ui_render(1);
        snprintf(path, sizeof path, "%s-network-chip.ppm", prefix);
        if (gfx_save_ppm(path) < 0)
            rc = 1;
        printf("wrote %s\n", path);
        NET = keep;
    }

    /* Android Auto: with TM_AAHELPER set to the fake helper (tests/fake-bsp-aa.py)
     * a "phone" connects and projects; the picture must show, and a tap in
     * the middle of the screen must reach the phone in picture pixels */
    if (getenv("TM_AAHELPER")) {
        surface_t *sf = gfx_surface();
        aa_init(sf ? sf->w : 1280, sf ? sf->h : 720);
        int64_t t1 = now_ms();
        while (!G.aa_full && now_ms() - t1 < 10000) {
            handle_aa();
            usleep(20000);
        }
        vframe_t f;
        int got = 0;
        while (G.aa_full && !got && now_ms() - t1 < 15000) {
            handle_aa();
            video_take(NULL, NULL);
            got = video_current(&f);
            usleep(20000);
        }
        usleep(300000); /* a few more pictures: the newest is shown */
        video_take(NULL, NULL);
        printf("android auto: %s, first picture %s\n", G.aa_full ? "projecting" : "NOT PROJECTING",
               got ? "shown" : "MISSING");
        if (!got)
            rc = 1;
        ui_render_aa(DIRTY_FULL);
        snprintf(path, sizeof path, "%s-android-auto.ppm", prefix);
        if (gfx_save_ppm(path) < 0)
            rc = 1;
        printf("wrote %s\n", path);
        G.mouse_x = sf ? sf->w / 2 : 640;
        G.mouse_y = sf ? sf->h / 2 : 360;
        aa_pointer(AA_TOUCH_DOWN);
        aa_pointer(AA_TOUCH_UP);
        aa_on_key(KEY_ENTER, 1);
        aa_on_key(KEY_ENTER, 0);
        aa_on_key(KEY_ESC, 1);
        aa_on_key(KEY_ESC, 0);
        printf("android auto: %s after Esc\n", G.aa_full ? "STILL FULL SCREEN" : "back to the player");
        if (G.aa_full)
            rc = 1;
        audio_stop();
    }
    G.view = V_AAUTO;
    ui_render(1);
    snprintf(path, sizeof path, "%s-android-auto-view.ppm", prefix);
    if (gfx_save_ppm(path) < 0)
        rc = 1;
    printf("wrote %s\n", path);
    aa_shutdown();

    /* video playback: the overlay, the Options sheet, the resume question */
    if (G.vidn > 0) {
        char *vp = xstrdup(G.vidv[0]->path);
        video_start(vp, 0);
        vframe_t f;
        int64_t t1 = now_ms();
        int got = 0;
        while (now_ms() - t1 < 10000 && !got) {
            handle_audio();
            double w;
            video_take(NULL, &w);
            got = video_current(&f);
            if (!G.vp.active)
                break;
            usleep(20000);
        }
        printf("video: %s first picture %s\n", path_basename(vp), got ? "shown" : "MISSING");
        if (!got)
            rc = 1;
        if (G.vp.active) {
            G.vp.controls = 1;
            G.vp.controls_until = now_ms() + 600000;
            if (G.vp.nsubch > 1)
                G.vp.subch = 1;
            static const struct {
                int sheet;
                const char *name;
            } vs[] = { { 0, "video" }, { 1, "video-options" }, { 2, "video-statistics" } };
            for (size_t i = 0; i < ARRAY_LEN(vs); i++) {
                G.vp.sheet = vs[i].sheet == 1;
                G.set.stats = vs[i].sheet == 2; /* the panel with the live video log */
                ui_render_video(DIRTY_FULL);
                snprintf(path, sizeof path, "%s-%s.ppm", prefix, vs[i].name);
                if (gfx_save_ppm(path) < 0)
                    rc = 1;
                printf("wrote %s\n", path);
            }
            G.set.stats = 0;
            video_exit();
        }
        rc |= video_turn_test(prefix);
        str_copy(G.vp.pending, sizeof G.vp.pending, vp);
        G.vp.pending_pos = 754;
        G.view = V_VIDEOS;
        open_dialog(DLG_RESUME, track_title(G.vidv[0]));
        ui_render(1);
        snprintf(path, sizeof path, "%s-dialog-resume.ppm", prefix);
        if (gfx_save_ppm(path) < 0)
            rc = 1;
        printf("wrote %s\n", path);
        G.dialog = DLG_NONE;
        free(vp);
    }
    /* the phone's Home key, which stands in for its power button */
    if (G.phone) {
        in_event_t e = { .type = IE_KEY, .code = KEY_HOME };
        in_event_t v = { .type = IE_KEY, .code = KEY_VOLUMEUP };
        int ok[8];
        G.dialog = DLG_NONE;
        G.view = V_LIBRARY;
#define PRESS(ev) (ev.value = 1, phone_input(&ev), ev.value = 0, phone_input(&ev))
        PRESS(e);
        ok[0] = G.view == V_HOME && !PH.dark;
        PRESS(e);
        ok[1] = PH.dark;
        PRESS(v); /* only switches the screen on: the volume stays */
        ok[2] = !PH.dark && !PH.eat;
        e.value = 1;
        phone_input(&e);
        int w1 = phone_keys_tick(5000); /* not held long enough yet */
        ok[3] = G.dialog == DLG_NONE && w1 <= PHONE_HOLD_MS;
        usleep((PHONE_HOLD_MS + 50) * 1000);
        phone_keys_tick(5000);
        e.value = 0;
        phone_input(&e);
        ok[4] = G.dialog == DLG_POWER;
        in_event_t tp = { .type = IE_BUTTON, .code = BTN_LEFT, .touch = 1 };
        phone_screen(0);
        PRESS(tp);
        ok[7] = PH.dark;
        PRESS(tp);
        ok[7] = ok[7] && !PH.dark;
        G.dialog = DLG_NONE;
        int was = G.set.volume;
        set_volume(75);
        v.code = KEY_VOLUMEDOWN;
        PRESS(v);
        ok[5] = G.set.volume == 60;
        v.code = KEY_VOLUMEUP;
        v.value = 1;
        phone_input(&v);
        usleep((PHONE_VOL_WAIT + 20) * 1000);
        int w2 = phone_keys_tick(5000);
        v.value = 0;
        phone_input(&v);
        usleep((PHONE_VOL_EVERY + 20) * 1000);
        phone_keys_tick(5000);
        ok[6] = G.set.volume == 80 && w2 <= PHONE_VOL_EVERY && !PH.vol;
        set_volume(was);
        G.dialog = DLG_POWER;
        static const char *const what[] = { "short = home", "twice = screen off", "volume = screen on",
                                            "no menu before the hold time", "held = power menu",
                                            "volume key = one step", "volume key held = more steps",
                                            "two taps = screen on" };
        for (int i = 0; i < 8; i++) {
            printf("phone key: %s: %s\n", what[i], ok[i] ? "ok" : "FAILED");
            if (!ok[i])
                rc = 1;
        }
#undef PRESS
        ui_render(1);
        snprintf(path, sizeof path, "%s-dialog-power.ppm", prefix);
        if (gfx_save_ppm(path) < 0)
            rc = 1;
        printf("wrote %s\n", path);
        G.dialog = DLG_NONE;
    }
    games_shutdown();
    audio_stop();
    audio_shutdown();
    video_shutdown();
    lib_shutdown();
    return rc;
}

/* ---------------- main ---------------- */

static void usage(void)
{
    printf(TM_PLAYER_NAME " %s - fullscreen music player\n\n"
           "usage: tinymusic [options]\n"
           "  --data DIR          settings/playlists directory (default /data/tinymusic)\n"
           "  --media DIR         treat DIR as connected storage (desktop testing; repeatable)\n"
           "  --no-display        run without a screen (keyboard control only)\n"
           "  --open WHAT         start with a view (\"Map\") or a video file\n"
           "  --silent            without sound; the volume set stays as it is\n"
           "  --render-test PFX   render every view off-screen to PFX-<view>.ppm and exit\n"
           "  --size WxH          resolution for --render-test (default 1920x1080)\n"
           "  --decode-test F...  decode files without audio output and report\n"
           "  --video-test F...   decode the pictures of video files and report\n"
           "  --eq-test           measure the equalizer's frequency response and exit\n"
           "  --game-test ROM N [PPM]  run a Game Boy ROM for N frames without a screen\n"
           "  --library-test DIR  check that files copied into DIR show up by themselves\n"
           "  --phone-test DIR    check the message, call and contact stores in an empty DIR\n"
           "  --photo-test DIR    read the pictures of tests/make-photos.py; places and pixels of the map\n"
           "  --ring-test VOL     play the message tone on a phone, VOL 0..100\n"
           "  --taxi-test [PPM]   run the built-in Cab Rush game without a screen and report\n"
           "  --touch-driver-test DIR  switch touch drivers in the fake sysfs of TM_SYSFS\n"
           "  --version\n",
           TM_VERSION);
}

int main(int argc, char **argv)
{
    /* block termination signals before any thread exists; handled via signalfd */
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGHUP);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stderr, NULL, _IOLBF, 0);

    const char *data = getenv("TINYMUSIC_DATA") ? getenv("TINYMUSIC_DATA") : "/data/tinymusic";
    const char *render_prefix = NULL, *open_what = NULL;
    int silent = 0;
    int rw = 1920, rh = 1080, decode_from = 0, video_test = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc)
            data = argv[++i];
        else if (!strcmp(argv[i], "--media") && i + 1 < argc)
            lib_add_static_root(argv[++i]);
        else if (!strcmp(argv[i], "--no-display"))
            no_display = 1;
        else if (!strcmp(argv[i], "--render-test") && i + 1 < argc)
            render_prefix = argv[++i];
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &rw, &rh) != 2 || rw < 320 || rh < 240) {
                fprintf(stderr, "bad --size\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--decode-test") || !strcmp(argv[i], "--video-test")) {
            video_test = argv[i][2] == 'v';
            decode_from = i + 1;
            break;
        } else if (!strcmp(argv[i], "--skip-test") && i + 1 < argc) {
            return video_skip_selftest(argv[i + 1]);
        } else if (!strcmp(argv[i], "--eq-test")) {
            return eq_selftest() | loud_selftest();
        } else if (!strcmp(argv[i], "--touch-driver-test") && i + 1 < argc) {
            touchdrv_init(argv[i + 1]);
            return touchdrv_selftest();
        } else if (!strcmp(argv[i], "--game-test") && i + 2 < argc) {
            return game_selftest(argv[i + 1], atoi(argv[i + 2]), i + 3 < argc ? argv[i + 3] : NULL);
        } else if (!strcmp(argv[i], "--library-test") && i + 1 < argc) {
            return lib_selftest(argv[i + 1]);
        } else if (!strcmp(argv[i], "--phone-test") && i + 1 < argc) {
            return phone_selftest(argv[i + 1]);
        } else if (!strcmp(argv[i], "--open") && i + 1 < argc) {
            open_what = argv[++i];
        } else if (!strcmp(argv[i], "--silent")) {
            silent = 1;
        } else if (!strcmp(argv[i], "--photo-test") && i + 1 < argc) {
            return photos_selftest(argv[i + 1]) + map_selftest() + yuvpx_selftest() + gps_selftest("/tmp/bsplayer-gps-test") + route_selftest() + storage_selftest("/tmp/bsplayer-storage-test") > 0;
        } else if (!strcmp(argv[i], "--ring-test") && i + 1 < argc) {
            phone_ring(TONE_MESSAGE, CLAMP(atoi(argv[i + 1]), 0, 100), 0);
            usleep(2500000);
            phone_ring_stop();
            return 0;
        } else if (!strcmp(argv[i], "--taxi-test")) {
            return taxi_selftest(i + 1 < argc ? argv[i + 1] : NULL);
        } else if (!strcmp(argv[i], "--version")) {
            printf(TM_PLAYER_NAME " %s\n", TM_VERSION);
            return 0;
        } else {
            usage();
            return strcmp(argv[i], "--help") ? 2 : 0;
        }
    }

    if (decode_from) {
        int rc = 0;
        if (decode_from >= argc) {
            fprintf(stderr, "--decode-test needs files\n");
            return 2;
        }
        for (int i = decode_from; i < argc; i++)
            rc |= video_test ? video_decode_test(argv[i]) : audio_decode_test(argv[i]);
        return rc;
    }

    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    G.appliance = getenv("TINYMUSIC_APPLIANCE") != NULL;
    G.opos = -1;
    LOG(TM_PLAYER_NAME " %s starting (appliance=%d)", TM_VERSION, G.appliance);

    str_copy(G.data_dir, sizeof G.data_dir, data);
    snprintf(G.settings_file, sizeof G.settings_file, "%s/settings.conf", G.data_dir);
    snprintf(G.queue_file, sizeof G.queue_file, "%s/queue.m3u", G.data_dir);
    snprintf(G.playlist_dir, sizeof G.playlist_dir, "%s/playlists", G.data_dir);
    snprintf(G.vpos_file, sizeof G.vpos_file, "%s/video-positions.txt", G.data_dir);
    G.data_ok = mkdir_p(G.playlist_dir) == 0 && access(G.data_dir, W_OK) == 0;
    if (!G.data_ok)
        LOG("main: %s not writable: settings will not be saved", G.data_dir);
    G.vp.upnext = -1;
    read_board();
    vpos_load(G.vpos_file);
    games_init(G.data_ok ? G.data_dir : NULL);
    touchdrv_init(G.data_ok ? G.data_dir : NULL);
    touchdrv_tick(); /* kept driver choices, before the first touch */
    if (G.data_ok) {
        char *td = xasprintf("%s/thumbs", G.data_dir);
        lib_set_thumb_dir(td);
        lib_set_covers(G.phone);
        free(td);
    }
    settings_defaults(&G.set);
    G.dr.batt = -1;
    G.dr.call_vol = 4;
    G.dr.idle = now_ms();
    G.dr.notif_from = 0;
    if (G.phone)
        G.set.layout = LAYOUT_ANDROID;
    else if (!strcmp(board, "ubislate7dcstar"))
        G.set.layout = LAYOUT_CAR; /* a small touch screen: large buttons, until the user picks another */
    if (!render_prefix)
        settings_load(&G.set, G.settings_file);
    sysup_init();
    if (G.phone)
        G.set.touch_orient = 0;
    if (G.phone && !G.set.android_once) { /* settings of a version before the Android layout */
        G.set.android_once = 1;
        G.set.layout = LAYOUT_ANDROID;
    }
    phone_init(G.data_ok ? G.data_dir : NULL, G.phone);
    if (G.phone && G.data_ok) {
        char md[600];
        snprintf(md, sizeof md, "%s/map", G.data_dir);
        map_init(md);
    }
    if (G.phone) {
        phone_radio(!G.set.airplane);
        phone_data(G.set.data_on, G.set.data_roam, G.set.apn);
    }
    net_keep_looking = G.phone;
    G.theme_idx = theme_find(G.set.theme);
    yt_set_audio_quality(G.set.yt_aq);
    /* before the first picture; full brightness leaves a backlight as it is (a phone's may be off) */
    if (G.set.brightness < 100 || G.phone)
        gfx_set_brightness(G.set.brightness);

    if (font_init() < 0)
        LOG("main: fonts unavailable, the screen will stay blank");
    if (render_prefix) {
        gfx_init(rw, rh);
    } else if (!no_display) {
        if (G.appliance)
            console_graphics(1);
        if (gfx_init(0, 0) < 0) {
            LOG("main: no display yet, running headless (retrying)");
            display_retry_at = now_ms() + 5000;
        }
        splash_begin(); /* the logo moves while the rest starts */
    }

    video_init();
    audio_init();
    apply_output();
    audio_set_volume(G.set.volume, G.set.muted || silent);
    if (render_prefix) { /* show a non-flat curve in the screenshot */
        eq_select_preset(4);
        G.settings_due = 0;
    }
    audio_set_eq(G.set.eq_on, G.set.eq_gains);
    lib_init();
    if (!render_prefix) {
        {
            char pf[600];
            snprintf(pf, sizeof pf, "%s/gamepads.conf", G.data_dir);
            input_pads_file(pf);
        }
        input_init(G.appliance);
        if (G.phone) /* before it connects: the service may be on already, and has to stay so */
            bt_set_powered(G.set.bt_on);
        G.bt_ok = bt_init(TM_PLAYER_NAME) >= 0;
        handle_bt();
    }

    if (!render_prefix && G.data_ok && m3u_load(G.queue_file, 0) > 0)
        rebuild_order(-1);
    G.resume_pending = G.set.resume_path[0] != 0;
    handle_mounts(1);
    G.view = V_HOME;
    playlists_reload();

    if (render_prefix)
        return run_render_test(render_prefix);

    {
        int sw, sh;
        video_screen(&sw, &sh);
        aa_init(sw, sh);
        aa_get_status(&G.aa);
    }
    int sfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    splash_end();
    G.running = 1;
    G.dirty = DIRTY_FULL;
    fprintf(stderr, "tinymusic: started\n");
    if (G.phone && G.appliance)
        standby_init();
    if (open_what && open_what[0] == '/')
        video_start(open_what, 0);
    else if (open_what)
        for (int v = 1; v < V_COUNT; v++)
            if (!strcasecmp(ui_view_name(v), open_what))
                set_view(v);

    struct pollfd pfd[32];
    while (G.running) {
        int timeout = periodic();
        int phone_wait = phone_keys_tick(timeout);
        phone_wait = MIN(phone_wait, droid_periodic(timeout));
        timeout = MIN(timeout, phone_wait);
        if (G.vp.active) { /* show the next picture when the sound reaches it */
            if (video_take(NULL, NULL))
                G.dirty |= DIRTY_VIDEO;
            audio_get_status(&G.as);
        } else if (G.aa_full && video_take(NULL, NULL)) { /* live: the newest picture */
            G.dirty |= DIRTY_VIDEO;
        }
        if (!G.vp.active && !G.aa_full && gfx_vlayer_active())
            G.dirty |= DIRTY_FULL; /* back from a video */
        if (G.dc_full) { /* Flycast has the display: nothing is drawn until it ends */
            if (G.dc_hold && now_ms() - G.dc_hold >= 1200) {
                G.dc_hold = 0;
                dc_stop();
            }
            if (G.dc_hold)
                timeout = MIN(timeout, 200);
            if (dc_poll())
                dc_finish();
        }
        if (G.dirty && gfx_ready() && !G.dc_full && !powering && !PH.dark) {
            if (G.game_full)
                ui_render_game(G.dirty);
            else if (G.aa_full)
                ui_render_aa(G.dirty);
            else if (G.vp.active)
                ui_render_video(G.dirty);
            else if (G.view != V_CAMERA || !(G.dirty & DIRTY_VIDEO) || (G.dirty & DIRTY_FULL) || !ui_render_camera())
                ui_render(G.dirty & (DIRTY_FULL | (G.view == V_CAMERA ? DIRTY_VIDEO : 0)));
            G.dirty = 0;
        }
        if (G.vp.active && G.as.state == AS_PLAYING) {
            /* asked after drawing: showing a picture waits for the display's
             * refresh, and that time is gone from the wait for the next one */
            /* Never a long sleep while a video plays. 1.14.7 report: about every
             * 10 s the loop slept its full 250 ms right after the controls were
             * drawn, and the next pictures were 230 ms late (2 to 4 lost each
             * time). Either no picture was ready at that moment or the sound
             * clock read low; video_note_far() logs which. */
            double wait = video_next_wait();
            timeout = MIN(timeout, wait >= 0 ? CLAMP((int)(wait * 1000), 0, VIDEO_NAP_MS) : VIDEO_NAP_MS);
            if (wait < 0 || wait > 0.1)
                video_note_far(wait);
        }
        if (cursor_dirty && gfx_ready() && !G.dc_full && !powering) {
            gfx_set_cursor(G.mouse_x, G.mouse_y, G.cursor_vis);
            cursor_dirty = 0;
            if (G.cursor_vis && gfx_surface_behind()) { /* what is under the pointer comes from the surface */
                G.dirty |= DIRTY_FULL;
                timeout = 0;
            }
        }
        int n = 0;
        pfd[n++] = (struct pollfd){ .fd = sfd, .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = audio_event_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = lib_mounts_fd(), .events = POLLPRI };
        pfd[n++] = (struct pollfd){ .fd = G.bt_ok ? bt_fd() : -1, .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = video_event_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = yt_event_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = aa_event_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = games_event_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = dc_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = phone_fd(), .events = POLLIN };
        int apps0 = n;
        pfd[n++] = (struct pollfd){ .fd = cam_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = photos_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = map_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = gps_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = route_fd(), .events = POLLIN };
        int in0 = n;
        n += input_pollfds(pfd + n, (int)ARRAY_LEN(pfd) - n);

        int64_t poll0 = now_ms();
        int r = poll(pfd, (nfds_t)n, timeout);
        if (r < 0 && errno != EINTR)
            break;
        if (G.vp.active && G.as.state == AS_PLAYING)
            video_note_wait(timeout, (int)(now_ms() - poll0));
        if (r <= 0)
            continue;
        if (pfd[0].revents) {
            struct signalfd_siginfo si;
            if (read(sfd, &si, sizeof si) == (ssize_t)sizeof si) {
                LOG("main: signal %u, saving state and exiting", si.ssi_signo);
                G.running = 0;
            }
        }
        if (pfd[1].revents)
            STEP("sound", handle_audio());
        if (pfd[2].revents & (POLLPRI | POLLERR))
            STEP("storage", handle_mounts(0));
        if (pfd[3].revents)
            STEP("bluetooth", bt_dispatch(); handle_bt());
        if (pfd[4].revents)
            video_take_events(); /* a new picture: taken at the top of the loop */
        if (pfd[5].revents)
            yt_take_events(); /* results: picked up by periodic() */
        if (pfd[6].revents)
            STEP("android-auto", handle_aa());
        if (pfd[7].revents)
            handle_games();
        if (pfd[8].revents && G.dc_full && dc_poll())
            dc_finish();
        if (pfd[9].revents)
            STEP("phone", phone_dispatch());
        if (pfd[apps0].revents || pfd[apps0 + 1].revents || pfd[apps0 + 2].revents || pfd[apps0 + 3].revents || pfd[apps0 + 4].revents)
            STEP("apps", apps_events());
        STEP("input", input_dispatch(pfd + in0, n - in0, on_input, NULL));
    }

    if (G.vp.active)
        video_save_pos();
    if (G.data_ok && G.vpos_due)
        vpos_save();
    dc_shutdown();
    games_shutdown(); /* keeps the game's progress */
    save_state_now();
    /* shut down from outside (power key, a terminal): a short goodbye. The
     * shutdown script waits 3 s for the player. */
    if (G.appliance && !no_display && !powering && !getenv("TINYMUSIC_NO_SPLASH"))
        splash_leave(SPLASH_BYE, 900);
    aa_shutdown();
    audio_stop();
    audio_shutdown();
    video_shutdown();
    yt_shutdown();
    if (G.appliance && !no_display)
        console_graphics(0);
    gfx_shutdown();
    return 0;
}
