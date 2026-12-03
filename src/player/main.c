/* main.c - BSPlayer: player logic, persistence and the event loop.
 *
 * Single-threaded UI/event loop (poll on input devices, the mount table, the
 * audio engine's eventfd and a signalfd). Decoding, output, scanning and
 * metadata probing run in their own threads (audio.c, library.c). */
#include "app.h"
#include "input.h"
#include "media.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <math.h>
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

static int path_on_volume(const char *p)
{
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
    case V_SETTINGS: return G.nouts + SET_FIXED_COUNT;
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
    return G.as.live && G.as.state != AS_STOPPED;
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

static void libview_rebuild(void)
{
    list_t *l = &G.lists[V_LIBRARY];
    char *selpath = (l->sel >= 0 && l->sel < G.libn) ? xstrdup(G.libv[l->sel]->path) : NULL;
    lib_lock();
    G.libv = xrealloc(G.libv, (size_t)(L.ntracks + 1) * sizeof *G.libv);
    if (L.ntracks)
        memcpy(G.libv, L.tracks, (size_t)L.ntracks * sizeof *G.libv);
    G.libn = L.ntracks;
    G.lib_gen_seen = L.gen;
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
        char *full = p[0] == '/' ? xstrdup(p) : xasprintf("%s/%s", dir, p);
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
    qsort(G.pl, (size_t)G.pln, sizeof *G.pl, cmp_str);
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
    if (G.as.path[0] && !G.as.live && (G.as.state == AS_PLAYING || G.as.state == AS_PAUSED)) {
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

/* ---------------- storage hotplug + resume ---------------- */

static void try_resume(void)
{
    if (!G.resume_pending || !G.set.resume_path[0])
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
        if (msg[0])
            toast("%s", msg);
        if (!G.cwd || !path_on_volume(G.cwd))
            folder_open(NULL, NULL);
        audio_get_status(&G.as);
        if (G.as.path[0] && !G.as.live && G.as.state != AS_STOPPED && G.as.state != AS_ERROR &&
            !path_on_volume(G.as.path)) {
            capture_position();
            G.resume_pending = 1; /* resume when the drive comes back */
            audio_stop();
            toast("Playback stopped: storage removed");
        }
        try_resume();
        G.dirty |= DIRTY_FULL;
    }
}

/* ---------------- audio events ---------------- */

static void handle_audio(void)
{
    unsigned ev = audio_take_events();
    audio_get_status(&G.as);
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
        toast("Bluetooth stream ended");
        G.dirty |= DIRTY_FULL;
    }
    if ((ev & AEV_ERROR) && G.as.live) {
        toast("Could not receive Bluetooth audio (%s)", G.as.error);
        ev &= ~(unsigned)AEV_ERROR;
    }
    if (ev & AEV_TRACK_END)
        next_track(NEXT_AUTO);
    if (ev & AEV_ERROR) {
        const char *base = path_basename(G.as.path);
        G.fail_count++;
        if (!path_on_volume(G.as.path)) {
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
    if (!live_now()) {
        capture_position(); /* the library resumes from here later */
        if (G.set.resume_path[0])
            G.resume_pending = 1;
    }
    char pcm[96];
    snprintf(pcm, sizeof pcm, "bluealsa:DEV=%s,PROFILE=a2dp", BT.stream_addr);
    audio_play_capture(pcm, BT.stream_name);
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
        toast("Bluetooth audio device disconnected \xE2\x80\x94 using the default output");
    }
    memcpy(prev, now, sizeof now);
    nprev = nnow;
}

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

/* ---------------- power ---------------- */

static void power_action(int reboot)
{
    save_state_now();
    if (!G.appliance) {
        toast("%s is only available on the appliance (TINYMUSIC_APPLIANCE=1)", reboot ? "Restart" : "Shut down");
        return;
    }
    audio_stop();
    toast(reboot ? "Restarting\xE2\x80\xA6" : "Shutting down\xE2\x80\xA6 unplug when the screen goes dark");
    ui_render(1);
    sync();
    /* BusyBox init: SIGTERM = reboot, SIGUSR2 = power off */
    kill(1, reboot ? SIGTERM : SIGUSR2);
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

static void open_dialog(int d, const char *arg)
{
    G.dialog = d;
    str_copy(G.dialog_arg, sizeof G.dialog_arg, arg ? arg : "");
    G.dirty |= DIRTY_FULL;
}

static void dialog_cancel(void)
{
    if (G.dialog == DLG_BT_PAIR)
        bt_prompt_answer(BT.prompt.kind == BT_PROMPT_SHOW); /* Hide keeps a shown code valid */
    G.dialog = DLG_NONE;
    G.dirty |= DIRTY_FULL;
}

static void dialog_confirm(void)
{
    int d = G.dialog;
    G.dialog = DLG_NONE;
    G.dirty |= DIRTY_FULL;
    switch (d) {
    case DLG_SHUTDOWN: power_action(0); break;
    case DLG_REBOOT: power_action(1); break;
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
    if (v < 0 || v >= V_COUNT)
        return;
    G.view = v;
    if (v == V_PLAYLISTS)
        playlists_reload();
    if (v == V_SETTINGS)
        list_outputs();
    if (v == V_FOLDERS && !G.cwd)
        folder_open(NULL, NULL);
    G.dirty |= DIRTY_FULL;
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
    toast("Rescanning music library\xE2\x80\xA6");
}

static void activate(void)
{
    if (G.view == V_NOW) {
        toggle_play();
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
            switch (i - G.nouts) {
            case SET_ARROWS:
                G.set.arrow_nav = !G.set.arrow_nav;
                mark_settings();
                toast(G.set.arrow_nav ? "Up/Down now move the list selection (+/- for volume)"
                                      : "Up/Down now change the volume (Shift+Up/Down move the list)");
                break;
            case SET_TOUCH:
                G.set.touch_orient = (G.set.touch_orient + 1) % 8;
                mark_settings();
                toast("Touch orientation: %s", touch_orient_names[G.set.touch_orient]);
                break;
            case SET_RESCAN: rescan(); break;
            case SET_DIAG: save_diagnostics(); break;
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
    }
}

/* ---------------- keyboard ---------------- */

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
    if (val == 0)
        return;
    int rep = val == 2;
    if (G.dialog) {
        if (rep)
            return;
        if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_Y)
            dialog_confirm();
        else if (code == KEY_ESC || code == KEY_N || code == KEY_BACKSPACE)
            dialog_cancel();
        return;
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
        if (in_list && (G.shift || G.ctrl || G.set.arrow_nav))
            list_move(-1);
        else
            set_volume(G.set.volume + 5);
        break;
    case KEY_DOWN:
        if (in_list && (G.shift || G.ctrl || G.set.arrow_nav))
            list_move(1);
        else
            set_volume(G.set.volume - 5);
        break;
    case KEY_PAGEUP: list_move(-page); break;
    case KEY_PAGEDOWN: list_move(page); break;
    case KEY_HOME: list_move(-1000000); break;
    case KEY_END: list_move(1000000); break;
    case KEY_ENTER: case KEY_KPENTER:
        if (!rep)
            activate();
        break;
    case KEY_BACKSPACE:
        if (G.view == V_FOLDERS)
            folder_up();
        break;
    case KEY_ESC:
        if (!rep)
            set_view(V_LIBRARY);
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
            set_view((G.view + (G.shift ? V_COUNT - 1 : 1)) % V_COUNT);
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
        break;
    case A_VIEW: set_view(h.arg); break;
    case A_LIST:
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
    case A_MUTE: toggle_mute(); break;
    case A_THEME: theme_set(h.arg, 0); break;
    case A_BT_POWER: bt_set_powered(!BT.powered); break;
    case A_BT_VISIBLE: bt_set_visible(!BT.discoverable); break;
    case A_BT_SCAN: bt_scan(!BT.discovering); break;
    case A_BT_FORGET:
        if (h.arg >= 0 && h.arg < G.bt_n) {
            G.lists[V_BT].sel = h.arg;
            open_dialog(DLG_BT_FORGET, BT.dev[G.bt_order[h.arg]].addr);
        }
        break;
    case A_BT_RESET: open_dialog(DLG_BT_RESET, NULL); break;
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
    case A_DLG_NO:
        dialog_cancel();
        break;
    }
}

static void mouse_up(void)
{
    if (G.drag == A_SEEKBAR && G.as.dur > 0)
        audio_seek(G.drag_frac * G.as.dur);
    else if (G.drag == A_VOLBAR)
        set_volume((int)(G.drag_frac * 100 + 0.5f));
    G.drag = 0;
    G.dirty |= DIRTY_BAR;
}

static void pointer_moved(int touch)
{
    G.mouse_seen = now_ms();
    G.touch_mode = touch;
    G.cursor_vis = !touch; /* no arrow cursor on touch screens */
    cursor_dirty = 1;
    if (G.drag == A_EQ_BAND) {
        eq_set_band(G.drag_hit.arg, eq_gain_at(G.mouse_y));
    } else if (G.drag) {
        G.drag_frac = hit_frac(&G.drag_hit);
        if (G.drag == A_VOLBAR)
            set_volume((int)(G.drag_frac * 100 + 0.5f));
        G.dirty |= DIRTY_BAR;
    }
}

static void on_input(const in_event_t *e, void *ud)
{
    (void)ud;
    surface_t *s = gfx_surface();
    int sw = s ? s->w : 1280, sh = s ? s->h : 720;
    switch (e->type) {
    case IE_KEY:
        on_key(e->code, e->value);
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
        break;
    }
    case IE_ABS: {
        int ax = e->ax, ay = e->ay;
        if (e->touch)
            touch_transform(&ax, &ay);
        G.mouse_x = (int)((int64_t)ax * (sw - 1) / 65535);
        G.mouse_y = (int)((int64_t)ay * (sh - 1) / 65535);
        if (e->touch && G.touch_down)
            touch_move();
        else
            pointer_moved(e->touch);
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
            if (e->value)
                mouse_down();
            else
                mouse_up();
        } else if (e->code == BTN_RIGHT && e->value && G.view == V_FOLDERS) {
            folder_up();
        }
        break;
    case IE_WHEEL:
        if (G.mouse_y >= ui_bar_top())
            set_volume(G.set.volume + e->value * 5);
        else if (G.view == V_EQ)
            eq_set_band(G.eq_band, G.set.eq_gains[G.eq_band] + e->value);
        else if (G.view == V_THEMES)
            theme_set(G.theme_idx - e->value, 0);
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
    if (G.touch_hit.action != A_LIST) {
        pointer_moved(1); /* dragging a slider */
        return;
    }
    int dy = G.mouse_y - G.touch_start_y, rh = ui_row_h();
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
    if (G.touch_hit.action == A_LIST) {
        if (!G.touch_scrolling) {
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

static int periodic(void)
{
    int64_t now = now_ms();
    int busy = lib_busy();
    static int64_t last_bt_tick;
    input_tick();
    diag_check();
    if (G.bt_ok && now - last_bt_tick >= 1000) {
        last_bt_tick = now;
        bt_tick();
        handle_bt();
        if (live_now()) /* AVRCP position moves every second */
            G.dirty |= DIRTY_BAR;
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
        if (G.view == V_LIBRARY)
            G.dirty |= DIRTY_FULL;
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
    }
    if (toast_visible && now > G.toast_until) {
        toast_visible = 0;
        G.dirty |= DIRTY_FULL;
    }
    if (G.view == V_SETTINGS && now - last_info_redraw > 2000) {
        last_info_redraw = now;
        G.dirty |= DIRTY_FULL;
    }
    /* persistence: debounced settings/queue, playback position every 60 s */
    if (G.as.state == AS_PLAYING && now - G.last_pos_save > 60000)
        G.settings_due = now;
    if ((G.settings_due && now >= G.settings_due) || (G.queue_due && now >= G.queue_due))
        save_state_now();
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
    if (toast_visible)
        timeout = (int)MIN((int64_t)timeout, MAX(G.toast_until - now, 10));
    if (G.cursor_vis)
        timeout = MIN(timeout, 1000);
    return timeout;
}

/* ---------------- render test (CI screenshots) ---------------- */

static int run_render_test(const char *prefix)
{
    int64_t t0 = now_ms();
    while (lib_busy() && now_ms() - t0 < 30000)
        usleep(100000);
    libview_rebuild();
    folder_open(NULL, NULL);
    playlists_reload();
    list_outputs();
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
    static const struct {
        int view;
        const char *name;
    } shots[] = { { V_NOW, "now-playing" }, { V_LIBRARY, "library" }, { V_FOLDERS, "folders" },
                  { V_QUEUE, "queue" },     { V_DEVICES, "devices" }, { V_EQ, "equalizer" },
                  { V_THEMES, "themes" },   { V_SETTINGS, "settings" },
                  { V_BT, "bluetooth" } };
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
    /* the Library and Now Playing views in every theme */
    for (int t = 0; t < nthemes; t++) {
        G.theme_idx = t;
        static const int tv[2] = { V_LIBRARY, V_NOW };
        for (int k = 0; k < 2; k++) {
            G.view = tv[k];
            ui_render(1);
            snprintf(path, sizeof path, "%s-theme-%02d-%s-%s.ppm", prefix, t + 1, themes[t].id,
                     k ? "now-playing" : "library");
            if (gfx_save_ppm(path) < 0)
                rc = 1;
        }
    }
    printf("wrote %d theme screenshots\n", nthemes * 2);
    G.theme_idx = 0;
    G.view = V_LIBRARY;
    G.dialog = DLG_SHUTDOWN;
    ui_render(1);
    snprintf(path, sizeof path, "%s-dialog.ppm", prefix);
    if (gfx_save_ppm(path) < 0)
        rc = 1;
    printf("wrote %s\n", path);
    G.dialog = DLG_NONE;
    audio_stop();
    audio_shutdown();
    lib_shutdown();
    return rc;
}

/* ---------------- main ---------------- */

static void usage(void)
{
    printf(TM_PLAYER_NAME " %s - fullscreen music player for TinyMusicOS\n\n"
           "usage: tinymusic [options]\n"
           "  --data DIR          settings/playlists directory (default /data/tinymusic)\n"
           "  --media DIR         treat DIR as connected storage (desktop testing; repeatable)\n"
           "  --no-display        run without a screen (keyboard control only)\n"
           "  --render-test PFX   render every view off-screen to PFX-<view>.ppm and exit\n"
           "  --size WxH          resolution for --render-test (default 1920x1080)\n"
           "  --decode-test F...  decode files without audio output and report\n"
           "  --eq-test           measure the equalizer's frequency response and exit\n"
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
    const char *render_prefix = NULL;
    int rw = 1920, rh = 1080, decode_from = 0;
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
        } else if (!strcmp(argv[i], "--decode-test")) {
            decode_from = i + 1;
            break;
        } else if (!strcmp(argv[i], "--eq-test")) {
            return eq_selftest();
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
            rc |= audio_decode_test(argv[i]);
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
    G.data_ok = mkdir_p(G.playlist_dir) == 0 && access(G.data_dir, W_OK) == 0;
    if (!G.data_ok)
        LOG("main: %s not writable: settings will not be saved", G.data_dir);
    settings_defaults(&G.set);
    if (!render_prefix)
        settings_load(&G.set, G.settings_file);
    G.theme_idx = theme_find(G.set.theme);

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
    }

    audio_init();
    apply_output();
    audio_set_volume(G.set.volume, G.set.muted);
    if (render_prefix) { /* show a non-flat curve in the screenshot */
        eq_select_preset(4);
        G.settings_due = 0;
    }
    audio_set_eq(G.set.eq_on, G.set.eq_gains);
    lib_init();
    if (!render_prefix) {
        input_init(G.appliance);
        G.bt_ok = bt_init(TM_PLAYER_NAME) >= 0;
        handle_bt();
    }

    if (!render_prefix && G.data_ok && m3u_load(G.queue_file, 0) > 0)
        rebuild_order(-1);
    G.resume_pending = G.set.resume_path[0] != 0;
    handle_mounts(1);
    G.view = G.qn > 0 ? V_NOW : V_LIBRARY;
    playlists_reload();

    if (render_prefix)
        return run_render_test(render_prefix);

    int sfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    G.running = 1;
    G.dirty = DIRTY_FULL;
    fprintf(stderr, "tinymusic: started\n");

    struct pollfd pfd[24];
    while (G.running) {
        int timeout = periodic();
        if (G.dirty && gfx_ready()) {
            ui_render(G.dirty & DIRTY_FULL);
            G.dirty = 0;
        }
        if (cursor_dirty && gfx_ready()) {
            gfx_set_cursor(G.mouse_x, G.mouse_y, G.cursor_vis);
            cursor_dirty = 0;
        }
        int n = 0;
        pfd[n++] = (struct pollfd){ .fd = sfd, .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = audio_event_fd(), .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = lib_mounts_fd(), .events = POLLPRI };
        pfd[n++] = (struct pollfd){ .fd = G.bt_ok ? bt_fd() : -1, .events = POLLIN };
        int in0 = n;
        n += input_pollfds(pfd + n, (int)ARRAY_LEN(pfd) - n);

        int r = poll(pfd, (nfds_t)n, timeout);
        if (r < 0 && errno != EINTR)
            break;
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
            handle_audio();
        if (pfd[2].revents & (POLLPRI | POLLERR))
            handle_mounts(0);
        if (pfd[3].revents) {
            bt_dispatch();
            handle_bt();
        }
        input_dispatch(pfd + in0, n - in0, on_input, NULL);
    }

    save_state_now();
    audio_stop();
    audio_shutdown();
    if (G.appliance && !no_display)
        console_graphics(0);
    gfx_shutdown();
    return 0;
}
