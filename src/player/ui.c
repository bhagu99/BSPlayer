/* ui.c - fullscreen dark-theme interface, drawn in software.
 *
 * Layout is specified in "design units" for a 1280x720 screen and scaled to
 * the real resolution (1080p -> x1.5). Every clickable element registers a
 * hit rectangle while it is drawn, so mouse handling always matches what is
 * on screen. */
#include "app.h"
#include "input.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* colours come from the active theme (theme.c); set at the start of every frame */
static const theme_t *TH = &themes[0];
#define OPAQUE(c)  (0xFF000000u | (c))
#define C_BG       OPAQUE(TH->bg)
#define C_SIDEBAR  OPAQUE(TH->sidebar)
#define C_PANEL    OPAQUE(TH->panel)
#define C_PANEL2   OPAQUE(TH->panel2)
#define C_ROW_SEL  OPAQUE(TH->sel)
#define C_LINE     OPAQUE(TH->line)
#define C_ACCENT   OPAQUE(TH->accent)
#define C_TEXT     OPAQUE(TH->text)
#define C_DIM      OPAQUE(TH->dim)
#define C_FAINT    OPAQUE(TH->faint)
#define C_DANGER   OPAQUE(TH->danger)
#define C_BARBG    OPAQUE(TH->barbg)
#define C_DARK     OPAQUE(TH->on_accent) /* glyphs drawn on accent-coloured fills */

#define SIDEBAR_W 232
#define BAR_H     112
#define HEADER_H  78
#define ROW_H     50

static float SC = 1.0f;
static int W, H;

static int S(float v)
{
    return (int)(v * SC + 0.5f);
}

static font_t *F(int bold, int size)
{
    return font_get(bold, S((float)size));
}

static const char *view_names[V_COUNT] = { "Now Playing", "Library",   "Folders",   "Queue",
                                            "Playlists",   "Devices",   "Bluetooth", "Equalizer",
                                            "Themes",      "Settings" };

/* ---------------- hit regions ---------------- */

static void hit_add(int x, int y, int w, int h, int action, int arg, int layer)
{
    if (G.nhits >= (int)ARRAY_LEN(G.hits) || w <= 0 || h <= 0)
        return;
    G.hits[G.nhits++] = (hit_t){ x, y, w, h, action, arg, layer };
}

static void hits_clear(int layer)
{
    int j = 0;
    for (int i = 0; i < G.nhits; i++)
        if (G.hits[i].layer != layer)
            G.hits[j++] = G.hits[i];
    G.nhits = j;
}

const hit_t *ui_hit_test(int x, int y)
{
    for (int i = G.nhits - 1; i >= 0; i--) {
        const hit_t *h = &G.hits[i];
        if (G.dialog && h->layer != HIT_DIALOG)
            continue;
        if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h)
            return h;
    }
    return NULL;
}

/* ---------------- text helpers ---------------- */

static int text(surface_t *s, int bold, int size, int x, int y, uint32_t c, const char *t, int maxw)
{
    return font_draw(s, F(bold, size), x, y, c, t, maxw);
}

static int text_w(int bold, int size, const char *t)
{
    return font_width(F(bold, size), t);
}

static int text_h(int bold, int size)
{
    return font_height(F(bold, size));
}

static void text_right(surface_t *s, int bold, int size, int xr, int y, uint32_t c, const char *t)
{
    text(s, bold, size, xr - text_w(bold, size, t), y, c, t, 0);
}

static void text_center(surface_t *s, int bold, int size, int cx, int y, uint32_t c, const char *t,
                        int maxw)
{
    int w = text_w(bold, size, t);
    if (maxw > 0 && w > maxw)
        w = maxw;
    text(s, bold, size, cx - w / 2, y, c, t, maxw);
}

/* ---------------- icons ---------------- */

static void icon_play(surface_t *s, float cx, float cy, float sz, uint32_t c)
{
    draw_tri(s, cx - sz * 0.32f, cy - sz * 0.5f, cx - sz * 0.32f, cy + sz * 0.5f, cx + sz * 0.55f, cy, c);
}

static void icon_pause(surface_t *s, float cx, float cy, float sz, uint32_t c)
{
    int bw = (int)(sz * 0.28f), bh = (int)sz;
    draw_rrect(s, (int)(cx - sz * 0.38f), (int)(cy - sz / 2), bw, bh, bw / 3, c);
    draw_rrect(s, (int)(cx + sz * 0.10f), (int)(cy - sz / 2), bw, bh, bw / 3, c);
}

static void icon_skip(surface_t *s, float cx, float cy, float sz, int dir, uint32_t c)
{
    float d = (float)dir;
    draw_tri(s, cx - d * sz * 0.42f, cy - sz * 0.45f, cx - d * sz * 0.42f, cy + sz * 0.45f,
             cx + d * sz * 0.28f, cy, c);
    int bw = MAX(2, (int)(sz * 0.14f));
    float bx = dir > 0 ? cx + sz * 0.30f : cx - sz * 0.30f - bw;
    draw_rect(s, (int)bx, (int)(cy - sz * 0.45f), bw, (int)(sz * 0.9f), c);
}

static void icon_stop(surface_t *s, float cx, float cy, float sz, uint32_t c)
{
    int a = (int)(sz * 0.78f);
    draw_rrect(s, (int)(cx - a / 2), (int)(cy - a / 2), a, a, MAX(2, a / 6), c);
}

static void icon_speaker(surface_t *s, float cx, float cy, float sz, uint32_t c)
{
    draw_rect(s, (int)(cx - sz * 0.5f), (int)(cy - sz * 0.18f), (int)(sz * 0.28f), (int)(sz * 0.36f), c);
    draw_tri(s, cx - sz * 0.25f, cy - sz * 0.18f, cx + sz * 0.12f, cy - sz * 0.5f, cx + sz * 0.12f,
             cy + sz * 0.5f, c);
    draw_tri(s, cx - sz * 0.25f, cy - sz * 0.18f, cx + sz * 0.12f, cy + sz * 0.5f, cx - sz * 0.25f,
             cy + sz * 0.18f, c);
}

static void icon_folder(surface_t *s, int x, int y, int sz, uint32_t c)
{
    draw_rrect(s, x, y + sz * 15 / 100, sz * 45 / 100, sz * 22 / 100, MAX(1, sz / 12), c);
    draw_rrect(s, x, y + sz * 27 / 100, sz, sz * 62 / 100, MAX(1, sz / 10), c);
}

static void icon_drive(surface_t *s, int x, int y, int sz, uint32_t c)
{
    draw_rrect(s, x, y + sz * 25 / 100, sz, sz * 50 / 100, MAX(1, sz / 8), c);
    draw_circle(s, (float)x + sz * 0.8f, (float)y + sz * 0.5f, sz * 0.07f, C_DARK);
}

/* ---------------- artwork ---------------- */

void ui_invalidate_art(void)
{
    free(G.art_big);
    free(G.art_thumb);
    G.art_big = G.art_thumb = NULL;
    G.art_big_sz = G.art_thumb_sz = 0;
}

static const uint32_t *art_sized(int sz, int big)
{
    if (!G.art || sz <= 0)
        return NULL;
    uint32_t **slot = big ? &G.art_big : &G.art_thumb;
    int *ssz = big ? &G.art_big_sz : &G.art_thumb_sz;
    if (*ssz != sz || !*slot) {
        free(*slot);
        /* centre-crop to a square, then area-average down/up to sz */
        int side = MIN(G.art_w, G.art_h);
        int ox = (G.art_w - side) / 2, oy = (G.art_h - side) / 2;
        uint32_t *sq = xmalloc((size_t)side * side * 4);
        for (int y = 0; y < side; y++)
            memcpy(sq + (size_t)y * side, G.art + (size_t)(y + oy) * G.art_w + ox, (size_t)side * 4);
        *slot = image_scale(sq, side, side, sz, sz);
        free(sq);
        *ssz = sz;
    }
    return *slot;
}

static void draw_art(surface_t *s, int x, int y, int sz, int big)
{
    const uint32_t *a = art_sized(sz, big);
    if (a) {
        draw_image(s, a, sz, sz, x, y);
        return;
    }
    draw_rrect(s, x, y, sz, sz, MAX(4, sz / 14), C_PANEL2);
    font_t *f = font_get(0, sz / 2);
    const char *note = "\xE2\x99\xAA"; /* U+266A */
    int w = font_width(f, note);
    font_draw(s, f, x + (sz - w) / 2, y + (sz - font_height(f)) / 2, C_FAINT, note, 0);
}

