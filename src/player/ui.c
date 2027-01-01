/* ui.c - fullscreen dark-theme interface, drawn in software.
 *
 * Layout is specified in "design units" for a 1280x720 screen and scaled to
 * the real resolution (1080p -> x1.5). Every clickable element registers a
 * hit rectangle while it is drawn, so mouse handling always matches what is
 * on screen. */
#include "app.h"
#include "taxi.h"
#include "dc.h"
#include "input.h"
#include "media.h"
#include "net.h"
#include "osk.h"
#include "util.h"
#include "video.h"
#include "videopos.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/utsname.h>
#include <time.h>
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

#define HEADER_H  78
/* in design units; car mode (Settings) has a narrow rail, a taller bar and taller rows */
static int SIDEBAR_W = 232, BAR_H = 112, ROW_H = 50;
static int CAR, TV; /* the car or the TV box layout (Settings): set at the start of every frame */

static float SC = 1.0f;
static int W, H;

static const theme_t *droid_theme(void); /* droid_ui.h */

static int S(float v)
{
    return (int)(v * SC + 0.5f);
}

static font_t *F(int bold, int size)
{
    return font_get(bold, S((float)size));
}

static const char *view_names[V_COUNT] = { "Home",      "Now Playing", "Library",   "Videos",       "Retro Games",
                                            "YouTube",   "YouTube Music", "Android Auto", "Folders",   "Queue",
                                            "Playlists", "Devices",     "Bluetooth", "Network",      "Equalizer",
                                            "Themes",    "Settings",     "Phone",         "Messages" };

/* each menu's colour (icons on the sidebar and the Home tiles) */
static const uint32_t view_hue[V_COUNT] = { 0x6C8CFF, 0x3DDC97, 0x5B9CFF, 0xFF7A59, 0xB36BFF, 0xFF4E45,
                                            0xFF5C8A, 0x34C3A0, 0xF2B544, 0x4FC3F7, 0x9C7CFF, 0x8FA3B8,
                                            0x3D8BFF, 0x2EC4B6, 0xFF9F43, 0xE76BD6, 0x94A3B8, 0x34A853, 0x4285F4 };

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

#define WRAP_LEN 320

/* breaks t into lines no wider than maxw (at spaces and newlines) */
static int wrap_lines(int bold, int size, const char *t, int maxw, char (*out)[WRAP_LEN], int maxl)
{
    int n = 0;
    const char *p = t;
    while (*p && n < maxl) {
        const char *e = strchr(p, '\n');
        const char *pend = e ? e : p + strlen(p);
        char line[WRAP_LEN] = "";
        size_t ll = 0;
        const char *q = p;
        while (q < pend && n < maxl) {
            while (q < pend && *q == ' ')
                q++;
            const char *ws = q;
            while (q < pend && *q != ' ')
                q++;
            int wl = (int)(q - ws);
            if (!wl)
                break;
            char trial[WRAP_LEN];
            if (ll)
                snprintf(trial, sizeof trial, "%s %.*s", line, wl, ws);
            else
                snprintf(trial, sizeof trial, "%.*s", wl, ws);
            if (ll && text_w(bold, size, trial) > maxw) {
                str_copy(out[n++], WRAP_LEN, line);
                snprintf(line, sizeof line, "%.*s", wl, ws);
            } else {
                str_copy(line, sizeof line, trial);
            }
            ll = strlen(line);
        }
        if (ll && n < maxl)
            str_copy(out[n++], WRAP_LEN, line);
        p = e ? e + 1 : pend;
    }
    return n;
}

/* wrapped text; centred on x when center is set. Returns the height used. */
static int text_wrap(surface_t *s, int bold, int size, int x, int y, uint32_t c, const char *t, int maxw, int maxl,
                     int center)
{
    char lines[6][WRAP_LEN];
    int n = wrap_lines(bold, size, t, maxw, lines, MIN(maxl, 6));
    int lh = text_h(bold, size) + S(2);
    for (int i = 0; i < n; i++) {
        if (center)
            text_center(s, bold, size, x, y + i * lh, c, lines[i], maxw);
        else
            text(s, bold, size, x, y + i * lh, c, lines[i], maxw);
    }
    return n * lh;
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

/* ---------------- menu icons (drawn, so they scale and follow the theme) ---------------- */

/* a + (b - a) * t for each channel (t 0..256) */
static uint32_t mix_rgb(uint32_t a, uint32_t b, int t)
{
    uint32_t r = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        int ca = (a >> sh) & 255, cb = (b >> sh) & 255;
        r |= (uint32_t)(ca + (cb - ca) * t / 256) << sh;
    }
    return r & 0xFFFFFF;
}

/* the menu colour, a little darker on light themes so it stays readable */
static uint32_t hue_of(int v)
{
    uint32_t h = view_hue[CLAMP(v, 0, V_COUNT - 1)];
    return OPAQUE(TH->light ? mix_rgb(h, 0x000000, 50) : h);
}

static void line_w(surface_t *s, float x0, float y0, float x1, float y1, float w, uint32_t c)
{
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
    if (l < 0.01f)
        return;
    float nx = -dy / l * w / 2, ny = dx / l * w / 2;
    draw_tri(s, x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, c);
    draw_tri(s, x0 + nx, y0 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, c);
    draw_circle(s, x0, y0, w / 2, c);
    draw_circle(s, x1, y1, w / 2, c);
}