/* ---------------- current track info ---------------- */

static int live_bt(void)
{
    return G.as.live && G.as.state != AS_STOPPED;
}

static const char *now_title(void)
{
    if (live_bt())
        return BT.title[0] ? BT.title : BT.stream_name[0] ? BT.stream_name : "Bluetooth audio";
    if (G.as.title[0])
        return G.as.title;
    int qi = cur_qi();
    if (qi >= 0 && G.q[qi].title && G.q[qi].title[0])
        return G.q[qi].title;
    if (G.as.path[0])
        return path_basename(G.as.path);
    return "";
}

static const char *now_artist(void)
{
    if (live_bt())
        return BT.artist[0] ? BT.artist : "";
    if (G.as.artist[0])
        return G.as.artist;
    int qi = cur_qi();
    if (qi >= 0 && G.q[qi].artist)
        return G.q[qi].artist;
    return "";
}

static int is_active_path(const char *p)
{
    return G.as.path[0] && G.as.state != AS_STOPPED && !strcmp(p, G.as.path);
}

/* ---------------- sidebar ---------------- */

static void draw_sidebar(surface_t *s)
{
    int w = S(SIDEBAR_W), h = H - S(BAR_H);
    draw_rect(s, 0, 0, w, h, C_SIDEBAR);
    draw_circle(s, (float)S(34), (float)S(42), (float)S(9), C_ACCENT);
    text(s, 1, 24, S(52), S(42) - text_h(1, 24) / 2, C_TEXT, TM_PLAYER_NAME, w - S(60));

    /* entry height adapts so all views fit, from 1080p down to 480x320 */
    int footer = (h - S(88) - S(108)) / V_COUNT - S(4) >= S(30) ? S(108) : 0;
    int y = S(88), ih = MIN(S(40), (h - y - footer) / V_COUNT - S(4));
    for (int v = 0; v < V_COUNT; v++) {
        int act = v == G.view;
        if (act) {
            draw_rrect(s, S(12), y, w - S(24), ih, S(10), C_ROW_SEL);
            draw_rrect(s, S(12), y + S(10), S(4), ih - S(20), S(2), C_ACCENT);
        }
        text(s, act, 19, S(32), y + (ih - text_h(act, 19)) / 2, act ? C_TEXT : C_DIM, view_names[v],
             w - S(80));
        char k[4];
        snprintf(k, sizeof k, "%d", (v + 1) % 10); /* keys 1-9, then 0 */
        text_right(s, 0, 14, w - S(28), y + (ih - text_h(0, 14)) / 2, C_FAINT, k);
        hit_add(0, y, w, ih, A_VIEW, v, HIT_CONTENT);
        y += ih + S(4);
    }

    int nv = 0, nt, scanning = 0;
    lib_lock();
    nt = L.ntracks;
    for (int i = 0; i < MAX_VOLUMES; i++)
        if (L.vols[i].used) {
            nv++;
            if (L.vols[i].scanning || L.vols[i].needs_scan)
                scanning = 1;
        }
    lib_unlock();
    if (!footer)
        return;
    char line[96];
    int fy = h - S(96);
    draw_rect(s, S(20), fy - S(12), w - S(40), MAX(1, S(1)), C_LINE);
    snprintf(line, sizeof line, "%d storage %s \xC2\xB7 %d tracks", nv, nv == 1 ? "device" : "devices", nt);
    text(s, 0, 14, S(24), fy, C_DIM, line, w - S(40));
    if (scanning)
        text(s, 0, 14, S(24), fy + S(22), C_ACCENT, "Scanning music\xE2\x80\xA6", w - S(40));
    text(s, 0, 13, S(24), fy + S(48), C_FAINT,
         "Space play \xC2\xB7 \xE2\x86\x90\xE2\x86\x92 track \xC2\xB7 \xE2\x86\x91\xE2\x86\x93 volume", w - S(36));
}

/* ---------------- lists ---------------- */

typedef void (*row_fn)(surface_t *s, int i, int x, int y, int w, int h, int sel);

static void draw_list(surface_t *s, int view, int n, int x, int y, int w, int h, row_fn fn,
                      const char *empty1, const char *empty2)
{
    list_t *l = &G.lists[view];
    int rh = S(ROW_H);
    int vis = MAX(1, h / rh);
    l->visible = vis;
    if (n <= 0) {
        l->sel = l->top = 0;
        int cy = y + h / 3;
        if (empty1)
            text_center(s, 1, 22, x + w / 2, cy, C_DIM, empty1, w - S(40));
        if (empty2)
            text_center(s, 0, 17, x + w / 2, cy + S(40), C_FAINT, empty2, w - S(40));
        return;
    }
    l->sel = CLAMP(l->sel, 0, n - 1);
    if (!l->free_scroll) { /* keyboard: keep the selection visible */
        if (l->sel < l->top)
            l->top = l->sel;
        if (l->sel >= l->top + vis)
            l->top = l->sel - vis + 1;
    }
    l->top = CLAMP(l->top, 0, MAX(0, n - vis));

    gfx_clip(s, x, y, w, h);
    for (int i = l->top; i < n && i < l->top + vis + 1; i++) {
        int ry = y + (i - l->top) * rh;
        int sel = i == l->sel;
        if (sel)
            draw_rrect(s, x, ry + S(2), w - S(16), rh - S(4), S(10), C_ROW_SEL);
        /* row area first: buttons drawn inside a row (e.g. Forget) register later
         * and therefore win the hit test */
        int hh = MIN(rh, y + h - ry);
        hit_add(x, ry, w - S(16), hh, A_LIST, i, HIT_CONTENT);
        fn(s, i, x + S(14), ry, w - S(44), rh, sel);
    }
    gfx_unclip(s);
    if (n > vis) {
        int th = MAX(S(30), h * vis / n);
        int ty = y + (int)((int64_t)(h - th) * l->top / MAX(1, n - vis));
        draw_rrect(s, x + w - S(6), ty, S(4), th, S(2), C_FAINT);
    }
}

/* one-line row: [marker] main  sub ............ right */
static void row_text(surface_t *s, int x, int y, int w, int h, const char *main, const char *sub,
                     const char *right, int active, int sel, uint32_t main_color)
{
    int mk = S(26);
    if (active) {
        icon_play(s, (float)x + S(8), (float)y + h / 2.0f, (float)S(12), C_ACCENT);
    }
    int rw = right && *right ? text_w(0, 16, right) + S(16) : 0;
    if (rw)
        text_right(s, 0, 16, x + w, y + (h - text_h(0, 16)) / 2, C_DIM, right);
    int avail = w - mk - rw;
    int bold = sel || active;
    uint32_t mc = active ? C_ACCENT : main_color;
    int mw = text(s, bold, 19, x + mk, y + (h - text_h(bold, 19)) / 2, mc, main,
                  sub && *sub ? avail * 62 / 100 : avail);
    if (sub && *sub) {
        int sx = x + mk + mw + S(14);
        int sw = x + mk + avail - sx;
        if (sw > S(40))
            text(s, 0, 16, sx, y + (h - text_h(0, 16)) / 2, C_DIM, sub, sw);
    }
}

static void row_library(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    track_t *t = G.libv[i];
    char sub[600] = "", dur[16] = "";
    if (t->artist && t->album)
        snprintf(sub, sizeof sub, "%s \xC2\xB7 %s", t->artist, t->album);
    else if (t->artist)
        str_copy(sub, sizeof sub, t->artist);
    if (t->duration > 0)
        fmt_time(dur, sizeof dur, t->duration);
    row_text(s, x, y, w, h, track_title(t), sub, dur, is_active_path(t->path), sel, C_TEXT);
}

static void row_folder(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    fentry_t *e = &G.fe[i];
    int isz = S(22), iy = y + (h - isz) / 2;
    int ix = x + S(2);
    uint32_t ic = sel ? C_ACCENT : C_FAINT;
    if (e->kind == FE_DIR) {
        icon_folder(s, ix, iy, isz, ic);
    } else if (e->kind == FE_VOLUME) {
        icon_drive(s, ix, iy, isz, ic);
    } else {
        const char *g = e->kind == FE_AUDIO ? "\xE2\x99\xAA" : "\xE2\x89\xA1";
        text(s, 0, 20, ix + S(3), y + (h - text_h(0, 20)) / 2, ic, g, 0);
    }
    int active = e->kind == FE_AUDIO && is_active_path(e->path);
    const char *right = (e->kind == FE_DIR || e->kind == FE_VOLUME) ? "\xE2\x80\xBA" : "";
    if (e->kind == FE_PLAYLIST)
        right = "playlist";
    int bold = sel || active;
    int rw = *right ? text_w(0, 18, right) + S(16) : 0;
    if (rw)
        text_right(s, 0, 18, x + w, y + (h - text_h(0, 18)) / 2, C_DIM, right);
    text(s, bold, 19, x + S(40), y + (h - text_h(bold, 19)) / 2, active ? C_ACCENT : C_TEXT, e->name,
         w - S(40) - rw);
}

static void row_queue(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    qitem_t *q = &G.q[i];
    char dur[16] = "";
    if (q->dur > 0)
        fmt_time(dur, sizeof dur, q->dur);
    int active = i == cur_qi() && G.as.state != AS_STOPPED;
    row_text(s, x, y, w, h, q->title ? q->title : path_basename(q->path), q->artist, dur, active, sel,
             C_TEXT);
}

static void row_playlist(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    char name[256];
    str_copy(name, sizeof name, G.pl[i]);
    char *dot = strrchr(name, '.');
    if (dot)
        *dot = 0;
    row_text(s, x, y, w, h, name, NULL, NULL, 0, sel, C_TEXT);
}

static int nth_volume(int idx, volume_t *out) /* copies the idx-th used volume */
{
    int k = 0, found = 0;
    lib_lock();
    for (int i = 0; i < MAX_VOLUMES; i++)
        if (L.vols[i].used) {
            if (k++ == idx) {
                *out = L.vols[i];
                found = 1;
                break;
            }
        }
    lib_unlock();
    return found;
}

static void row_device(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    volume_t v;
    if (!nth_volume(i, &v))
        return;
    int isz = S(22);
    icon_drive(s, x + S(2), y + (h - isz) / 2, isz, sel ? C_ACCENT : C_FAINT);
    char sub[200], right[64];
    snprintf(sub, sizeof sub, "%s \xC2\xB7 %s", v.fstype, v.dev);
    if (v.scanning || v.needs_scan)
        snprintf(right, sizeof right, "scanning\xE2\x80\xA6 %d", v.ntracks);
    else
        snprintf(right, sizeof right, "%d tracks", v.ntracks);
    row_text(s, x + S(14), y, w - S(14), h, v.name, sub, right, 0, sel, C_TEXT);
}

static void row_settings(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    if (i < G.nouts) {
        audio_output_t *o = &G.outs[i];
        int on = !strcmp(o->id, G.set.output);
        const char *mark = on ? "\xE2\x97\x8F" : "\xE2\x97\x8B";
        text(s, 0, 18, x + S(2), y + (h - text_h(0, 18)) / 2, on ? C_ACCENT : C_FAINT, mark, 0);
        char sub[160] = "";
        if (on && G.as.device[0])
            snprintf(sub, sizeof sub, G.as.device_ok ? "active (%s)" : "unavailable (%s)", G.as.device);
        int bold = sel || on;
        int mw = text(s, bold, 19, x + S(30), y + (h - text_h(bold, 19)) / 2, C_TEXT, o->label, w / 2);
        if (sub[0])
            text(s, 0, 15, x + S(44) + mw, y + (h - text_h(0, 15)) / 2, G.as.device_ok ? C_DIM : C_DANGER,
                 sub, w - mw - S(60));
        return;
    }
    int k = i - G.nouts;
    switch (k) {
    case SET_ARROWS:
        row_text(s, x, y, w, h, "Arrow keys \xE2\x86\x91 \xE2\x86\x93", NULL,
                 G.set.arrow_nav ? "move list selection" : "volume (default)", 0, sel, C_TEXT);
        break;
    case SET_TOUCH:
        row_text(s, x, y, w, h, "Touch orientation", NULL,
                 touch_orient_names[CLAMP(G.set.touch_orient, 0, 7)], 0, sel, C_TEXT);
        break;
    case SET_RESCAN:
        row_text(s, x, y, w, h, "Rescan music library", NULL, "F5", 0, sel, C_TEXT);
        break;
    case SET_DIAG:
        row_text(s, x, y, w, h, "Save diagnostics report", NULL, "bsplayer-report.txt on USB drive / SD card", 0, sel,
                 C_TEXT);
        break;
    case SET_REBOOT:
        row_text(s, x, y, w, h, "Restart", NULL, NULL, 0, sel, C_TEXT);
        break;
    case SET_SHUTDOWN:
        row_text(s, x, y, w, h, "Shut down", NULL, "safe to unplug afterwards", 0, sel, C_DANGER);
        break;
    }
}

const char *const touch_orient_names[8] = {
    "normal",        "rotated 90\xC2\xB0",   "rotated 180\xC2\xB0", "rotated 270\xC2\xB0",
    "mirrored left-right", "mirrored up-down", "swapped axes", "swapped + mirrored",
};

/* ---------------- Bluetooth ---------------- */

static const char *bt_kind(const bt_dev_t *d)
{
    if (strstr(d->icon, "phone"))
        return "Phone";
    if (strstr(d->icon, "computer"))
        return "Computer";
    if (strstr(d->icon, "headset") || strstr(d->icon, "headphone"))
        return "Headphones";
    if (d->audio_sink)
        return "Speaker";
    if (d->audio_source)
        return "Audio source";
    return "Device";
}

static void row_bt(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    if (i < 0 || i >= G.bt_n)
        return;
    const bt_dev_t *d = &BT.dev[G.bt_order[i]];
    char sub[160], right[48];
    snprintf(sub, sizeof sub, "%s \xC2\xB7 %s%s", bt_kind(d),
             d->connected ? "connected" : d->paired ? "paired" : "not paired",
             BT.streaming && !strcasecmp(BT.stream_addr, d->addr) ? " \xC2\xB7 streaming" : "");
    if (d->busy)
        snprintf(right, sizeof right, "working\xE2\x80\xA6");
    else
        snprintf(right, sizeof right, "%s", d->connected ? "Disconnect" : d->paired ? "Connect" : "Pair");
    int fw = 0;
    if (d->paired || d->connected) { /* "Forget" button at the end of the row */
        const char *fl = "Forget";
        fw = text_w(1, 14, fl) + S(28);
        int fh = MIN(S(34), h - S(10)), fx = x + w - fw + S(24), fy = y + (h - fh) / 2;
        draw_rrect(s, fx - 1, fy - 1, fw + 2, fh + 2, fh / 2 + 1, C_DANGER);
        draw_rrect(s, fx, fy, fw, fh, fh / 2, sel ? C_ROW_SEL : C_BG);
        text_center(s, 1, 14, fx + fw / 2, fy + (fh - text_h(1, 14)) / 2, C_DANGER, fl, 0);
        hit_add(fx, fy, fw, fh, A_BT_FORGET, i, HIT_CONTENT);
        fw += S(12);
    }
    row_text(s, x, y, w - fw + S(24) - (fw ? S(12) : 0), h, d->name[0] ? d->name : d->addr, sub, right,
             d->connected, sel, C_TEXT);
}

enum { PILL_NORMAL, PILL_ON, PILL_DANGER };

static int pill_w(const char *label)
{
    return text_w(1, 15, label) + S(32);
}

static int pill(surface_t *s, int x, int y, const char *label, int style, int action)
{
    int w = pill_w(label), h = S(40);
    uint32_t fg = style == PILL_ON ? C_DARK : style == PILL_DANGER ? C_DANGER : C_TEXT;
    if (style == PILL_DANGER)
        draw_rrect(s, x - 1, y - 1, w + 2, h + 2, h / 2 + 1, C_DANGER);
    draw_rrect(s, x, y, w, h, h / 2, style == PILL_ON ? C_ACCENT : style == PILL_DANGER ? C_BG : C_ROW_SEL);
    text_center(s, 1, 15, x + w / 2, y + (h - text_h(1, 15)) / 2, fg, label, 0);
    hit_add(x, y, w, h, action, 0, HIT_CONTENT);
    return w;
}