/* the icon of view v in a u x u box centred on (cx, cy); bg = what is behind it */
static void draw_view_icon(surface_t *s, int v, float cx, float cy, float u, uint32_t c, uint32_t bg)
{
    int R = MAX(1, (int)(u * 0.12f));
    switch (v) {
    case V_HOME:
        draw_tri(s, cx - u * 0.48f, cy - u * 0.02f, cx, cy - u * 0.46f, cx + u * 0.48f, cy - u * 0.02f, c);
        draw_rect(s, (int)(cx - u * 0.32f), (int)(cy - u * 0.06f), (int)(u * 0.64f), (int)(u * 0.48f), c);
        draw_rect(s, (int)(cx - u * 0.08f), (int)(cy + u * 0.14f), (int)(u * 0.16f), (int)(u * 0.28f), bg);
        break;
    case V_NOW:
        draw_circle(s, cx, cy, u * 0.46f, c);
        icon_play(s, cx + u * 0.04f, cy, u * 0.42f, bg);
        break;
    case V_LIBRARY:
        draw_circle(s, cx - u * 0.24f, cy + u * 0.28f, u * 0.15f, c);
        draw_circle(s, cx + u * 0.24f, cy + u * 0.20f, u * 0.15f, c);
        draw_rect(s, (int)(cx - u * 0.14f), (int)(cy - u * 0.36f), MAX(2, (int)(u * 0.09f)), (int)(u * 0.64f), c);
        draw_rect(s, (int)(cx + u * 0.34f), (int)(cy - u * 0.44f), MAX(2, (int)(u * 0.09f)), (int)(u * 0.64f), c);
        line_w(s, cx - u * 0.10f, cy - u * 0.36f, cx + u * 0.38f, cy - u * 0.44f, u * 0.13f, c);
        break;
    case V_VIDEOS:
        draw_rrect(s, (int)(cx - u * 0.46f), (int)(cy - u * 0.32f), (int)(u * 0.92f), (int)(u * 0.64f), R, c);
        icon_play(s, cx + u * 0.02f, cy, u * 0.34f, bg);
        break;
    case V_GAMES:
        draw_rrect(s, (int)(cx - u * 0.48f), (int)(cy - u * 0.26f), (int)(u * 0.96f), (int)(u * 0.54f),
                   (int)(u * 0.22f), c);
        draw_rect(s, (int)(cx - u * 0.34f), (int)(cy - u * 0.04f), (int)(u * 0.24f), MAX(2, (int)(u * 0.08f)), bg);
        draw_rect(s, (int)(cx - u * 0.26f), (int)(cy - u * 0.12f), MAX(2, (int)(u * 0.08f)), (int)(u * 0.24f), bg);
        draw_circle(s, cx + u * 0.18f, cy + u * 0.05f, u * 0.065f, bg);
        draw_circle(s, cx + u * 0.32f, cy - u * 0.07f, u * 0.065f, bg);
        break;
    case V_YOUTUBE:
        draw_rrect(s, (int)(cx - u * 0.47f), (int)(cy - u * 0.32f), (int)(u * 0.94f), (int)(u * 0.64f),
                   (int)(u * 0.18f), c);
        icon_play(s, cx + u * 0.02f, cy, u * 0.32f, bg);
        break;
    case V_YTMUSIC:
        draw_circle(s, cx, cy, u * 0.46f, c);
        draw_circle(s, cx, cy, u * 0.34f, bg);
        icon_play(s, cx + u * 0.03f, cy, u * 0.30f, c);
        break;
    case V_AAUTO:
        draw_tri(s, cx, cy - u * 0.46f, cx + u * 0.36f, cy + u * 0.42f, cx, cy + u * 0.22f, c);
        draw_tri(s, cx, cy - u * 0.46f, cx, cy + u * 0.22f, cx - u * 0.36f, cy + u * 0.42f, c);
        break;
    case V_FOLDERS:
        icon_folder(s, (int)(cx - u * 0.46f), (int)(cy - u * 0.48f), (int)(u * 0.92f), c);
        break;
    case V_QUEUE:
        for (int k = -1; k <= 1; k++) {
            draw_circle(s, cx - u * 0.36f, cy + k * u * 0.28f, u * 0.075f, c);
            draw_rrect(s, (int)(cx - u * 0.2f), (int)(cy + k * u * 0.28f - u * 0.05f), (int)(u * 0.64f),
                       MAX(2, (int)(u * 0.1f)), MAX(1, (int)(u * 0.05f)), c);
        }
        break;
    case V_PLAYLISTS:
        for (int k = 0; k < 3; k++)
            draw_rrect(s, (int)(cx - u * 0.46f), (int)(cy - u * 0.34f + k * u * 0.24f), (int)(u * (k < 2 ? 0.56f : 0.36f)),
                       MAX(2, (int)(u * 0.1f)), MAX(1, (int)(u * 0.05f)), c);
        draw_circle(s, cx + u * 0.22f, cy + u * 0.3f, u * 0.14f, c);
        draw_rect(s, (int)(cx + u * 0.29f), (int)(cy - u * 0.4f), MAX(2, (int)(u * 0.08f)), (int)(u * 0.7f), c);
        break;
    case V_DEVICES:
        draw_rrect(s, (int)(cx - u * 0.46f), (int)(cy - u * 0.24f), (int)(u * 0.92f), (int)(u * 0.48f), R, c);
        draw_circle(s, cx + u * 0.28f, cy, u * 0.07f, bg);
        draw_rect(s, (int)(cx - u * 0.32f), (int)(cy - u * 0.03f), (int)(u * 0.3f), MAX(1, (int)(u * 0.06f)), bg);
        break;
    case V_BT: {
        float w = u * 0.09f;
        line_w(s, cx - u * 0.22f, cy - u * 0.2f, cx + u * 0.2f, cy + u * 0.2f, w, c);
        line_w(s, cx + u * 0.2f, cy + u * 0.2f, cx, cy + u * 0.42f, w, c);
        line_w(s, cx, cy + u * 0.42f, cx, cy - u * 0.42f, w, c);
        line_w(s, cx, cy - u * 0.42f, cx + u * 0.2f, cy - u * 0.2f, w, c);
        line_w(s, cx + u * 0.2f, cy - u * 0.2f, cx - u * 0.22f, cy + u * 0.2f, w, c);
        break;
    }
    case V_NETWORK:
        for (int k = 0; k < 4; k++) {
            int bh = (int)(u * (0.22f + k * 0.22f));
            draw_rrect(s, (int)(cx - u * 0.44f + k * u * 0.24f), (int)(cy + u * 0.44f) - bh, MAX(2, (int)(u * 0.16f)),
                       bh, MAX(1, (int)(u * 0.04f)), c);
        }
        break;
    case V_EQ: {
        static const float knob[3] = { 0.15f, -0.2f, 0.05f };
        for (int k = -1; k <= 1; k++) {
            float x = cx + k * u * 0.3f;
            draw_rect(s, (int)(x - u * 0.035f), (int)(cy - u * 0.42f), MAX(2, (int)(u * 0.07f)), (int)(u * 0.84f), c);
            draw_circle(s, x, cy + knob[k + 1] * u * 2, u * 0.12f, c);
        }
        break;
    }
    case V_THEMES:
        draw_circle(s, cx, cy, u * 0.46f, c);
        draw_circle(s, cx - u * 0.18f, cy - u * 0.16f, u * 0.08f, bg);
        draw_circle(s, cx + u * 0.12f, cy - u * 0.22f, u * 0.08f, bg);
        draw_circle(s, cx + u * 0.24f, cy + u * 0.06f, u * 0.08f, bg);
        draw_circle(s, cx - u * 0.1f, cy + u * 0.22f, u * 0.11f, bg);
        break;
    case V_SETTINGS:
        for (int k = 0; k < 8; k++) {
            float a = (float)k * 0.785398f;
            draw_circle(s, cx + cosf(a) * u * 0.36f, cy + sinf(a) * u * 0.36f, u * 0.1f, c);
        }
        draw_circle(s, cx, cy, u * 0.34f, c);
        draw_circle(s, cx, cy, u * 0.14f, bg);
        break;
    }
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
    return G.as.live == LIVE_BT && G.as.state != AS_STOPPED;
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

/* the menus come in groups (listen, online, browse, system): the last menu of each */
static const int side_group_end[] = { V_GAMES, V_AAUTO, V_PLAYLISTS, V_SETTINGS };

/* a shorter name where the sidebar has no room for the full one */
static const char *side_name(int v)
{
    return v == V_YTMUSIC ? "YT Music" : view_names[v];
}

/* the key that opens menu v ("" = none): 1-9 for the first nine, 0 = Settings */
static void view_key(int v, char *k, size_t n)
{
    if (v < 9)
        snprintf(k, n, "%d", v + 1);
    else
        str_copy(k, n, v == V_SETTINGS ? "0" : "");
}

/* car mode: five large buttons instead of the seventeen menus. Every menu belongs
 * to one of them (it is lit while that menu is open); the others are opened from Home. */
static const struct {
    int view;
    const char *name;
} rail[5] = { { V_HOME, "Home" }, { V_NOW, "Playing" }, { V_LIBRARY, "Music" }, { V_VIDEOS, "Videos" }, { V_BT, "Phone" } };

static int rail_of(int v)
{
    switch (v) {
    case V_NOW: return 1;
    case V_LIBRARY: case V_FOLDERS: case V_QUEUE: case V_PLAYLISTS: case V_YTMUSIC: return 2;
    case V_VIDEOS: case V_YOUTUBE: return 3;
    case V_BT: case V_AAUTO: return 4;
    default: return 0;
    }
}

static void draw_rail(surface_t *s)
{
    int w = S(SIDEBAR_W), h = H - S(BAR_H);
    draw_rect(s, 0, 0, w, h, C_SIDEBAR);
    draw_rect(s, w - MAX(1, S(1)), 0, MAX(1, S(1)), h, C_LINE);
    int n = (int)ARRAY_LEN(rail), pad = S(6);
    int ih = (h - pad) / n;
    int act = rail_of(G.view);
    for (int i = 0; i < n; i++) {
        int y = pad / 2 + i * ih, on = i == act;
        int v = rail[i].view;
        if (on) {
            draw_rrect(s, pad, y + pad / 2, w - 2 * pad, ih - pad, S(12), C_ROW_SEL);
            draw_rrect(s, pad, y + ih / 2 - S(14), S(4), S(28), S(2), C_ACCENT);
        }
        uint32_t hue = hue_of(v);
        int fh = text_h(on, 14), isz = MIN(S(30), ih - fh - S(18));
        int top = y + (ih - isz - S(6) - fh) / 2;
        draw_view_icon(s, v, (float)(w / 2), (float)(top + isz / 2), (float)isz,
                       on ? hue : OPAQUE(mix_rgb(hue & 0xFFFFFF, TH->sidebar, 60)), on ? C_ROW_SEL : C_SIDEBAR);
        text_center(s, on, 14, w / 2, top + isz + S(6), on ? C_TEXT : C_DIM, rail[i].name, w - S(8));
        hit_add(0, y, w, ih, A_VIEW, v, HIT_CONTENT);
    }
}

static void draw_sidebar(surface_t *s)
{
    if (CAR) {
        draw_rail(s);
        return;
    }
    if (TV) /* a remote control cannot reach it: Home is the menu */
        return;
    int w = S(SIDEBAR_W), h = H - S(BAR_H);
    draw_rect(s, 0, 0, w, h, C_SIDEBAR);
    draw_rect(s, w - MAX(1, S(1)), 0, MAX(1, S(1)), h, C_LINE);

    /* brand: a play tile and the name */
    int lx = S(18), ly = S(16), lsz = S(28);
    draw_rrect(s, lx, ly, lsz, lsz, S(8), C_ACCENT);
    icon_play(s, lx + lsz / 2.0f + S(1), ly + lsz / 2.0f, (float)S(13), C_DARK);
    text(s, 1, 21, lx + lsz + S(10), ly + (lsz - text_h(1, 21)) / 2, C_TEXT, TM_PLAYER_NAME, w - lx - lsz - S(24));

    /* the row height adapts so every menu fits, from 1080p down to 480x320; thin
     * lines separate the groups while there is room for them */
    int nsep = (int)ARRAY_LEN(side_group_end) - 1;
    int y = S(60), gap = MAX(1, S(1)), sep = S(12);
    int nv = home_tiles() + 1;
    int ih = (h - y - S(6) - nsep * sep) / nv - gap;
    if (ih < S(24)) {
        sep = 0;
        ih = (h - y - S(6)) / nv - gap;
    }
    ih = CLAMP(ih, S(16), S(38));
    int fs = ih >= S(26) ? 17 : 15;
    int gi = 0;
    for (int v = 0; v < V_MENUS; v++) {
        if (view_hidden(v)) {
            if (gi < nsep && v == side_group_end[gi]) { /* the group's line all the same */
                if (sep)
                    draw_rect(s, S(22), y + sep / 2, w - S(44), MAX(1, S(1)), C_LINE);
                y += sep;
                gi++;
            }
            continue;
        }
        int act = v == G.view;
        if (act) {
            draw_rrect(s, S(10), y, w - S(20), ih, S(8), C_ROW_SEL);
            draw_rrect(s, S(10), y + ih / 2 - S(8), S(3), S(16), S(2), C_ACCENT);
        }
        int isz = MIN(S(19), ih - S(6));
        uint32_t hue = hue_of(v);
        draw_view_icon(s, v, (float)S(34), (float)(y + ih / 2), (float)isz,
                       act ? hue : OPAQUE(mix_rgb(hue & 0xFFFFFF, TH->sidebar, 80)), act ? C_ROW_SEL : C_SIDEBAR);
        /* the shortcut, as a small key cap at the right edge */
        char k[4];
        view_key(v, k, sizeof k);
        int kw = 0;
        if (k[0] && ih >= S(22)) {
            kw = S(18);
            int kx = w - S(18) - kw, ky = y + (ih - kw) / 2;
            draw_rrect(s, kx, ky, kw, kw, S(4), act ? OPAQUE(mix_rgb(TH->sel, TH->text, 28)) : C_LINE);
            text_center(s, 1, 11, kx + kw / 2, ky + (kw - text_h(1, 11)) / 2, act ? C_DIM : C_FAINT, k, 0);
            kw += S(6);
        }
        text(s, act, fs, S(54), y + (ih - text_h(act, fs)) / 2, act ? C_TEXT : C_DIM, side_name(v),
             w - S(54) - S(18) - kw);
        hit_add(0, y, w, ih, A_VIEW, v, HIT_CONTENT);
        y += ih + gap;
        if (sep && gi < nsep && v == side_group_end[gi]) {
            draw_rect(s, S(22), y + sep / 2, w - S(44), MAX(1, S(1)), C_LINE);
            y += sep;
            gi++;
        }
    }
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
    else if (v.nvideos)
        snprintf(right, sizeof right, "%d tracks \xC2\xB7 %d videos", v.ntracks - v.nvideos, v.nvideos);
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
    int k = set_kind(i - G.nouts);
    switch (k) {
    case SET_LAYOUT: {
        static const char *const n[LAYOUT_COUNT] = { "standard", "car (large touch buttons)", "TV box (remote control)",
                                                         "Android (phone)" };
        row_text(s, x, y, w, h, "Layout", NULL, n[CLAMP(G.set.layout, 0, LAYOUT_COUNT - 1)], 0, sel, C_TEXT);
        break;
    }
    case SET_ARROWS:
        row_text(s, x, y, w, h, "Arrow keys \xE2\x86\x91 \xE2\x86\x93", NULL,
                 TV ? "move list selection (TV box layout)" : G.set.arrow_nav ? "move list selection" : "volume (default)",
                 0, sel, C_TEXT);
        break;
    case SET_TOUCH:
        row_text(s, x, y, w, h, "Touch orientation", NULL,
                 touch_orient_names[CLAMP(G.set.touch_orient, 0, 7)], 0, sel, C_TEXT);
        break;
    case SET_TOUCH_TEST:
        row_text(s, x, y, w, h, "Touch screen test", NULL, "drivers and live touches", 0, sel, C_TEXT);
        break;
    case SET_V_RESUME: {
        static const char *const n[3] = { "ask", "continue", "start over" };
        row_text(s, x, y, w, h, "Videos: resume where you stopped", NULL, n[CLAMP(G.set.v_resume, 0, 2)], 0, sel,
                 C_TEXT);
        break;
    }
    case SET_V_NEXT:
        row_text(s, x, y, w, h, "Videos: play the next one in the folder", NULL,
                 G.set.v_next ? "on (5 s countdown)" : "off", 0, sel, C_TEXT);
        break;
    case SET_BRIGHT: {
        char b[24];
        snprintf(b, sizeof b, "%d %%", G.set.brightness);
        row_text(s, x, y, w, h, "Screen brightness", NULL, b, 0, sel, C_TEXT);
        break;
    }
    case SET_V_SUBS: {
        static const char *const n[4] = { "off", "small", "medium", "large" };
        row_text(s, x, y, w, h, "Videos: subtitles", NULL, n[CLAMP(G.set.v_subs, 0, 3)], 0, sel, C_TEXT);
        break;
    }
    case SET_V_FIT: {
        static const char *const n[VFIT_COUNT] = { "fit (black bars)", "fill (crop)", "stretch" };
        row_text(s, x, y, w, h, "Videos: picture", NULL, n[CLAMP(G.set.v_fit, 0, VFIT_COUNT - 1)], 0, sel, C_TEXT);
        break;
    }
    case SET_V_HW:
        row_text(s, x, y, w, h, "Videos: hardware decoding", NULL,
                 !G.set.v_hw                  ? "off"
                 : video_hw_stateless()      ? "on"
                 : video_hw_h264_available() ? "on (H.264)"
                                             : "on (no hardware decoder found)",
                 0, sel, C_TEXT);
        break;
    case SET_V_DELAY: {
        char d[32];
        if (G.set.v_delay_ms < 0)
            str_copy(d, sizeof d, "automatic");
        else
            snprintf(d, sizeof d, "%d ms", G.set.v_delay_ms);
        row_text(s, x, y, w, h, "Videos: Bluetooth audio delay", NULL, d, 0, sel, C_TEXT);
        break;
    }
    case SET_YT_QUALITY: {
        char q[48];
        if (G.set.yt_maxh > 0)
            snprintf(q, sizeof q, "up to %dp", G.set.yt_maxh);
        else
            str_copy(q, sizeof q, "automatic");
        row_text(s, x, y, w, h, "YouTube: video quality", NULL, q, 0, sel, C_TEXT);
        break;
    }
    case SET_YT_AUDIO:
        row_text(s, x, y, w, h, "YouTube Music: sound quality", NULL,
                 yt_audio_quality_name(G.set.yt_aq), 0, sel, C_TEXT);
        break;
    case SET_YT_UPDATE: {
        char v[240];
        yt_lock();
        if (YT.update_msg[0])
            str_copy(v, sizeof v, YT.update_msg);
        else if (YT.version[0])
            snprintf(v, sizeof v, "yt-dlp %s \xC2\xB7 Enter: update", YT.version);
        else
            str_copy(v, sizeof v, "Enter: download the newest yt-dlp");
        yt_unlock();
        row_text(s, x, y, w, h, "YouTube: update support", NULL, v, 0, sel, C_TEXT);
        break;
    }
    case SET_RESCAN:
        row_text(s, x, y, w, h, "Rescan music and videos", NULL, "F5", 0, sel, C_TEXT);
        break;
    case SET_STATS:
        row_text(s, x, y, w, h, "Show system statistics", NULL,
                 G.set.stats ? "on (processor, memory, video, video log)" : "off", 0, sel, C_TEXT);
        break;
    case SET_DIAG:
        row_text(s, x, y, w, h, "Save diagnostics report", NULL, "bsplayer-report.txt on USB drive / SD card", 0, sel,
                 C_TEXT);
        break;
    case SET_PADMAP: {
        char name[64], v[120];
        int mapped = 0;
        if (input_pad_info(0, name, sizeof name, NULL, NULL, &mapped) == 0)
            snprintf(v, sizeof v, "%s \xC2\xB7 %s", name, mapped ? "your layout" : "standard layout");
        else
            str_copy(v, sizeof v, "connect a controller, then set its buttons");
        row_text(s, x, y, w, h, "Game controller buttons", NULL, v, 0, sel, C_TEXT);
        break;
    }
    case SET_ABOUT:
        row_text(s, x, y, w, h, "About " TM_PLAYER_NAME, NULL, "version " TM_VERSION, 0, sel, C_TEXT);
        break;
    case SET_BOX_BACKUP:
    case SET_BOX_INSTALL:
    case SET_BOX_RESTORE: {
        static const char *const label[] = { "Back up the box's system (Android)", "Install BSPlayer to the internal memory",
                                             "Restore the box's system from the backup" };
        static const char *const hint[] = { "to a USB drive or the card", "erases Android: back up first",
                                            "erases the internal memory" };
        const char *v = hint[k - SET_BOX_BACKUP];
        if (G.box_op == k && G.box_state != BOX_IDLE)
            v = G.box_state == BOX_RUNNING ? "working\xE2\x80\xA6 do not switch off" : G.box_state == BOX_OK ? "done" : "failed";
        row_text(s, x, y, w, h, label[k - SET_BOX_BACKUP], NULL, v, 0, sel,
                 k == SET_BOX_BACKUP || G.box_state == BOX_RUNNING ? C_TEXT : C_DANGER);
        break;
    }
    case SET_BOX_USBPC: {
        /* "on: connected to a computer (http://...)", "off", "failed: ..." */
        const char *v = G.usbpc[0] && strcmp(G.usbpc, "off") ? G.usbpc : "off (the USB 2 socket is for sticks and controllers)";
        row_text(s, x, y, w, h, "Connect to a computer (USB 2 socket)", NULL, v, 0, sel,
                 !strncmp(G.usbpc, "failed", 6) ? C_DANGER : C_TEXT);
        break;
    }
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
    char cut[256];
    if (TV && G.view != V_HOME) { /* the way back, for a mouse or a finger too */
        const char *l = "Back: Home";
        int pw = text_w(1, 14, l) + S(28), ph = S(36), px = x + w - S(16) - pw, py = S(26);
        draw_rrect(s, px, py, pw, ph, ph / 2, C_PANEL2);
        text_center(s, 1, 14, px + pw / 2, py + (ph - text_h(1, 14)) / 2, C_DIM, l, 0);
        hit_add(px, py, pw, ph, A_VIEW, V_HOME, HIT_CONTENT);
        w -= pw + S(16);
    }
    if ((CAR || TV) && sub) { /* no keyboard in a car or on a sofa: leave the key hints out */
        static const char *const keys[] = { "Enter ", "/ search", "arrows or" };
        str_copy(cut, sizeof cut, sub);
        for (size_t i = 0; i < ARRAY_LEN(keys); i++) {
            char *p = strstr(cut, keys[i]);
            if (p) {
                while (p > cut && (p[-1] == ' ' || (unsigned char)p[-1] == 0xB7 || (unsigned char)p[-1] == 0xC2))
                    p--;
                *p = 0;
            }
        }
        sub = cut;
    }
    if (sub && *sub)
        text(s, 0, 16, x + tw + S(18), S(24) + text_h(1, 30) - text_h(0, 16) - S(3), C_DIM, sub,
             w - tw - S(30));
}

/* a large on/off button of car mode */
static void car_toggle(surface_t *s, int x, int y, int w, int h, const char *label, int on, int action)
{
    draw_rrect(s, x, y, w, h, h / 2, on ? C_ACCENT : C_PANEL2);
    text_center(s, 1, 17, x + w / 2, y + (h - text_h(1, 17)) / 2, on ? C_DARK : C_DIM, label, w - S(16));
    hit_add(x, y, w, h, action, 0, HIT_CONTENT);
}

/* Now Playing in car mode: the cover, the title in large letters, shuffle and
 * repeat as large buttons. No format details; the transport is in the bar below. */
static void draw_now_car(surface_t *s, int x, int y, int w, int h)
{
    int art = CLAMP(MIN(h - S(16), w * 40 / 100), S(120), S(300));
    int ax = x, ay = y + (h - S(8) - art) / 2;
    draw_art(s, ax, ay, art, 1);
    int tx = ax + art + S(28), tw = x + w - tx - S(16);
    int live = live_bt();
    int bh = S(58), th = text_h(1, 34), ah = text_h(0, 23), lh = text_h(1, 14), uh = text_h(0, 16);
    const char *ar = now_artist();
    int total = lh + S(10) + th + (*ar ? S(6) + ah : 0) + S(18) + (live ? uh : bh + S(14) + uh);
    int ty = y + MAX(0, (h - S(8) - total) / 2);
    char btlabel[140];
    snprintf(btlabel, sizeof btlabel, "BLUETOOTH \xC2\xB7 %s", BT.stream_name[0] ? BT.stream_name : "phone");
    const char *label = live                       ? btlabel
                        : G.as.state == AS_PAUSED  ? "PAUSED"
                        : G.as.state == AS_LOADING ? "LOADING"
                        : G.as.state == AS_ERROR   ? "ERROR"
                        : G.as.state == AS_STOPPED ? "STOPPED"
                                                   : "NOW PLAYING";
    text(s, 1, 14, tx, ty, G.as.state == AS_ERROR ? C_DANGER : C_ACCENT, label, tw);
    ty += lh + S(10);
    text(s, 1, 34, tx, ty, C_TEXT, now_title(), tw);
    ty += th;
    if (*ar) {
        text(s, 0, 23, tx, ty + S(6), C_DIM, ar, tw);
        ty += S(6) + ah;
    }
    ty += S(18);
    char line[256];
    if (live) {
        text(s, 0, 16, tx, ty, C_FAINT, "The buttons below control the phone", tw);
        return;
    }
    int bw = MIN(S(170), (tw - S(12)) / 2);
    car_toggle(s, tx, ty, bw, bh, "Shuffle", G.set.shuffle, A_SHUFFLE);
    car_toggle(s, tx + bw + S(12), ty, bw, bh,
               G.set.repeat == REPEAT_ONE ? "Repeat one" : G.set.repeat == REPEAT_ALL ? "Repeat all" : "Repeat",
               G.set.repeat != REPEAT_OFF, A_REPEAT);
    ty += bh + S(14);
    if (G.as.state == AS_ERROR && G.as.error[0]) {
        snprintf(line, sizeof line, "Cannot play this file: %s", G.as.error);
        text(s, 0, 16, tx, ty, C_DANGER, line, tw);
    } else if (cur_qi() >= 0 && G.opos + 1 < G.qn) {
        qitem_t *nq = &G.q[G.order[G.opos + 1]];
        snprintf(line, sizeof line, "Next: %s%s%s", nq->title ? nq->title : path_basename(nq->path),
                 nq->artist && *nq->artist ? " \xE2\x80\x94 " : "", nq->artist ? nq->artist : "");
        text(s, 0, 16, tx, ty, C_FAINT, line, tw);
    }
}

static void draw_now(surface_t *s, int x, int y, int w, int h)
{
    if (!G.as.path[0]) {
        draw_art(s, x + (w - S(200)) / 2, y + h / 2 - S(170), S(200), 1);
        text_center(s, 1, 26, x + w / 2, y + h / 2 + S(50), C_TEXT, "Nothing playing", w);
        text_center(s, 0, 18, x + w / 2, y + h / 2 + S(92), C_DIM,
                    CAR ? "Pick a song in Music" : "Open Library (2) or Folders (4) and press Enter to play", w);
        return;
    }
    if (CAR) {
        draw_now_car(s, x, y, w, h);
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

/* ---------------- system statistics panel ----------------
 * Settings > "Show system statistics": a small panel in the top right corner
 * of every screen, also over a video. Sampled once a second. */
#define ST_MAXCPU 8
static struct {
    int64_t at;
    int ncpu, total, core[ST_MAXCPU];
    unsigned long long busy[ST_MAXCPU + 1], all[ST_MAXCPU + 1];
    int mhz, mhz_max;
    char temp[24];
    long mem_total, mem_avail, mem_cached, rss; /* kB */
    long shown, dropped;
    double fps; /* pictures shown per second, measured */
    int64_t video_at;
} ST;

static void stats_sample(void)
{
    int64_t now = now_ms();
    if (ST.at && now - ST.at < 950)
        return;
    char buf[4096];
    if (read_small_file("/proc/stat", buf, sizeof buf) > 0) {
        int n = 0;
        for (char *ln = strtok(buf, "\n"); ln; ln = strtok(NULL, "\n")) {
            if (strncmp(ln, "cpu", 3))
                break;
            int idx = ln[3] == ' ' ? 0 : atoi(ln + 3) + 1; /* 0 = all cores together */
            if (idx > ST_MAXCPU)
                continue;
            unsigned long long v[8] = { 0 };
            char *p = strchr(ln, ' ');
            for (int k = 0; k < 8 && p; k++) {
                v[k] = strtoull(p, &p, 10);
            }
            unsigned long long all = 0;
            for (int k = 0; k < 8; k++)
                all += v[k];
            unsigned long long busy = all - v[3] - v[4]; /* not idle, not waiting for the disk */
            int pct = 0;
            if (ST.at && all > ST.all[idx])
                pct = (int)((busy - ST.busy[idx]) * 100 / (all - ST.all[idx]));
            ST.busy[idx] = busy;
            ST.all[idx] = all;
            if (idx == 0)
                ST.total = CLAMP(pct, 0, 100);
            else {
                ST.core[idx - 1] = CLAMP(pct, 0, 100);
                n = MAX(n, idx);
            }
        }
        ST.ncpu = n;
    }
    char t[64];
    ST.mhz = ST.mhz_max = 0;
    if (read_small_file("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", t, sizeof t) > 0)
        ST.mhz = atoi(t) / 1000;
    if (read_small_file("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", t, sizeof t) > 0)
        ST.mhz_max = atoi(t) / 1000;
    ST.temp[0] = 0;
    if (read_small_file("/sys/class/thermal/thermal_zone0/temp", t, sizeof t) > 0)
        snprintf(ST.temp, sizeof ST.temp, "%ld \xC2\xB0" "C", atol(t) / 1000);
    ST.mem_total = read_meminfo("MemTotal:");
    ST.mem_avail = read_meminfo("MemAvailable:");
    ST.mem_cached = read_meminfo("\nCached:");
    ST.rss = 0;
    if (read_small_file("/proc/self/statm", t, sizeof t) > 0) {
        long pages = 0;
        if (sscanf(t, "%*s %ld", &pages) == 1)
            ST.rss = pages * (sysconf(_SC_PAGESIZE) / 1024);
    }
    sample_cpu();
    vinfo_t vi;
    video_get_info(&vi);
    if (vi.active && ST.video_at && now > ST.video_at && vi.shown >= ST.shown)
        ST.fps = (double)(vi.shown - ST.shown) * 1000.0 / (double)(now - ST.video_at);
    else
        ST.fps = 0;
    ST.shown = vi.shown;
    ST.dropped = vi.dropped;
    ST.video_at = vi.active ? now : 0;
    ST.at = now;
}

static void draw_stats(surface_t *s)
{
    if (!G.set.stats)
        return;
    stats_sample();
    char l[14][200];
    int n = 0, nlog = 0; /* the last nlog lines of l are log lines */
    int verdict = -1;    /* line with the answer "is the hardware decoder in use", and its colour */
    uint32_t vcol = 0;
    char cores[80] = "";
    for (int i = 0; i < ST.ncpu; i++) {
        size_t k = strlen(cores);
        snprintf(cores + k, sizeof cores - k, i ? " %d" : "%d", ST.core[i]);
    }
    snprintf(l[n++], sizeof l[0], "Processor %d%% \xC2\xB7 cores %s%s", ST.total, cores[0] ? cores : "n/a",
             cores[0] ? " %" : "");
    char freq[48] = "speed n/a";
    if (ST.mhz)
        snprintf(freq, sizeof freq, "%d of %d MHz", ST.mhz, ST.mhz_max);
    snprintf(l[n++], sizeof l[0], "%s \xC2\xB7 %s \xC2\xB7 player %d%% of one core", freq, ST.temp[0] ? ST.temp : "temp n/a",
             G.cpu_pct);
    if (ST.mem_total > 0)
        snprintf(l[n++], sizeof l[0], "Memory %ld of %ld MB used \xC2\xB7 files cache %ld MB \xC2\xB7 player %ld MB",
                 (ST.mem_total - MAX(ST.mem_avail, 0)) / 1024, ST.mem_total / 1024, MAX(ST.mem_cached, 0) / 1024,
                 ST.rss / 1024);
    vinfo_t vi;
    video_get_info(&vi);
    if (vi.active) {
        snprintf(l[n++], sizeof l[0], "Video %dx%d %s (%s) \xC2\xB7 %s", vi.width, vi.height, vi.codec,
                 vi.hw ? "hardware decoder" : "processor decodes",
                 !gfx_vlayer_active() ? "drawn by the processor"
                 : vi.direct          ? "decoder's pictures on the display's video layer, no copy"
                                      : "copied to the display's video layer");
        snprintf(l[n++], sizeof l[0], "%.1f pictures/s shown (file: %.1f) \xC2\xB7 %ld shown, %ld dropped", ST.fps, vi.fps,
                 vi.shown, vi.dropped);
        if (vi.dropped > 0)
            snprintf(l[n++], sizeof l[0], "Dropped: %ld decoder late \xC2\xB7 %ld data came late \xC2\xB7 %ld at the display",
                     vi.late, vi.starved, vi.skipped);
        /* the plain answer: pictures on the screen while the hardware decoder
         * is the one in use = it works (a refused video is back on the
         * software decoder before its first picture) */
        verdict = n;
        if (vi.hw && vi.shown > 0) {
            snprintf(l[n++], sizeof l[0], "Hardware decoding: WORKING for this video");
            vcol = 0xFF50E090u;
        } else if (vi.hw) {
            snprintf(l[n++], sizeof l[0], "Hardware decoding: being tried, no picture yet");
            vcol = 0xFFFFD060u;
        } else if (!G.set.v_hw) {
            snprintf(l[n++], sizeof l[0], "Hardware decoding: off in the settings");
            vcol = 0xFFFFD060u;
        } else {
            snprintf(l[n++], sizeof l[0], "Hardware decoding: NOT in use for this video (the lines below say why)");
            vcol = 0xFFFF7060u;
        }
        /* what the player wrote to its log about this video, as it happens */
        char lg[6][200];
        int age[6];
        int k = tm_log_video(lg, age, 6);
        for (int i = 0; i < k; i++) {
            if (age[i] < 60)
                snprintf(l[n++], sizeof l[0], "%2d s ago  %.180s", age[i], lg[i]);
            else
                snprintf(l[n++], sizeof l[0], "%2d min ago  %.180s", MIN(age[i] / 60, 99), lg[i]);
        }
        nlog = k;
    } else {
        snprintf(l[n++], sizeof l[0], "Display %dx%d (%s)", W, H, gfx_backend());
    }
    int pw = 0, lh = text_h(0, 13) + S(4);
    for (int i = 0; i < n; i++)
        pw = MAX(pw, text_w(0, 13, l[i]));
    pw = MIN(pw + S(24), W - S(20));
    int ph = n * lh + S(14), px = W - pw - S(10), py = S(8);
    if (G.toast[0] && now_ms() <= G.toast_until)
        py = S(68); /* under the message at the top */
    draw_rrect(s, px, py, pw, ph, S(10), 0xD0000000u);
    for (int i = 0; i < n; i++)
        text(s, 0, 13, px + S(12), py + S(7) + i * lh,
             i == verdict ? vcol : i == 0 ? 0xFFFFFFFFu : i >= n - nlog ? 0xFF9FB4C8u : 0xFFC8D0D8u, l[i], pw - S(24));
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
    snprintf(l[0], sizeof l[0], "BSPlayer %s \xC2\xB7 display %s %dx%d", TM_VERSION, gfx_backend(), W, H);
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

/* ---------------- Videos ---------------- */

/* decoded thumbnails, scaled to the grid cell (least recently used goes first) */
typedef struct {
    char *file;
    int w, h;
    uint32_t *px;
    int64_t used;
} thumb_cache_t;
static thumb_cache_t tcache[48];

static const uint32_t *thumb_file(const char *file, int w, int h)
{
    if (!file || w <= 0 || h <= 0)
        return NULL;
    int64_t now = now_ms();
    int victim = 0;
    for (int i = 0; i < (int)ARRAY_LEN(tcache); i++) {
        thumb_cache_t *c = &tcache[i];
        if (c->file && c->w == w && c->h == h && !strcmp(c->file, file)) {
            c->used = now;
            return c->px;
        }
        if (!tcache[victim].file)
            continue;
        if (!c->file || c->used < tcache[victim].used)
            victim = i;
    }
    uint32_t *px = NULL;
    int iw = 0, ih = 0;
    if (media_load_image_file(file, 1024, &px, &iw, &ih) < 0 || !px || iw <= 0 || ih <= 0) {
        free(px);
        return NULL;
    }
    /* centre-crop to the cell's shape, then scale */
    int cw = iw, chh = ih;
    if ((int64_t)iw * h > (int64_t)ih * w)
        cw = (int)((int64_t)ih * w / h);
    else
        chh = (int)((int64_t)iw * h / w);
    cw = MAX(cw, 1);
    chh = MAX(chh, 1);
    uint32_t *crop = xmalloc((size_t)cw * chh * 4);
    int ox = (iw - cw) / 2, oy = (ih - chh) / 2;
    for (int y = 0; y < chh; y++)
        memcpy(crop + (size_t)y * cw, px + (size_t)(y + oy) * iw + ox, (size_t)cw * 4);
    free(px);
    uint32_t *sc = image_scale(crop, cw, chh, w, h);
    free(crop);
    thumb_cache_t *c = &tcache[victim];
    free(c->file);
    free(c->px);
    c->file = xstrdup(file);
    c->w = w;
    c->h = h;
    c->px = sc;
    c->used = now;
    return sc;
}

static const uint32_t *thumb_get(const track_t *t, int w, int h)
{
    return thumb_file(t->thumb, w, h);
}

static void video_meta(const track_t *t, char *buf, size_t n)
{
    char dur[16] = "", res[16] = "";
    if (t->duration > 0)
        fmt_time(dur, sizeof dur, t->duration);
    int lo = MIN(t->width, t->height);
    if (lo >= 2000)
        str_copy(res, sizeof res, "4K");
    else if (lo > 0)
        snprintf(res, sizeof res, "%dp", lo);
    snprintf(buf, n, "%s%s%s", res, res[0] && dur[0] ? " \xC2\xB7 " : "", dur);
}

static void draw_videos(surface_t *s, int x, int y, int w, int h)
{
    /* folder chips */
    int chh = S(36), cx = x, cy = y;
    char lab[160];
    for (int c = 0; c <= G.nchips + 1; c++) {
        if (c == 0)
            snprintf(lab, sizeof lab, "All  %d", G.vidn);
        else if (c <= G.nchips)
            str_copy(lab, sizeof lab, G.chips[c - 1]);
        else
            str_copy(lab, sizeof lab, "Continue watching");
        int act = c == G.vchip;
        int cw = MIN(text_w(act, 15, lab) + S(30), S(260));
        if (cx + cw > x + w - S(16))
            break; /* F still reaches the hidden ones */
        draw_rrect(s, cx, cy, cw, chh, chh / 2, act ? C_ROW_SEL : C_PANEL);
        text_center(s, act, 15, cx + cw / 2, cy + (chh - text_h(act, 15)) / 2, act ? C_ACCENT : C_DIM, lab,
                    cw - S(24));
        hit_add(cx, cy, cw, chh, A_V_CHIP, c, HIT_CONTENT);
        cx += cw + S(8);
    }

    int gy = y + chh + S(18), gh = y + h - gy;
    list_t *l = &G.lists[V_VIDEOS];
    int n = G.vfn;
    if (n <= 0) {
        l->sel = l->top = 0;
        int ty = gy + gh / 3;
        if (G.vchip == G.nchips + 1) {
            text_center(s, 1, 22, x + w / 2, ty, C_DIM, "Nothing to continue", w - S(40));
            text_center(s, 0, 17, x + w / 2, ty + S(40), C_FAINT,
                        "Videos you stop before the end appear here", w - S(40));
        } else {
            text_center(s, 1, 22, x + w / 2, ty, C_DIM, "No videos found", w - S(40));
            text_center(s, 0, 17, x + w / 2, ty + S(40), C_FAINT,
                        "Copy MP4, MKV, MOV, WEBM or AVI files to a USB drive or the MUSIC partition", w - S(40));
        }
        return;
    }
    int gw = w - S(16), gap = S(18);
    int cols = gw >= S(1150) ? 5 : gw >= S(850) ? 4 : gw >= S(560) ? 3 : 2;
    int cw = (gw - gap * (cols - 1)) / cols;
    int th = cw * 9 / 16, cap = S(58);
    int rh = th + cap + gap;
    int rows = (n + cols - 1) / cols, vis = MAX(1, gh / rh);
    G.vid_cols = cols;
    G.vid_row_h = rh;
    l->visible = vis * cols;
    l->sel = CLAMP(l->sel, 0, n - 1);
    int srow = l->sel / cols;
    if (!l->free_scroll) {
        if (srow < l->top)
            l->top = srow;
        if (srow >= l->top + vis)
            l->top = srow - vis + 1;
    }
    l->top = CLAMP(l->top, 0, MAX(0, rows - vis));

    gfx_clip(s, x - S(6), gy - S(6), w + S(6), gh + S(6));
    for (int r = l->top; r < rows && r <= l->top + vis; r++) {
        for (int c = 0; c < cols; c++) {
            int k = r * cols + c;
            if (k >= n)
                break;
            const track_t *t = G.vidv[G.vf[k]];
            int px = x + c * (cw + gap), py = gy + (r - l->top) * rh;
            int sel = k == l->sel;
            if (sel)
                draw_rrect(s, px - S(4), py - S(4), cw + S(8), th + S(8), S(12), C_ACCENT);
            const uint32_t *img = thumb_get(t, cw, th);
            if (img) {
                draw_image(s, img, cw, th, px, py);
            } else {
                draw_rrect(s, px, py, cw, th, S(9), C_PANEL2);
                icon_play(s, (float)(px + cw / 2), (float)(py + th / 2), (float)S(26), C_FAINT);
            }
            /* how far it was watched */
            double vd = 0, vp = vpos_get(t->path, &vd);
            if (vd <= 0)
                vd = t->duration;
            if (vp > 0 && vd > 0) {
                int bw = (int)(cw * CLAMP(vp / vd, 0.02, 1.0));
                draw_rect(s, px, py + th - S(5), cw, S(5), 0xA0000000u);
                draw_rect(s, px, py + th - S(5), bw, S(5), C_ACCENT);
            }
            if (t->duration > 0) {
                char d[16];
                fmt_time(d, sizeof d, t->duration);
                int dw = text_w(1, 13, d) + S(14), dh = S(22);
                int dx = px + cw - dw - S(8), dy = py + th - dh - S(12);
                draw_rrect(s, dx, dy, dw, dh, S(5), 0xC0000000u);
                text_center(s, 1, 13, dx + dw / 2, dy + (dh - text_h(1, 13)) / 2, 0xFFFFFFFFu, d, 0);
            }
            int ty = py + th + S(8);
            text(s, sel, 16, px + S(2), ty, sel ? C_TEXT : C_DIM, track_title(t), cw - S(4));
            char meta[64];
            video_meta(t, meta, sizeof meta);
            const char *folder = G.vtop[G.vf[k]];
            char sub[200];
            snprintf(sub, sizeof sub, "%s%s%s", folder, folder[0] && meta[0] ? " \xC2\xB7 " : "", meta);
            text(s, 0, 13, px + S(2), ty + S(24), C_FAINT, sub, cw - S(4));
            hit_add(px, py, cw, th + cap, A_LIST, k, HIT_CONTENT);
        }
    }
    gfx_unclip(s);
    if (rows > vis) {
        int sh = MAX(S(30), gh * vis / rows);
        int sy = gy + (int)((int64_t)(gh - sh) * l->top / MAX(1, rows - vis));
        draw_rrect(s, x + w - S(6), sy, S(4), sh, S(2), C_FAINT);
    }
}

/* ---------------- YouTube ---------------- */

/* the search box at the top of the YouTube views; returns its height */
static int draw_search(surface_t *s, int x, int y, int w, int kind)
{
    int bh = S(46), focus = G.search_focus[kind];
    const char *q = G.search[kind];
    int btw = S(130), bw = w - S(16) - btw - S(12);
    draw_rrect(s, x - 1, y - 1, bw + 2, bh + 2, bh / 2 + 1, focus ? C_ACCENT : C_LINE);
    draw_rrect(s, x, y, bw, bh, bh / 2, C_PANEL);
    int tx = x + S(22), ty = y + (bh - text_h(0, 18)) / 2;
    if (q[0]) {
        /* the end of a long query stays visible */
        const char *show = q;
        while (*show && text_w(0, 18, show) > bw - S(60))
            show++;
        int tw = text(s, 0, 18, tx, ty, C_TEXT, show, bw - S(44));
        if (focus)
            draw_rect(s, tx + tw + S(2), y + S(11), MAX(S(2), 1), bh - S(22), C_ACCENT);
    } else {
        if (focus)
            draw_rect(s, tx, y + S(11), MAX(S(2), 1), bh - S(22), C_ACCENT);
        text(s, 0, 18, tx + (focus ? S(8) : 0), ty, C_FAINT,
             kind == YT_MUSIC ? "Search songs and artists" : "Search YouTube", bw - S(44));
    }
    hit_add(x, y, bw, bh, A_SEARCH_BOX, kind, HIT_CONTENT);
    int bx = x + bw + S(12);
    draw_rrect(s, bx, y, btw, bh, bh / 2, q[0] ? C_ACCENT : C_ROW_SEL);
    text_center(s, 1, 16, bx + btw / 2, y + (bh - text_h(1, 16)) / 2, q[0] ? C_DARK : C_TEXT, "Search",
                btw - S(10));
    hit_add(bx, y, btw, bh, A_SEARCH, kind, HIT_CONTENT);
    return bh;
}

/* below the search box when there are no results: why */
static void yt_empty(surface_t *s, int x, int y, int w, int h, const yt_results_t *r, int kind)
{
    const char *a, *b;
    char e[260];
    if (!NET.online) {
        a = "Not connected to the internet";
        b = NET.nifs ? "Connect a network cable, or join a Wi-Fi network in the Network view"
                     : "Connect a network cable or a USB Wi-Fi adapter";
    } else if (r->busy) {
        a = "Searching\xE2\x80\xA6";
        b = YT.version[0] ? "" : "Starting YouTube support (the first search takes a little longer)";
    } else if (r->error[0]) {
        a = "The search did not work";
        snprintf(e, sizeof e, "%s", r->error);
        b = e;
    } else if (r->query[0]) {
        a = "Nothing found";
        b = "Try other words";
    } else {
        a = kind == YT_MUSIC ? "Search for songs, artists or albums" : "Search for videos";
        b = "Tap the search box to type, or use a USB keyboard (/ jumps to the search box)";
    }
    text_center(s, 1, 22, x + w / 2, y + h / 3, C_DIM, a, w - S(40));
    if (b && *b)
        text_center(s, 0, 17, x + w / 2, y + h / 3 + S(40), C_FAINT, b, w - S(40));
}

static void draw_youtube(surface_t *s, int x, int y, int w, int h)
{
    int sh = draw_search(s, x, y, w, YT_VIDEO);
    int gy = y + sh + S(20), gh = y + h - gy;
    list_t *l = &G.lists[V_YOUTUBE];
    yt_lock();
    yt_results_t *r = &YT.res[YT_VIDEO];
    int n = r->n;
    if (n <= 0) {
        l->sel = l->top = 0;
        yt_empty(s, x, gy, w, gh, r, YT_VIDEO);
        yt_unlock();
        return;
    }
    int gw = w - S(16), gap = S(18);
    int cols = gw >= S(1150) ? 5 : gw >= S(850) ? 4 : gw >= S(560) ? 3 : 2;
    int cw = (gw - gap * (cols - 1)) / cols;
    int th = cw * 9 / 16, cap = S(58);
    int rh = th + cap + gap;
    int rows = (n + cols - 1) / cols, vis = MAX(1, gh / rh);
    G.yt_cols = cols;
    G.yt_row_h = rh;
    l->visible = vis * cols;
    l->sel = CLAMP(l->sel, 0, n - 1);
    int srow = l->sel / cols, focus = !G.search_focus[YT_VIDEO];
    if (!l->free_scroll) {
        if (srow < l->top)
            l->top = srow;
        if (srow >= l->top + vis)
            l->top = srow - vis + 1;
    }
    l->top = CLAMP(l->top, 0, MAX(0, rows - vis));
    char tb[256];
    gfx_clip(s, x - S(6), gy - S(6), w + S(6), gh + S(6));
    for (int rr = l->top; rr < rows && rr <= l->top + vis; rr++) {
        for (int c = 0; c < cols; c++) {
            int k = rr * cols + c;
            if (k >= n)
                break;
            const yt_item_t *it = &r->v[k];
            int px = x + c * (cw + gap), py = gy + (rr - l->top) * rh;
            int sel = k == l->sel && focus;
            if (sel)
                draw_rrect(s, px - S(4), py - S(4), cw + S(8), th + S(8), S(12), C_ACCENT);
            const uint32_t *img = thumb_file(yt_thumb(it->id, tb, sizeof tb), cw, th);
            if (img) {
                draw_image(s, img, cw, th, px, py);
            } else {
                draw_rrect(s, px, py, cw, th, S(9), C_PANEL2);
                icon_play(s, (float)(px + cw / 2), (float)(py + th / 2), (float)S(26), C_FAINT);
            }
            char d[16];
            if (it->dur > 0)
                fmt_time(d, sizeof d, it->dur);
            else
                str_copy(d, sizeof d, "LIVE");
            int dw = text_w(1, 13, d) + S(14), dh = S(22);
            int dx = px + cw - dw - S(8), dy = py + th - dh - S(8);
            draw_rrect(s, dx, dy, dw, dh, S(5), it->dur > 0 ? 0xC0000000u : 0xE0C02020u);
            text_center(s, 1, 13, dx + dw / 2, dy + (dh - text_h(1, 13)) / 2, 0xFFFFFFFFu, d, 0);
            int ty = py + th + S(8);
            text(s, sel, 16, px + S(2), ty, sel ? C_TEXT : C_DIM, it->title, cw - S(4));
            text(s, 0, 13, px + S(2), ty + S(24), C_FAINT, it->channel, cw - S(4));
            hit_add(px, py, cw, th + cap, A_LIST, k, HIT_CONTENT);
        }
    }
    gfx_unclip(s);
    yt_unlock();
    if (rows > vis) {
        int bh = MAX(S(30), gh * vis / rows);
        int by = gy + (int)((int64_t)(gh - bh) * l->top / MAX(1, rows - vis));
        draw_rrect(s, x + w - S(6), by, S(4), bh, S(2), C_FAINT);
    }
}

static void row_ytm(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    /* called inside yt_lock (draw_ytmusic) */
    const yt_results_t *r = &YT.res[YT_MUSIC];
    if (i < 0 || i >= r->n)
        return;
    const yt_item_t *it = &r->v[i];
    char d[16] = "", path[32], tb[256];
    if (it->dur > 0)
        fmt_time(d, sizeof d, it->dur);
    snprintf(path, sizeof path, YT_MUSIC_PREFIX "%s", it->id);
    /* small cover (the middle of the 16:9 thumbnail) */
    int sz = h - S(12);
    const uint32_t *img = thumb_file(yt_thumb(it->id, tb, sizeof tb), sz, sz);
    if (img)
        draw_image(s, img, sz, sz, x + S(26), y + S(6));
    else
        draw_rrect(s, x + S(26), y + S(6), sz, sz, S(6), C_PANEL2);
    row_text(s, x + sz + S(14), y, w - sz - S(14), h, it->title, it->channel, d, is_active_path(path),
             sel && !G.search_focus[YT_MUSIC], C_TEXT);
}

static void draw_ytmusic(surface_t *s, int x, int y, int w, int h)
{
    int sh = draw_search(s, x, y, w, YT_MUSIC);
    int ly = y + sh + S(16), lh = y + h - ly;
    yt_lock();
    yt_results_t *r = &YT.res[YT_MUSIC];
    if (r->n <= 0) {
        G.lists[V_YTMUSIC].sel = G.lists[V_YTMUSIC].top = 0;
        yt_empty(s, x, ly, w, lh, r, YT_MUSIC);
    } else {
        draw_list(s, V_YTMUSIC, r->n, x, ly, w, lh, row_ytm, NULL, NULL);
    }
    yt_unlock();
}

/* ---------------- Network ---------------- */

static void row_ap(surface_t *s, int i, int x, int y, int w, int h, int sel)
{
    if (i < 0 || i >= NET.naps)
        return;
    const net_ap_t *a = &NET.aps[i];
    /* signal: 4 bars from the dBm value */
    int bars = a->signal >= -55 ? 4 : a->signal >= -65 ? 3 : a->signal >= -75 ? 2 : 1;
    for (int b = 0; b < 4; b++) {
        int bh2 = S(6) + b * S(4), bx = x + S(2) + b * S(6);
        draw_rect(s, bx, y + h / 2 + S(9) - bh2, S(4), bh2, b < bars ? (a->current ? C_ACCENT : C_DIM) : C_LINE);
    }
    char sub[96], right[64];
    int connecting = NET.connecting[0] && !strcmp(NET.connecting, a->ssid);
    snprintf(sub, sizeof sub, "%s%s", a->secure ? (a->sae_only ? "WPA3" : "secured") : "open",
             a->saved && !a->current ? " \xC2\xB7 saved" : "");
    if (a->current)
        snprintf(right, sizeof right, "connected%s%s", NET.online_ip[0] ? " \xC2\xB7 " : "", NET.online_ip);
    else if (connecting)
        str_copy(right, sizeof right, "connecting\xE2\x80\xA6");
    else
        str_copy(right, sizeof right, a->saved || !a->secure ? "Connect" : "Enter password");
    int fw = 0;
    if (a->saved) { /* Forget button */
        const char *fl = "Forget";
        fw = text_w(1, 14, fl) + S(28);
        int fh = MIN(S(34), h - S(10)), fx = x + w - fw + S(24), fy = y + (h - fh) / 2;
        draw_rrect(s, fx - 1, fy - 1, fw + 2, fh + 2, fh / 2 + 1, C_DANGER);
        draw_rrect(s, fx, fy, fw, fh, fh / 2, sel ? C_ROW_SEL : C_BG);
        text_center(s, 1, 14, fx + fw / 2, fy + (fh - text_h(1, 14)) / 2, C_DANGER, fl, 0);
        hit_add(fx, fy, fw, fh, A_NET_FORGET, i, HIT_CONTENT);
        fw += S(12);
    }
    row_text(s, x + S(14), y, w - S(14) - fw + S(24) - (fw ? S(12) : 0), h, a->ssid, sub, right, a->current, sel,
             C_TEXT);
}

static void draw_network(surface_t *s, int x, int y, int w, int h)
{
    /* connection summary, one line per interface */
    int ly = y + S(4);
    if (!NET.nifs) {
        text(s, 1, 18, x, ly, C_DIM, "No network adapter found", w);
        ly += S(28);
    }
    for (int i = 0; i < NET.nifs; i++) {
        const net_if_t *f = &NET.ifs[i];
        char line[200];
        char kind[64];
        /* the driver tells which Wi-Fi chip a TV box has */
        snprintf(kind, sizeof kind, "%s", f->wifi ? "Wi-Fi" : "Ethernet");
        char name[48];
        snprintf(name, sizeof name, "%s%s%s", f->name, f->wifi && f->driver[0] ? ", " : "", f->wifi ? f->driver : "");
        if (f->ip[0])
            snprintf(line, sizeof line, "%s (%s): connected \xC2\xB7 %s%s%s", kind, name, f->ip,
                     f->wifi && NET.ssid[0] ? " \xC2\xB7 " : "", f->wifi ? NET.ssid : "");
        else if (f->wifi)
            snprintf(line, sizeof line, "%s (%s): %s", kind, name,
                     NET.connecting[0] ? "connecting\xE2\x80\xA6" : "not connected \xE2\x80\x94 choose a network below");
        else
            snprintf(line, sizeof line, "%s (%s): %s", kind, name,
                     f->carrier ? "cable connected, getting an address\xE2\x80\xA6" : "no cable");
        draw_circle(s, (float)(x + S(7)), (float)(ly + text_h(0, 17) / 2), (float)S(5),
                    f->ip[0] ? C_ACCENT : C_FAINT);
        text(s, 0, 17, x + S(22), ly, f->ip[0] ? C_TEXT : C_DIM, line, w - S(30));
        ly += S(28);
        if (ly > y + S(120))
            break;
    }
    char clk[96];
    if (NET.online && !net_clock_ok())
        str_copy(clk, sizeof clk, "Getting the time from the internet\xE2\x80\xA6");
    else
        clk[0] = 0;
    if (clk[0]) {
        text(s, 0, 15, x, ly, C_FAINT, clk, w);
        ly += S(24);
    }
    ly += S(8);
    if (!NET.wifi_if[0]) {
        int any_wifi = 0;
        for (int i = 0; i < NET.nifs; i++)
            any_wifi |= NET.ifs[i].wifi;
        text_center(s, 1, 20, x + w / 2, ly + S(60), C_DIM, any_wifi ? "Wi-Fi is starting\xE2\x80\xA6" : "No Wi-Fi adapter",
                    w - S(40));
        text_center(s, 0, 16, x + w / 2, ly + S(98), C_FAINT,
                    any_wifi ? "" : "Use a network cable, or plug in a USB Wi-Fi adapter", w - S(40));
        /* which chip the box has, and whether a driver took it */
        if (!any_wifi && (NET.chip[0] || G.box)) {
            char chip[200];
            snprintf(chip, sizeof chip, "Built-in Wi-Fi chip: %s", NET.chip[0] ? NET.chip : "none detected");
            text_center(s, 0, 15, x + w / 2, ly + S(132), C_FAINT, chip, w - S(40));
        }
        return;
    }
    pill(s, x, ly, NET.scanning ? "Searching\xE2\x80\xA6" : "Search for Wi-Fi networks",
         NET.scanning ? PILL_ON : PILL_NORMAL, A_NET_SCAN);
    ly += S(54);
    draw_list(s, V_NETWORK, NET.naps, x, ly, w, y + h - ly, row_ap,
              NET.scanning ? "Searching for Wi-Fi networks\xE2\x80\xA6" : "No Wi-Fi networks found",
              "Enter or tap: connect \xC2\xB7 Del or Forget: remove a saved network");
}

static void draw_aauto(surface_t *s, int x, int y, int w, int h)
{
    const aa_status_t *a = &G.aa;
    char line[256];
    int ly = y + S(6);
    const char *head;
    uint32_t dot = C_FAINT;
    if (!a->available) {
        head = "Android Auto is not installed in this image";
    } else if (a->state == AA_PROJECTING) {
        snprintf(line, sizeof line, "%s is connected", a->phone[0] ? a->phone : "Your phone");
        head = line;
        dot = C_ACCENT;
    } else if (a->state == AA_CONNECTING) {
        snprintf(line, sizeof line, "Connecting to %s\xE2\x80\xA6", a->phone[0] ? a->phone : "the phone");
        head = line;
        dot = C_ACCENT;
    } else if (a->state == AA_ERROR) {
        snprintf(line, sizeof line, "Android Auto: %s", a->error[0] ? a->error : "error");
        head = line;
        dot = C_DANGER;
    } else if (a->state == AA_WAITING) {
        head = "Waiting for a phone on USB";
    } else {
        head = "Android Auto is starting\xE2\x80\xA6";
    }
    draw_circle(s, (float)(x + S(8)), (float)(ly + text_h(1, 22) / 2), (float)S(6), dot);
    text(s, 1, 22, x + S(26), ly, a->state == AA_ERROR ? C_DANGER : C_TEXT, head, w - S(30));
    ly += S(44);
    if (a->state == AA_PROJECTING) {
        pill(s, x, ly, "Open Android Auto", PILL_ON, A_AA_OPEN);
        text(s, 0, 15, x + pill_w("Open Android Auto") + S(16), ly + (S(40) - text_h(0, 15)) / 2, C_FAINT,
             "Enter or tap \xC2\xB7 Esc or right-click returns here; navigation keeps talking", w);
        ly += S(58);
    }
    static const char *const steps[] = {
        "Navigation, maps, music and messages come from your Android phone (Android 10 or newer): Google Maps, "
        "Waze and other Android Auto apps, using the phone's GPS and mobile data.",
        "Connect the phone to a USB port with a data cable. The first time, unlock the phone and allow "
        "Android Auto when it asks.",
        "If the phone does not start Android Auto: open Android Auto settings on the phone, tap "
        "\xE2\x80\x9CVersion\xE2\x80\x9D ten times to unlock developer settings, then in the \xE2\x8B\xAE menu "
        "open Developer settings and turn on \xE2\x80\x9CUnknown sources\xE2\x80\x9D.",
        "On the screen: touch works like on the phone. Keyboard: Enter select, Backspace back, H home, "
        "Space play/pause, N/B next/previous, +/\xE2\x88\x92 volume, Esc back to " TM_PLAYER_NAME ".",
        "Sound plays through the output chosen in Settings, with the equalizer.",
    };
    for (size_t i = 0; i < ARRAY_LEN(steps) && ly < y + h - S(30); i++) {
        char num[8];
        snprintf(num, sizeof num, "%d", (int)i + 1);
        draw_circle(s, (float)(x + S(12)), (float)(ly + S(11)), (float)S(11), C_ROW_SEL);
        text_center(s, 1, 13, x + S(12), ly + S(11) - text_h(1, 13) / 2, C_TEXT, num, 0);
        int th = text_wrap(s, 0, 16, x + S(34), ly, C_DIM, steps[i], w - S(50), 4, 0);
        ly += MAX(th, S(22)) + S(14);
    }
}

/* ---------------- Home ---------------- */

/* 1234567 -> "1,234,567" */
static const char *fmt_num(char *buf, size_t n, long v)
{
    char t[32];
    snprintf(t, sizeof t, "%ld", v < 0 ? -v : v);
    size_t len = strlen(t), j = 0;
    if (v < 0 && j + 1 < n)
        buf[j++] = '-';
    for (size_t i = 0; i < len && j + 1 < n; i++) {
        if (i && (len - i) % 3 == 0 && j + 1 < n)
            buf[j++] = ',';
        buf[j++] = t[i];
    }
    buf[j] = 0;
    return buf;
}

static int games_playable(void)
{
    return GL.n;
}

/* the second line of a Home tile: what is there or going on */
static void tile_status(int v, char *b, size_t n)
{
    char a[32];
    b[0] = 0;
    switch (v) {
    case V_NOW: {
        const char *t = now_title();
        if (G.as.live == LIVE_GAME)
            snprintf(b, n, "Playing %s", G.as.title);
        else if (t[0] && G.as.state != AS_STOPPED)
            snprintf(b, n, "%s %s", G.as.state == AS_PAUSED ? "Paused:" : "\xE2\x99\xAA", t);
        else
            snprintf(b, n, "Nothing playing");
        break;
    }
    case V_LIBRARY: snprintf(b, n, "%s tracks", fmt_num(a, sizeof a, G.libn)); break;
    case V_VIDEOS: snprintf(b, n, "%s videos", fmt_num(a, sizeof a, G.vidn)); break;
    case V_GAMES: {
        gsync_t st;
        games_sync_status(&st);
        if (st.running && st.total)
            snprintf(b, n, "Downloading \xC2\xB7 %d%%", st.done * 100 / MAX(st.total, 1));
        else if (st.running)
            snprintf(b, n, "Downloading\xE2\x80\xA6");
        else if (games_library_count())
            snprintf(b, n, "%s games \xC2\xB7 offline", fmt_num(a, sizeof a, games_playable()));
        else
            snprintf(b, n, "Cab Rush \xC2\xB7 get 1,300+ free games");
        break;
    }
    case V_YOUTUBE: snprintf(b, n, "%s", NET.online ? "Search and watch" : "Needs the internet"); break;
    case V_YTMUSIC: snprintf(b, n, "%s", NET.online ? "Songs, artists, albums" : "Needs the internet"); break;
    case V_AAUTO:
        snprintf(b, n, "%s", !G.aa.available                ? "Not installed"
                             : G.aa.state == AA_PROJECTING ? "Phone connected"
                             : G.aa.state == AA_CONNECTING ? "Connecting\xE2\x80\xA6"
                                                           : "Plug in a phone");
        break;
    case V_FOLDERS:
    case V_DEVICES: {
        int nv = list_count(V_DEVICES);
        snprintf(b, n, "%d %s connected", nv, nv == 1 ? "drive" : "drives");
        break;
    }
    case V_QUEUE: snprintf(b, n, "%d %s", G.qn, G.qn == 1 ? "track" : "tracks"); break;
    case V_PLAYLISTS: snprintf(b, n, "%d saved", G.pln); break;
    case V_BT: {
        int c = 0;
        for (int i = 0; i < BT.ndev; i++)
            c += BT.dev[i].connected;
        if (!G.bt_ok || !BT.available)
            snprintf(b, n, "Not available");
        else if (!BT.powered)
            snprintf(b, n, "Off");
        else
            snprintf(b, n, c ? "On \xC2\xB7 %d connected" : "On", c);
        break;
    }
    case V_NETWORK:
        if (NET.online)
            snprintf(b, n, "Online \xC2\xB7 %s", NET.online_ip);
        else
            snprintf(b, n, "Not connected");
        break;
    case V_EQ: {
        int p = G.set.eq_preset;
        snprintf(b, n, "%s", !G.set.eq_on ? "Off" : p >= 0 && p < eq_npresets ? eq_presets[p].name : "Custom");
        break;
    }
    case V_THEMES: snprintf(b, n, "%s", themes[CLAMP(G.theme_idx, 0, nthemes - 1)].name); break;
    case V_SETTINGS: snprintf(b, n, "Version %s", TM_VERSION); break;
    }
}

/* index of the most recently played game in GL, -1 = none */
static int last_game(void)
{
    int best = -1;
    for (int i = 0; i < GL.n; i++)
        if (GL.v[i].played && (best < 0 || GL.v[i].played > GL.v[best].played))
            best = i;
    return best;
}

/* a game's picture fitted into w x h (screenshot, or a drawn cartridge) */
static void game_picture(surface_t *s, const game_t *g, int x, int y, int w, int h, int r)
{
    if (g && g->platform == GP_NATIVE) {
        static struct {
            uint32_t *px;
            int w, h;
        } still[2];
        int k = w >= S(200) ? 0 : 1;
        if (!still[k].px || still[k].w != w || still[k].h != h) {
            free(still[k].px);
            still[k].px = xmalloc((size_t)w * h * 4);
            still[k].w = w;
            still[k].h = h;
            taxi_render_still(still[k].px, w, h);
        }
        draw_image(s, still[k].px, w, h, x, y);
        return;
    }
    const uint32_t *img = g && g->img ? thumb_file(g->img, w, h) : NULL;
    if (img) {
        draw_image(s, img, w, h, x, y);
        return;
    }
    uint32_t hue = hue_of(V_GAMES);
    draw_rrect(s, x, y, w, h, r, OPAQUE(mix_rgb(TH->panel2, hue & 0xFFFFFF, 40)));
    float u = (float)MIN(w, h) * 0.42f;
    draw_view_icon(s, V_GAMES, (float)(x + w / 2), (float)(y + h / 2), u, OPAQUE(mix_rgb(TH->panel2, hue & 0xFFFFFF, 140)),
                   OPAQUE(mix_rgb(TH->panel2, hue & 0xFFFFFF, 40)));
}

static void draw_home(surface_t *s, int x, int y, int w, int h)
{
    char line[300], a[32];
    int gap = S(14);
    w -= S(16);
    /* top row: what plays, and the game to continue */
    int hh = h >= S(430) ? S(112) : 0;
    if (hh) {
        int w1 = (w - gap) * 58 / 100, w2 = w - gap - w1;
        /* now playing */
        draw_rrect(s, x, y, w1, hh, S(14), C_PANEL);
        int asz = hh - S(24);
        if (G.as.live == LIVE_GAME) {
            draw_rrect(s, x + S(12), y + S(12), asz, asz, S(10), C_PANEL2);
            draw_view_icon(s, V_GAMES, (float)(x + S(12) + asz / 2), (float)(y + S(12) + asz / 2), asz * 0.55f,
                           hue_of(V_GAMES), C_PANEL2);
        } else {
            draw_art(s, x + S(12), y + S(12), asz, 0);
        }
        int tx = x + asz + S(28), tw = w1 - asz - S(44);
        const char *t = now_title();
        int playing = G.as.state == AS_PLAYING || G.as.state == AS_PAUSED;
        text(s, 0, 13, tx, y + S(16), C_ACCENT, playing ? (G.as.state == AS_PAUSED ? "PAUSED" : "NOW PLAYING") : "MUSIC",
             tw);
        text(s, 1, 20, tx, y + S(36), C_TEXT, playing && t[0] ? t : "Nothing playing", tw);
        const char *ar = now_artist();
        text(s, 0, 15, tx, y + S(64), C_DIM,
             playing ? (ar[0] ? ar : "") : G.libn ? "Pick something in the Library" : "Connect a drive with music", tw);
        if (playing && G.as.dur > 0) {
            int bw = tw - S(8), by = y + hh - S(18);
            draw_rrect(s, tx, by, bw, S(4), S(2), C_ROW_SEL);
            draw_rrect(s, tx, by, (int)(bw * CLAMP(G.as.pos / G.as.dur, 0.0, 1.0)), S(4), S(2), C_ACCENT);
        }
        hit_add(x, y, w1, hh, A_VIEW, V_NOW, HIT_CONTENT);

        /* retro games */
        int gx = x + w1 + gap;
        draw_rrect(s, gx, y, w2, hh, S(14), C_PANEL);
        int lg = last_game();
        int pw = (hh - S(24)) * 10 / 9, ph = hh - S(24);
        game_picture(s, lg >= 0 ? &GL.v[lg] : NULL, gx + S(12), y + S(12), pw, ph, S(8));
        tx = gx + pw + S(26);
        tw = w2 - pw - S(40);
        if (lg >= 0) {
            text(s, 0, 13, tx, y + S(16), hue_of(V_GAMES), "CONTINUE PLAYING", tw);
            text(s, 1, 19, tx, y + S(36), C_TEXT, GL.v[lg].title, tw);
            text(s, 0, 15, tx, y + S(64), C_DIM,
                 GL.v[lg].platform == GP_NATIVE ? "Built-in arcade game"
                 : GL.v[lg].platform == GP_DC   ? "Dreamcast, in Flycast"
                 : GL.v[lg].platform == GP_GBC  ? "Game Boy Color"
                                                : "Game Boy",
                 tw);
            hit_add(gx, y, w2, hh, A_HOME_TILE, 1000 + lg, HIT_CONTENT);
        } else {
            text(s, 0, 13, tx, y + S(16), hue_of(V_GAMES), "RETRO GAMES", tw);
            if (games_library_count())
                snprintf(line, sizeof line, "%s games ready", fmt_num(a, sizeof a, GL.n));
            else
                snprintf(line, sizeof line, "Cab Rush, built in");
            text(s, 1, 19, tx, y + S(36), C_TEXT, line, tw);
            text(s, 0, 15, tx, y + S(64), C_DIM,
                 games_library_count() ? "Cab Rush, Game Boy and Game Boy Color" : "Plus 1,300+ free Game Boy games",
                 tw);
            hit_add(gx, y, w2, hh, A_VIEW, V_GAMES, HIT_CONTENT);
        }
        y += hh + gap + S(4);
        h -= hh + gap + S(4);
    }

    /* a tile for every menu */
    int ntiles = home_tiles();
    int cols = w >= S(900) ? 4 : w >= S(620) ? 3 : 2;
    if (CAR) { /* every menu on one page (a finger cannot scroll this grid): four small tiles a row */
        cols = 4;
        gap = S(10);
    }
    int rows = (ntiles + cols - 1) / cols;
    int tw = (w - gap * (cols - 1)) / cols;
    int th = CLAMP((h - gap * (rows - 1)) / rows, CAR ? S(40) : S(54), S(104));
    G.home_cols = cols;
    G.home_sel = CLAMP(G.home_sel, 0, ntiles - 1);
    /* scroll by rows when they do not all fit */
    int vis = MAX(1, (h + gap) / (th + gap));
    int srow = G.home_sel / cols, top = srow >= vis ? srow - vis + 1 : 0;
    gfx_clip(s, x - S(4), y - S(4), w + S(8), h + S(8));
    for (int i = 0; i < ntiles; i++) {
        int r = i / cols - top, c = i % cols, v = home_view(i);
        if (r < 0 || r >= vis + 1)
            continue;
        int tx = x + c * (tw + gap), ty = y + r * (th + gap);
        int sel = i == G.home_sel;
        if (sel)
            draw_rrect(s, tx - S(3), ty - S(3), tw + S(6), th + S(6), S(16), C_ACCENT);
        draw_rrect(s, tx, ty, tw, th, S(13), sel ? C_ROW_SEL : C_PANEL);
        uint32_t hue = hue_of(v);
        if (CAR) { /* the icon above the name, nothing else */
            int fh = text_h(1, 15), isz = CLAMP(th - fh - S(18), S(14), S(34));
            int top = ty + (th - isz - S(5) - fh) / 2;
            draw_view_icon(s, v, (float)(tx + tw / 2), (float)(top + isz / 2), (float)isz, hue, sel ? C_ROW_SEL : C_PANEL);
            text_center(s, 1, 15, tx + tw / 2, top + isz + S(5), C_TEXT,
                        text_w(1, 15, view_names[v]) > tw - S(12) ? side_name(v) : view_names[v], tw - S(12));
            hit_add(tx, ty, tw, th, A_HOME_TILE, i, HIT_CONTENT);
            continue;
        }
        int isz = MIN(th - S(24), S(52));
        int ix = tx + S(12), iy = ty + (th - isz) / 2;
        uint32_t chip = OPAQUE(mix_rgb(sel ? TH->sel : TH->panel, hue & 0xFFFFFF, TH->light ? 46 : 52));
        draw_rrect(s, ix, iy, isz, isz, isz / 4, chip);
        draw_view_icon(s, v, (float)(ix + isz / 2), (float)(iy + isz / 2), isz * 0.56f, hue, chip);
        int lx = ix + isz + S(14), lw = tw - isz - (TV ? S(34) : S(40));
        int nf = TV ? 16 : 18; /* the names of the TV box layout fit their narrower tiles */
        int fh = text_h(1, nf), sh2 = text_h(0, 14);
        int ly = ty + (th - fh - sh2 - S(4)) / 2;
        text(s, 1, nf, lx, ly, C_TEXT, text_w(1, nf, view_names[v]) > lw ? side_name(v) : view_names[v], lw);
        tile_status(v, line, sizeof line);
        text(s, 0, 14, lx, ly + fh + S(4), C_DIM, line, lw);
        char k[4];
        view_key(v, k, sizeof k);
        if (k[0] && !TV) /* few remote controls have number keys */
            text_right(s, 0, 13, tx + tw - S(12), ty + S(10), C_FAINT, k);
        hit_add(tx, ty, tw, th, A_HOME_TILE, i, HIT_CONTENT);
    }
    gfx_unclip(s);
}

/* ---------------- Retro Games ---------------- */

static const char *gchip_name(int c)
{
    static const char *n[GCHIP_COUNT] = { "All",   "Recent",       "Game Boy", "Game Boy Color", "Dreamcast",
                                          "Games", "Demos & more", "My files" };
    return n[CLAMP(c, 0, GCHIP_COUNT - 1)];
}

/* the search box of the Retro Games view (filters as you type) */
static int draw_game_search(surface_t *s, int x, int y, int w)
{
    int bh = S(44), focus = G.search_focus[SEARCH_GAMES];
    const char *q = G.search[SEARCH_GAMES];
    draw_rrect(s, x - 1, y - 1, w + 2, bh + 2, bh / 2 + 1, focus ? C_ACCENT : C_LINE);
    draw_rrect(s, x, y, w, bh, bh / 2, C_PANEL);
    /* magnifier */
    float mx = (float)(x + S(24)), my = (float)(y + bh / 2 - S(2));
    draw_circle(s, mx, my, (float)S(8), C_FAINT);
    draw_circle(s, mx, my, (float)S(5), C_PANEL);
    line_w(s, mx + S(5), my + S(5), mx + S(10), my + S(10), (float)S(3), C_FAINT);
    int tx = x + S(44), ty = y + (bh - text_h(0, 17)) / 2;
    if (q[0]) {
        const char *show = q;
        while (*show && text_w(0, 17, show) > w - S(70))
            show++;
        int tw = text(s, 0, 17, tx, ty, C_TEXT, show, w - S(60));
        if (focus)
            draw_rect(s, tx + tw + S(2), y + S(11), MAX(S(2), 1), bh - S(22), C_ACCENT);
    } else {
        if (focus)
            draw_rect(s, tx, y + S(11), MAX(S(2), 1), bh - S(22), C_ACCENT);
        text(s, 0, 17, tx + (focus ? S(8) : 0), ty, C_FAINT, "Search games, makers, tags", w - S(60));
    }
    hit_add(x, y, w, bh, A_SEARCH_BOX, SEARCH_GAMES, HIT_CONTENT);
    return bh;
}

/* the panel that explains the free library and offers the download */
static void draw_games_promo(surface_t *s, int x, int ty, int w, int gh, const gsync_t *st, int have_drive)
{
    char line[300];
        int pw = MIN(w - S(16), S(760)), px = x + (w - S(16) - pw) / 2;
        int ph = MIN(gh - S(10), S(330));
        draw_rrect(s, px, ty, pw, ph, S(18), C_PANEL);
        float u = (float)S(64);
        draw_rrect(s, px + S(28), ty + S(28), (int)u + S(20), (int)u + S(20), S(18),
                   OPAQUE(mix_rgb(TH->panel, view_hue[V_GAMES], 60)));
        draw_view_icon(s, V_GAMES, px + S(38) + u / 2, ty + S(38) + u / 2, u * 0.8f, hue_of(V_GAMES),
                       OPAQUE(mix_rgb(TH->panel, view_hue[V_GAMES], 60)));
        int tx = px + S(132), tw = pw - S(160), ly = ty + S(30);
        text(s, 1, 24, tx, ly, C_TEXT, st->running ? "Downloading the games\xE2\x80\xA6" : "1,300+ free Game Boy games",
             tw);
        ly += S(42);
        ly += text_wrap(s, 0, 16, tx, ly, C_DIM,
                        "Homebrew Hub's library of new games, demos and tools for the Game Boy and Game Boy "
                        "Color, made by the gbdev community. Download it once over Ethernet or Wi-Fi to the "
                        "SD card or a USB drive; after that everything plays offline.",
                        tw, 5, 0) + S(16);
        if (st->running) {
            snprintf(line, sizeof line, "%s", st->msg);
            text(s, 0, 16, tx, ly, C_ACCENT, line, tw);
            ly += S(34);
        } else if (!have_drive) {
            text(s, 1, 16, tx, ly, C_DANGER, "No storage: the MUSIC partition or a USB drive is needed", tw);
            ly += S(34);
        } else if (!NET.online) {
            text(s, 1, 16, tx, ly, C_DANGER, "Not connected: join a network in the Network view first", tw);
            ly += S(34);
        } else {
            pill(s, tx, ly, "Download games", PILL_ON, A_G_SYNC);
            text(s, 0, 14, tx + pill_w("Download games") + S(14), ly + (S(40) - text_h(0, 14)) / 2, C_FAINT,
                 "about 250 MB \xC2\xB7 takes a few minutes", tw - pill_w("Download games") - S(20));
            ly += S(56);
        }
        if (st->finished < 0 && !st->running) {
            snprintf(line, sizeof line, "Last try: %s", st->msg);
            text(s, 0, 14, tx, ly, C_DANGER, line, tw);
            ly += S(26);
        }
        text_wrap(s, 0, 14, tx, ly, C_FAINT,
                  "Your own .gb and .gbc files work too: put them in a folder called Games or ROMs on a USB "
                  "drive or the MUSIC partition.",
                  tw, 3, 0);
}

static void draw_games(surface_t *s, int x, int y, int w, int h)
{
    char line[300];
    gsync_t st;
    games_sync_status(&st);
    char dest[600];
    int have_drive = games_sync_dest(dest, sizeof dest);
    int lib = games_library_count();

    /* top row: search, and download / progress on the right */
    int bw = st.running ? S(110) : pill_w(lib ? "Update library" : "Download games");
    int sw = w - S(16) - bw - S(14);
    if (st.running && st.total) {
        snprintf(line, sizeof line, "%d / %d", st.done, st.total);
        sw -= text_w(0, 15, line) + S(150);
    }
    int sh = draw_game_search(s, x, y, MAX(sw, S(160)));
    int rx = x + w - S(16) - bw;
    if (st.running) {
        int pw = S(140), px = rx - pw - S(14), py = y + sh / 2 - S(3);
        draw_rrect(s, px, py, pw, S(6), S(3), C_ROW_SEL);
        if (st.total)
            draw_rrect(s, px, py, MAX(S(6), pw * st.done / MAX(st.total, 1)), S(6), S(3), C_ACCENT);
        if (st.total) {
            snprintf(line, sizeof line, "%d / %d", st.done, st.total);
            text_right(s, 0, 15, px - S(10), y + (sh - text_h(0, 15)) / 2, C_DIM, line);
        }
        draw_rrect(s, rx, y + (sh - S(40)) / 2, bw, S(40), S(20), C_ROW_SEL);
        text_center(s, 1, 15, rx + bw / 2, y + (sh - text_h(1, 15)) / 2, C_TEXT, "Stop", bw);
        hit_add(rx, y, bw, sh, A_G_SYNC, 0, HIT_CONTENT);
    } else if (have_drive) {
        pill(s, rx, y + (sh - S(40)) / 2, lib ? "Update library" : "Download games", lib ? PILL_NORMAL : PILL_ON,
             A_G_SYNC);
    }

    /* chips */
    int cy = y + sh + S(14), chh = S(34), cx = x;
    int own = 0, dcn = 0;
    for (int i = 0; i < GL.n; i++) {
        own += GL.v[i].own;
        dcn += GL.v[i].platform == GP_DC;
    }
    for (int c = 0; c < GCHIP_COUNT; c++) {
        if ((c == GCHIP_OWN && !own) || (c == GCHIP_DC && !dcn))
            continue;
        int act = c == G.gchip;
        const char *lab = gchip_name(c);
        int cw = text_w(act, 15, lab) + S(30);
        if (cx + cw > x + w - S(16))
            break;
        draw_rrect(s, cx, cy, cw, chh, chh / 2, act ? C_ROW_SEL : C_PANEL);
        text_center(s, act, 15, cx + cw / 2, cy + (chh - text_h(act, 15)) / 2, act ? C_ACCENT : C_DIM, lab, cw);
        hit_add(cx, cy, cw, chh, A_G_CHIP, c, HIT_CONTENT);
        cx += cw + S(8);
    }

    int gy = cy + chh + S(16), gh = y + h - gy;
    list_t *l = &G.lists[V_GAMES];
    int n = G.gfn;
    if (n <= 0) {
        l->sel = l->top = 0;
        int ty = gy + S(20);
        if (G.search[SEARCH_GAMES][0] && GL.n) {
            text_center(s, 1, 22, x + w / 2, gy + gh / 3, C_DIM, "No games match", w - S(40));
            text_center(s, 0, 17, x + w / 2, gy + gh / 3 + S(40), C_FAINT, "Try other words, or the All filter",
                        w - S(40));
        } else if (GL.n && G.gchip == GCHIP_RECENT) {
            text_center(s, 1, 22, x + w / 2, gy + gh / 3, C_DIM, "Nothing played yet", w - S(40));
            text_center(s, 0, 17, x + w / 2, gy + gh / 3 + S(40), C_FAINT, "Games you start appear here", w - S(40));
        } else if (GL.n) {
            text_center(s, 1, 22, x + w / 2, gy + gh / 3, C_DIM, "None in this group", w - S(40));
        } else {
            draw_games_promo(s, x, ty, w, gh - S(20), &st, have_drive);
        }
        return;
    }
    int gw = w - S(16), gap = S(16);
    int cols = gw >= S(1150) ? 6 : gw >= S(900) ? 5 : gw >= S(640) ? 4 : 3;
    int cw = (gw - gap * (cols - 1)) / cols;
    int th = cw * 9 / 10, cap = S(52);
    int rh = th + cap + gap;
    /* with no library yet: the built-in game, and under it how to get the rest */
    int promo = !lib && !G.search[SEARCH_GAMES][0] && G.gchip == GCHIP_ALL && gh >= rh + S(170);
    int pan_y = gy + rh, pan_h = gy + gh - pan_y;
    if (promo)
        gh = rh;
    int rows = (n + cols - 1) / cols, vis = MAX(1, gh / rh);
    G.game_cols = cols;
    G.game_row_h = rh;
    l->visible = vis * cols;
    l->sel = CLAMP(l->sel, 0, n - 1);
    int srow = l->sel / cols;
    if (!l->free_scroll) {
        if (srow < l->top)
            l->top = srow;
        if (srow >= l->top + vis)
            l->top = srow - vis + 1;
    }
    l->top = CLAMP(l->top, 0, MAX(0, rows - vis));

    gfx_clip(s, x - S(6), gy - S(6), w + S(6), gh + S(6));
    for (int r = l->top; r < rows && r <= l->top + vis; r++) {
        for (int c = 0; c < cols; c++) {
            int k = r * cols + c;
            if (k >= n)
                break;
            const game_t *g = &GL.v[G.gf[k]];
            int px = x + c * (cw + gap), py = gy + (r - l->top) * rh;
            int sel = k == l->sel && !G.search_focus[SEARCH_GAMES];
            if (sel)
                draw_rrect(s, px - S(4), py - S(4), cw + S(8), th + S(8), S(12), C_ACCENT);
            game_picture(s, g, px, py, cw, th, S(9));
            /* platform badge */
            int nat = g->platform == GP_NATIVE, dc = g->platform == GP_DC;
            const char *badge = nat ? "ARCADE"
                                : dc  ? (g->tags && strstr(g->tags, "NAOMI") ? "NAOMI" : "DREAMCAST")
                                : g->platform == GP_GBC ? "COLOR"
                                                        : "GB";
            int bw2 = text_w(1, 11, badge) + S(12), bh2 = S(20);
            draw_rrect(s, px + S(8), py + S(8), bw2, bh2, S(5),
                       nat  ? 0xFFF2C318u
                       : dc ? 0xFFE8601Cu
                       : g->platform == GP_GBC ? OPAQUE(view_hue[V_GAMES])
                                               : 0xD0303030u);
            text_center(s, 1, 11, px + S(8) + bw2 / 2, py + S(8) + (bh2 - text_h(1, 11)) / 2,
                        nat ? 0xFF202020u : 0xFFFFFFFFu, badge, 0);
            int ty = py + th + S(7);
            text(s, sel, 16, px + S(2), ty, sel ? C_TEXT : C_DIM, g->title, cw - S(4));
            const char *kind = g->kind == GK_DEMO ? "Demo" : g->kind == GK_OTHER ? "Tool / music" : "";
            char year[8] = "";
            if (g->date && strlen(g->date) >= 4)
                snprintf(year, sizeof year, "%.4s", g->date);
            snprintf(line, sizeof line, "%s%s%s%s%s", g->dev && g->dev[0] ? g->dev : g->own ? "Your file" : "",
                     year[0] ? " \xC2\xB7 " : "", year, kind[0] ? " \xC2\xB7 " : "", kind);
            text(s, 0, 13, px + S(2), ty + S(23), C_FAINT, line, cw - S(4));
            hit_add(px, py, cw, th + cap, A_LIST, k, HIT_CONTENT);
        }
    }
    gfx_unclip(s);
    if (rows > vis) {
        int sbh = MAX(S(30), gh * vis / rows);
        int sy = gy + (int)((int64_t)(gh - sbh) * l->top / MAX(1, rows - vis));
        draw_rrect(s, x + w - S(6), sy, S(4), sbh, S(2), C_FAINT);
    }
    if (promo)
        draw_games_promo(s, x, pan_y + S(6), w, pan_h - S(6), &st, have_drive);
}

static void draw_settings(surface_t *s, int x, int y, int w, int h);

static void draw_view(surface_t *s, int x, int w, int ch)
{
    char sub[256];
    int ly = S(HEADER_H), lh = ch - ly - S(12);
    switch (G.view) {
    case V_HOME: {
        char a[32], b[32], c[32];
        snprintf(sub, sizeof sub, "%s tracks \xC2\xB7 %s videos \xC2\xB7 %s games", fmt_num(a, sizeof a, G.libn),
                 fmt_num(b, sizeof b, G.vidn), fmt_num(c, sizeof c, GL.n));
        draw_header(s, x, w, "Home", sub);
        /* the time, once the clock has been set from the network */
        time_t now = time(NULL);
        struct tm tm;
        if (localtime_r(&now, &tm) && tm.tm_year + 1900 >= 2025) {
            char t[64];
            strftime(t, sizeof t, "%a %d %b \xC2\xB7 %H:%M", &tm);
            text_right(s, 0, 17, x + w - S(16), S(24) + text_h(1, 30) - text_h(0, 17) - S(3), C_DIM, t);
        }
        draw_home(s, x, ly, w, lh);
        break;
    }
    case V_GAMES: {
        char a[32];
        int shown = G.gfn;
        snprintf(sub, sizeof sub, "%s%s \xC2\xB7 %s \xC2\xB7 Enter play \xC2\xB7 F filter", fmt_num(a, sizeof a, shown),
                 shown == 1 ? " game" : " games",
                 dc_available() ? "Dreamcast, Game Boy & Game Boy Color" : "Game Boy & Game Boy Color");
        draw_header(s, x, w, "Retro Games", sub);
        draw_games(s, x, ly, w, lh);
        break;
    }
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
    case V_VIDEOS: {
        int pending = lib_thumbs_pending() && !L.thumbs_paused;
        snprintf(sub, sizeof sub, "%d videos%s \xC2\xB7 Enter play \xC2\xB7 F folder", G.vfn,
                 pending ? " (making thumbnails\xE2\x80\xA6)" : "");
        draw_header(s, x, w, "Videos", sub);
        draw_videos(s, x, ly, w, lh);
        break;
    }
    case V_YOUTUBE:
        draw_header(s, x, w, "YouTube", "/ search \xC2\xB7 Enter play \xC2\xB7 A add the sound to the queue");
        draw_youtube(s, x, ly, w, lh);
        break;
    case V_YTMUSIC:
        draw_header(s, x, w, "YouTube Music", "/ search \xC2\xB7 Enter play \xC2\xB7 A add to queue");
        draw_ytmusic(s, x, ly, w, lh);
        break;
    case V_AAUTO:
        draw_header(s, x, w, "Android Auto", "Navigation and apps from your phone, over USB");
        draw_aauto(s, x, ly, w, lh);
        break;
    case V_NETWORK:
        snprintf(sub, sizeof sub, "%s", NET.online ? "Connected to the internet" : "Ethernet and Wi-Fi \xC2\xB7 for YouTube");
        draw_header(s, x, w, "Network", sub);
        draw_network(s, x, ly, w, lh);
        break;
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
    case V_SETTINGS:
        draw_header(s, x, w, "Settings", NULL);
        draw_settings(s, x, ly, w, lh);
        break;
    }
}

/* Settings: one page that scrolls, the system information after the last row
 * (it used to sit under the list and leave room for only five rows) */
static void draw_settings(surface_t *s, int x, int y, int w, int h)
{
    list_t *l = &G.lists[V_SETTINGS];
    int n = list_count(V_SETTINGS);
    int rh = S(ROW_H), gap = S(14), ih = S(210);
    int extra = (gap + ih + rh - 1) / rh; /* the info panel, in rows */
    int total = n + extra;
    int vis = MAX(1, h / rh);
    l->visible = vis;
    l->sel = CLAMP(l->sel, 0, MAX(n - 1, 0));
    if (!l->free_scroll) { /* keyboard: keep the selection visible; the last row shows the panel too */
        if (l->sel < l->top)
            l->top = l->sel;
        if (l->sel >= l->top + vis)
            l->top = l->sel - vis + 1;
        if (n > 0 && l->sel == n - 1)
            l->top = total - vis;
    }
    l->top = CLAMP(l->top, 0, MAX(0, total - vis));

    gfx_clip(s, x, y, w, h);
    /* behind the rows: a drag that starts on the panel or between rows scrolls the page too */
    hit_add(x, y, w - S(16), h, A_LIST, -1, HIT_CONTENT);
    for (int i = l->top; i < n && i < l->top + vis + 1; i++) {
        int ry = y + (i - l->top) * rh;
        int sel = i == l->sel;
        if (sel)
            draw_rrect(s, x, ry + S(2), w - S(16), rh - S(4), S(10), C_ROW_SEL);
        hit_add(x, ry, w - S(16), MIN(rh, y + h - ry), A_LIST, i, HIT_CONTENT);
        row_settings(s, i, x + S(14), ry, w - S(44), rh, sel);
    }
    int iy = y + (n - l->top) * rh + gap;
    if (iy < y + h && iy + ih > y)
        draw_info(s, x, iy, w - S(16), ih);
    gfx_unclip(s);
    if (total > vis) {
        int th = MAX(S(30), h * vis / total);
        int ty = y + (int)((int64_t)(h - th) * l->top / MAX(1, total - vis));
        draw_rrect(s, x + w - S(6), ty, S(4), th, S(2), C_FAINT);
    }
}

/* ---------------- bottom bar ---------------- */

/* the short name of the chosen output, for its button */
static const char *output_short(void)
{
    if (!strcmp(G.set.output, "analog"))
        return "JACK";
    if (!strcmp(G.set.output, "hdmi"))
        return "HDMI";
    if (!strcmp(G.set.output, "hdmi2"))
        return "HDMI 2";
    if (str_starts_with(G.set.output, "card:"))
        return "USB";
    if (str_starts_with(G.set.output, "bt:"))
        return "BT";
    return "AUTO";
}

/* a round transport button: glyph (UTF-8 text) or icon drawn by the caller */
static void bar_button(surface_t *s, int cx, int cy, int bs, int action)
{
    hit_add(cx - bs / 2, cy - bs / 2, bs, bs, action, 0, HIT_BAR);
}

/* a large square button of the car bar, with the glyph drawn by the caller */
static void car_button(surface_t *s, int x, int y, int sz, uint32_t fill, int action, int arg)
{
    draw_rrect(s, x, y, sz, sz, S(16), fill);
    hit_add(x - S(4), y - S(4), sz + S(8), sz + S(8), action, arg, HIT_BAR);
}

/* the player bar of car mode: progress along the top edge | what plays |
 * previous PLAY next | volume - and +. Each button is 84 units (14 mm on a
 * 7 inch screen) and always in the same place, so it can be found without
 * reading. Shuffle and repeat are on Now Playing, the output in Settings. */
static void draw_bar_car(surface_t *s, int y0, int bh)
{
    /* progress: a thick strip over the whole width; tap or drag to seek */
    int ph = S(8), zone = S(22);
    double dur = G.as.dur, pos = G.as.pos;
    if (G.drag == A_SEEKBAR && dur > 0)
        pos = G.drag_frac * dur;
    draw_rect(s, 0, y0 + S(1), W, ph, C_BARBG);
    if (dur > 0)
        draw_rect(s, 0, y0 + S(1), (int)(W * CLAMP(pos / dur, 0.0, 1.0)), ph, C_ACCENT);
    if (!live_bt())
        hit_add(0, y0, W, zone, A_SEEKBAR, 0, HIT_BAR);

    int by = y0 + zone, bs = MIN(S(84), H - by - S(10)), gap = S(10);
    by += (H - by - bs) / 2;
    int cy = by + bs / 2;

    /* right: volume down, the level (tap to mute), volume up */
    int vs = bs, lw = S(64);
    int x = W - S(14) - vs;
    car_button(s, x, by, vs, C_PANEL2, A_VOL_STEP, 5);
    draw_rect(s, x + vs / 2 - S(13), cy - S(2), S(26), S(4), C_TEXT);
    draw_rect(s, x + vs / 2 - S(2), cy - S(13), S(4), S(26), C_TEXT);
    x -= lw;
    char vb[8];
    snprintf(vb, sizeof vb, "%d%%", G.set.volume);
    text_center(s, 1, 17, x + lw / 2, cy - text_h(1, 17) / 2, G.set.muted ? C_DANGER : C_DIM, G.set.muted ? "Mute" : vb,
                lw);
    hit_add(x, by, lw, bs, A_MUTE, 0, HIT_BAR);
    x -= vs;
    car_button(s, x, by, vs, C_PANEL2, A_VOL_STEP, -5);
    draw_rect(s, x + vs / 2 - S(13), cy - S(2), S(26), S(4), C_TEXT);
    int vol_x = x;

    /* middle: previous, play / pause, next */
    int tr_w = 3 * bs + 2 * gap;
    int left_min = S(16) + S(72) + S(14);
    int tr_x = vol_x - S(28) - tr_w;
    int free_w = tr_x - left_min; /* what is left for the title */
    if (free_w > S(260)) /* a wide screen: the transport moves towards the middle */
        tr_x -= MIN((free_w - S(260)) / 2, S(120));
    x = tr_x;
    car_button(s, x, by, bs, C_PANEL2, A_PREV, 0);
    icon_skip(s, (float)(x + bs / 2), (float)cy, (float)S(30), -1, C_TEXT);
    x += bs + gap;
    car_button(s, x, by, bs, C_ACCENT, A_PLAY, 0);
    if (G.as.state == AS_PLAYING || G.as.state == AS_LOADING)
        icon_pause(s, (float)(x + bs / 2), (float)cy, (float)S(30), C_DARK);
    else
        icon_play(s, (float)(x + bs / 2) + S(2), (float)cy, (float)S(32), C_DARK);
    x += bs + gap;
    car_button(s, x, by, bs, C_PANEL2, A_NEXT, 0);
    icon_skip(s, (float)(x + bs / 2), (float)cy, (float)S(30), 1, C_TEXT);

    /* left: the cover, the title and the time (opens Now Playing) */
    int ts = MIN(S(72), bs), ty = by + (bs - ts) / 2;
    draw_art(s, S(16), ty, ts, 0);
    int tx = S(16) + ts + S(14), tw = tr_x - S(16) - tx;
    if (tw > S(90)) {
        const char *t = now_title(), *ar = now_artist();
        char tpos[16], tdur[16], sub[600];
        fmt_time(tpos, sizeof tpos, G.as.path[0] ? pos : -1);
        fmt_time(tdur, sizeof tdur, dur > 0 ? dur : -1);
        if (dur > 0)
            snprintf(sub, sizeof sub, "%s / %s%s%s", tpos, tdur, ar[0] ? " \xC2\xB7 " : "", ar);
        else
            str_copy(sub, sizeof sub, ar);
        int th = text_h(1, 19), sh = text_h(0, 15);
        int ly = by + (bs - th - sh - S(4)) / 2;
        text(s, 1, 19, tx, ly, C_TEXT, *t ? t : "Not playing", tw);
        text(s, 0, 15, tx, ly + th + S(4), C_DIM, *t ? sub : "Pick a song in Music", tw);
    }
    hit_add(0, y0 + zone, tr_x - S(8), bh - zone, A_VIEW, V_NOW, HIT_BAR);
}

/* the player bar: what plays | stop shuffle prev PLAY next repeat + progress | output, volume */
static void draw_bar(surface_t *s)
{
    int y0 = H - S(BAR_H), bh = H - y0;
    hits_clear(HIT_BAR);
    if (CAR) {
        draw_rect(s, 0, y0, W, bh, C_SIDEBAR);
        draw_bar_car(s, y0, bh);
        return;
    }
    draw_rect(s, 0, y0, W, bh, C_SIDEBAR);
    draw_rect(s, 0, y0, W, MAX(1, S(1)), C_LINE);

    /* left: the track (opens Now Playing) */
    int units_w = (int)(W / SC);
    int wide = units_w >= 1150;
    int left_w = S(wide ? 380 : 104), right_w = S(wide ? 310 : 250);
    int ts = S(72), ty = y0 + (bh - ts) / 2;
    draw_art(s, S(16), ty, ts, 0);
    if (wide) {
        int tx = S(16) + ts + S(14), tw = left_w - tx - S(8);
        const char *t = now_title(), *ar = now_artist();
        char sub[520];
        if (ar[0] && G.as.album[0])
            snprintf(sub, sizeof sub, "%s \xC2\xB7 %s", ar, G.as.album);
        else
            str_copy(sub, sizeof sub, ar[0] ? ar : G.as.album);
        int th = text_h(1, 18), sh = text_h(0, 15);
        int ly = y0 + (bh - th - sh - S(4)) / 2;
        text(s, 1, 18, tx, ly, C_TEXT, *t ? t : "Not playing", tw);
        text(s, 0, 15, tx, ly + th + S(4), C_DIM, *t ? sub : "Pick something in the Library", tw);
    }
    hit_add(0, y0, left_w, bh, A_VIEW, V_NOW, HIT_BAR);

    /* middle: play in the centre, under the middle of the progress bar; the spacing
     * shrinks on narrow screens (480x320 SPI, 800x480 DSI) */
    int cl = left_w + S(12), cr = W - right_w;
    int st = MIN(S(62), (cr - cl - S(60)) / 6);
    int bs = MIN(S(46), st);
    int cx = (cl + cr) / 2, cy = y0 + S(40);

    /* stop */
    icon_stop(s, (float)(cx - 3 * st), (float)cy, (float)S(16), C_FAINT);
    bar_button(s, cx - 3 * st, cy, bs, A_STOP);
    /* shuffle */
    uint32_t c = G.set.shuffle ? C_ACCENT : C_FAINT;
    text_center(s, 0, 25, cx - 2 * st, cy - text_h(0, 25) / 2, c, "\xE2\x87\x84", 0);
    if (G.set.shuffle)
        draw_circle(s, (float)(cx - 2 * st), (float)(cy + S(19)), (float)S(2.5f), C_ACCENT);
    bar_button(s, cx - 2 * st, cy, bs, A_SHUFFLE);
    /* previous */
    icon_skip(s, (float)(cx - st), (float)cy, (float)S(20), -1, C_TEXT);
    bar_button(s, cx - st, cy, bs, A_PREV);
    /* play / pause */
    draw_circle(s, (float)cx, (float)cy, (float)S(26), C_ACCENT);
    if (G.as.state == AS_PLAYING || G.as.state == AS_LOADING)
        icon_pause(s, (float)cx, (float)cy, (float)S(18), C_DARK);
    else
        icon_play(s, (float)cx + S(1), (float)cy, (float)S(20), C_DARK);
    bar_button(s, cx, cy, S(58), A_PLAY);
    /* next */
    icon_skip(s, (float)(cx + st), (float)cy, (float)S(20), 1, C_TEXT);
    bar_button(s, cx + st, cy, bs, A_NEXT);
    /* repeat */
    c = G.set.repeat != REPEAT_OFF ? C_ACCENT : C_FAINT;
    text_center(s, 0, 25, cx + 2 * st, cy - text_h(0, 25) / 2, c, "\xE2\x86\xBB", 0);
    if (G.set.repeat == REPEAT_ONE)
        text(s, 1, 12, cx + 2 * st + S(9), cy + S(2), C_ACCENT, "1", 0);
    if (G.set.repeat != REPEAT_OFF)
        draw_circle(s, (float)(cx + 2 * st), (float)(cy + S(19)), (float)S(2.5f), C_ACCENT);
    bar_button(s, cx + 2 * st, cy, bs, A_REPEAT);

    /* progress */
    int px0 = cl + S(46), px1 = cr - S(46), py = y0 + S(86);
    double dur = G.as.dur, pos = G.as.pos;
    if (G.drag == A_SEEKBAR && dur > 0)
        pos = G.drag_frac * dur;
    char tpos[16], tdur[16];
    fmt_time(tpos, sizeof tpos, G.as.path[0] ? pos : -1);
    fmt_time(tdur, sizeof tdur, dur > 0 ? dur : -1);
    text_right(s, 0, 13, px0 - S(10), py - text_h(0, 13) / 2, C_DIM, tpos);
    text(s, 0, 13, px1 + S(10), py - text_h(0, 13) / 2, C_DIM, tdur, 0);
    int bw = px1 - px0;
    draw_rrect(s, px0, py - S(2), bw, S(5), S(2), C_BARBG);
    if (dur > 0 && bw > 0) {
        double f = CLAMP(pos / dur, 0.0, 1.0);
        int fw = (int)(bw * f);
        draw_rrect(s, px0, py - S(2), MAX(fw, S(5)), S(5), S(2), C_ACCENT);
        draw_circle(s, (float)(px0 + fw), (float)py, (float)S(6), C_TEXT);
    }
    if (!live_bt()) /* a live Bluetooth stream cannot be seeked */
        hit_add(px0 - S(8), py - S(14), bw + S(16), S(28), A_SEEKBAR, 0, HIT_BAR);

    /* right, row 1: the output button and the device it stands for */
    int rx = cr + S(12);
    const char *label = "System default";
    for (int i = 0; i < G.nouts; i++)
        if (!strcmp(G.outs[i].id, G.set.output))
            label = G.outs[i].label;
    int bad = !G.as.device_ok && (G.as.state == AS_PLAYING || G.as.state == AS_PAUSED);
    const char *ol = output_short();
    int oh = S(26), ow = text_w(1, 12, ol) + S(22), oy = y0 + S(27);
    draw_rrect(s, rx, oy, ow, oh, oh / 2, C_ROW_SEL);
    text_center(s, 1, 12, rx + ow / 2, oy + (oh - text_h(1, 12)) / 2, C_TEXT, ol, 0);
    hit_add(rx - S(4), oy - S(8), ow + S(8), oh + S(16), A_OUTPUT, 0, HIT_BAR);
    int lx = rx + ow + S(10);
    text(s, 0, 14, lx, oy + (oh - text_h(0, 14)) / 2, bad ? C_DANGER : C_FAINT,
         bad ? "Audio output unavailable" : label, W - S(16) - lx);

    /* right, row 2: mute and the volume */
    int vy = y0 + S(79);
    icon_speaker(s, (float)(rx + S(10)), (float)vy, (float)S(20), G.set.muted ? C_FAINT : C_DIM);
    if (G.set.muted)
        text(s, 1, 16, rx + S(22), vy - text_h(1, 16) / 2, C_DANGER, "\xC3\x97", 0);
    hit_add(rx - S(8), vy - S(18), S(44), S(36), A_MUTE, 0, HIT_BAR);
    int vx0 = rx + S(42), vx1 = W - S(66);
    int vol = G.drag == A_VOLBAR ? (int)(G.drag_frac * 100 + 0.5f) : G.set.volume;
    int vw = vx1 - vx0;
    draw_rrect(s, vx0, vy - S(2), vw, S(5), S(2), C_BARBG);
    int fw = vw * vol / 100;
    draw_rrect(s, vx0, vy - S(2), MAX(fw, S(5)), S(5), S(2), G.set.muted ? C_FAINT : C_ACCENT);
    draw_circle(s, (float)(vx0 + fw), (float)vy, (float)S(6), C_TEXT);
    char vb[8];
    snprintf(vb, sizeof vb, "%d%%", vol);
    text_right(s, 0, 13, W - S(16), vy - text_h(0, 13) / 2, C_DIM, vb);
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

/* ---------------- on-screen keyboard ---------------- */

static int droid_osk_height(void);

/* height of the keyboard panel at the bottom of the screen */
static int osk_height(void)
{
    if (droid_on())
        return droid_osk_height();
    return MIN(S(5 * 62 + 24), H * 11 / 20);
}

static void draw_osk(surface_t *s)
{
    int kh = osk_height(), ky = H - kh;
    int layer = G.dialog ? HIT_DIALOG : HIT_CONTENT;
    draw_rect(s, 0, ky, W, kh, C_SIDEBAR);
    draw_rect(s, 0, ky, W, MAX(1, S(1)), C_LINE);
    hit_add(0, ky, W, kh, A_NONE, 0, layer); /* taps between the keys stay here */
    int pad = S(8), gap = S(7);
    /* on wide screens the keys stay at most 1.6x as wide as high: centred block */
    int rh = (kh - pad * 2) / OSK_ROWS;
    int bw = MIN(W - pad * 2, (int)(rh * 1.6f * OSK_UNITS));
    int bx = (W - bw) / 2;
    float unit = (float)bw / OSK_UNITS;
    const char *enter = G.dialog == DLG_WIFI_PASS ? "Connect" : "Search";
    for (int r = 0; r < OSK_ROWS; r++) {
        const osk_key_t *k;
        float ind;
        int n = osk_row(G.osk_page, r, &k, &ind);
        float x = bx + ind * unit;
        int y = ky + pad + r * rh;
        for (int c = 0; c < n; c++) {
            int x0 = (int)x + gap / 2, w = (int)(k[c].w * unit) - gap, h = rh - gap;
            x += k[c].w * unit;
            int arg = r * 32 + c;
            int special = k[c].code != OSK_CHAR && k[c].code != OSK_SPACE;
            uint32_t bg = special ? C_ROW_SEL : C_PANEL2, fg = C_TEXT;
            if (k[c].code == OSK_ENTER || (k[c].code == OSK_SHIFT && G.osk_shift) || G.osk_down == arg + 1) {
                bg = C_ACCENT;
                fg = C_DARK;
            }
            draw_rrect(s, x0, y, w, h, S(8), bg);
            if (k[c].code == OSK_SHIFT && G.osk_shift == 2) /* caps lock: a bar under the arrow */
                draw_rect(s, x0 + w / 2 - S(10), y + h - S(10), S(20), MAX(2, S(3)), fg);
            const char *label = k[c].code == OSK_ENTER                           ? enter
                                : k[c].code == OSK_CHAR && G.osk_shift && k[c].hi ? k[c].hi
                                                                                  : k[c].lo;
            /* the symbol keys (shift, backspace, hide) use the regular face */
            int sym = (unsigned char)label[0] >= 0x80;
            int size = sym ? 24 : k[c].code == OSK_CHAR ? 21 : 16;
            int bold = !sym && k[c].code == OSK_ENTER;
            text_center(s, bold, size, x0 + w / 2, y + (h - text_h(bold, size)) / 2,
                        k[c].code == OSK_SPACE ? C_FAINT : fg, label, w - S(6));
            hit_add(x0 - gap / 2, y - gap / 2, w + gap, h + gap, A_OSK, arg, layer);
        }
    }
}

/* One value of /etc/os-release (written by the image build: version, release
 * date, board, what the release is about). "" when it is not there. */
static void os_release(const char *key, char *out, size_t n)
{
    out[0] = 0;
    const char *path = getenv("TM_OS_RELEASE");
    FILE *f = fopen(path ? path : "/etc/os-release", "r");
    if (!f)
        return;
    char line[1024];
    size_t kl = strlen(key);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, key, kl) || line[kl] != '=')
            continue;
        char *v = line + kl + 1;
        v[strcspn(v, "\r\n")] = 0;
        size_t l = strlen(v);
        if (l >= 2 && v[0] == '"' && v[l - 1] == '"') {
            v[l - 1] = 0;
            v++;
        }
        str_copy(out, n, v);
        break;
    }
    fclose(f);
}

/* the About page: which release this is */
static void draw_about(surface_t *s, int bx, int by, int bw)
{
    char date[40], board[80], built[40], sum[700], v[300];
    os_release("BSPLAYER_RELEASE_DATE", date, sizeof date);
    os_release("BSPLAYER_BOARD_NAME", board, sizeof board);
    os_release("BUILD_ID", built, sizeof built);
    os_release("BSPLAYER_SUMMARY", sum, sizeof sum);
    struct utsname u;
    memset(&u, 0, sizeof u);
    uname(&u);
    int lx = bx + S(32), vx = bx + S(190), vw = bw - S(190) - S(32), y = by + S(84), lh = S(32);
    snprintf(v, sizeof v, "%s%s%s", TM_VERSION, date[0] ? "  \xC2\xB7  released " : "", date);
    text(s, 0, 17, lx, y, C_FAINT, "Version", vx - lx);
    text(s, 1, 17, vx, y, C_TEXT, v, vw);
    y += lh;
    if (board[0]) {
        snprintf(v, sizeof v, "%s%s%s", board, built[0] ? "  \xC2\xB7  built " : "", built);
        text(s, 0, 17, lx, y, C_FAINT, "Image for", vx - lx);
        text(s, 0, 17, vx, y, C_TEXT, v, vw);
        y += lh;
    }
    snprintf(v, sizeof v, "%s %s (%s)", u.sysname, u.release, u.machine);
    text(s, 0, 17, lx, y, C_FAINT, "System", vx - lx);
    text(s, 0, 17, vx, y, C_TEXT, v, vw);
    y += lh;
    text(s, 0, 17, lx, y, C_FAINT, "Website", vx - lx);
    text(s, 0, 17, vx, y, C_TEXT, "github.com/bhagu99/BSPlayer  \xC2\xB7  all changes: Releases", vw);
    y += lh + S(8);
    if (sum[0]) {
        text(s, 0, 17, lx, y, C_FAINT, "In this release", vx - lx);
        text_wrap(s, 0, 16, vx, y + S(1), C_DIM, sum, vw, 5, 0);
    }
}

/* game pad buttons: the user presses each button in turn */
static void draw_padmap(surface_t *s, int bx, int by, int bw)
{
    static const char *const role[PAD_ROLES] = { "A", "B", "X", "Y", "L", "R", "Select", "Start" };
    static const char *const what[PAD_ROLES] = {
        "choose, confirm",          "go back",
        "",                         "",
        "left shoulder button",     "right shoulder button",
        "also marked \xE2\x88\x92 or Back", "also marked + or Menu",
    };
    int lx = bx + S(32), cw = bw - S(64), y = by + S(80);
    char l[200];
    if (G.padmap_have)
        snprintf(l, sizeof l, "%s  (%04x:%04x)", G.padmap_name[0] ? G.padmap_name : "Game controller", G.padmap_vid,
                 G.padmap_pid);
    else
        str_copy(l, sizeof l, "Use the controller you want to set up.");
    text(s, 0, 17, lx, y, C_DIM, l, cw);
    y += S(40);
    int st = CLAMP(G.padmap_step, 0, PAD_ROLES - 1);
    snprintf(l, sizeof l, "Press the button marked  %s", role[st]);
    text(s, 1, 30, lx, y, C_ACCENT, l, cw);
    y += S(46);
    long left = (long)((G.padmap_until - now_ms() + 999) / 1000);
    snprintf(l, sizeof l, "%s%sbutton %d of %d%s", what[st], what[st][0] ? "  \xC2\xB7  " : "", st + 1, PAD_ROLES,
             G.padmap_have ? "" : "");
    text(s, 0, 17, lx, y, C_DIM, l, cw);
    y += S(40);
    /* the buttons so far */
    int x = lx, cell = cw / PAD_ROLES;
    for (int r = 0; r < PAD_ROLES; r++) {
        int done = r < G.padmap_step;
        uint32_t c = r == st ? C_ACCENT : done ? C_TEXT : C_FAINT;
        text_center(s, r == st, 17, x + cell / 2, y, c, role[r], cell);
        text_center(s, 0, 13, x + cell / 2, y + S(26), C_FAINT,
                    !done ? (r == st ? "\xE2\x80\xA6" : "") : G.padmap_codes[r] ? "set" : "skipped", cell);
        x += cell;
    }
    y += S(64);
    if (G.padmap_have)
        snprintf(l, sizeof l, "No such button? It is skipped in %ld s (keyboard: Space).", MAX(left, 0L));
    else
        str_copy(l, sizeof l, "The layout is remembered for this controller model.");
    text(s, 0, 15, lx, y, C_FAINT, l, cw);
}

/* what a question says; m = room for 700 characters */
typedef struct {
    const char *title, *msg, *yes, *no;
    int danger;
} dlg_t;

static void dialog_texts(dlg_t *d, char *m)
{
    *d = (dlg_t){ "", "", "OK", "Cancel  (Esc)", 0 };
    switch (G.dialog) {
    case DLG_BT_PAIR:
        if (BT.prompt.kind == BT_PROMPT_CONFIRM) {
            d->title = "Bluetooth pairing";
            snprintf(m, 700, "Does %s show this code? Confirm on both devices.", BT.prompt.name);
            d->yes = "Pair";
            d->no = "Reject";
        } else if (BT.prompt.kind == BT_PROMPT_AUTHORIZE) {
            d->title = "Bluetooth pairing";
            snprintf(m, 700, "%s wants to pair with " TM_PLAYER_NAME ". Allow it?", BT.prompt.name);
            d->yes = "Allow";
            d->no = "Reject";
        } else {
            d->title = "Bluetooth pairing code";
            snprintf(m, 700, "Type this code on %s:", BT.prompt.name);
            d->yes = "OK";
            d->no = "Hide";
        }
        d->msg = m;
        break;
    case DLG_SHUTDOWN:
        d->title = "Shut down?";
        d->msg = "Playback position is saved. Unplug power when the green LED stops blinking.";
        d->yes = "Shut down";
        d->danger = 1;
        break;
    case DLG_POWER: /* a phone: Home held down */
        d->title = "Shut down or restart?";
        d->msg = "To start again after shutting down: connect a charger and hold Home for 3 seconds.";
        d->yes = "Shut down";
        d->no = "Restart";
        d->danger = 1;
        break;
    case DLG_BOX_BACKUP:
        d->title = "Back up the box's system?";
        d->msg = "Copies the internal memory (Android) to the USB drive or card with most free space. "
              "Takes up to an hour.";
        d->yes = "Back up";
        break;
    case DLG_BOX_INSTALL:
        d->title = "Install to the internal memory?";
        d->msg = "Android and everything else in the internal memory is erased. Back up the box's system first.";
        d->yes = "Erase and install";
        d->danger = 1;
        break;
    case DLG_BOX_RESTORE:
        d->title = "Restore the box's system?";
        d->msg = "Writes the newest backup to the internal memory. BSPlayer installed there is erased.";
        d->yes = "Restore";
        d->danger = 1;
        break;
    case DLG_REBOOT:
        d->title = "Restart?";
        d->msg = "The player will be back in a few seconds.";
        d->yes = "Restart";
        break;
    case DLG_DELETE_PLAYLIST:
        d->title = "Delete playlist?";
        snprintf(m, 700, "\xE2\x80\x9C%s\xE2\x80\x9D will be removed. Songs are not deleted.", G.dialog_arg);
        d->msg = m;
        d->yes = "Delete";
        d->danger = 1;
        break;
    case DLG_BT_FORGET: {
        const bt_dev_t *dev = bt_find(G.dialog_arg);
        d->title = "Forget this Bluetooth device?";
        snprintf(m, 700, "%s is unpaired. To pair again, also remove " TM_PLAYER_NAME
                 " from its Bluetooth list.", dev && dev->name[0] ? dev->name : G.dialog_arg);
        d->msg = m;
        d->yes = "Forget";
        d->danger = 1;
        break;
    }
    case DLG_BT_RESET:
        d->title = "Forget all Bluetooth devices?";
        d->msg = "Every paired phone, speaker and headphone is removed. Also remove " TM_PLAYER_NAME
              " from your phone's Bluetooth list before pairing again.";
        d->yes = "Forget all";
        d->danger = 1;
        break;
    case DLG_CLEAR_QUEUE:
        d->title = "Clear the queue?";
        d->msg = "Playback stops and all tracks are removed from the queue.";
        d->yes = "Clear";
        d->danger = 1;
        break;
    case DLG_RESUME: {
        char ts[32];
        fmt_time(ts, sizeof ts, G.vp.pending_pos);
        d->title = "Continue watching?";
        snprintf(m, 700, "\xE2\x80\x9C%s\xE2\x80\x9D stopped at %s.", G.dialog_arg, ts);
        d->msg = m;
        d->yes = "Resume";
        d->no = "Start over";
        break;
    }
    case DLG_WIFI_PASS:
        d->title = "Wi-Fi password";
        snprintf(m, 700, "Password for \xE2\x80\x9C%s\xE2\x80\x9D:", G.wifi_ssid);
        d->msg = m;
        d->yes = "Connect";
        break;
    case DLG_WIFI_FORGET:
        d->title = "Forget this Wi-Fi network?";
        snprintf(m, 700, "\xE2\x80\x9C%s\xE2\x80\x9D and its password are removed.", G.dialog_arg);
        d->msg = m;
        d->yes = "Forget";
        d->danger = 1;
        break;
    case DLG_PADMAP:
        d->title = "Game controller buttons";
        d->yes = "Standard layout";
        break;
    case DLG_ABOUT:
        d->title = "About " TM_PLAYER_NAME;
        d->yes = "Close";
        break;
    case DLG_THREAD_DELETE:
        d->title = "Delete this conversation?";
        snprintf(m, 700, "All messages with %s are removed from this phone.", phone_name(G.dialog_arg));
        d->msg = m;
        d->yes = "Delete";
        d->danger = 1;
        break;
    case DLG_CONTACT_ADD:
        d->title = "New contact";
        snprintf(m, 700, "Name for %s:", G.dialog_arg);
        d->msg = m;
        d->yes = "Save";
        break;
    case DLG_CONTACT_DELETE:
        d->title = "Delete this contact?";
        snprintf(m, 700, "%s is removed from this phone.", phone_name(G.dialog_arg));
        d->msg = m;
        d->yes = "Delete";
        d->danger = 1;
        break;
    case DLG_PIN:
        d->title = "SIM card locked";
        d->msg = "Type the PIN of the SIM card. After three wrong ones it is blocked.";
        d->yes = "Unlock";
        break;
    case DLG_USSD:
        d->title = "From the network";
        d->msg = phone_ussd_text;
        d->yes = "OK";
        d->no = "Close";
        break;
    case DLG_HEAVY:
        d->title = "This video may stutter";
        snprintf(m, 700, "%s", G.dialog_arg);
        d->msg = m;
        d->yes = "Play anyway";
        break;
    }
}

static void draw_dialog(surface_t *s)
{
    draw_rect(s, 0, 0, W, H, 0xB0000000u);
    const char *code = G.dialog == DLG_BT_PAIR ? BT.prompt.code : "";
    int pass = G.dialog == DLG_WIFI_PASS, about = G.dialog == DLG_ABOUT, padmap = G.dialog == DLG_PADMAP;
    int bw = about || padmap ? S(820) : S(580), bh = about || padmap ? S(450) : code[0] || pass ? S(320) : S(236);
    int kbh = osk_visible() ? osk_height() : 0; /* above the on-screen keyboard */
    int bx = (W - bw) / 2, by = kbh ? MAX(S(8), (H - kbh - bh) / 2) : (H - bh) / 2;
    draw_rrect(s, bx, by, bw, bh, S(18), C_PANEL2);
    char m[700];
    dlg_t d;
    dialog_texts(&d, m);
    const char *title = d.title, *msg = d.msg, *yes = d.yes, *no = d.no;
    int danger = d.danger;
    text(s, 1, 28, bx + S(32), by + S(28), C_TEXT, title, bw - S(64));
    if (about)
        draw_about(s, bx, by, bw);
    else if (padmap)
        draw_padmap(s, bx, by, bw);
    else if (code[0] || pass)
        text(s, 0, 17, bx + S(32), by + S(82), C_DIM, msg, bw - S(64));
    else
        text_wrap(s, 0, 17, bx + S(32), by + S(82), C_DIM, msg, bw - S(64), 2, 0);
    if (code[0]) { /* the pairing code, large: compare it with the phone */
        char spaced[32];
        size_t n = strlen(code);
        if (n == 6)
            snprintf(spaced, sizeof spaced, "%.3s %.3s", code, code + 3);
        else
            str_copy(spaced, sizeof spaced, code);
        text_center(s, 1, 56, bx + bw / 2, by + S(118), C_ACCENT, spaced, bw - S(40));
    }
    if (pass) { /* the typed password (dots unless shown) */
        int fx = bx + S(32), fy = by + S(118), fw = bw - S(64), fh = S(50);
        draw_rrect(s, fx - 1, fy - 1, fw + 2, fh + 2, S(10) + 1, C_ACCENT);
        draw_rrect(s, fx, fy, fw, fh, S(10), C_BG);
        char shown[400];
        size_t n = 0;
        if (G.wifi_show)
            str_copy(shown, sizeof shown, G.wifi_pass);
        else {
            for (const char *p = G.wifi_pass; *p && n + 3 < sizeof shown; p++)
                if (((unsigned char)*p & 0xC0) != 0x80) {
                    memcpy(shown + n, "\xE2\x80\xA2", 3); /* bullet */
                    n += 3;
                }
            shown[n] = 0;
        }
        const char *vis = shown;
        while (*vis && text_w(0, 20, vis) > fw - S(40))
            vis++;
        int tw = text(s, 0, 20, fx + S(16), fy + (fh - text_h(0, 20)) / 2, C_TEXT, vis, fw - S(32));
        draw_rect(s, fx + S(18) + tw, fy + S(12), MAX(S(2), 1), fh - S(24), C_ACCENT);
        const char *hint = osk_visible() ? (G.wifi_show ? "Tap here to hide the password" : "Tap here to show the password")
                                         : (G.wifi_show ? "Tab: hide the password" : "Tab: show the password");
        text(s, 0, 14, fx, fy + fh + S(10), C_FAINT, hint, fw);
    }
    int btw = S(200), bth = S(54), bty = by + bh - bth - S(28);
    int nx = bx + bw - S(32) - btw * 2 - S(16), yx = bx + bw - S(32) - btw;
    if (!about) {
        draw_rrect(s, nx, bty, btw, bth, S(12), C_ROW_SEL);
        text_center(s, 0, 19, nx + btw / 2, bty + (bth - text_h(0, 19)) / 2, C_TEXT, no, btw);
    }
    /* "Standard layout" is not what one usually wants here: a plain button */
    draw_rrect(s, yx, bty, btw, bth, S(12), padmap ? C_ROW_SEL : danger ? C_DANGER : C_ACCENT);
    text_center(s, !padmap, 19, yx + btw / 2, bty + (bth - text_h(!padmap, 19)) / 2, padmap ? C_TEXT : C_DARK, yes,
                btw);
    /* hit testing walks the list backwards: the catcher must come first */
    hits_clear(HIT_DIALOG);
    /* swallow clicks elsewhere; the power menu has no Cancel, a tap beside it closes it */
    hit_add(0, 0, W, H, G.dialog == DLG_POWER ? A_DLG_CLOSE : A_NONE, 0, HIT_DIALOG);
    if (G.dialog == DLG_POWER)
        hit_add(bx, by, bw, bh, A_NONE, 0, HIT_DIALOG);
    if (pass) {
        int fx = bx + S(32), fy = by + S(118), fh = S(50);
        hit_add(fx, fy + fh + S(4), text_w(0, 14, "Tap here to hide the password") + S(10), S(28), A_WIFI_SHOW, 0,
                HIT_DIALOG);
    }
    if (!about)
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

static void frame_begin(surface_t *s)
{
    W = s->w;
    H = s->h;
    TH = &themes[CLAMP(G.theme_idx, 0, nthemes - 1)];
    font_family(G.set.layout == LAYOUT_ANDROID);
    if (G.set.layout == LAYOUT_ANDROID)
        TH = droid_theme();
    SC = MIN(H / 720.0f, W / 1000.0f);
    if (SC < 0.6f) /* small panels (480x320): keep text and touch targets usable */
        SC = 0.6f;
    /* car mode: everything 1.4 times larger, for a finger at arm's length (rows of
     * about 10 mm and transport buttons of 14 mm on a 7 inch screen), as long as the
     * screen keeps the 800 x 500 units the layouts need */
    CAR = G.set.layout == LAYOUT_CAR;
    /* TV box layout: 1.25 times larger, to be read from a sofa, and no sidebar: with
     * a remote control the menus are the tiles of Home (arrows, OK, Back) */
    TV = G.set.layout == LAYOUT_TV;
    if (CAR || TV)
        SC = MAX(SC, MIN(SC * (CAR ? 1.4f : 1.25f), MIN(H / 500.0f, W / 800.0f)));
    SIDEBAR_W = CAR ? 108 : TV ? 12 : 232;
    BAR_H = CAR ? 124 : 112;
    ROW_H = CAR ? 62 : 50;
}

/* ---------------- fullscreen video ---------------- */

/* darkening towards the top or bottom edge, for text over the picture */
static void shade(surface_t *s, int y, int h, int down, int max_alpha)
{
    int bands = 12;
    for (int b = 0; b < bands; b++) {
        int y0 = y + h * b / bands, y1 = y + h * (b + 1) / bands;
        int a = max_alpha * (down ? b + 1 : bands - b) / bands;
        draw_rect(s, 0, y0, W, y1 - y0, (uint32_t)a << 24);
    }
}

static void vbutton(surface_t *s, int x, int y, int w, int h, const char *label, int action, int arg, int on)
{
    draw_rrect(s, x, y, w, h, h / 2, on ? C_ACCENT : 0x70000000u | (TH->sel & 0xFFFFFF));
    text_center(s, 1, 15, x + w / 2, y + (h - text_h(1, 15)) / 2, on ? C_DARK : 0xFFFFFFFFu, label, w - S(16));
    hit_add(x, y, w, h, action, arg, HIT_CONTENT);
}

/* the subtitle to show now ("" = none) */
static void sub_now(char *t, size_t n)
{
    vplay_t *v = &G.vp;
    t[0] = 0;
    if (v->subch > 0 && v->subch < v->nsubch && !sub_text_at(v->subch_src[v->subch], video_clock(), t, n))
        t[0] = 0;
}

static void draw_subtitles(surface_t *s, int bottom)
{
    char t[1024];
    sub_now(t, sizeof t);
    if (!t[0])
        return;
    static const int sizes[4] = { 34, 26, 34, 44 };
    int sz = sizes[CLAMP(G.set.v_subs, 0, 3)];
    char lines[4][WRAP_LEN];
    int n = wrap_lines(1, sz, t, W * 82 / 100, lines, 4);
    int lh = text_h(1, sz) + S(8);
    int y = bottom - n * lh;
    for (int i = 0; i < n; i++, y += lh) {
        int tw = MIN(text_w(1, sz, lines[i]), W * 82 / 100);
        int bx = (W - tw) / 2 - S(12);
        draw_rrect(s, bx, y - S(2), tw + S(24), lh, S(8), 0xA8000000u);
        text_center(s, 1, sz, W / 2, y + (lh - text_h(1, sz)) / 2 - S(2), 0xFFFFFFFFu, lines[i], W * 82 / 100);
    }
}

typedef struct {
    int header; /* section title (not focusable) */
    char label[64], right[48];
    int action, arg, checked;
} sheet_row_t;

static void draw_sheet(surface_t *s)
{
    vplay_t *v = &G.vp;
    sheet_row_t rows[64];
    int nr = 0;
#define SHEET_ROW(hdr, lab, rt, act, ar, chk)                                                                   \
    do {                                                                                                        \
        if (nr < (int)ARRAY_LEN(rows)) {                                                                        \
            sheet_row_t *r_ = &rows[nr++];                                                                      \
            r_->header = hdr;                                                                                   \
            str_copy(r_->label, sizeof r_->label, lab);                                                         \
            str_copy(r_->right, sizeof r_->right, rt);                                                          \
            r_->action = act;                                                                                   \
            r_->arg = ar;                                                                                       \
            r_->checked = chk;                                                                                  \
        }                                                                                                       \
    } while (0)
    SHEET_ROW(1, "Audio track", "", 0, 0, 0);
    if (!v->tracks.n_audio)
        SHEET_ROW(1, "   no sound", "", 0, 0, 0);
    for (int k = 0; k < v->tracks.n_audio; k++)
        SHEET_ROW(0, v->tracks.audio_label[k], "", A_V_SHEET_AUDIO, k, v->tracks.audio_idx[k] == v->tracks.cur_audio);
    SHEET_ROW(1, "Subtitles", "", 0, 0, 0);
    for (int c = 0; c < v->nsubch; c++)
        SHEET_ROW(0, v->subch_label[c], v->subch_stream[c] < 0 && c ? ".srt file" : "", A_V_SHEET_SUB, c, c == v->subch);
    SHEET_ROW(1, "Picture", "", 0, 0, 0);
    static const char *const fits[VFIT_COUNT] = { "Fit (black bars)", "Fill (crop)", "Stretch" };
    for (int f = 0; f < VFIT_COUNT; f++)
        SHEET_ROW(0, fits[f], "", A_V_SHEET_FIT, f, f == v->fit);
    SHEET_ROW(1, "Audio delay", "", 0, 0, 0);
    char d[48];
    if (v->delay_ms < 0)
        snprintf(d, sizeof d, "auto");
    else
        snprintf(d, sizeof d, "%d ms", v->delay_ms);
    SHEET_ROW(0, "\xE2\x88\x92   \xE2\x86\x90  delay  \xE2\x86\x92   +", d, A_V_DELAY, 0, 0);
    SHEET_ROW(0, "Automatic delay", "", A_V_DELAY_AUTO, 0, v->delay_ms < 0);
    SHEET_ROW(0, "Close", "Esc", A_V_SHEET_CLOSE, 0, 0);
#undef SHEET_ROW

    /* focusable items, for the keyboard */
    v->sheet_n = 0;
    for (int i = 0; i < nr; i++)
        if (!rows[i].header && v->sheet_n < SHEET_MAX) {
            v->sheet_item[v->sheet_n].action = rows[i].action;
            v->sheet_item[v->sheet_n].arg = rows[i].arg;
            v->sheet_n++;
        }
    v->sheet_sel = CLAMP(v->sheet_sel, 0, MAX(v->sheet_n - 1, 0));
    int selrow = 0;
    for (int i = 0, k = 0; i < nr; i++)
        if (!rows[i].header && k++ == v->sheet_sel)
            selrow = i;

    int pw = MIN(S(440), W * 9 / 10), px = W - pw;
    draw_rect(s, px, 0, pw, H, 0xF0000000u | (TH->panel & 0xFFFFFF));
    draw_rect(s, px, 0, MAX(1, S(1)), H, C_LINE);
    hit_add(px, 0, pw, H, A_NONE, 0, HIT_CONTENT); /* taps on the sheet's background stay there */
    text(s, 1, 24, px + S(26), S(22), C_TEXT, "Options", pw - S(52));
    int top = S(70), ih = S(44), hh = S(38);
    int y = 0, sel_y = 0, total = 0;
    for (int i = 0; i < nr; i++) {
        if (i == selrow)
            sel_y = total;
        total += rows[i].header ? hh : ih;
    }
    int avail = H - top - S(20), off = 0;
    if (total > avail && sel_y + ih > avail)
        off = MIN(sel_y + ih - avail + S(10), total - avail);
    gfx_clip(s, px, top, pw, avail);
    y = top - off;
    for (int i = 0; i < nr; i++) {
        sheet_row_t *r = &rows[i];
        if (r->header) {
            text(s, 1, 14, px + S(26), y + hh - text_h(1, 14) - S(6), C_ACCENT, r->label, pw - S(52));
            y += hh;
            continue;
        }
        int focus = i == selrow;
        if (focus)
            draw_rrect(s, px + S(12), y + S(2), pw - S(24), ih - S(4), S(10), C_ROW_SEL);
        if (r->checked)
            text(s, 1, 17, px + S(26), y + (ih - text_h(1, 17)) / 2, C_ACCENT, "\xE2\x9C\x93", 0);
        if (r->action == A_V_DELAY) { /* - value + */
            int bw = S(56);
            text_center(s, 1, 22, px + S(26) + S(20), y + (ih - text_h(1, 22)) / 2, C_TEXT, "\xE2\x88\x92", 0);
            text_center(s, 1, 17, px + pw / 2, y + (ih - text_h(1, 17)) / 2, C_TEXT, r->right, 0);
            text_center(s, 1, 22, px + pw - S(26) - S(20), y + (ih - text_h(1, 22)) / 2, C_TEXT, "+", 0);
            hit_add(px + S(12), y, bw, ih, A_V_DELAY, -1, HIT_CONTENT);
            hit_add(px + pw - S(12) - bw, y, bw, ih, A_V_DELAY, 1, HIT_CONTENT);
        } else {
            int rw = r->right[0] ? text_w(0, 14, r->right) + S(20) : 0;
            text(s, focus || r->checked, 17, px + S(56), y + (ih - text_h(1, 17)) / 2, C_TEXT, r->label,
                 pw - S(80) - rw);
            if (rw)
                text_right(s, 0, 14, px + pw - S(26), y + (ih - text_h(0, 14)) / 2, C_FAINT, r->right);
            hit_add(px, y, pw, ih, r->action, r->arg, HIT_CONTENT);
        }
        y += ih;
    }
    gfx_unclip(s);
}

static void draw_upnext(surface_t *s)
{
    vplay_t *v = &G.vp;
    if (v->upnext < 0 || v->upnext >= G.vidn)
        return;
    const track_t *t = G.vidv[v->upnext];
    int pw = MIN(S(460), W - S(40)), tw = S(160), th = tw * 9 / 16;
    int ph = th + S(110), px = W - pw - S(30), py = H - ph - S(40);
    draw_rrect(s, px, py, pw, ph, S(16), 0xE8000000u | (TH->panel2 & 0xFFFFFF));
    int secs = (int)((v->upnext_at - now_ms() + 999) / 1000);
    char hdr[48];
    snprintf(hdr, sizeof hdr, "Up next in %d", MAX(secs, 0));
    text(s, 1, 15, px + S(20), py + S(16), C_ACCENT, hdr, pw - S(40));
    int iy = py + S(46);
    const uint32_t *img = thumb_get(t, tw, th);
    if (img)
        draw_image(s, img, tw, th, px + S(20), iy);
    else
        draw_rrect(s, px + S(20), iy, tw, th, S(8), C_PANEL);
    int tx = px + S(20) + tw + S(16);
    text_wrap(s, 1, 17, tx, iy, C_TEXT, track_title(t), px + pw - tx - S(20), 2, 0);
    char meta[64];
    video_meta(t, meta, sizeof meta);
    text(s, 0, 14, tx, iy + S(56), C_DIM, meta, px + pw - tx - S(20));
    int bh = S(40), by = py + ph - bh - S(14), bw = (pw - S(52)) / 2;
    vbutton(s, px + S(20), by, bw, bh, "Cancel", A_V_UPNEXT, 0, 0);
    vbutton(s, px + S(32) + bw, by, bw, bh, "Play now", A_V_UPNEXT, 1, 1);
}

static void draw_video_controls(surface_t *s)
{
    vplay_t *v = &G.vp;
    shade(s, 0, S(120), 0, 0xB0);
    int bh = S(176);
    shade(s, H - bh, bh, 1, 0xC8);
    /* top: back, title, options */
    int top = S(22), btn = S(40);
    int backw = text_w(1, 15, "\xE2\x80\xB9  Back") + S(36);
    vbutton(s, S(24), top, backw, btn, "\xE2\x80\xB9  Back", A_V_BACK, 0, 0);
    int optw = text_w(1, 15, "Options") + S(40);
    vbutton(s, W - optw - S(24), top, optw, btn, "Options", A_V_OPTIONS, 0, v->sheet);
    int tx = S(24) + backw + S(20);
    text(s, 1, 22, tx, top + (btn - text_h(1, 22)) / 2, 0xFFFFFFFFu, v->title, W - tx - optw - S(70));

    /* seek strip */
    double dur = G.as.dur > 0 ? G.as.dur : v->dur, pos = G.as.pos;
    if (G.drag == A_V_STRIP && dur > 0)
        pos = G.drag_frac * dur;
    int sx0 = S(120), sx1 = W - S(120), sy = H - S(128);
    char tp[16], td[16];
    fmt_time(tp, sizeof tp, pos);
    fmt_time(td, sizeof td, dur > 0 ? dur : -1);
    text_right(s, 0, 15, sx0 - S(16), sy - text_h(0, 15) / 2, 0xFFFFFFFFu, tp);
    text(s, 0, 15, sx1 + S(16), sy - text_h(0, 15) / 2, 0xFFDDDDDDu, td, 0);
    int bw = sx1 - sx0;
    draw_rrect(s, sx0, sy - S(3), bw, S(6), S(3), 0x60FFFFFFu);
    if (dur > 0 && bw > 0) {
        int fw = (int)(bw * CLAMP(pos / dur, 0.0, 1.0));
        draw_rrect(s, sx0, sy - S(3), MAX(fw, S(6)), S(6), S(3), C_ACCENT);
        draw_circle(s, (float)(sx0 + fw), (float)sy, (float)S(9), 0xFFFFFFFFu);
    }
    hit_add(sx0 - S(10), sy - S(22), bw + S(20), S(44), A_V_STRIP, 0, HIT_CONTENT);

    /* transport */
    int cy = H - S(62), cx = W / 2, st = S(84), bs = S(56);
    int playing = G.as.state == AS_PLAYING || G.as.state == AS_LOADING;
    icon_skip(s, (float)(cx - 2 * st), (float)cy, (float)S(20), -1, 0xFFFFFFFFu);
    hit_add(cx - 2 * st - bs / 2, cy - bs / 2, bs, bs, A_V_PREV, 0, HIT_CONTENT);
    text_center(s, 1, 17, cx - st, cy - text_h(1, 17) / 2, 0xFFFFFFFFu, "\xE2\x88\x92" "10", 0);
    hit_add(cx - st - bs / 2, cy - bs / 2, bs, bs, A_V_REW, 0, HIT_CONTENT);
    draw_circle(s, (float)cx, (float)cy, (float)S(30), C_ACCENT);
    if (playing)
        icon_pause(s, (float)cx, (float)cy, (float)S(22), C_DARK);
    else
        icon_play(s, (float)cx + S(2), (float)cy, (float)S(24), C_DARK);
    hit_add(cx - S(34), cy - S(34), S(68), S(68), A_V_PLAY, 0, HIT_CONTENT);
    text_center(s, 1, 17, cx + st, cy - text_h(1, 17) / 2, 0xFFFFFFFFu, "+30", 0);
    hit_add(cx + st - bs / 2, cy - bs / 2, bs, bs, A_V_FWD, 0, HIT_CONTENT);
    icon_skip(s, (float)(cx + 2 * st), (float)cy, (float)S(20), 1, 0xFFFFFFFFu);
    hit_add(cx + 2 * st - bs / 2, cy - bs / 2, bs, bs, A_V_NEXT, 0, HIT_CONTENT);

    /* left: what is playing; right: audio track, subtitles, volume */
    vinfo_t vi;
    video_get_info(&vi);
    char info[96] = "";
    if (vi.width > 0) {
        int lo = MIN(vi.width, vi.height);
        snprintf(info, sizeof info, "%dp \xC2\xB7 %s%s", lo, vi.codec, vi.hw ? " \xC2\xB7 hardware" : "");
    }
    if (W >= S(1000))
        text(s, 0, 14, S(28), cy - text_h(0, 14) / 2, 0xFFCCCCCCu, info, cx - 2 * st - S(80));
    /* volume: speaker (tap to mute), a slider to drag, the level */
    int rx = W - S(24);
    int vol = G.drag == A_VOLBAR ? (int)(G.drag_frac * 100 + 0.5f) : G.set.volume;
    char vt[16];
    snprintf(vt, sizeof vt, G.set.muted ? "muted" : "%d%%", vol);
    int pw = MAX(text_w(1, 15, "100%"), text_w(1, 15, "muted"));
    rx -= pw;
    text(s, 1, 15, rx, cy - text_h(1, 15) / 2, G.set.muted ? 0xFFFF8A80u : 0xFFFFFFFFu, vt, 0);
    int vbw = W >= S(1100) ? S(150) : S(100);
    int vx0 = rx - S(14) - vbw;
    draw_rrect(s, vx0, cy - S(3), vbw, S(6), S(3), 0x60FFFFFFu);
    int vfw = vbw * vol / 100;
    draw_rrect(s, vx0, cy - S(3), MAX(vfw, S(6)), S(6), S(3), G.set.muted ? 0xA0FFFFFFu : C_ACCENT);
    draw_circle(s, (float)(vx0 + vfw), (float)cy, (float)S(8), 0xFFFFFFFFu);
    hit_add(vx0, cy - S(22), vbw, S(44), A_VOLBAR, 0, HIT_CONTENT); /* exact width: the knob follows the finger */
    int spx = vx0 - S(26);
    icon_speaker(s, (float)spx, (float)cy, (float)S(20), 0xFFFFFFFFu);
    if (G.set.muted)
        text(s, 1, 16, spx + S(12), cy - text_h(1, 16) / 2, 0xFFFF8A80u, "\xC3\x97", 0);
    hit_add(spx - S(22), cy - S(22), S(44), S(44), A_MUTE, 0, HIT_CONTENT);
    rx = spx - S(22);
    if (v->nsubch > 1 && W >= S(900)) {
        char cc[64];
        snprintf(cc, sizeof cc, "CC  %s", v->subch_label[v->subch]);
        int w2 = MIN(text_w(1, 15, cc) + S(32), S(200));
        rx -= w2 + S(10);
        vbutton(s, rx, cy - S(20), w2, S(40), cc, A_V_SUBS, 0, v->subch > 0);
    }
    if (v->tracks.n_audio > 1 && W >= S(900)) {
        const char *al = "Audio";
        for (int k = 0; k < v->tracks.n_audio; k++)
            if (v->tracks.audio_idx[k] == v->tracks.cur_audio)
                al = v->tracks.audio_lang[k];
        int w2 = MIN(text_w(1, 15, al) + S(32), S(180));
        rx -= w2 + S(10);
        vbutton(s, rx, cy - S(20), w2, S(40), al, A_V_ATRACK, 0, 0);
    }
}

/* everything drawn over the picture */
static void draw_video_osd(surface_t *s)
{
    vplay_t *v = &G.vp;
    int paused = G.as.state == AS_PAUSED;
    int ctl = v->controls || paused || v->upnext >= 0;
    draw_subtitles(s, ctl ? H - S(190) : H - S(56));
    if (ctl)
        draw_video_controls(s);
    if (paused && !v->sheet && !G.dialog) {
        int r = S(46);
        draw_circle(s, (float)(W / 2), (float)(H / 2), (float)r, 0x90000000u);
        icon_pause(s, (float)(W / 2), (float)(H / 2), (float)S(30), 0xFFFFFFFFu);
    }
    if (v->bubble[0]) {
        int bw = text_w(1, 22, v->bubble) + S(48), bh = S(58);
        int bx = (W - bw) / 2, by = H / 2 - bh / 2 - (paused ? S(90) : 0);
        draw_rrect(s, bx, by, bw, bh, bh / 2, 0xB0000000u);
        text_center(s, 1, 22, W / 2, by + (bh - text_h(1, 22)) / 2, 0xFFFFFFFFu, v->bubble, bw);
    }
    draw_upnext(s);
    if (v->sheet)
        draw_sheet(s);
    draw_toast(s, 0, W);
    draw_stats(s);
    if (G.dialog)
        draw_dialog(s);
}

/* video layer: the display controller shows and scales the picture; the
 * surface only holds what is drawn over it, on a transparent background, and
 * is redrawn only when that changes */
static struct {
    int valid, was_on;
    long seq; /* the picture the video layer shows */
    char sub[1024];
} VL;

static int render_video_planes(surface_t *s, const vframe_t *f, int dirty)
{
    vplay_t *v = &G.vp;
    char sub[1024];
    sub_now(sub, sizeof sub);
    int paused = G.as.state == AS_PAUSED;
    int osd = v->controls || paused || v->upnext >= 0 || sub[0] || v->bubble[0] || v->sheet || G.dialog ||
              (G.toast[0] && now_ms() <= G.toast_until);
    int redraw = !VL.valid || !gfx_vlayer_active() || (dirty & (DIRTY_FULL | DIRTY_BAR)) || osd != VL.was_on ||
                 strcmp(sub, VL.sub);
    if (redraw) {
        hits_clear(HIT_CONTENT);
        hits_clear(HIT_BAR);
        hits_clear(HIT_DIALOG);
        hit_add(0, 0, W, H, A_V_PICTURE, 0, HIT_CONTENT);
        if (osd || VL.was_on || !VL.valid) {
            int64_t t1 = now_ms();
            draw_clear(s, 0, 0, W, H);
            draw_video_osd(s);
            video_note_step("controls", (double)(now_ms() - t1));
        } else {
            redraw = 0; /* nothing over the picture before or now */
        }
    }
    /* The same picture and nothing new over it: the display shows this
     * already. Sending it once more waits for the next refresh (up to 17 ms at
     * 60 Hz), and the next picture may be due in that time. This is asked for
     * once a second (the position moved on) even with nothing to draw. */
    if (!redraw && VL.valid && gfx_vlayer_active() && f->seq == VL.seq && osd == VL.was_on)
        return 0;
    int dx = (W - f->w) / 2, dy = (H - f->h) / 2;
    int64_t t0 = now_ms();
    if (gfx_vlayer_show(f->vb, f->sx, f->sy, f->sw, f->sh, dx, dy, f->w, f->h, f->bt709, osd) < 0)
        return -1;
    video_note_show((double)(now_ms() - t0));
    video_scanout(f->slot);
    if (redraw) {
        int64_t t1 = now_ms();
        gfx_present(0, 0, W, H); /* to the overlay plane */
        video_note_step("screen copy", (double)(now_ms() - t1));
    }
    VL.valid = 1;
    VL.was_on = osd;
    VL.seq = f->seq;
    str_copy(VL.sub, sizeof VL.sub, sub);
    return 0;
}

/* back to drawing everything on the normal screen */
static void leave_video_planes(void)
{
    if (gfx_vlayer_active()) {
        gfx_vlayer_hide();
        video_scanout(-1);
    }
    VL.valid = 0;
}

void ui_render_video(int dirty)
{
    surface_t *s = gfx_surface();
    if (!s)
        return;
    frame_begin(s);
    audio_get_status(&G.as);
    gfx_unclip(s);

    vframe_t f;
    int have = video_current(&f);
    if (have && f.vb) {
        if (render_video_planes(s, &f, dirty) == 0)
            return;
        LOG("ui: video layer failed, drawing the pictures instead");
        video_set_planes(0);
        have = 0; /* until the next picture is drawn the old way */
    }
    hits_clear(HIT_CONTENT);
    hits_clear(HIT_BAR);
    hits_clear(HIT_DIALOG);
    if (have && f.px && f.w > 0 && f.h > 0) {
        int dx = (W - f.w) / 2, dy = (H - f.h) / 2;
        if (dy > 0) { /* black bars only where the picture is not */
            draw_rect(s, 0, 0, W, dy, 0xFF000000u);
            draw_rect(s, 0, dy + f.h, W, H - dy - f.h, 0xFF000000u);
        }
        if (dx > 0) {
            draw_rect(s, 0, MAX(dy, 0), dx, MIN(f.h, H), 0xFF000000u);
            draw_rect(s, dx + f.w, MAX(dy, 0), W - dx - f.w, MIN(f.h, H), 0xFF000000u);
        }
        draw_pixels(s, f.px, f.w, f.h, f.w, dx, dy);
    } else {
        draw_rect(s, 0, 0, W, H, 0xFF000000u);
        vinfo_t vi;
        video_get_info(&vi);
        const char *msg = vi.failed                    ? "This picture format cannot be decoded"
                          : G.as.state == AS_ERROR     ? "Cannot play this video"
                          : G.as.state == AS_LOADING || G.as.state == AS_PLAYING ? "Loading\xE2\x80\xA6"
                                                                                  : "";
        text_center(s, 0, 20, W / 2, H / 2 - text_h(0, 20) / 2, 0xFFAAAAAAu, msg, W - S(40));
    }
    hit_add(0, 0, W, H, A_V_PICTURE, 0, HIT_CONTENT);
    draw_video_osd(s);
    leave_video_planes();
    gfx_present(0, 0, W, H);
}

#include "droid_ui.h"

void ui_render(int full)
{
    surface_t *s = gfx_surface();
    if (!s)
        return;
    if (droid_on()) {
        droid_render(s, full);
        return;
    }
    frame_begin(s);
    if (live_bt()) { /* show the phone's track info (AVRCP) */
        str_copy(G.as.album, sizeof G.as.album, BT.album);
        G.as.dur = BT.duration_ms / 1000.0;
        G.as.pos = bt_position_ms() / 1000.0;
    }
    int osk = osk_visible();
    if (G.dialog || gfx_vlayer_active() || osk)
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
        draw_stats(s);
    }
    draw_bar(s);
    if (G.dialog)
        draw_dialog(s);
    if (osk)
        draw_osk(s);
    leave_video_planes(); /* after a video */
    if (full) {
        gfx_present(0, 0, W, H);
    } else {
        int y0 = H - S(BAR_H);
        gfx_present(0, y0, W, H - y0);
    }
}

/* ---------------- start-up and shut-down animation ---------------- */

/* 0..1, fast at first and settling */
static float ease_out(float x)
{
    x = CLAMP(x, 0.0f, 1.0f);
    float u = 1.0f - x;
    return 1.0f - u * u * u;
}

/* 0..1 with a small overshoot: the tile pops in */
static float ease_pop(float x)
{
    x = CLAMP(x, 0.0f, 1.0f);
    float u = x - 1.0f;
    return 1.0f + 2.70158f * u * u * u + 1.70158f * u * u;
}

/* The brand tile pops in, the name rises under it, and five equalizer bars
 * move while the player gets ready. On the way out everything fades: into
 * the first screen at start-up, to black before the power goes off. Only the
 * middle of the screen is drawn again for each step. */
void ui_render_splash(int mode, double t, double out)
{
    static int last_mode = -1;
    static double last_t;
    static uint32_t last_bg;
    surface_t *s = gfx_surface();
    if (!s)
        return;
    frame_begin(s);
    gfx_unclip(s);
    int leaving = mode != SPLASH_START;
    int o = (int)(CLAMP(out, 0.0, 1.0) * 256);
    uint32_t end = leaving ? 0xFF000000u : C_BG; /* what the screen fades to */
    uint32_t bg = OPAQUE(mix_rgb(C_BG, end, o));
#define SPLASH_C(c, a) OPAQUE(mix_rgb(mix_rgb(C_BG, (c), (int)((a) * 256)), end, o))
    int bw = MIN(W, S(620)), bh = MIN(H, S(430));
    int bx = (W - bw) / 2, by = (H - bh) / 2;
    int full = mode != last_mode || t < last_t || bg != last_bg;
    last_mode = mode;
    last_t = t;
    last_bg = bg;
    if (full)
        draw_rect(s, 0, 0, W, H, bg);
    else
        draw_rect(s, bx, by, bw, bh, bg);

    float tt = (float)t;
    float in = leaving ? 1.0f : ease_pop(tt / 0.55f); /* the tile's size */
    float seen = leaving ? 1.0f : ease_out(tt / 0.3f);
    float cx = W / 2.0f, cy = H / 2.0f - S(46);
    float beat = 0.5f + 0.5f * sinf(tt * 3.6f);
    /* a soft halo behind the tile, breathing */
    float hs = S(132) * in * (1.12f + 0.10f * beat);
    draw_rrect(s, (int)(cx - hs / 2), (int)(cy - hs / 2), (int)hs, (int)hs, (int)(hs * 0.30f),
               SPLASH_C(C_ACCENT, seen * (0.10f + 0.10f * beat)));
    float ts = S(112) * in;
    if (ts >= 2) {
        draw_rrect(s, (int)(cx - ts / 2), (int)(cy - ts / 2), (int)ts, (int)ts, (int)(ts * 0.28f),
                   SPLASH_C(C_ACCENT, seen));
        icon_play(s, cx + ts * 0.03f, cy, ts * 0.46f, SPLASH_C(C_DARK, seen));
    }
    /* the name rises into place */
    float na = leaving ? 1.0f : ease_out((tt - 0.30f) / 0.45f);
    int ny = (int)(cy + S(84) + (1.0f - na) * S(14));
    if (na > 0)
        text_center(s, 1, 40, W / 2, ny, SPLASH_C(C_TEXT, na), TM_PLAYER_NAME, bw - S(40));
    /* equalizer bars: busy at start-up, coming to rest on the way out */
    float ba = leaving ? 1.0f : ease_out((tt - 0.55f) / 0.4f);
    float amp = leaving ? CLAMP(1.0f - tt / 1.1f, 0.0f, 1.0f) : 1.0f;
    int nb = 5, barw = S(7), gap = S(7), maxh = S(30);
    int x0 = W / 2 - (nb * barw + (nb - 1) * gap) / 2, base = ny + text_h(1, 40) + S(22) + maxh;
    for (int i = 0; ba > 0 && i < nb; i++) {
        float v = 0.5f + 0.5f * sinf(tt * (5.2f + 0.9f * (float)i) + 1.7f * (float)i);
        int hgt = S(5) + (int)((float)(maxh - S(5)) * v * amp);
        draw_rrect(s, x0 + i * (barw + gap), base - hgt, barw, hgt, barw / 2, SPLASH_C(C_ACCENT, ba));
    }
    const char *msg = mode == SPLASH_START     ? "Starting\xE2\x80\xA6"
                      : mode == SPLASH_OFF     ? "Shutting down\xE2\x80\xA6"
                      : mode == SPLASH_RESTART ? "Restarting\xE2\x80\xA6"
                                               : "";
    if (msg[0] && ba > 0)
        text_center(s, 0, 17, W / 2, base + S(18), SPLASH_C(C_DIM, ba), msg, bw - S(40));
    if (mode == SPLASH_OFF)
        text_center(s, 0, 14, W / 2, base + S(18) + text_h(0, 17) + S(6), SPLASH_C(C_FAINT, 1.0f),
                    "Unplug when the screen goes dark", bw - S(40));
#undef SPLASH_C
    if (full)
        gfx_present(0, 0, W, H);
    else
        gfx_present(bx, by, bw, bh);
}

/* Android Auto full screen: only the phone's picture (touch goes to the phone) */
void ui_render_aa(int dirty)
{
    surface_t *s = gfx_surface();
    if (!s)
        return;
    frame_begin(s);
    gfx_unclip(s);
    hits_clear(HIT_CONTENT);
    hits_clear(HIT_BAR);
    hits_clear(HIT_DIALOG);
    vframe_t f;
    int have = video_current(&f);
    if (have && f.vb) {
        if (!VL.valid || !gfx_vlayer_active() || (dirty & DIRTY_FULL)) {
            draw_clear(s, 0, 0, W, H);
            VL.was_on = 0;
        }
        int dx = (W - f.w) / 2, dy = (H - f.h) / 2;
        if (gfx_vlayer_show(f.vb, f.sx, f.sy, f.sw, f.sh, dx, dy, f.w, f.h, f.bt709, 0) == 0) {
            video_scanout(f.slot);
            VL.valid = 1;
            VL.sub[0] = 0;
            return;
        }
        LOG("ui: video layer failed, drawing the pictures instead");
        video_set_planes(0);
        have = 0;
    }
    if (have && f.px && f.w > 0 && f.h > 0) {
        int dx = (W - f.w) / 2, dy = (H - f.h) / 2;
        if (dy > 0) {
            draw_rect(s, 0, 0, W, dy, 0xFF000000u);
            draw_rect(s, 0, dy + f.h, W, H - dy - f.h, 0xFF000000u);
        }
        if (dx > 0) {
            draw_rect(s, 0, MAX(dy, 0), dx, MIN(f.h, H), 0xFF000000u);
            draw_rect(s, dx + f.w, MAX(dy, 0), W - dx - f.w, MIN(f.h, H), 0xFF000000u);
        }
        draw_pixels(s, f.px, f.w, f.h, f.w, dx, dy);
    } else {
        draw_rect(s, 0, 0, W, H, 0xFF000000u);
        vinfo_t vi;
        video_get_info(&vi);
        text_center(s, 1, 22, W / 2, H / 2 - text_h(1, 22), 0xFFDDDDDDu,
                    vi.failed ? "The phone's picture cannot be decoded" : "Starting Android Auto\xE2\x80\xA6", W - S(40));
        text_center(s, 0, 16, W / 2, H / 2 + S(16), 0xFF888888u, "Esc or right-click: back to " TM_PLAYER_NAME,
                    W - S(40));
    }
    leave_video_planes();
    gfx_present(0, 0, W, H);
}

/* ---------------- retro game: full screen ---------------- */

static int GX, GY, GK; /* where the game's picture is and its scale */

/* a sw x sh picture scaled k times at (dx, dy), pixels kept sharp */
static void blit_game(surface_t *s, const uint32_t *src, int sw, int sh, int k, int dx, int dy)
{
    int ow = sw * k;
    for (int y = 0; y < sh; y++) {
        int y0 = dy + y * k;
        if (y0 < 0 || y0 + k > s->h || dx < 0 || dx + ow > s->w)
            continue;
        uint32_t *row = s->px + (size_t)y0 * s->stride + dx;
        const uint32_t *sp = src + (size_t)y * sw;
        for (int x = 0; x < sw; x++) {
            uint32_t c = sp[x];
            for (int i = 0; i < k; i++)
                row[x * k + i] = c;
        }
        for (int i = 1; i < k; i++)
            memcpy(s->px + (size_t)(y0 + i) * s->stride + dx, row, (size_t)ow * 4);
    }
}

static int gpad_hits = 1; /* 0: the controls are only redrawn, their hit areas stay */

/* a round touch button with a label */
static void gpad_button(surface_t *s, int cx, int cy, int r, const char *label, unsigned bit, int down)
{
    draw_circle(s, (float)cx, (float)cy, (float)r, down ? 0xFFFFFFFFu : 0x40FFFFFFu);
    text_center(s, 1, 20, cx, cy - text_h(1, 20) / 2, down ? 0xFF000000u : 0xC0FFFFFFu, label, 0);
    if (gpad_hits)
        hit_add(cx - r, cy - r, 2 * r, 2 * r, A_G_PAD, (int)bit, HIT_CONTENT);
}

static void gpad_pill(surface_t *s, int x, int y, int w, int h, const char *label, int action, int arg, int down)
{
    draw_rrect(s, x, y, w, h, h / 2, down ? 0xFFFFFFFFu : 0x40FFFFFFu);
    text_center(s, 1, 14, x + w / 2, y + (h - text_h(1, 14)) / 2, down ? 0xFF000000u : 0xC0FFFFFFu, label, w - S(8));
    if (gpad_hits)
        hit_add(x, y, w, h, action, arg, HIT_CONTENT);
}

/* on-screen controls beside the picture (touch screens) */
static void draw_game_pad(surface_t *s, int left_w)
{
    unsigned held = G.game_touch | G.game_keys;
    int u = MIN(left_w * 2 / 7, S(70));
    /* D-pad, left */
    int cx = left_w / 2, cy = H * 62 / 100;
    struct {
        int dx, dy;
        unsigned bit;
    } d[4] = { { -1, 0, GB_LEFT }, { 1, 0, GB_RIGHT }, { 0, -1, GB_UP }, { 0, 1, GB_DOWN } };
    draw_rrect(s, cx - u / 2, cy - u * 3 / 2, u, u * 3, S(10), 0x40FFFFFFu);
    draw_rrect(s, cx - u * 3 / 2, cy - u / 2, u * 3, u, S(10), 0x40FFFFFFu);
    for (int i = 0; i < 4; i++) {
        int bx = cx + d[i].dx * u - u / 2, by = cy + d[i].dy * u - u / 2;
        if (held & d[i].bit)
            draw_rrect(s, bx, by, u, u, S(10), 0xFFFFFFFFu);
        float ax = (float)(bx + u / 2), ay = (float)(by + u / 2), a = u * 0.22f;
        uint32_t ac = (held & d[i].bit) ? 0xFF000000u : 0xA0FFFFFFu;
        if (d[i].dx)
            draw_tri(s, ax + d[i].dx * a, ay, ax - d[i].dx * a, ay - a, ax - d[i].dx * a, ay + a, ac);
        else
            draw_tri(s, ax, ay + d[i].dy * a, ax - a, ay - d[i].dy * a, ax + a, ay - d[i].dy * a, ac);
        if (gpad_hits)
            hit_add(bx, by, u, u, A_G_PAD, (int)d[i].bit, HIT_CONTENT);
    }
    /* A and B, right */
    int rx0 = W - left_w, rc = rx0 + left_w / 2, r = MIN(u * 6 / 10, S(42));
    gpad_button(s, rc + r * 9 / 10, cy - r * 6 / 10, r, "A", GB_A, (held & GB_A) != 0);
    gpad_button(s, rc - r * 9 / 10, cy + r * 6 / 10, r, "B", GB_B, (held & GB_B) != 0);
    /* Select and Start, under them */
    int pw = MIN(left_w * 2 / 5, S(96)), ph = S(34), py = H - ph - S(30);
    gpad_pill(s, rc - pw - S(6), py, pw, ph, "SELECT", A_G_PAD, GB_SELECT, (held & GB_SELECT) != 0);
    gpad_pill(s, rc + S(6), py, pw, ph, "START", A_G_PAD, GB_START, (held & GB_START) != 0);
}

static void draw_game_menu(surface_t *s)
{
    draw_rect(s, 0, 0, W, H, 0xA0000000u);
    int pw = MIN(W - S(40), S(440)), bh = S(50), gap = S(12);
    const char *err = game_error();
    int ph = S(110) + GMENU_COUNT * (bh + gap) + (err[0] ? S(40) : 0);
    int px = (W - pw) / 2, py = (H - ph) / 2;
    draw_rrect(s, px, py, pw, ph, S(18), C_PANEL);
    text_center(s, 1, 22, W / 2, py + S(24), C_TEXT, game_title(), pw - S(40));
    text_center(s, 0, 14, W / 2, py + S(58), C_FAINT,
                game_is_native()  ? "Built-in arcade game \xC2\xB7 your best score is kept"
                : game_is_color() ? "Game Boy Color \xC2\xB7 progress is kept when you quit"
                                  : "Game Boy \xC2\xB7 progress is kept when you quit",
                pw - S(40));
    int y = py + S(92);
    if (err[0]) {
        char m[200];
        snprintf(m, sizeof m, "The game stopped: %s", err);
        text_center(s, 0, 15, W / 2, y, C_DANGER, m, pw - S(40));
        y += S(40);
    }
    const char *labels[GMENU_COUNT] = { "Resume", game_is_native() ? "Back to the title screen" : "Restart from the beginning",
                                        "Quit to Retro Games" };
    for (int i = 0; i < GMENU_COUNT; i++) {
        int sel = i == G.game_menu_sel;
        draw_rrect(s, px + S(24), y, pw - S(48), bh, bh / 2, sel ? C_ACCENT : C_ROW_SEL);
        text_center(s, 1, 17, W / 2, y + (bh - text_h(1, 17)) / 2, sel ? C_DARK : C_TEXT, labels[i], pw - S(70));
        hit_add(px + S(24), y, pw - S(48), bh, A_G_MENU, i, HIT_DIALOG);
        y += bh + gap;
    }
}

/* the menu button, and the touch controls or the key help beside (or over) the picture */
static void game_overlay(surface_t *s, int side, int hits)
{
    gpad_hits = hits;
    if (game_is_native()) { /* the picture fills the screen: the controls lie over it */
        gpad_pill(s, W - S(124), S(20), S(104), S(38), "\xE2\x98\xB0  Menu", A_G_OPEN_MENU, 0, 0);
        if (G.touch_mode)
            draw_game_pad(s, MIN(W / 4, S(230)));
    } else if (side >= S(140)) {
        gpad_pill(s, S(20), S(20), S(104), S(38), "\xE2\x98\xB0  Menu", A_G_OPEN_MENU, 0, 0);
        if (G.touch_mode) {
            draw_game_pad(s, side);
        } else {
            int ty = S(80), tw = side - S(40);
            static const char *help[] = { "Arrows", "move", "X / K", "A button", "Z / J", "B button", "Enter",
                                          "Start", "Backspace", "Select", "Esc", "menu" };
            for (size_t i = 0; i + 1 < ARRAY_LEN(help) && ty < H - S(40); i += 2) {
                text(s, 1, 14, S(24), ty, 0xFF8A8A90u, help[i], tw);
                text(s, 0, 14, S(24), ty + S(18), 0xFF5E5E66u, help[i + 1], tw);
                ty += S(46);
            }
            text_wrap(s, 0, 13, W - side + S(20), S(24), 0xFF5E5E66u, game_title(), side - S(40), 3, 0);
        }
    }
    gpad_hits = 1;
}

void ui_render_game(int dirty)
{
    surface_t *s = gfx_surface();
    if (!s)
        return;
    frame_begin(s);
    gfx_unclip(s);
    int gw0, gh0, k;
    game_frame_size(&gw0, &gh0, &k);
    size_t need = (size_t)gw0 * (size_t)gh0;
    if (G.game_px_cap < need) {
        G.game_px = xrealloc(G.game_px, need * 4);
        G.game_px_cap = need;
        G.game_px_ok = 0;
    }
    if (game_take_frame(G.game_px))
        G.game_px_ok = 1;
    if (!k)
        k = MAX(1, MIN(W / gw0, H / gh0));
    int gw = gw0 * k, gh = gh0 * k;
    int dx = (W - gw) / 2, dy = (H - gh) / 2;
    int native = game_is_native();
    int full = (dirty & DIRTY_FULL) || dx != GX || dy != GY || k != GK || G.game_menu;
    if (full) {
        GX = dx;
        GY = dy;
        GK = k;
        leave_video_planes();
        hits_clear(HIT_CONTENT);
        hits_clear(HIT_BAR);
        hits_clear(HIT_DIALOG);
        draw_rect(s, 0, 0, W, H, 0xFF0B0B0Eu);
        if (G.game_px_ok)
            blit_game(s, G.game_px, gw0, gh0, k, dx, dy);
        else
            draw_rect(s, dx, dy, gw, gh, 0xFF000000u);
        hit_add(dx, dy, gw, gh, A_G_PAD, 0, HIT_CONTENT); /* the picture: no button */
        game_overlay(s, dx, 1);
        if (G.game_menu)
            draw_game_menu(s);
        gfx_present(0, 0, W, H);
        return;
    }
    if (G.game_px_ok) {
        blit_game(s, G.game_px, gw0, gh0, k, dx, dy);
        if (native) { /* the controls lie over the picture: draw them again */
            game_overlay(s, dx, 0);
            gfx_present(0, 0, W, H);
        } else {
            gfx_present(dx, dy, gw, gh);
        }
    }
}

/* ---------------- touch screen test (Settings) ---------------- */

static void tt_pill(surface_t *s, int x, int y, int w, int h, const char *label, int action, int arg, int on,
                    int focus)
{
    if (focus)
        draw_rrect(s, x - S(3), y - S(3), w + S(6), h + S(6), (h + S(6)) / 2, C_TEXT);
    draw_rrect(s, x, y, w, h, h / 2, on ? C_ACCENT : C_PANEL2);
    text_center(s, 1, 14, x + w / 2, y + (h - text_h(1, 14)) / 2, on ? C_DARK : C_TEXT, label, w - S(14));
    hit_add(x, y, w, h, action, arg, HIT_CONTENT);
}

static int tt_pill_w(const char *label)
{
    return text_w(1, 14, label) + S(30);
}

/* the driver choice a controller is on now (the trial one while it runs) */
static int tt_current(int i)
{
    const tdev_t *d = &G.tt_dev[i];
    if (G.tt_pending && d->vid == G.tt_pdev.vid && d->pid == G.tt_pdev.pid)
        return G.tt_pchoice;
    int c = touchdrv_choice_of_driver(d->driver);
    if (c == TD_MULTITOUCH && (d->saved == TD_MT_WIN8 || d->saved == TD_MT_EGALAX))
        c = d->saved;
    return c;
}

void ui_render_touchtest(void)
{
    surface_t *s = gfx_surface();
    if (!s)
        return;
    frame_begin(s);
    gfx_unclip(s);
    leave_video_planes();
    hits_clear(HIT_CONTENT);
    hits_clear(HIT_BAR);
    hits_clear(HIT_DIALOG);
    draw_rect(s, 0, 0, W, H, C_BG);
    int64_t now = now_ms();
    char b[320];

    /* header */
    int mx = S(32);
    text(s, 1, 28, mx, S(22), C_TEXT, "Touch screen test", 0);
    text(s, 0, 15, mx, S(22) + text_h(1, 28) + S(2), C_DIM,
         "Touch anywhere: dots show where BSPlayer sees your finger. A keyboard or mouse works here too.", W - S(220));
    int bw = tt_pill_w("\xE2\x80\xB9  Back");
    tt_pill(s, W - mx - bw, S(26), bw, S(40), "\xE2\x80\xB9  Back", A_TT_BACK, 0, 0, 0);

    int top = S(100), bottom = H - S(100);
    int lw = MIN(W * 52 / 100, S(900));
    int x0 = mx, x1 = x0 + lw + S(24), rw = W - mx - x1;

    /* left: USB touch controllers and their drivers */
    int y = top;
    text(s, 1, 17, x0, y, C_TEXT, "USB touch controllers", lw);
    y += text_h(1, 17) + S(8);
    if (!G.tt_ndev) {
        y += text_wrap(s, 0, 15, x0, y, C_DIM,
                       "No USB HID device found. The touch of an HDMI screen needs its own USB cable: from the "
                       "screen's Touch port (not its power-only port) to a USB port of the board. Plug it in and "
                       "wait a few seconds.",
                       lw, 4, 0) + S(12);
    }
    for (int i = 0; i < G.tt_ndev; i++) {
        const tdev_t *d = &G.tt_dev[i];
        int sel = i == G.tt_sel;
        int ch = S(62);
        if (y + ch > bottom - S(140))
            break;
        draw_rrect(s, x0, y, lw, ch, S(12), sel ? C_ROW_SEL : C_PANEL);
        if (sel)
            draw_rrect(s, x0 + S(6), y + S(12), S(4), ch - S(24), S(2), C_ACCENT);
        hit_add(x0, y, lw, ch, A_TT_DEV, i, HIT_CONTENT);
        int tx = x0 + S(20);
        int bx = x0 + lw - S(14);
        if (d->digitizer) {
            int w2 = text_w(1, 12, "TOUCH") + S(16);
            bx -= w2;
            draw_rrect(s, bx, y + S(12), w2, S(22), S(11), C_ACCENT);
            text_center(s, 1, 12, bx + w2 / 2, y + S(12) + (S(22) - text_h(1, 12)) / 2, C_DARK, "TOUCH", 0);
            bx -= S(8);
        }
        snprintf(b, sizeof b, "%s  %04x:%04x", d->name, d->vid, d->pid);
        text(s, 1, 16, tx, y + S(10), C_TEXT, b, bx - tx);
        long ev = 0;
        for (int k = 0; k < G.tt_nin; k++) {
            char nb[20];
            snprintf(nb, sizeof nb, " %s ", G.tt_in[k].node);
            char evs[64];
            snprintf(evs, sizeof evs, " %s ", d->events);
            if (strstr(evs, nb))
                ev += G.tt_in[k].nev;
        }
        snprintf(b, sizeof b, "driver: %s%s \xC2\xB7 %s \xC2\xB7 %ld events%s", d->driver,
                 !strcmp(d->driver, "none") ? " (nothing claimed it)" : "", d->events[0] ? d->events : "no input node",
                 ev, d->saved != TD_AUTO ? " \xC2\xB7 kept choice" : "");
        text(s, 0, 14, tx, y + S(36), !strcmp(d->driver, "none") ? C_DANGER : C_DIM, b, lw - S(34));
        y += ch + S(8);
        if (!sel)
            continue;
        /* the drivers to try */
        int cur = tt_current(i);
        int cx = x0, cy = y + S(4), chh = S(36);
        for (int c = 0; c < TD_COUNT; c++) {
            const char *nm = touchdrv_choice_name(c);
            int w2 = tt_pill_w(nm);
            if (cx + w2 > x0 + lw) {
                cx = x0;
                cy += chh + S(10);
            }
            tt_pill(s, cx, cy, w2, chh, nm, A_TT_CHIP, c, c == cur, c == G.tt_chip);
            cx += w2 + S(10);
        }
        y = cy + chh + S(10);
        snprintf(b, sizeof b, "%s: %s. Enter or a tap tries it.", touchdrv_choice_name(G.tt_chip),
                 touchdrv_choice_help(G.tt_chip));
        text(s, 0, 14, x0, y, C_FAINT, b, lw);
        y += text_h(0, 14) + S(16);
    }

    /* left, below: every input device and what it sends */
    y += S(6);
    if (y < bottom - S(60)) {
        text(s, 1, 17, x0, y, C_TEXT, "Input devices", lw);
        y += text_h(1, 17) + S(6);
        int rh = S(44);
        for (int k = 0; k < G.tt_nin && y + rh <= bottom; k++) {
            const in_devinfo_t *v = &G.tt_in[k];
            int live = v->last_ms && now - v->last_ms < 1200;
            draw_circle(s, (float)(x0 + S(7)), (float)(y + S(11)), (float)S(5),
                        live ? C_ACCENT : v->nev ? C_DIM : C_LINE);
            snprintf(b, sizeof b, "%s  %s  %04x:%04x", v->node, v->label, v->vid, v->pid);
            text(s, 1, 14, x0 + S(20), y + S(2), C_TEXT, b, lw - S(20));
            char en[48], last[120] = "nothing received yet";
            if (v->last_ms)
                snprintf(last, sizeof last, "last %s %d, %.0f s ago",
                         input_event_name(v->last_type, v->last_code, en, sizeof en), v->last_value,
                         (now - v->last_ms) / 1000.0);
            snprintf(b, sizeof b, "%s \xC2\xB7 %ld events \xC2\xB7 %s", v->kind, v->nev, last);
            text(s, 0, 13, x0 + S(20), y + S(22), v->used_touch ? C_ACCENT : C_DIM, b, lw - S(20));
            y += rh;
        }
    }

    /* right: the touch area */
    draw_rrect(s, x1, top, rw, bottom - top, S(16), C_PANEL);
    int ry = top + S(18);
    if (G.tt_have) {
        snprintf(b, sizeof b, "x %d, y %d", G.tt_x, G.tt_y);
        text(s, 1, 22, x1 + S(20), ry, C_TEXT, b, rw - S(40));
        ry += text_h(1, 22) + S(4);
        snprintf(b, sizeof b, "%s %d, %d of 65535 \xC2\xB7 %ld touches", G.tt_from_touch ? "touch" : "pointer",
                 G.tt_rawx, G.tt_rawy, G.tt_touches);
        text(s, 0, 14, x1 + S(20), ry, C_DIM, b, rw - S(40));
    } else {
        text_wrap(s, 0, 16, x1 + rw / 2, top + (bottom - top) / 2 - S(30), C_DIM,
                  "Touch the screen. If no dot appears and no device above counts events, the touch does not reach "
                  "Linux: try another driver on the left.",
                  rw - S(60), 4, 1);
    }
    char ob[80];
    snprintf(ob, sizeof ob, "Orientation: %s", touch_orient_names[CLAMP(G.set.touch_orient, 0, 7)]);
    int ow = tt_pill_w(ob), cw = tt_pill_w("Clear");
    tt_pill(s, x1 + S(20), bottom - S(56), ow, S(38), ob, A_TT_ORIENT, 0, 0, 0);
    tt_pill(s, x1 + S(32) + ow, bottom - S(56), cw, S(38), "Clear", A_TT_CLEAR, 0, 0, 0);

    /* bottom: the trial, the last result, the keys */
    int by = bottom + S(20);
    if (G.tt_pending) {
        int left = (int)((G.tt_pending - now + 999) / 1000);
        snprintf(b, sizeof b, "Trying %s. Keep it? It goes back by itself in %d s.", touchdrv_choice_name(G.tt_pchoice),
                 MAX(left, 0));
        int kw = tt_pill_w("Keep this driver"), gw = tt_pill_w("Go back");
        tt_pill(s, W - mx - kw - gw - S(12), by, kw, S(44), "Keep this driver", A_TT_KEEP, 0, 1, 0);
        tt_pill(s, W - mx - gw, by, gw, S(44), "Go back", A_TT_REVERT, 0, 0, 0);
        text(s, 1, 17, mx, by + (S(44) - text_h(1, 17)) / 2, C_TEXT, b, W - 2 * mx - kw - gw - S(40));
    } else {
        if (G.tt_msg[0])
            text(s, 1, 15, mx, by, G.tt_msg_bad ? C_DANGER : C_TEXT, G.tt_msg, W - 2 * mx);
        text(s, 0, 14, mx, by + S(28), C_FAINT,
             "\xE2\x86\x91\xE2\x86\x93 controller \xC2\xB7 \xE2\x86\x90\xE2\x86\x92 driver \xC2\xB7 Enter try "
             "\xC2\xB7 O orientation \xC2\xB7 C clear \xC2\xB7 Esc back",
             W - 2 * mx);
    }

    /* the touches: a trail, the newest larger, and lines through the last one */
    for (int i = 0; i < G.tt_npts; i++) {
        int k = (G.tt_head - G.tt_npts + i + 128) % 128;
        int newest = i == G.tt_npts - 1;
        draw_circle(s, (float)G.tt_px[k], (float)G.tt_py[k], (float)(newest ? S(10) : S(5)), C_ACCENT);
    }
    if (G.tt_have) {
        draw_rect(s, 0, G.tt_y, W, MAX(1, S(1)), C_ACCENT);
        draw_rect(s, G.tt_x, 0, MAX(1, S(1)), H, C_ACCENT);
    }
    gfx_present(0, 0, W, H);
}