static void draw_bt(surface_t *s, int x, int y, int w, int h)
{
    if (!G.bt_ok || !BT.available) {
        text_center(s, 1, 22, x + w / 2, y + h / 3, C_DIM,
                    G.bt_ok ? "Bluetooth is starting\xE2\x80\xA6" : "Bluetooth is not available", w - S(40));
        text_center(s, 0, 17, x + w / 2, y + h / 3 + S(40), C_FAINT,
                    G.bt_ok ? "The Bluetooth controller appears a few seconds after boot"
                            : "This build or device has no Bluetooth support",
                    w - S(40));
        return;
    }
    /* toolbar; wraps onto a second row on narrow screens */
    int paired = 0;
    for (int i = 0; i < BT.ndev; i++)
        paired += BT.dev[i].paired || BT.dev[i].trusted;
    struct {
        const char *label;
        int style, action;
    } btns[4] = {
        { BT.powered ? "Bluetooth on" : "Bluetooth off", BT.powered ? PILL_ON : PILL_NORMAL, A_BT_POWER },
        { BT.discoverable ? "Visible to phones" : "Make visible to phones",
          BT.discoverable ? PILL_ON : PILL_NORMAL, A_BT_VISIBLE },
        { BT.discovering ? "Searching\xE2\x80\xA6" : "Find speakers & headphones",
          BT.discovering ? PILL_ON : PILL_NORMAL, A_BT_SCAN },
        { "Forget all devices", PILL_DANGER, A_BT_RESET },
    };
    int nb = paired ? 4 : 3;
    int px = x, py = y + S(2);
    for (int b = 0; b < nb; b++) {
        int bw = pill_w(btns[b].label);
        if (px > x && px + bw > x + w) {
            px = x;
            py += S(50);
        }
        px += pill(s, px, py, btns[b].label, btns[b].style, btns[b].action) + S(12);
    }
    const char *help = BT.discoverable
                           ? "On your phone, open Bluetooth settings and pick " TM_PLAYER_NAME ". Visible for 3 minutes."
                           : "Phones: tap \xE2\x80\x9CMake visible\xE2\x80\x9D, then pair from the phone.  "
                             "Speakers/headphones: switch them to pairing mode, then tap \xE2\x80\x9C" "Find\xE2\x80\x9D.";
    text(s, 0, 15, x, py + S(52), BT.discoverable ? C_ACCENT : C_FAINT, help, w);
    char status[200];
    snprintf(status, sizeof status, "Pairing agent: %s \xC2\xB7 Audio receiver: %s",
             BT.agent_ok ? "ready" : "not ready (pairing will fail)",
             BT.receiver_ok ? "ready" : "not running (phones will not see a speaker)");
    text(s, 0, 14, x, py + S(76), BT.agent_ok && BT.receiver_ok ? C_FAINT : C_DANGER, status, w);
    int ly = py + S(104);
    draw_list(s, V_BT, G.bt_n, x, ly, w, y + h - ly, row_bt,
              BT.discovering ? "Searching for devices\xE2\x80\xA6" : "No Bluetooth devices yet",
              "Enter or tap: pair / connect / disconnect \xC2\xB7 Forget button or Del: remove a device");
}

/* ---------------- views ---------------- */

static void draw_header(surface_t *s, int x, int w, const char *title, const char *sub)
{
    int tw = text(s, 1, 30, x, S(24), C_TEXT, title, w / 2);
    if (sub && *sub)
        text(s, 0, 16, x + tw + S(18), S(24) + text_h(1, 30) - text_h(0, 16) - S(3), C_DIM, sub,
             w - tw - S(30));
}

static void draw_now(surface_t *s, int x, int y, int w, int h)
{
    if (!G.as.path[0]) {
        draw_art(s, x + (w - S(200)) / 2, y + h / 2 - S(170), S(200), 1);
        text_center(s, 1, 26, x + w / 2, y + h / 2 + S(50), C_TEXT, "Nothing playing", w);
        text_center(s, 0, 18, x + w / 2, y + h / 2 + S(92), C_DIM,
                    "Open Library (2) or Folders (3) and press Enter to play", w);
        return;
    }
    int art = MIN(h - S(40), w * 42 / 100);
    art = MAX(art, S(120));
    int ax = x + S(4), ay = y + (h - art) / 2;
    draw_art(s, ax, ay, art, 1);

    int tx = ax + art + S(44), tw = x + w - tx - S(16);
    int ty = ay + S(8);
    char btlabel[140];
    snprintf(btlabel, sizeof btlabel, "BLUETOOTH \xC2\xB7 %s", BT.stream_name[0] ? BT.stream_name : "phone");
    const char *label = live_bt()                  ? btlabel
                        : G.as.state == AS_PAUSED  ? "PAUSED"
                        : G.as.state == AS_LOADING ? "LOADING"
                        : G.as.state == AS_ERROR   ? "ERROR"
                        : G.as.state == AS_STOPPED ? "STOPPED"
                                                   : "NOW PLAYING";
    text(s, 1, 15, tx, ty, G.as.state == AS_ERROR ? C_DANGER : C_ACCENT, label, tw);
    ty += S(34);
    text(s, 1, 40, tx, ty, C_TEXT, now_title(), tw);
    ty += text_h(1, 40) + S(10);
    const char *ar = now_artist();
    if (*ar) {
        text(s, 0, 26, tx, ty, C_DIM, ar, tw);
        ty += text_h(0, 26) + S(6);
    }
    if (G.as.album[0]) {
        text(s, 0, 21, tx, ty, C_FAINT, G.as.album, tw);
        ty += text_h(0, 21) + S(6);
    }
    ty += S(18);
    char line[256], dur[16];
    fmt_time(dur, sizeof dur, G.as.dur > 0 ? G.as.dur : -1);
    char codec[32];
    str_copy(codec, sizeof codec, G.as.codec);
    for (char *p = codec; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p = (char)(*p - 32);
    if (G.as.rate > 0) {
        int n = snprintf(line, sizeof line, "%s \xC2\xB7 %.1f kHz \xC2\xB7 %d ch", codec, G.as.rate / 1000.0,
                         G.as.channels);
        if (G.as.bitrate > 0 && n > 0 && (size_t)n < sizeof line)
            snprintf(line + n, sizeof line - (size_t)n, " \xC2\xB7 %d kbps", G.as.bitrate / 1000);
        text(s, 0, 17, tx, ty, C_DIM, line, tw);
        ty += S(28);
    }
    snprintf(line, sizeof line, "Duration %s", dur);
    text(s, 0, 17, tx, ty, C_DIM, line, tw);
    ty += S(28);
    if (live_bt()) {
        text(s, 0, 17, tx, ty, C_FAINT, "Play/pause and next/previous control the phone", tw);
        return;
    }
    int qi = cur_qi();
    if (qi >= 0 && G.qn > 0) {
        char eqs[48] = "";
        if (G.set.eq_on)
            snprintf(eqs, sizeof eqs, " \xC2\xB7 EQ %s",
                     G.set.eq_preset >= 0 ? eq_presets[G.set.eq_preset].name : "custom");
        snprintf(line, sizeof line, "Track %d of %d%s%s%s", G.opos + 1, G.qn, G.set.shuffle ? " \xC2\xB7 shuffle" : "",
                 G.set.repeat == REPEAT_ONE ? " \xC2\xB7 repeat one"
                 : G.set.repeat == REPEAT_ALL ? " \xC2\xB7 repeat all" : "", eqs);
        text(s, 0, 17, tx, ty, C_DIM, line, tw);
        ty += S(28);
        if (G.opos + 1 < G.qn) {
            qitem_t *nq = &G.q[G.order[G.opos + 1]];
            snprintf(line, sizeof line, "Up next: %s%s%s", nq->title ? nq->title : path_basename(nq->path),
                     nq->artist && *nq->artist ? " \xE2\x80\x94 " : "", nq->artist ? nq->artist : "");
            text(s, 0, 17, tx, ty, C_FAINT, line, tw);
            ty += S(28);
        }
    }
    if (G.as.state == AS_ERROR && G.as.error[0]) {
        snprintf(line, sizeof line, "Cannot play this file: %s", G.as.error);
        text(s, 0, 17, tx, ty + S(10), C_DANGER, line, tw);
    }
}

static long read_meminfo(const char *key)
{
    char buf[2048];
    if (read_small_file("/proc/meminfo", buf, sizeof buf) < 0)
        return -1;
    char *p = strstr(buf, key);
    return p ? atol(p + strlen(key)) : -1;
}

static void sample_cpu(void)
{
    char buf[1024];
    if (read_small_file("/proc/self/stat", buf, sizeof buf) < 0)
        return;
    char *p = strrchr(buf, ')');
    if (!p)
        return;
    /* fields after ")": state(3) ... utime(14) stime(15) */
    long utime = 0, stime = 0;
    int field = 2;
    for (char *tok = strtok(p + 1, " "); tok; tok = strtok(NULL, " ")) {
        field++;
        if (field == 14)
            utime = atol(tok);
        else if (field == 15) {
            stime = atol(tok);
            break;
        }
    }
    long ticks = utime + stime;
    int64_t now = now_ms();
    if (G.cpu_prev_ms && now > G.cpu_prev_ms) {
        double cpu_s = (double)(ticks - G.cpu_prev_ticks) / (double)sysconf(_SC_CLK_TCK);
        G.cpu_pct = (int)(cpu_s * 100000.0 / (double)(now - G.cpu_prev_ms) + 0.5);
    }
    G.cpu_prev_ticks = ticks;
    G.cpu_prev_ms = now;
}

static void draw_info(surface_t *s, int x, int y, int w, int h)
{
    draw_rrect(s, x, y, w, h, S(14), C_PANEL);
    sample_cpu();
    char l[6][320];
    long tot = read_meminfo("MemTotal:"), avail = read_meminfo("MemAvailable:");
    char temp[32] = "";
    if (read_small_file("/sys/class/thermal/thermal_zone0/temp", temp, sizeof temp) > 0)
        snprintf(temp, sizeof temp, "%.1f \xC2\xB0" "C", atol(temp) / 1000.0);
    double up = 0;
    char ub[64];
    if (read_small_file("/proc/uptime", ub, sizeof ub) > 0)
        up = atof(ub);
    snprintf(l[0], sizeof l[0], "TinyMusicOS %s \xC2\xB7 display %s %dx%d", TM_VERSION, gfx_backend(), W, H);
    snprintf(l[1], sizeof l[1], "Memory used %ld MB of %ld MB \xC2\xB7 player CPU %d%%",
             (tot > 0 && avail >= 0) ? (tot - avail) / 1024 : 0, tot > 0 ? tot / 1024 : 0, G.cpu_pct);
    snprintf(l[2], sizeof l[2], "CPU temperature %s \xC2\xB7 uptime %ld h %ld min", temp[0] ? temp : "n/a",
             (long)up / 3600, ((long)up / 60) % 60);
    snprintf(l[3], sizeof l[3], "Settings storage: %s \xC2\xB7 keys: S shuffle, R repeat, O output, M mute",
             G.data_ok ? "OK" : "unavailable (not saved)");
    char touch[300];
    int ntouch = input_describe(touch, sizeof touch);
    snprintf(l[4], sizeof l[4], "Touch: %s", touch);
    snprintf(l[5], sizeof l[5], "Report: %s", G.diag_status[0] ? G.diag_status : "not saved yet");
    int ly = y + S(16);
    for (int i = 0; i < 6; i++) {
        uint32_t c = i == 0 ? C_TEXT : (i == 4 && !ntouch) ? C_FAINT : C_DIM;
        text(s, 0, 16, x + S(20), ly, c, l[i], w - S(40));
        ly += S(30);
    }
}

static void draw_eq(surface_t *s, int x, int y, int w, int h)
{
    int on = G.set.eq_on;
    /* on/off switch */
    int tw = S(176), th = S(42);
    draw_rrect(s, x, y, tw, th, th / 2, on ? C_ACCENT : C_ROW_SEL);
    draw_circle(s, (float)(on ? x + tw - th / 2 : x + th / 2), (float)(y + th / 2), (float)(th / 2 - S(5)),
                on ? C_DARK : C_DIM);
    text_center(s, 1, 16, on ? x + (tw - th / 2) / 2 + S(2) : x + th / 2 + (tw - th / 2) / 2, y + (th - text_h(1, 16)) / 2,
                on ? C_DARK : C_DIM, on ? "Equalizer on" : "Equalizer off", 0);
    hit_add(x, y, tw, th, A_EQ_TOGGLE, 0, HIT_CONTENT);

    /* preset chips (wrap onto further rows when narrow) */
    int cx = x + tw + S(20), cy = y + (th - S(36)) / 2, chh = S(36);
    for (int p = 0; p <= eq_npresets; p++) {
        int custom = p == eq_npresets;
        if (custom && G.set.eq_preset >= 0)
            break;
        const char *name = custom ? "Custom" : eq_presets[p].name;
        int cw = text_w(0, 15, name) + S(28);
        if (cx + cw > x + w) {
            cx = x + tw + S(20);
            cy += chh + S(8);
        }
        int act = custom || p == G.set.eq_preset;
        draw_rrect(s, cx, cy, cw, chh, chh / 2, act ? C_ROW_SEL : C_PANEL);
        text_center(s, act, 15, cx + cw / 2, cy + (chh - text_h(act, 15)) / 2, act ? C_ACCENT : C_DIM, name, 0);
        if (!custom)
            hit_add(cx, cy, cw, chh, A_EQ_PRESET, p, HIT_CONTENT);
        cx += cw + S(8);
    }

    /* sliders */
    int top = MAX(y + th, cy + chh) + S(22), bottom = y + h - S(34);
    int t0 = top + S(34), t1 = bottom - S(34);
    int trh = MAX(t1 - t0, S(40));
    G.eq_track_y = t0;
    G.eq_track_h = trh;
    int colw = w / EQ_BANDS;
    int maxboost = 0;
    for (int b = 0; b < EQ_BANDS; b++)
        maxboost = MAX(maxboost, G.set.eq_gains[b]);
    for (int b = 0; b < EQ_BANDS; b++) {
        int g = G.set.eq_gains[b];
        int colx = x + colw * b, mid = colx + colw / 2;
        int sel = b == G.eq_band;
        if (sel)
            draw_rrect(s, colx + S(4), top, colw - S(8), bottom - top + S(28), S(12), C_PANEL);
        char v[16];
        snprintf(v, sizeof v, g > 0 ? "+%d" : "%d", g);
        text_center(s, sel, 16, mid, top + S(4), g ? C_TEXT : C_DIM, v, 0);
        draw_rrect(s, mid - S(3), t0, S(6), trh, S(3), C_BARBG);
        int zy = t0 + trh / 2;
        for (int k = -2; k <= 2; k++) /* tick marks at -12, -6, 0, +6, +12 dB */
            draw_rect(s, mid - S(k ? 9 : 15), t0 + trh * (k + 2) / 4, S(k ? 18 : 30), MAX(1, S(1)), C_FAINT);
        int ky = t0 + (int)((int64_t)trh * (EQ_MAX_DB - g) / (2 * EQ_MAX_DB));
        uint32_t fc = on ? C_ACCENT : C_FAINT;
        draw_rect(s, mid - S(3), MIN(ky, zy), S(6), abs(ky - zy), fc);
        if (sel)
            draw_circle(s, (float)mid, (float)ky, (float)S(12), on ? C_ACCENT : C_DIM);
        draw_circle(s, (float)mid, (float)ky, (float)S(sel ? 8 : 9), C_TEXT);
        text_center(s, sel, 15, mid, bottom + S(2), sel ? C_TEXT : C_DIM, eq_labels[b], 0);
        hit_add(colx, t0 - S(16), colw, trh + S(32), A_EQ_BAND, b, HIT_CONTENT);
    }
    text(s, 0, 13, x, bottom + S(4), C_FAINT, "Hz", 0);

    char foot[200];
    snprintf(foot, sizeof foot,
             "Preamp %s%d dB (prevents clipping) \xC2\xB7 \xE2\x86\x90\xE2\x86\x92 band \xC2\xB7 \xE2\x86\x91\xE2\x86\x93 gain \xC2\xB7 "
             "Enter or E on/off \xC2\xB7 P next preset \xC2\xB7 0 flat",
             maxboost > 0 ? "\xE2\x88\x92" : "", maxboost);
    text(s, 0, 14, x, y + h - S(4), C_FAINT, foot, w);
}

/* miniature of the player drawn in theme t's colours */
static void theme_thumb(surface_t *s, const theme_t *t, int x, int y, int w, int h)
{
    int r = MAX(S(6), h / 14);
    draw_rrect(s, x, y, w, h, r, OPAQUE(t->bg));
    gfx_clip(s, x, y, w, h);
    int sw = w * 24 / 100, bh = h * 22 / 100;
    draw_rect(s, x, y, sw, h - bh, OPAQUE(t->sidebar));
    draw_circle(s, (float)(x + sw * 22 / 100), (float)(y + h * 12 / 100), (float)MAX(2, h / 30), OPAQUE(t->accent));
    draw_rrect(s, x + sw * 38 / 100, y + h * 10 / 100, sw * 50 / 100, MAX(2, h / 28), 2, OPAQUE(t->text));
    for (int i = 0; i < 4; i++) { /* menu entries, the second one active */
        int my = y + h * (26 + i * 13) / 100;
        if (i == 1)
            draw_rrect(s, x + sw * 8 / 100, my - h * 3 / 100, sw * 84 / 100, h * 10 / 100, 3, OPAQUE(t->sel));
        draw_rrect(s, x + sw * 20 / 100, my, sw * (i == 1 ? 55 : 45) / 100, MAX(2, h / 36), 2,
                   OPAQUE(i == 1 ? t->text : t->dim));
    }
    int lx = x + sw + w * 5 / 100, lw = w - sw - w * 10 / 100;
    draw_rrect(s, lx, y + h * 9 / 100, lw * 35 / 100, MAX(3, h / 18), 2, OPAQUE(t->text));
    for (int i = 0; i < 4; i++) { /* track rows: one playing, one selected */
        int ry = y + h * (26 + i * 13) / 100;
        if (i == 2)
            draw_rrect(s, lx - w * 2 / 100, ry - h * 3 / 100, lw + w * 4 / 100, h * 10 / 100, 3, OPAQUE(t->sel));
        draw_rrect(s, lx, ry, lw * (i == 1 ? 40 : 32) / 100, MAX(2, h / 36), 2,
                   OPAQUE(i == 1 ? t->accent : t->text));
        draw_rrect(s, lx + lw * 46 / 100, ry, lw * 30 / 100, MAX(2, h / 40), 2, OPAQUE(t->dim));
    }
    int by = y + h - bh;
    draw_rect(s, x, by, w, bh, OPAQUE(t->panel));
    draw_rect(s, x, by, w, 1, OPAQUE(t->line));
    draw_rrect(s, x + w * 3 / 100, by + bh * 18 / 100, bh * 64 / 100, bh * 64 / 100, 3, OPAQUE(t->panel2));
    int pcx = x + w / 2, pcy = by + bh * 40 / 100;
    draw_circle(s, (float)pcx, (float)pcy, (float)(bh * 24 / 100), OPAQUE(t->accent));
    draw_tri(s, pcx - bh * 0.07f, pcy - bh * 0.11f, pcx - bh * 0.07f, pcy + bh * 0.11f, pcx + bh * 0.12f, (float)pcy,
             OPAQUE(t->on_accent));
    int px0 = x + w * 30 / 100, px1 = x + w * 72 / 100, py = by + bh * 80 / 100;
    draw_rect(s, px0, py, px1 - px0, MAX(2, bh / 14), OPAQUE(t->barbg));
    draw_rect(s, px0, py, (px1 - px0) * 4 / 10, MAX(2, bh / 14), OPAQUE(t->accent));
    gfx_unclip(s);
}

static void draw_themes(surface_t *s, int x, int y, int w, int h)
{
    int cols = w >= S(900) ? 4 : 3;
    int rows = (nthemes + cols - 1) / cols;
    int gap = S(16), cw = (w - gap * (cols - 1)) / cols;
    int cap = S(30);
    int ch = MIN((h - gap * (rows - 1)) / rows, cw * 62 / 100 + cap);
    G.theme_cols = cols;
    for (int i = 0; i < nthemes; i++) {
        const theme_t *t = &themes[i];
        int cx = x + (i % cols) * (cw + gap), cy = y + (i / cols) * (ch + gap);
        int act = i == G.theme_idx;
        if (act)
            draw_rrect(s, cx - S(4), cy - S(4), cw + S(8), ch + S(8), S(14), C_ACCENT);
        draw_rrect(s, cx, cy, cw, ch, S(11), C_PANEL);
        theme_thumb(s, t, cx + S(6), cy + S(6), cw - S(12), ch - cap - S(8));
        int ty = cy + ch - cap + (cap - text_h(act, 15)) / 2 - S(1);
        draw_circle(s, (float)(cx + S(16)), (float)(ty + text_h(act, 15) / 2), (float)S(5), OPAQUE(t->accent));
        text(s, act, 15, cx + S(28), ty, act ? C_TEXT : C_DIM, t->name, cw - S(64));
        if (act)
            text_right(s, 1, 15, cx + cw - S(12), ty, C_ACCENT, "\xE2\x9C\x93");
        hit_add(cx, cy, cw, ch, A_THEME, i, HIT_CONTENT);
    }
}

static void draw_view(surface_t *s, int x, int w, int ch)
{
    char sub[256];
    int ly = S(HEADER_H), lh = ch - ly - S(12);
    switch (G.view) {
    case V_NOW:
        draw_header(s, x, w, "Now Playing", NULL);
        draw_now(s, x, ly, w, lh);
        break;
    case V_LIBRARY: {
        int busy = 0;
        lib_lock();
        for (int i = 0; i < MAX_VOLUMES; i++)
            if (L.vols[i].used && (L.vols[i].scanning || L.vols[i].needs_scan))
                busy = 1;
        lib_unlock();
        snprintf(sub, sizeof sub, "%d tracks%s \xC2\xB7 Enter play \xC2\xB7 A add to queue", G.libn,
                 busy ? " (scanning\xE2\x80\xA6)" : "");
        draw_header(s, x, w, "Library", sub);
        draw_list(s, V_LIBRARY, G.libn, x, ly, w, lh, row_library, "No music found yet",
                  "Connect a USB drive or copy music to the SD card's MUSIC partition");
        break;
    }
    case V_FOLDERS:
        snprintf(sub, sizeof sub, "%s", G.cwd ? G.cwd : "Connected storage \xC2\xB7 Enter open \xC2\xB7 Backspace up");
        draw_header(s, x, w, "Folders", sub);
        draw_list(s, V_FOLDERS, G.fen, x, ly, w, lh, row_folder,
                  G.cwd ? "This folder is empty" : "No storage connected",
                  G.cwd ? "Press Backspace to go up" : "Plug in a USB drive with music");
        break;
    case V_QUEUE:
        snprintf(sub, sizeof sub, "%d tracks \xC2\xB7 Enter play \xC2\xB7 Del remove \xC2\xB7 P save as playlist \xC2\xB7 C clear",
                 G.qn);
        draw_header(s, x, w, "Queue", sub);
        draw_list(s, V_QUEUE, G.qn, x, ly, w, lh, row_queue, "The queue is empty",
                  "Press Enter on a song to play it, or A to add it here");
        break;
    case V_PLAYLISTS:
        draw_header(s, x, w, "Playlists", "Enter play \xC2\xB7 A append to queue \xC2\xB7 Del delete");
        draw_list(s, V_PLAYLISTS, G.pln, x, ly, w, lh, row_playlist, "No saved playlists",
                  "Build a queue, then press P in the Queue view to save it");
        break;
    case V_DEVICES:
        draw_header(s, x, w, "Devices", "USB drives and the SD card MUSIC partition are detected automatically");
        draw_list(s, V_DEVICES, list_count(V_DEVICES), x, ly, w, lh, row_device, "No storage connected",
                  "Supported: FAT32, exFAT, NTFS, ext4 (mounted read-only)");
        break;
    case V_EQ:
        draw_header(s, x, w, "Equalizer", "10 bands \xC2\xB7 \xC2\xB1" "12 dB");
        draw_eq(s, x, ly, w - S(16), lh - S(20));
        break;
    case V_BT:
        snprintf(sub, sizeof sub, "%s", BT.streaming ? "Streaming from a phone" : "Phones \xC2\xB7 speakers \xC2\xB7 headphones");
        draw_header(s, x, w, "Bluetooth", sub);
        draw_bt(s, x, ly, w, lh);
        break;
    case V_THEMES:
        snprintf(sub, sizeof sub, "%d themes \xC2\xB7 arrows or click to apply \xC2\xB7 T cycles from anywhere", nthemes);
        draw_header(s, x, w, "Themes", sub);
        draw_themes(s, x + S(4), ly + S(6), w - S(24), lh - S(10));
        break;
    case V_SETTINGS: {
        draw_header(s, x, w, "Settings", NULL);
        int ih = S(210);
        draw_list(s, V_SETTINGS, list_count(V_SETTINGS), x, ly, w, lh - ih - S(14), row_settings, NULL, NULL);
        draw_info(s, x, ly + lh - ih, w - S(16), ih);
        break;
    }
    }
}

/* ---------------- bottom bar ---------------- */

static void draw_bar(surface_t *s)
{
    int y0 = H - S(BAR_H);
    hits_clear(HIT_BAR);
    draw_rect(s, 0, y0, W, H - y0, C_PANEL);
    draw_rect(s, 0, y0, W, MAX(1, S(1)), C_LINE);

    int units_w = (int)(W / SC);
    int left_w = units_w >= 1150 ? 392 : 112;
    int ts = S(80);
    draw_art(s, S(16), y0 + S(16), ts, 0);
    if (left_w > 112) {
        int tx = S(112), tw = S(left_w) - tx - S(10);
        const char *t = now_title();
        text(s, 1, 19, tx, y0 + S(24), C_TEXT, *t ? t : "Not playing", tw);
        text(s, 0, 16, tx, y0 + S(52), C_DIM, now_artist(), tw);
        if (G.as.album[0])
            text(s, 0, 14, tx, y0 + S(76), C_FAINT, G.as.album, tw);
    }

    int cl = S(left_w + 10), cr = W - S(300);
    int cx = (cl + cr) / 2, cy = y0 + S(40);
    /* button spacing shrinks on narrow screens (480x320 SPI, 800x480 DSI) */
    int st = MIN(S(66), (cr - cl - S(40)) / 6);
    int bs = MIN(S(48), st);

    /* shuffle */
    uint32_t c = G.set.shuffle ? C_ACCENT : C_FAINT;
    text_center(s, 0, 26, cx - 3 * st, cy - text_h(0, 26) / 2, c, "\xE2\x87\x84", 0);
    if (G.set.shuffle)
        draw_circle(s, (float)(cx - 3 * st), (float)(cy + S(19)), (float)S(2.5f), C_ACCENT);
    hit_add(cx - 3 * st - bs / 2, cy - bs / 2, bs, bs, A_SHUFFLE, 0, HIT_BAR);
    /* stop */
    icon_stop(s, (float)(cx - 2 * st), (float)cy, (float)S(18), C_DIM);
    hit_add(cx - 2 * st - bs / 2, cy - bs / 2, bs, bs, A_STOP, 0, HIT_BAR);
    /* previous */
    icon_skip(s, (float)(cx - st), (float)cy, (float)S(20), -1, C_TEXT);
    hit_add(cx - st - bs / 2, cy - bs / 2, bs, bs, A_PREV, 0, HIT_BAR);
    /* play / pause */
    draw_circle(s, (float)cx, (float)cy, (float)S(25), C_ACCENT);
    if (G.as.state == AS_PLAYING || G.as.state == AS_LOADING)
        icon_pause(s, (float)cx, (float)cy, (float)S(18), C_DARK);
    else
        icon_play(s, (float)cx + S(1), (float)cy, (float)S(20), C_DARK);
    hit_add(cx - S(28), cy - S(28), S(56), S(56), A_PLAY, 0, HIT_BAR);
    /* next */
    icon_skip(s, (float)(cx + st), (float)cy, (float)S(20), 1, C_TEXT);
    hit_add(cx + st - bs / 2, cy - bs / 2, bs, bs, A_NEXT, 0, HIT_BAR);
    /* repeat */
    c = G.set.repeat != REPEAT_OFF ? C_ACCENT : C_FAINT;
    text_center(s, 0, 26, cx + 2 * st, cy - text_h(0, 26) / 2, c, "\xE2\x86\xBB", 0);
    if (G.set.repeat == REPEAT_ONE)
        text(s, 1, 12, cx + 2 * st + S(9), cy + S(2), C_ACCENT, "1", 0);
    if (G.set.repeat != REPEAT_OFF)
        draw_circle(s, (float)(cx + 2 * st), (float)(cy + S(19)), (float)S(2.5f), C_ACCENT);
    hit_add(cx + 2 * st - bs / 2, cy - bs / 2, bs, bs, A_REPEAT, 0, HIT_BAR);
    /* output selector */
    const char *ol = "AUTO";
    if (!strcmp(G.set.output, "analog"))
        ol = "JACK";
    else if (!strcmp(G.set.output, "hdmi"))
        ol = "HDMI";
    else if (!strcmp(G.set.output, "hdmi2"))
        ol = "HDMI 2";
    else if (str_starts_with(G.set.output, "card:"))
        ol = "USB";
    else if (str_starts_with(G.set.output, "bt:"))
        ol = "BT";
    int ow = text_w(1, 13, ol) + S(18), oh = S(26);
    draw_rrect(s, cx + 3 * st - ow / 2, cy - oh / 2, ow, oh, oh / 2, C_ROW_SEL);
    text_center(s, 1, 13, cx + 3 * st, cy - text_h(1, 13) / 2, C_DIM, ol, 0);
    hit_add(cx + 3 * st - bs / 2, cy - bs / 2, bs, bs, A_OUTPUT, 0, HIT_BAR);

    /* progress */
    int px0 = cl + S(58), px1 = cr - S(58), py = y0 + S(88);
    double dur = G.as.dur, pos = G.as.pos;
    if (G.drag == A_SEEKBAR && dur > 0)
        pos = G.drag_frac * dur;
    char tpos[16], tdur[16];
    fmt_time(tpos, sizeof tpos, G.as.path[0] ? pos : -1);
    fmt_time(tdur, sizeof tdur, dur > 0 ? dur : -1);
    text_right(s, 0, 14, px0 - S(12), py - text_h(0, 14) / 2, C_DIM, tpos);
    text(s, 0, 14, px1 + S(12), py - text_h(0, 14) / 2, C_DIM, tdur, 0);
    int bw = px1 - px0;
    draw_rrect(s, px0, py - S(3), bw, S(6), S(3), C_BARBG);
    if (dur > 0 && bw > 0) {
        double f = CLAMP(pos / dur, 0.0, 1.0);
        int fw = (int)(bw * f);
        draw_rrect(s, px0, py - S(3), MAX(fw, S(6)), S(6), S(3), C_ACCENT);
        draw_circle(s, (float)(px0 + fw), (float)py, (float)S(7), C_TEXT);
    }
    if (!live_bt()) /* a live Bluetooth stream cannot be seeked */
        hit_add(px0 - S(8), py - S(14), bw + S(16), S(28), A_SEEKBAR, 0, HIT_BAR);

    /* output label + volume */
    int rx = W - S(286);
    const char *label = "System default";
    for (int i = 0; i < G.nouts; i++)
        if (!strcmp(G.outs[i].id, G.set.output))
            label = G.outs[i].label;
    char ob[160];
    snprintf(ob, sizeof ob, "Output: %s", label);
    int bad = !G.as.device_ok && (G.as.state == AS_PLAYING || G.as.state == AS_PAUSED);
    text(s, 0, 14, rx, y0 + S(22), bad ? C_DANGER : C_FAINT, bad ? "Audio output unavailable" : ob, S(270));

    int vy = y0 + S(68);
    icon_speaker(s, (float)(rx + S(12)), (float)vy, (float)S(20), G.set.muted ? C_FAINT : C_DIM);
    if (G.set.muted)
        text(s, 1, 16, rx + S(24), vy - text_h(1, 16) / 2, C_DANGER, "\xC3\x97", 0);
    hit_add(rx - S(6), vy - S(18), S(44), S(36), A_MUTE, 0, HIT_BAR);
    int vx0 = rx + S(46), vx1 = W - S(70);
    int vol = G.drag == A_VOLBAR ? (int)(G.drag_frac * 100 + 0.5f) : G.set.volume;
    int vw = vx1 - vx0;
    draw_rrect(s, vx0, vy - S(3), vw, S(6), S(3), C_BARBG);
    int fw = vw * vol / 100;
    draw_rrect(s, vx0, vy - S(3), MAX(fw, S(6)), S(6), S(3), G.set.muted ? C_FAINT : C_ACCENT);
    draw_circle(s, (float)(vx0 + fw), (float)vy, (float)S(7), C_TEXT);
    char vb[8];
    snprintf(vb, sizeof vb, "%d%%", vol);
    text(s, 0, 14, vx1 + S(14), vy - text_h(0, 14) / 2, C_DIM, vb, 0);
    hit_add(vx0 - S(8), vy - S(16), vw + S(16), S(32), A_VOLBAR, 0, HIT_BAR);
}

/* ---------------- overlays ---------------- */

static void draw_toast(surface_t *s, int x, int w)
{
    if (!G.toast[0] || now_ms() > G.toast_until)
        return;
    int tw = MIN(text_w(0, 17, G.toast) + S(44), w - S(20));
    int th = S(46);
    int tx = x + (w - tw) / 2, ty = S(14);
    draw_rrect(s, tx - S(1), ty - S(1), tw + S(2), th + S(2), th / 2 + S(1), C_LINE);
    draw_rrect(s, tx, ty, tw, th, th / 2, 0xF8000000u | TH->sel);
    text_center(s, 0, 17, tx + tw / 2, ty + (th - text_h(0, 17)) / 2, C_TEXT, G.toast, tw - S(30));
}

static void draw_dialog(surface_t *s)
{
    draw_rect(s, 0, 0, W, H, 0xB0000000u);
    const char *code = G.dialog == DLG_BT_PAIR ? BT.prompt.code : "";
    int bw = S(580), bh = code[0] ? S(320) : S(236);
    int bx = (W - bw) / 2, by = (H - bh) / 2;
    draw_rrect(s, bx, by, bw, bh, S(18), C_PANEL2);
    const char *title = "", *msg = "", *yes = "OK", *no = "Cancel  (Esc)";
    int danger = 0;
    char m[700];
    switch (G.dialog) {
    case DLG_BT_PAIR:
        if (BT.prompt.kind == BT_PROMPT_CONFIRM) {
            title = "Bluetooth pairing";
            snprintf(m, sizeof m, "Does %s show this code? Confirm on both devices.", BT.prompt.name);
            yes = "Pair";
            no = "Reject";
        } else if (BT.prompt.kind == BT_PROMPT_AUTHORIZE) {
            title = "Bluetooth pairing";
            snprintf(m, sizeof m, "%s wants to pair with " TM_PLAYER_NAME ". Allow it?", BT.prompt.name);
            yes = "Allow";
            no = "Reject";
        } else {
            title = "Bluetooth pairing code";
            snprintf(m, sizeof m, "Type this code on %s:", BT.prompt.name);
            yes = "OK";
            no = "Hide";
        }
        msg = m;
        break;
    case DLG_SHUTDOWN:
        title = "Shut down?";
        msg = "Playback position is saved. Unplug power when the green LED stops blinking.";
        yes = "Shut down";
        danger = 1;
        break;
    case DLG_REBOOT:
        title = "Restart?";
        msg = "The player will be back in a few seconds.";
        yes = "Restart";
        break;
    case DLG_DELETE_PLAYLIST:
        title = "Delete playlist?";
        snprintf(m, sizeof m, "\xE2\x80\x9C%s\xE2\x80\x9D will be removed. Songs are not deleted.", G.dialog_arg);
        msg = m;
        yes = "Delete";
        danger = 1;
        break;
    case DLG_BT_FORGET: {
        const bt_dev_t *d = bt_find(G.dialog_arg);
        title = "Forget this Bluetooth device?";
        snprintf(m, sizeof m, "%s is unpaired. To pair again, also remove " TM_PLAYER_NAME
                 " from its Bluetooth list.", d && d->name[0] ? d->name : G.dialog_arg);
        msg = m;
        yes = "Forget";
        danger = 1;
        break;
    }
    case DLG_BT_RESET:
        title = "Forget all Bluetooth devices?";
        msg = "Every paired phone, speaker and headphone is removed. Also remove " TM_PLAYER_NAME
              " from your phone's Bluetooth list before pairing again.";
        yes = "Forget all";
        danger = 1;
        break;
    case DLG_CLEAR_QUEUE:
        title = "Clear the queue?";
        msg = "Playback stops and all tracks are removed from the queue.";
        yes = "Clear";
        danger = 1;
        break;
    }
    text(s, 1, 28, bx + S(32), by + S(28), C_TEXT, title, bw - S(64));
    text(s, 0, 17, bx + S(32), by + S(82), C_DIM, msg, bw - S(64));
    if (code[0]) { /* the pairing code, large: compare it with the phone */
        char spaced[32];
        size_t n = strlen(code);
        if (n == 6)
            snprintf(spaced, sizeof spaced, "%.3s %.3s", code, code + 3);
        else
            str_copy(spaced, sizeof spaced, code);
        text_center(s, 1, 56, bx + bw / 2, by + S(118), C_ACCENT, spaced, bw - S(40));
    }
    int btw = S(200), bth = S(54), bty = by + bh - bth - S(28);
    int nx = bx + bw - S(32) - btw * 2 - S(16), yx = bx + bw - S(32) - btw;
    draw_rrect(s, nx, bty, btw, bth, S(12), C_ROW_SEL);
    text_center(s, 0, 19, nx + btw / 2, bty + (bth - text_h(0, 19)) / 2, C_TEXT, no, btw);
    draw_rrect(s, yx, bty, btw, bth, S(12), danger ? C_DANGER : C_ACCENT);
    text_center(s, 1, 19, yx + btw / 2, bty + (bth - text_h(1, 19)) / 2, C_DARK, yes, btw);
    /* hit testing walks the list backwards: the catcher must come first */
    hit_add(0, 0, W, H, A_NONE, 0, HIT_DIALOG); /* swallow clicks elsewhere */
    hit_add(nx, bty, btw, bth, A_DLG_NO, 0, HIT_DIALOG);
    hit_add(yx, bty, btw, bth, A_DLG_YES, 0, HIT_DIALOG);
}

/* ---------------- entry point ---------------- */

int ui_bar_top(void)
{
    return H - S(BAR_H);
}

int ui_row_h(void)
{
    return MAX(1, S(ROW_H));
}

void ui_render(int full)
{
    surface_t *s = gfx_surface();
    if (!s)
        return;
    W = s->w;
    H = s->h;
    TH = &themes[CLAMP(G.theme_idx, 0, nthemes - 1)];
    SC = MIN(H / 720.0f, W / 1000.0f);
    if (SC < 0.6f) /* small panels (480x320): keep text and touch targets usable */
        SC = 0.6f;
    if (live_bt()) { /* show the phone's track info (AVRCP) */
        str_copy(G.as.album, sizeof G.as.album, BT.album);
        G.as.dur = BT.duration_ms / 1000.0;
        G.as.pos = bt_position_ms() / 1000.0;
    }
    if (G.dialog)
        full = 1;
    gfx_unclip(s);
    if (full) {
        hits_clear(HIT_CONTENT);
        hits_clear(HIT_DIALOG);
        int ch = H - S(BAR_H);
        draw_rect(s, 0, 0, W, ch, C_BG);
        draw_sidebar(s);
        int cx = S(SIDEBAR_W) + S(28), cw = W - cx - S(20);
        gfx_clip(s, cx, 0, cw + S(20), ch);
        draw_view(s, cx, cw, ch);
        gfx_unclip(s);
        draw_toast(s, cx, cw);
    }
    draw_bar(s);
    if (G.dialog)
        draw_dialog(s);
    if (full) {
        gfx_present(0, 0, W, H);
    } else {
        int y0 = H - S(BAR_H);
        gfx_present(0, y0, W, H - y0);
    }
}
