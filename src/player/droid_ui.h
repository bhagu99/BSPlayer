/* droid_ui.h - the Android layout: every screen in the form of Android 17
 * (Material 3 Expressive). A part of ui.c, which includes it once: it uses
 * ui.c's drawing helpers. What a tap does is in droid_logic.h (main.c).
 *
 * Sizes are in dp, as on Android: a phone is 360 dp wide. The text face and
 * the icons are Android's own free ones (assets/android). */
#include "icons.h"

static float ease_out(float x);

int droid_on(void)
{
    return G.set.layout == LAYOUT_ANDROID;
}

int droid_dp(float v)
{
    return S(v);
}

/* ---------------- colours ----------------
 * Android makes its colours from one: a hue at fixed lightness steps. */
static struct pal {
    uint32_t prim, onprim, pcont, onpcont, scont, onscont, tcont, ontcont, low, cont, high, highest, text, dim, outline,
        line, err, onerr, econt, onecont;
    uint32_t wall[3];
    int key;
} P = { .key = -1 };
static theme_t AT;

static float lin(float c)
{
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static float gam(float c)
{
    c = CLAMP(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - 0.055f;
}

static float hue_rgb(uint32_t c)
{
    float r = lin((c >> 16 & 255) / 255.0f), g = lin((c >> 8 & 255) / 255.0f), b = lin((c & 255) / 255.0f);
    float l = cbrtf(0.4122215f * r + 0.5363325f * g + 0.0514460f * b), m = cbrtf(0.2119035f * r + 0.6806996f * g + 0.1073970f * b),
          s = cbrtf(0.0883025f * r + 0.2817188f * g + 0.6299787f * b);
    return atan2f(0.0259040f * l + 0.7827718f * m - 0.8086758f * s, 1.9779985f * l - 2.4285922f * m + 0.4505937f * s);
}

/* hue (radians), chroma and lightness 0..100 as Android counts it */
static uint32_t tone(float hue, float chroma, float t)
{
    float y = t > 8 ? powf((t + 16) / 116, 3) : t / 903.3f, L_ = cbrtf(y);
    for (;; chroma *= 0.92f) { /* less colour until the screen can show it */
        float a = chroma * cosf(hue), b = chroma * sinf(hue);
        float l = L_ + 0.3963378f * a + 0.2158038f * b, m = L_ - 0.1055613f * a - 0.0638542f * b,
              s = L_ - 0.0894842f * a - 1.2914855f * b;
        l = l * l * l, m = m * m * m, s = s * s * s;
        float R = 4.0767417f * l - 3.3077116f * m + 0.2309699f * s, G_ = -1.2684380f * l + 2.6097574f * m - 0.3413194f * s,
              B = -0.0041961f * l - 0.7034186f * m + 1.7076147f * s;
        if (chroma > 0.002f && (MIN(R, MIN(G_, B)) < -0.002f || MAX(R, MAX(G_, B)) > 1.002f))
            continue;
        return OPAQUE((uint32_t)(gam(R) * 255 + 0.5f) << 16 | (uint32_t)(gam(G_) * 255 + 0.5f) << 8 |
                      (uint32_t)(gam(B) * 255 + 0.5f));
    }
}

static const theme_t *droid_theme(void)
{
    int key = CLAMP(G.theme_idx, 0, nthemes - 1) * 2 + (G.set.light != 0);
    if (P.key == key)
        return &AT;
    P.key = key;
    float h = hue_rgb(themes[key / 2].accent);
    int d = !G.set.light;
    const float n = 0.010f, v = 0.017f, c = 0.125f, c2 = 0.045f;
#define T_(hue, chr, dark, light) tone(hue, chr, d ? dark : light)
    P.prim = T_(h, c, 80, 40), P.onprim = T_(h, c, 20, 100), P.pcont = T_(h, c, 30, 90), P.onpcont = T_(h, c, 90, 10);
    P.scont = T_(h, c2, 30, 90), P.onscont = T_(h, c2, 90, 10);
    P.tcont = T_(h + 1.05f, 0.075f, 30, 90), P.ontcont = T_(h + 1.05f, 0.075f, 90, 10);
    uint32_t bg = T_(h, n, 6, 98);
    P.low = T_(h, n, 10, 96), P.cont = T_(h, n, 12, 94), P.high = T_(h, n, 17, 92), P.highest = T_(h, n, 22, 90);
    P.text = T_(h, n, 90, 10), P.dim = T_(h, v, 80, 30), P.outline = T_(h, v, 60, 50), P.line = T_(h, v, 30, 80);
    P.err = T_(0.45f, 0.17f, 80, 40), P.onerr = T_(0.45f, 0.17f, 20, 100), P.econt = T_(0.45f, 0.17f, 30, 90),
    P.onecont = T_(0.45f, 0.17f, 90, 10);
    P.wall[0] = T_(h, 0.075f, 22, 88), P.wall[1] = T_(h + 0.7f, 0.08f, 36, 78), P.wall[2] = T_(h + 1.3f, 0.06f, 12, 93);
#undef T_
    /* the same colours for the screens all layouts share: videos, games, the splash */
    AT = (theme_t){ "android", "Android", G.set.light, bg, P.low, P.cont, P.high, P.scont, P.line, P.prim, P.text, P.dim,
                    P.outline, P.highest, P.onprim, P.err };
    return &AT;
}

/* ---------------- pieces ---------------- */

static void ic(surface_t *s, uint32_t icon, float cx, float cy, int dp, uint32_t c, int fill)
{
    font_icon(s, font_icons(fill, S(dp)), cx, cy, icon, c);
}

static int mid(int y, int h, int bold, int size)
{
    return y + (h - text_h(bold, size)) / 2;
}

/* a box whose upper and lower corners differ: the rows of a group */
static void card(surface_t *s, int x, int y, int w, int h, int rt, int rb, uint32_t c)
{
    int x0 = s->cx0, y0 = s->cy0, x1 = s->cx1, y1 = s->cy1, m = y + h / 2;
    if (rt == rb) {
        draw_rrect(s, x, y, w, h, rt, c);
        return;
    }
    s->cy1 = MIN(y1, m);
    if (s->cy1 > s->cy0)
        draw_rrect(s, x, y, w, h, rt, c);
    s->cy1 = y1;
    s->cy0 = MAX(y0, m);
    if (s->cy1 > s->cy0)
        draw_rrect(s, x, y, w, h, rb, c);
    s->cx0 = x0, s->cy0 = y0, s->cx1 = x1, s->cy1 = y1;
}

/* rounds the corners of a picture that was just drawn: paints them in the colour around it */
static void round_off(surface_t *s, int x, int y, int w, int h, int r, uint32_t c)
{
    for (int j = 0; j < r; j++) {
        float d = r - j - 0.5f, e = r - sqrtf(MAX((float)r * r - d * d, 0.0f));
        int n = (int)e, a = (int)((e - (float)n) * 255);
        uint32_t part = (uint32_t)a << 24 | (c & 0xFFFFFF);
        for (int k = 0; k < 2; k++) {
            int yy = k ? y + h - 1 - j : y + j;
            draw_rect(s, x, yy, n, 1, c);
            draw_rect(s, x + n, yy, 1, 1, part);
            draw_rect(s, x + w - n, yy, n, 1, c);
            draw_rect(s, x + w - n - 1, yy, 1, 1, part);
        }
    }
}

static int pressed(int action, int arg)
{
    return G.dr.pressed && G.dr.press.action == action && G.dr.press.arg == arg;
}

/* a touch makes a surface a little lighter (or darker) */
static uint32_t lit(uint32_t c, int on)
{
    return on ? OPAQUE(mix_rgb(c & 0xFFFFFF, P.text & 0xFFFFFF, 30)) : c;
}

static void d_switch(surface_t *s, int xr, int cy, int on)
{
    int w = S(52), h = S(32), x = xr - w, y = cy - h / 2;
    if (on) {
        draw_rrect(s, x, y, w, h, h / 2, P.prim);
        draw_circle(s, (float)(x + w - h / 2), (float)cy, (float)S(12), P.onprim);
        ic(s, IC_CHECK, (float)(x + w - h / 2), (float)cy, 16, P.prim, 0);
    } else {
        draw_rrect(s, x, y, w, h, h / 2, P.outline);
        draw_rrect(s, x + S(2), y + S(2), w - S(4), h - S(4), h / 2 - S(2), P.highest);
        draw_circle(s, (float)(x + h / 2), (float)cy, (float)S(8), P.outline);
    }
}

/* Android 17's thick slider: the active part, a handle, the rest */
static void d_slider(surface_t *s, int x, int y, int w, int h, double f, uint32_t icon)
{
    /* one bar; the filled part is never smaller than a circle with the icon in it */
    draw_rrect(s, x, y, w, h, h / 2, P.scont);
    draw_rrect(s, x, y, h + (int)((w - h) * CLAMP(f, 0.0, 1.0) + 0.5), h, h / 2, P.prim);
    if (icon)
        ic(s, icon, (float)(x + h / 2), (float)(y + h / 2), 20, P.onprim, 1);
}

enum { B_FILLED, B_TONAL, B_TEXT, B_DANGER, B_OUTLINE };
static int btn_w(const char *t, int icon)
{
    return text_w(1, 14, t) + S(icon ? 52 : 40);
}
static void btn(surface_t *s, int x, int y, int w, int h, const char *t, uint32_t icon, int style, int action, int arg, int layer)
{
    uint32_t bg = style == B_FILLED ? P.prim : style == B_DANGER ? P.err : P.scont;
    uint32_t fg = style == B_FILLED ? P.onprim : style == B_DANGER ? P.onerr : style == B_TONAL ? P.onscont : P.prim;
    int down = pressed(action, arg);
    if (style == B_OUTLINE) {
        draw_rrect(s, x, y, w, h, h / 2, P.line);
        draw_rrect(s, x + S(1), y + S(1), w - 2 * S(1), h - 2 * S(1), h / 2 - S(1), C_BG);
    } else if (style != B_TEXT)
        draw_rrect(s, x, y, w, h, down ? S(10) : h / 2, lit(bg, down)); /* buttons change their shape when touched */
    int tw = text_w(1, 14, t), iw = icon ? S(t[0] ? 26 : 20) : 0, x0 = x + (w - tw - iw) / 2;
    if (icon)
        ic(s, icon, (float)(x0 + S(10)), (float)(y + h / 2), 20, fg, 1);
    text(s, 1, 14, x0 + iw, mid(y, h, 1, 14), fg, t, w - S(8));
    hit_add(x, y - S(2), w, h + S(4), action, arg, layer);
}

/* a round button with an icon only */
static void ibtn(surface_t *s, int cx, int cy, int dp, uint32_t icon, uint32_t bg, uint32_t fg, int action, int arg, int layer)
{
    int d = S(dp), down = pressed(action, arg);
    if (bg)
        draw_rrect(s, cx - d / 2, cy - d / 2, d, d, down ? d / 4 : d / 2, lit(bg, down));
    else if (down)
        draw_circle(s, (float)cx, (float)cy, d / 2.0f, P.high);
    ic(s, icon, (float)cx, (float)cy, dp >= 56 ? 28 : 24, fg, bg != 0);
    int t = MAX(d, S(48));
    hit_add(cx - t / 2, cy - t / 2, t, t, action, arg, layer);
}

/* a round picture with a letter for a person without one */
static void avatar(surface_t *s, int cx, int cy, int dp, const char *name)
{
    static const float hues[] = { 0.5f, 1.3f, 2.3f, 3.2f, 4.1f, 4.9f, 5.6f };
    unsigned h = 0;
    for (const char *p = name; *p; p++)
        h = h * 31 + (unsigned char)*p;
    float hu = hues[h % ARRAY_LEN(hues)];
    draw_circle(s, (float)cx, (float)cy, S(dp) / 2.0f, tone(hu, 0.09f, G.set.light ? 85 : 35));
    uint32_t fg = tone(hu, 0.09f, G.set.light ? 20 : 90);
    char l[8] = "";
    const char *p = name;
    uint32_t c = utf8_next(&p);
    if (c > 127 || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
        memcpy(l, name, MIN((size_t)(p - name), sizeof l - 1));
        if (c >= 'a' && c <= 'z')
            l[0] = (char)(l[0] - 32);
        text_center(s, 1, dp * 45 / 100, cx, cy - text_h(1, dp * 45 / 100) / 2, fg, l, 0);
    } else
        ic(s, IC_PERSON, (float)cx, (float)cy, dp * 6 / 10, fg, 1);
}

/* ---------------- pages that scroll ---------------- */

static int page_id(void)
{
    if (G.dr.shade)
        return V_COUNT;
    if (G.dr.recents)
        return V_COUNT + 1;
    if (G.dr.drawer)
        return V_COUNT + 2;
    if (G.view == V_SETTINGS)
        return V_COUNT + 3 + G.dr.set_page;
    if (G.view == V_PHONE)
        return V_COUNT + 20 + (G.dr.sheet ? 4 : G.dr.tab);
    if (G.view == V_LIBRARY)
        return V_COUNT + 40 + (G.dr.mu_album[0] ? 3 : G.dr.mu_page);
    if (G.view == V_NOW && G.dr.mu_lyrics)
        return V_COUNT + 44;
    if (G.view == V_MESSAGES)
        return V_COUNT + 30 + (G.dr.newmsg ? 2 : G.dr.thread[0] ? 1 : 0);
    return G.view;
}

int *droid_scroll(void)
{
    return &G.dr.scroll[page_id()];
}

static struct { int top, bot, y, x, w; } pg;

static void pg_begin(surface_t *s, int x, int w, int top, int bot)
{
    pg.top = top;
    pg.bot = bot;
    pg.x = x;
    pg.w = w;
    pg.y = top - *droid_scroll();
    gfx_clip(s, x, top, w, bot - top);
}

static int pg_vis(int h)
{
    return pg.y + h > pg.top && pg.y < pg.bot;
}

static void pg_end(surface_t *s)
{
    int *sc = droid_scroll(), content = pg.y + *sc - pg.top + S(12);
    G.dr.smax = MAX(0, content - (pg.bot - pg.top));
    G.dr.supside = 0;
    if (*sc > G.dr.smax) {
        *sc = G.dr.smax;
        G.dr.again = 1;
    }
    gfx_unclip(s);
}

/* touch areas of a page end where the page is cut off */
static void hit_pg(int x, int y, int w, int h, int action, int arg)
{
    int y0 = MAX(y, pg.top), y1 = MIN(y + h, pg.bot);
    hit_add(x, y0, w, y1 - y0, action, arg, HIT_CONTENT);
}

/* one row of a group */
typedef struct {
    uint32_t icon, ibg, ifg; /* a round icon; ibg 0 = without the circle */
    const uint32_t *img;     /* or a picture of 48 dp */
    const char *person;      /* or a round letter */
    const char *title, *sub, *right;
    int sw;     /* 1 = switch off, 2 = switch on */
    int radio;  /* the same, a round mark at the left */
    int chev, danger, on; /* on = the row that is playing / connected */
    int action, arg;
    uint32_t act2;        /* a second button at the right: its icon */
    int action2;
} it_t;

static void item(surface_t *s, it_t i, int first, int last)
{
    int h = S(i.sub && i.sub[0] ? 68 : 58), gap = S(2), x = pg.x + S(12), w = pg.w - S(24);
    if (!pg_vis(h)) {
        pg.y += h + (last ? 0 : gap);
        return;
    }
    int y = pg.y, big = S(22), small = S(5), down = pressed(i.action, i.arg);
    uint32_t bg = lit(i.on ? P.scont : P.cont, down), fg = i.danger ? P.err : i.on ? P.onscont : P.text;
    card(s, x, y, w, h, first || down ? big : small, last || down ? big : small, bg);
    if (i.action)
        hit_pg(x, y, w, h, i.action, i.arg);
    int tx = x + S(16), xr = x + w - S(16), cy = y + h / 2;
    if (i.img) {
        draw_image(s, i.img, S(44), S(44), tx - S(4), cy - S(22));
        round_off(s, tx - S(4), cy - S(22), S(44), S(44), S(10), bg);
        tx += S(52);
    } else if (i.person) {
        avatar(s, tx + S(18), cy, 40, i.person);
        tx += S(52);
    } else if (i.icon) {
        if (i.ibg) {
            draw_circle(s, (float)(tx + S(18)), (float)cy, (float)S(19), i.ibg);
            ic(s, i.icon, (float)(tx + S(18)), (float)cy, 22, i.ifg, 1);
            tx += S(52);
        } else {
            ic(s, i.icon, (float)(tx + S(12)), (float)cy, 24, i.ifg ? i.ifg : i.on ? P.onscont : P.dim, i.on);
            tx += S(40);
        }
    }
    if (i.radio) {
        ic(s, i.radio == 2 ? IC_RADIO_BUTTON_CHECKED : IC_RADIO_BUTTON_UNCHECKED, (float)(tx + S(12)), (float)cy, 24,
           i.radio == 2 ? P.prim : P.dim, 0);
        tx += S(40);
    }
    if (i.sw) {
        d_switch(s, xr, cy, i.sw == 2);
        xr -= S(64);
    }
    if (i.act2) {
        ic(s, i.act2, (float)(xr - S(12)), (float)cy, 24, i.on ? P.onscont : P.dim, 0);
        hit_pg(xr - S(36), y, S(52), h, i.action2, i.arg);
        xr -= S(40);
    }
    if (i.chev) {
        ic(s, IC_CHEVRON_RIGHT, (float)(xr - S(8)), (float)cy, 20, P.dim, 0);
        xr -= S(26);
    }
    if (i.right && i.right[0]) {
        int rw = MIN(text_w(0, 13, i.right), (xr - tx) * 55 / 100);
        text(s, 0, 13, xr - rw, mid(y, h, 0, 13), i.on ? P.onscont : P.dim, i.right, rw + 1);
        xr -= rw + S(10);
    }
    if (i.sub && i.sub[0]) {
        int th = text_h(0, 16), sh = text_h(0, 13), t0 = y + (h - th - sh - S(1)) / 2;
        text(s, i.on, 16, tx, t0, fg, i.title, xr - tx);
        text(s, 0, 13, tx, t0 + th + S(1), i.on ? P.onscont : P.dim, i.sub, xr - tx);
    } else
        text(s, i.on, 16, tx, mid(y, h, i.on, 16), fg, i.title, xr - tx);
    pg.y += h + (last ? 0 : gap);
}

static void head(surface_t *s, const char *t)
{
    int h = S(42);
    if (pg_vis(h))
        text(s, 1, 14, pg.x + S(24), pg.y + S(18), P.prim, t, pg.w - S(48));
    pg.y += h;
}

static void para(surface_t *s, const char *t, uint32_t c)
{
    int h = pg_vis(S(120)) ? text_wrap(s, 0, 14, pg.x + S(24), pg.y + S(8), c, t, pg.w - S(48), 6, 0) : S(20);
    pg.y += h + S(16);
}

/* an empty page: a large icon and what to do */
static void empty(surface_t *s, uint32_t icon, const char *a, const char *b)
{
    int cx = pg.x + pg.w / 2, y = pg.top + (pg.bot - pg.top) / 2 - S(80);
    draw_rrect(s, cx - S(40), y, S(80), S(80), S(28), P.scont);
    ic(s, icon, (float)cx, (float)(y + S(40)), 40, P.onscont, 1);
    text_center(s, 1, 18, cx, y + S(96), P.text, a, pg.w - S(40));
    text_wrap(s, 0, 14, cx, y + S(126), P.dim, b, pg.w - S(56), 4, 1);
}

/* chips in a row; they go off the right edge like Android's. Returns the next x. */
static int chip(surface_t *s, int x, int y, const char *t, int on, int action, int arg)
{
    int w = text_w(1, 13, t) + S(on ? 46 : 28), h = S(34);
    if (on)
        draw_rrect(s, x, y, w, h, h / 2, P.scont);
    else
        draw_rrect(s, x, y, w, h, S(10), P.cont);
    if (on)
        ic(s, IC_CHECK, (float)(x + S(19)), (float)(y + h / 2), 18, P.onscont, 0);
    text(s, 1, 13, x + S(on ? 32 : 14), mid(y, h, 1, 13), on ? P.onscont : P.dim, t, 0);
    hit_add(x, y - S(4), w, h + S(8), action, arg, HIT_CONTENT);
    return x + w + S(8);
}

/* ---------------- bars ---------------- */

#define D_STATUS S(28) /* height of the status bar */
#define D_NAV S(18)    /* of the gesture bar */

static int d_bottom(void) /* where the content ends */
{
    return osk_visible() ? H - osk_height() : H - D_NAV;
}

static void clock_text(char *o, size_t n, time_t t, int ampm)
{
    struct tm tm;
    localtime_r(&t, &tm);
    int h = tm.tm_hour % 12;
    snprintf(o, n, "%d:%02d%s", h ? h : 12, tm.tm_min, !ampm ? "" : tm.tm_hour < 12 ? " AM" : " PM");
}

/* when something happened, as short as it goes */
static void when(char *o, size_t n, int64_t t)
{
    time_t now = time(NULL), tt = (time_t)t;
    struct tm a, b;
    localtime_r(&now, &a);
    localtime_r(&tt, &b);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday)
        clock_text(o, n, tt, 1);
    else if (now - tt < 6 * 86400 && now > tt)
        strftime(o, n, now - tt < 86400 ? "Yesterday" : "%a", &b);
    else
        strftime(o, n, a.tm_year == b.tm_year ? "%-d %b" : "%-d %b %Y", &b);
}

static void bars(surface_t *s, int x, int cy, int level, uint32_t c)
{
    uint32_t off = 0x50000000u | (c & 0xFFFFFF);
    for (int b = 0; b < 4; b++) {
        int h = S(4 + b * 3);
        draw_rrect(s, x + b * S(4), cy + S(7) - h, S(3), h, S(1), b < level ? c : off);
    }
}

static void d_status(surface_t *s, uint32_t fg)
{
    int cy = D_STATUS / 2 + S(1);
    char t[32];
    clock_text(t, sizeof t, time(NULL), 0);
    int x = S(18) + text(s, 1, 14, S(18), cy - text_h(1, 14) / 2, fg, t, 0) + S(10);
    const ph_call_t *c = phone_front();
    if (c && G.dr.call_small) { /* the way back to the call */
        char d[24] = "Call";
        if (c->since)
            fmt_time(d, sizeof d, (double)((now_ms() - c->since) / 1000));
        int w = text_w(1, 12, d) + S(32);
        draw_rrect(s, x, cy - S(10), w, S(20), S(10), 0xFF1E8E3Eu);
        ic(s, IC_CALL, (float)(x + S(13)), (float)cy, 14, 0xFFFFFFFFu, 1);
        text(s, 1, 12, x + S(23), cy - text_h(1, 12) / 2, 0xFFFFFFFFu, d, 0);
        hit_add(x - S(4), 0, w + S(8), D_STATUS, A_D_CALLVIEW, 0, HIT_CONTENT);
        x += w + S(8);
    }
    if (phone_missed()) {
        ic(s, IC_CALL_MISSED, (float)(x + S(7)), (float)cy, 15, fg, 0);
        x += S(19);
    }
    if (G.phone && phone_unread()) {
        ic(s, IC_CHAT, (float)(x + S(7)), (float)cy, 15, fg, 1);
        x += S(19);
    }
    if (G.as.state == AS_PLAYING || G.as.state == AS_PAUSED)
        ic(s, IC_MUSIC_NOTE, (float)(x + S(7)), (float)cy, 15, fg, 1);
    /* from the right edge: battery, mobile network, Wi-Fi, Bluetooth, silent */
    int r = W - S(16);
    if (G.dr.batt >= 0) {
        int w = S(25), h = S(14), y = cy - h / 2;
        uint32_t full = G.dr.charging ? 0xFF34C759u : G.dr.batt <= 15 ? P.err : fg;
        draw_rrect(s, r - S(2), cy - S(3), S(2), S(6), S(1), 0x60000000u | (fg & 0xFFFFFF));
        r -= S(3);
        draw_rrect(s, r - w, y, w, h, S(4), 0x60000000u | (fg & 0xFFFFFF));
        int x0 = s->cx0, x1 = s->cx1; /* the charge, as a part of the same shape */
        s->cx0 = MAX(s->cx0, r - w);
        s->cx1 = MIN(s->cx1, r - w + w * G.dr.batt / 100);
        if (s->cx1 > s->cx0)
            draw_rrect(s, r - w, y, w, h, S(4), full);
        s->cx0 = x0, s->cx1 = x1;
        snprintf(t, sizeof t, "%d", G.dr.batt);
        text_center(s, 1, 10, r - w / 2, cy - text_h(1, 10) / 2, G.set.light && !G.dr.charging ? 0xFFFFFFFFu : 0xFF101010u, t, 0);
        r -= w + S(7);
    }
    if (G.phone) {
        for (int k = 1; k >= 0; k--) {
            const ph_sim_t *m = &PHN.sim[k];
            if (m->sim != PHSIM_READY || m->radio < 1)
                continue;
            bars(s, r - S(15), cy, m->reg == 1 || m->reg == 5 ? m->level : 0, fg);
            r -= S(21);
            if (k == PHN.use && PHN.data == 3) {
                const char *kn = PHN.data_kind[0] ? PHN.data_kind : "D";
                int w = text_w(1, 11, kn);
                text(s, 1, 11, r - w + S(2), cy - text_h(1, 11) / 2, fg, kn, 0);
                r -= w + S(3);
            }
        }
        if (PHN.there && PHN.sim[0].radio == 0) {
            ic(s, IC_AIRPLANEMODE_ACTIVE, (float)(r - S(8)), (float)cy, 16, fg, 1);
            r -= S(20);
        }
    }
    if (NET.online && !NET.mobile) {
        ic(s, NET.ssid[0] ? IC_WIFI : IC_LAN, (float)(r - S(8)), (float)cy, 16, fg, 0);
        r -= S(20);
    }
    if (G.bt_ok && BT.powered) {
        ic(s, IC_BLUETOOTH, (float)(r - S(7)), (float)cy, 15, fg, 0);
        r -= S(18);
    }
    if (G.set.muted)
        ic(s, IC_VOLUME_OFF, (float)(r - S(7)), (float)cy, 15, fg, 1);
}

static void d_navbar(surface_t *s, uint32_t fg)
{
    draw_rrect(s, W / 2 - S(54), H - S(9), S(108), S(4), S(2), fg);
}

/* the title bar; returns where the page begins. back = an arrow at the left */
static int d_bar(surface_t *s, const char *title, int back)
{
    int y = D_STATUS, h = S(56), x = S(20);
    if (back) {
        ibtn(s, S(30), y + h / 2, 40, IC_ARROW_BACK, P.cont, P.text, A_D_BACK, 0, HIT_CONTENT);
        x = S(62);
    }
    text(s, 1, 22, x, mid(y, h, 1, 22), P.text, title, W - x - S(70));
    return y + h;
}

/* what an app is called and how its icon looks */
static const char *app_name(int v)
{
    switch (v) {
    case V_NOW: return "Player";
    case V_LIBRARY: return "Music";
    case V_GAMES: return "Games";
    case V_YTMUSIC: return "YT Music";
    case V_FOLDERS: return "Files";
    case V_DEVICES: return "Storage";
    case V_NETWORK: return "Internet";
    case V_THEMES: return "Wallpaper";
    default: return view_names[v];
    }
}
static uint32_t app_icon(int v)
{
    static const uint32_t i[V_COUNT] = { IC_HOME,    IC_PLAY_ARROW,  IC_LIBRARY_MUSIC, IC_MOVIE,     IC_SPORTS_ESPORTS,
                                         IC_SMART_DISPLAY, IC_MUSIC_VIDEO, IC_DIRECTIONS_CAR, IC_FOLDER, IC_QUEUE_MUSIC,
                                         IC_PLAYLIST_PLAY, IC_SD_CARD, IC_BLUETOOTH,  IC_WIFI,      IC_EQUALIZER,
                                         IC_PALETTE, IC_SETTINGS,    IC_CALL,          IC_CHAT,      IC_PHOTO_CAMERA,
                                         IC_PHOTO_LIBRARY, IC_MAP };
    return i[CLAMP(v, 0, V_COUNT - 1)];
}
static void app_tile(surface_t *s, int cx, int cy, int dp, int v)
{
    float h = hue_rgb(view_hue[CLAMP(v, 0, V_COUNT - 1)]), c = v == V_SETTINGS || v == V_DEVICES ? 0.03f : 0.15f;
    int d = S(dp), down = pressed(A_D_APP, v);
    draw_rrect(s, cx - d / 2, cy - d / 2, d, d, down ? d / 3 : d / 2, tone(h, c, G.set.light ? 48 : 45));
    ic(s, app_icon(v), (float)cx, (float)cy, dp * 54 / 100, 0xFFFFFFFFu, 1);
    int n = v == V_PHONE ? phone_missed() : v == V_MESSAGES ? phone_unread() : 0;
    if (n) { /* the notification dot */
        draw_circle(s, (float)(cx + d * 36 / 100), (float)(cy - d * 36 / 100), (float)S(7), P.prim);
        char b[8];
        snprintf(b, sizeof b, "%d", MIN(n, 99));
        text_center(s, 1, 9, cx + d * 36 / 100, cy - d * 36 / 100 - text_h(1, 9) / 2, P.onprim, b, 0);
    }
}

/* ---------------- text fields ---------------- */

static void field(surface_t *s, int x, int y, int w, int h, int f, const char *hint, uint32_t icon, uint32_t bg)
{
    const char *t = G.dr.text[f];
    int on = G.dr.field == f, tx = x + S(icon ? 48 : 20);
    draw_rrect(s, x, y, w, h, MIN(h / 2, S(28)), bg);
    if (icon)
        ic(s, icon, (float)(x + S(26)), (float)(y + h / 2), 22, P.dim, 0);
    int room = x + w - tx - S(t[0] ? 48 : 20);
    const char *v = t;
    while (*v && text_w(0, 16, v) > room) /* the end stays in view */
        utf8_next(&v);
    int tw = t[0] ? text(s, 0, 16, tx, mid(y, h, 0, 16), P.text, v, room + S(4)) : 0;
    if (!t[0])
        text(s, 0, 16, tx + S(on ? 4 : 0), mid(y, h, 0, 16), P.dim, hint, room);
    if (on)
        draw_rect(s, tx + tw + S(1), y + h / 2 - S(10), S(2), S(20), P.prim);
    int layer = G.dialog ? HIT_DIALOG : HIT_CONTENT;
    hit_add(x, y, w, h, A_D_FIELD, f, layer);
    if (t[0]) {
        ic(s, IC_CLOSE, (float)(x + w - S(24)), (float)(y + h / 2), 20, P.dim, 0);
        hit_add(x + w - S(48), y, S(48), h, A_D_FIELD_CLEAR, f, layer);
    }
}

/* the search field of the online views and the games: the state is shared with the other layouts */
static void field_search(surface_t *s, int x, int y, int w, int kind, const char *hint)
{
    const char *t = G.search[kind], *v = t;
    int h = S(50), on = G.search_focus[kind], tx = x + S(48), room = w - S(100);
    draw_rrect(s, x, y, w, h, h / 2, P.high);
    ic(s, IC_SEARCH, (float)(x + S(26)), (float)(y + h / 2), 22, P.dim, 0);
    while (*v && text_w(0, 16, v) > room)
        utf8_next(&v);
    int tw = t[0] ? text(s, 0, 16, tx, mid(y, h, 0, 16), P.text, v, room + S(4)) : 0;
    if (!t[0])
        text(s, 0, 16, tx + S(on ? 4 : 0), mid(y, h, 0, 16), P.dim, hint, room);
    if (on)
        draw_rect(s, tx + tw + S(1), y + h / 2 - S(10), S(2), S(20), P.prim);
    hit_add(x, y, w, h, A_SEARCH_BOX, kind, HIT_CONTENT);
    if (t[0]) {
        ibtn(s, x + w - S(26), y + h / 2, 36, IC_SEARCH, P.prim, P.onprim, A_SEARCH, kind, HIT_CONTENT);
    }
}

/* ---------------- wallpaper, blur ---------------- */

static uint32_t *wall;
static int wall_key = -1, wall_w, wall_h;

static void d_wallpaper(surface_t *s)
{
    if (!wall || wall_key != P.key || wall_w != W || wall_h != H) {
        wall = xrealloc(wall, (size_t)W * H * 4);
        wall_key = P.key, wall_w = W, wall_h = H;
        const float bx[4] = { 0.15f, 0.95f, 0.35f, 0.80f }, by[4] = { 0.10f, 0.35f, 0.75f, 1.00f },
                    br[4] = { 0.55f, 0.50f, 0.50f, 0.45f };
        const int bc[4] = { 1, 0, 1, 2 };
        for (int y = 0; y < H; y += 2)
            for (int x = 0; x < W; x += 2) { /* soft clouds of colour; every 2nd point is enough */
                float c[3], sum = 1;
                for (int k = 0; k < 3; k++)
                    c[k] = (float)(P.wall[0] >> (16 - 8 * k) & 255) * (1 - (float)y / (float)H) +
                           (float)(P.wall[2] >> (16 - 8 * k) & 255) * (float)y / (float)H;
                for (int b = 0; b < 4; b++) {
                    float dx = (float)x / (float)W - bx[b], dy = ((float)y / (float)H - by[b]) * 1.5f,
                          q = 1 - (dx * dx + dy * dy) / (br[b] * br[b]);
                    if (q <= 0)
                        continue;
                    q = q * q * 1.6f;
                    for (int k = 0; k < 3; k++)
                        c[k] += q * (float)(P.wall[bc[b]] >> (16 - 8 * k) & 255);
                    sum += q;
                }
                uint32_t v = (uint32_t)(c[0] / sum) << 16 | (uint32_t)(c[1] / sum) << 8 | (uint32_t)(c[2] / sum);
                for (int j = 0; j < 2 && y + j < H; j++)
                    for (int i = 0; i < 2 && x + i < W; i++)
                        wall[(size_t)(y + j) * W + x + i] = v;
            }
    }
    draw_pixels(s, wall, W, H, W, 0, 0);
}

/* what is on the screen becomes a blurred background, as behind Android's shade */
static void d_blur(surface_t *s, uint32_t tint)
{
    int bw = MAX(W / 12, 1), bh = MAX(H / 12, 1);
    static uint32_t *full;
    full = xrealloc(full, (size_t)W * H * 4);
    for (int y = 0; y < H; y++)
        memcpy(full + (size_t)y * W, s->px + (size_t)y * s->stride, (size_t)W * 4);
    uint32_t *sm = image_scale(full, W, H, bw, bh);
    for (int pass = 0; pass < 2; pass++) { /* and a little more, on the small picture */
        uint32_t *o = xmalloc((size_t)bw * bh * 4);
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++) {
                int c[3] = { 0 }, n = 0;
                for (int j = MAX(y - 2, 0); j <= MIN(y + 2, bh - 1); j++)
                    for (int i = MAX(x - 2, 0); i <= MIN(x + 2, bw - 1); i++, n++)
                        for (int k = 0; k < 3; k++)
                            c[k] += (int)(sm[j * bw + i] >> (16 - 8 * k) & 255);
                o[y * bw + x] = (uint32_t)(c[0] / n) << 16 | (uint32_t)(c[1] / n) << 8 | (uint32_t)(c[2] / n);
            }
        free(sm);
        sm = o;
    }
    for (int y = 0; y < H; y++) { /* large again, smoothly */
        int fy = y * (bh - 1) * 256 / MAX(H - 1, 1), y0 = fy >> 8, wy = fy & 255, y1 = MIN(y0 + 1, bh - 1);
        uint32_t *d = s->px + (size_t)y * s->stride;
        for (int x = 0; x < W; x++) {
            int fx = x * (bw - 1) * 256 / MAX(W - 1, 1), x0 = fx >> 8, wx = fx & 255, x1 = MIN(x0 + 1, bw - 1);
            uint32_t a = sm[y0 * bw + x0], b = sm[y0 * bw + x1], c = sm[y1 * bw + x0], e = sm[y1 * bw + x1], v = 0;
            for (int k = 0; k < 24; k += 8) {
                int t = (int)(a >> k & 255) * (256 - wx) + (int)(b >> k & 255) * wx,
                    u = (int)(c >> k & 255) * (256 - wx) + (int)(e >> k & 255) * wx;
                v |= (uint32_t)((t * (256 - wy) + u * wy) >> 16) << k;
            }
            d[x] = v;
        }
    }
    free(sm);
    draw_rect(s, 0, 0, W, H, tint);
}

/* ---------------- media ---------------- */

static const char *player_state(void)
{
    return G.as.state == AS_PLAYING || G.as.state == AS_LOADING ? "1" : "";
}

/* Android's progress line: a wave up to where the song is */
static void d_wave(surface_t *s, int x, int cy, int w, double f, uint32_t on, uint32_t off)
{
    int k = (int)(w * CLAMP(f, 0.0, 1.0));
    float amp = player_state()[0] ? S(3) : 0, len = (float)S(26);
    for (int i = 0; i < k - S(4); i++) {
        float y = (float)cy + amp * sinf((float)i * 2 * (float)M_PI / len) * MIN(1.0f, (float)(k - i) / (float)S(12));
        draw_circle(s, (float)(x + i), y, S(4) / 2.0f, on);
    }
    draw_rrect(s, x + k, cy - S(8), S(4), S(16), S(2), on);
    if (w - k > S(12))
        draw_rrect(s, x + k + S(9), cy - S(2), w - k - S(9), S(4), S(2), off);
}

/* the player in the shade, on the lock screen and on the home screen */
static int media_card(surface_t *s, int x, int y, int w)
{
    if (G.as.state != AS_PLAYING && G.as.state != AS_PAUSED && G.as.state != AS_LOADING)
        return 0;
    int h = S(118), r = S(26);
    draw_rrect(s, x, y, w, h, r, P.pcont);
    hit_add(x, y, w, h, A_D_APP, V_NOW, HIT_CONTENT);
    int a = S(52);
    draw_art(s, x + S(14), y + S(14), a, 0);
    round_off(s, x + S(14), y + S(14), a, a, S(12), P.pcont);
    int tx = x + S(78);
    text(s, 1, 15, tx, y + S(20), P.onpcont, now_title(), x + w - tx - S(70));
    text(s, 0, 13, tx, y + S(41), P.onpcont, now_artist(), x + w - tx - S(70));
    int play = player_state()[0];
    int px = x + w - S(60), py = y + S(14), pr = play ? S(16) : S(26); /* the button changes its shape */
    draw_rrect(s, px, py, S(48), S(52), pr, lit(P.prim, pressed(A_PLAY, 0)));
    ic(s, play ? IC_PAUSE : IC_PLAY_ARROW, (float)(px + S(24)), (float)(py + S(26)), 28, P.onprim, 1);
    hit_add(px - S(6), py - S(6), S(60), S(60), A_PLAY, 0, HIT_CONTENT);
    int cy = y + h - S(26);
    ibtn(s, x + S(30), cy, 36, IC_SKIP_PREVIOUS, 0, P.onpcont, A_PREV, 0, HIT_CONTENT);
    ibtn(s, x + w - S(30), cy, 36, IC_SKIP_NEXT, 0, P.onpcont, A_NEXT, 0, HIT_CONTENT);
    double f = G.as.dur > 0 ? (G.drag == A_SEEKBAR ? G.drag_frac : G.as.pos / G.as.dur) : 0;
    d_wave(s, x + S(56), cy, w - S(112), f, P.prim, OPAQUE(mix_rgb(P.pcont & 0xFFFFFF, P.onpcont & 0xFFFFFF, 50)));
    if (G.as.dur > 0 && !live_bt())
        hit_add(x + S(56), cy - S(18), w - S(112), S(36), A_SEEKBAR, 0, HIT_CONTENT);
    return h;
}

/* tabs at the bottom; returns where they begin */
typedef struct { uint32_t icon; const char *name; int action, arg, on, badge; } tab_t;
static int tabs(surface_t *s, const tab_t *t, int n)
{
    int h = S(64), y = H - D_NAV - h, w = W / n;
    if (osk_visible())
        return d_bottom();
    draw_rect(s, 0, y, W, H - y, P.cont);
    for (int i = 0; i < n; i++) {
        int cx = w * i + w / 2;
        if (t[i].on)
            draw_rrect(s, cx - S(28), y + S(8), S(56), S(30), S(15), P.scont);
        ic(s, t[i].icon, (float)cx, (float)(y + S(23)), 24, t[i].on ? P.onscont : P.dim, t[i].on);
        if (t[i].badge) {
            draw_circle(s, (float)(cx + S(11)), (float)(y + S(14)), (float)S(4), P.err);
        }
        text_center(s, t[i].on, 12, cx, y + S(42), t[i].on ? P.text : P.dim, t[i].name, w - S(4));
        hit_add(w * i, y, w, h, t[i].action, t[i].arg, HIT_CONTENT);
    }
    return y;
}

/* ---------------- home screen, drawer ---------------- */

static void big_date(char *o, size_t n)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(o, n, "%A, %-d %B", &tm);
}

static void home_icon(surface_t *s, int v, int cx, int y, int cw, int dp, int label)
{
    app_tile(s, cx, y + S(dp) / 2, dp, v);
    if (label)
        text_center(s, 0, 12, cx, y + S(dp + 5), P.text, app_name(v), cw - S(4));
    hit_add(cx - cw / 2, y - S(4), cw, S(dp + (label ? 26 : 8)), A_D_APP, v, HIT_CONTENT);
}

static const int apps_phone[] = { V_LIBRARY, V_CAMERA, V_PHOTOS, V_MAP, V_VIDEOS, V_YOUTUBE, V_YTMUSIC, V_GAMES, V_FOLDERS, V_PLAYLISTS, V_EQ, V_BT, V_NETWORK,
                                  V_THEMES, V_DEVICES };
static const int dock_phone[] = { V_PHONE, V_MESSAGES, V_NOW, V_SETTINGS };
static const int dock_other[] = { V_LIBRARY, V_VIDEOS, V_NOW, V_SETTINGS };

static void d_home(surface_t *s)
{
    char t[64];
    d_wallpaper(s);
    int y = D_STATUS + S(10);
    big_date(t, sizeof t);
    text(s, 1, 20, S(24), y, P.text, t, W - S(48));
    y += S(28);
    if (G.dr.batt >= 0) {
        snprintf(t, sizeof t, G.dr.charging ? "Charging \xC2\xB7 %d%%" : "Battery %d%%", G.dr.batt);
        text(s, 0, 14, S(24), y, P.dim, t, W - S(48));
    } else {
        snprintf(t, sizeof t, "%d songs \xC2\xB7 %d videos", G.libn, G.vidn);
        text(s, 0, 14, S(24), y, P.dim, t, W - S(48));
    }
    y += S(28);
    /* from the bottom: search field, dock */
    int sy = H - D_NAV - S(58);
    draw_rrect(s, S(20), sy, W - S(40), S(48), S(24), (P.high & 0xFFFFFF) | 0xE0000000u);
    ic(s, IC_SEARCH, (float)S(46), (float)(sy + S(24)), 22, P.prim, 0);
    text(s, 0, 15, S(68), mid(sy, S(48), 0, 15), P.dim, "Search apps", 0);
    hit_add(S(20), sy, W - S(40), S(48), A_D_DRAWER, 1, HIT_CONTENT);
    int dy = sy - S(68), cols = W > S(560) ? 6 : 4;
    const int *dock = G.phone ? dock_phone : dock_other;
    int cw = (W - S(20)) / cols, dw = (W - S(20)) / 4;
    for (int i = 0; i < 4; i++)
        home_icon(s, dock[i], S(10) + dw * i + dw / 2, dy, dw, 54, 0);
    int mh = media_card(s, S(16), y, W - S(32));
    y += mh ? mh + S(10) : S(6);
    int rows = (dy - S(6) - y) / S(84), n = (int)ARRAY_LEN(apps_phone), k = 0;
    rows = CLAMP(rows, 1, (n + cols - 1) / cols);
    int rh = MIN((dy - S(8) - y) / rows, S(96));
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            while (k < n && (view_hidden(apps_phone[k]) || (!G.phone && apps_phone[k] == V_LIBRARY)))
                k++;
            if (k < n)
                home_icon(s, apps_phone[k++], S(10) + cw * c + cw / 2, y + r * rh, cw, 52, 1);
        }
    G.dr.smax = 0;
}

static int app_cmp(const void *a, const void *b)
{
    return strcasecmp(app_name(*(const int *)a), app_name(*(const int *)b));
}

static void d_drawer(surface_t *s)
{
    int v[V_COUNT], n = 0;
    const char *q = G.dr.text[FD_APPS];
    for (int i = 1; i < V_COUNT; i++)
        if (!view_hidden(i) && (!q[0] || strcasestr(app_name(i), q) || strcasestr(view_names[i], q)))
            v[n++] = i;
    qsort(v, (size_t)n, sizeof *v, app_cmp);
    draw_rect(s, 0, 0, W, H, P.low);
    int y = D_STATUS + S(8), cols = W > S(560) ? 6 : 4, cw = (W - S(20)) / cols;
    field(s, S(16), y, W - S(32), S(50), FD_APPS, "Search apps", IC_SEARCH, P.high);
    pg_begin(s, 0, W, y + S(58), d_bottom());
    pg.y += S(10);
    for (int i = 0; i < n; i++) {
        int x = S(10) + cw * (i % cols) + cw / 2;
        if (pg_vis(S(96)))
            home_icon(s, v[i], x, pg.y, cw, 54, 1);
        if (i % cols == cols - 1 || i == n - 1)
            pg.y += S(94);
    }
    if (!n)
        empty(s, IC_SEARCH, "No app with this name", "Try another word.");
    pg_end(s);
}

/* ---------------- shade: quick settings and notifications ---------------- */

static void qtile(surface_t *s, int x, int y, int w, int id, uint32_t icon, const char *t, const char *sub, int on)
{
    int h = S(62), down = pressed(A_D_TILE, id), r = on || down ? S(20) : h / 2;
    draw_rrect(s, x, y, w, h, r, lit(on ? P.prim : (P.highest & 0xFFFFFF) | 0xC0000000u, down));
    uint32_t fg = on ? P.onprim : P.text;
    if (t) {
        ic(s, icon, (float)(x + S(28)), (float)(y + h / 2), 24, fg, on);
        int tx = x + S(50), th = text_h(1, 14), sh = text_h(0, 12);
        text(s, 1, 14, tx, y + (h - th - sh) / 2, fg, t, x + w - tx - S(8));
        text(s, 0, 12, tx, y + (h - th - sh) / 2 + th, fg, sub, x + w - tx - S(8));
    } else
        ic(s, icon, (float)(x + w / 2), (float)(y + h / 2), 24, fg, on);
    hit_add(x, y, w, h, A_D_TILE, id, HIT_CONTENT);
}

/* a notification; returns its height */
static int notif(surface_t *s, int x, int y, int w, uint32_t icon, const char *app, const char *t, const char *b, int64_t at,
                 int action, int arg)
{
    char d[24] = "", hd[80];
    int h = S(74);
    if (at)
        when(d, sizeof d, at);
    draw_rrect(s, x, y, w, h, S(22), lit(OPAQUE(P.high), pressed(action, arg)));
    draw_circle(s, (float)(x + S(30)), (float)(y + h / 2), (float)S(17), P.pcont);
    ic(s, icon, (float)(x + S(30)), (float)(y + h / 2), 20, P.onpcont, 1);
    snprintf(hd, sizeof hd, "%s%s%s", app, d[0] ? " \xC2\xB7 " : "", d);
    text(s, 0, 11, x + S(58), y + S(9), P.dim, hd, w - S(70));
    text(s, 1, 15, x + S(58), y + S(25), P.text, t, w - S(70));
    text(s, 0, 13, x + S(58), y + S(46), P.dim, b, w - S(70));
    hit_add(x, y, w, h, action, arg, HIT_CONTENT);
    return h;
}

/* the notifications, shared by the shade and the lock screen. Returns the y after them. */
static int notifs(surface_t *s, int x, int y, int w, int bot, int *count)
{
    char b[160];
    int n, shown = 0, gap = S(6);
    const ph_call_t *c = phone_front();
    if (c) {
        y += notif(s, x, y, w, IC_CALL, "Phone", phone_name(c->num), "Ongoing call \xC2\xB7 tap to return", 0, A_D_CALLVIEW, 0) + gap;
        shown++;
    }
    if (phone_missed() && phone_log(0) && y + S(74) <= bot) {
        const ph_log_t *l = NULL;
        for (int i = 0; (l = phone_log(i)) && l->kind != LOG_MISSED;)
            i++;
        if (l) {
            snprintf(b, sizeof b, phone_missed() > 1 ? "%d missed calls" : "Missed call", phone_missed());
            y += notif(s, x, y, w, IC_CALL_MISSED, "Phone", phone_name(l->num), b, l->t, A_D_APP, V_PHONE) + gap;
            shown++;
        }
    }
    const ph_msg_t *m = phone_msgs(&n);
    const ph_thread_t *t = phone_threads(&n);
    for (int i = 0; i < n && y + S(74) <= bot; i++) {
        const ph_msg_t *k = &m[t[i].last];
        if (!t[i].unread || k->t < G.dr.notif_from)
            continue;
        str_copy(b, sizeof b, k->text);
        for (char *p = b; *p; p++)
            if (*p == '\n')
                *p = ' ';
        y += notif(s, x, y, w, IC_CHAT, "Messages", phone_name(k->num), b, k->t, A_D_THREAD, i) + gap;
        shown++;
    }
    *count = shown;
    return y;
}

static void d_shade(surface_t *s)
{
    char t[64];
    int x = S(14), w = W - S(28), y = S(12), g = S(8);
    clock_text(t, sizeof t, time(NULL), 0);
    int cw = text(s, 1, 26, x + S(6), y, P.text, t, 0);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(t, sizeof t, "%a, %-d %b", &tm);
    text(s, 1, 14, x + cw + S(16), y + S(13), P.dim, t, 0);
    const ph_sim_t *m = &PHN.sim[PHN.use];
    char r[80] = "";
    if (G.phone && m->oper[0])
        snprintf(r, sizeof r, "%s%s", m->oper, m->reg == 5 ? " (roaming)" : "");
    else if (G.phone)
        str_copy(r, sizeof r, !PHN.there ? "No phone service" : m->sim == PHSIM_NONE ? "No SIM card" : "No network");
    if (G.dr.batt >= 0)
        snprintf(r + strlen(r), sizeof r - strlen(r), "%s%d%%", r[0] ? " \xC2\xB7 " : "", G.dr.batt);
    text_right(s, 1, 13, x + w - S(6), y + S(13), P.dim, r);
    y += S(48);
    d_slider(s, x, y, w, S(40), (G.set.brightness - GFX_BRIGHT_MIN) / (100.0 - GFX_BRIGHT_MIN), IC_LIGHT_MODE);
    hit_add(x - S(6), y - S(8), w + S(12), S(56), A_D_BRIGHT, 0, HIT_CONTENT);
    y += S(54);
    int half = (w - g) / 2, q = (w - 3 * g) / 4;
    qtile(s, x, y, half, QT_NET, NET.mobile ? IC_NETWORK_CELL : NET.online && !NET.ssid[0] ? IC_LAN : IC_WIFI, "Internet",
          NET.ssid[0] ? NET.ssid : NET.mobile ? "Mobile data" : NET.online ? "Connected" : "Off", NET.online);
    qtile(s, x + half + g, y, half, QT_BT, IC_BLUETOOTH, "Bluetooth", !G.bt_ok ? "Not ready yet" : BT.powered ? "On" : "Off",
          G.bt_ok && BT.powered);
    y += S(62) + g;
    int air = PHN.there && PHN.sim[0].radio == 0;
    qtile(s, x, y, q, QT_SOUND, G.set.muted ? IC_VOLUME_OFF : IC_VOLUME_UP, NULL, NULL, !G.set.muted);
    if (G.phone)
        qtile(s, x + (q + g), y, q, QT_AIR, IC_AIRPLANEMODE_ACTIVE, NULL, NULL, air);
    else
        qtile(s, x + (q + g), y, q, QT_SHUFFLE, IC_SHUFFLE, NULL, NULL, G.set.shuffle);
    qtile(s, x + 2 * (q + g), y, q, QT_LIGHT, IC_DARK_MODE, NULL, NULL, !G.set.light);
    if (G.phone)
        qtile(s, x + 3 * (q + g), y, q, QT_LOCK, IC_LOCK, NULL, NULL, 0);
    else
        qtile(s, x + 3 * (q + g), y, q, QT_EQ, IC_EQUALIZER, NULL, NULL, G.set.eq_on);
    y += S(62) + S(12);
    int mh = media_card(s, x, y, w), n = 0;
    y += mh ? mh + S(8) : 0;
    int foot = H - D_NAV - S(48);
    y = notifs(s, x, y, w, foot - S(6), &n);
    if (!n && !mh)
        text_center(s, 0, 15, W / 2, y + S(30), P.dim, "No notifications", 0);
    /* the foot: clear all, settings, power */
    if (n)
        btn(s, x, foot, btn_w("Clear all", 0), S(40), "Clear all", 0, B_TONAL, A_D_CLEAR, 0, HIT_CONTENT);
    ibtn(s, x + w - S(68), foot + S(20), 40, IC_SETTINGS, P.highest, P.text, A_D_APP, V_SETTINGS, HIT_CONTENT);
    ibtn(s, x + w - S(20), foot + S(20), 40, IC_POWER_SETTINGS_NEW, P.pcont, P.onpcont, A_D_POWER, 0, HIT_CONTENT);
    G.dr.smax = 0;
}

/* ---------------- lock screen ---------------- */

static void d_lock(surface_t *s)
{
    char t[64];
    int n;
    d_wallpaper(s);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    big_date(t, sizeof t);
    text(s, 1, 16, S(24), D_STATUS + S(12), P.text, t, W - S(48));
    if (G.dr.batt >= 0 && G.dr.charging) {
        snprintf(t, sizeof t, "%d%% \xC2\xB7 charging", G.dr.batt);
        text(s, 0, 14, S(24), D_STATUS + S(34), P.dim, t, W - S(48));
    }
    hit_add(0, 0, W, H, A_D_UNLOCK, 0, HIT_CONTENT);
    int y = D_STATUS + S(56), busy = G.as.state == AS_PLAYING || G.as.state == AS_PAUSED || phone_unread() || phone_missed();
    if (busy) {
        clock_text(t, sizeof t, now, 0);
        text(s, 1, 64, S(22), y, P.prim, t, 0);
        y += S(90);
    } else { /* Android's large clock in two lines */
        int h = tm.tm_hour % 12;
        snprintf(t, sizeof t, "%02d", h ? h : 12);
        text_center(s, 1, 132, W / 2, y + S(20), P.prim, t, 0);
        snprintf(t, sizeof t, "%02d", tm.tm_min);
        text_center(s, 1, 132, W / 2, y + S(146), P.prim, t, 0);
    }
    int mh = media_card(s, S(14), y, W - S(28));
    y += mh ? mh + S(8) : 0;
    notifs(s, S(14), y, W - S(28), H - S(90), &n);
    ic(s, IC_LOCK_OPEN, W / 2.0f, (float)(H - S(62)), 20, P.dim, 1);
    text_center(s, 1, 13, W / 2, H - S(46), P.dim, G.phone ? "Tap or swipe up to open" : "Swipe up to open", 0);
    G.dr.smax = 0;
}

/* ---------------- recent apps ---------------- */

static void d_recents(surface_t *s)
{
    d_wallpaper(s);
    draw_rect(s, 0, 0, W, H, (P.low & 0xFFFFFF) | 0xB0000000u);
    int g = S(14), y0 = D_STATUS + S(10), ch = (H - D_NAV - S(56) - y0 - g - 2 * S(30)) / 2, cw = MIN(ch * W / H, W * 46 / 100);
    int x0 = (W - 2 * cw - g) / 2;
    if (!G.dr.nrecent) {
        pg_begin(s, 0, W, D_STATUS, H - D_NAV);
        empty(s, IC_APPS, "No recent apps", "The apps you open appear here.");
        pg_end(s);
        return;
    }
    gfx_clip(s, 0, D_STATUS, W, H - D_NAV - S(56) - D_STATUS);
    for (int i = 0; i < G.dr.nrecent && i < 4; i++) {
        int x = x0 + (i % 2) * (cw + g), y = y0 + (i / 2) * (ch + S(30) + g), v = G.dr.recent[i];
        app_tile(s, x + S(14), y + S(13), 24, v);
        text(s, 1, 13, x + S(32), y + S(4), P.text, app_name(v), cw - S(36));
        uint32_t *sc = G.dr.shot[i] ? image_scale(G.dr.shot[i], W / 2, H / 2, cw, ch) : NULL;
        if (sc)
            draw_pixels(s, sc, cw, ch, cw, x, y + S(30));
        else
            draw_rrect(s, x, y + S(30), cw, ch, S(6), P.cont);
        free(sc);
        hit_add(x, y, cw, ch + S(30), A_D_RECENT, i, HIT_CONTENT);
    }
    gfx_unclip(s);
    int w = btn_w("Clear all", 1);
    btn(s, (W - w) / 2, H - D_NAV - S(48), w, S(40), "Clear all", IC_CLEAR_ALL, B_TONAL, A_D_RECENTS_CLEAR, 0, HIT_CONTENT);
    G.dr.smax = 0;
}

/* ---------------- phone ---------------- */

static void sim_line(char *o, size_t n, int k)
{
    const ph_sim_t *m = &PHN.sim[k];
    str_copy(o, n,
             !PHN.there || m->radio < 0    ? "The phone service is not ready"
             : m->radio == 0               ? "Airplane mode is on"
             : m->sim == PHSIM_NONE        ? "No SIM card"
             : m->sim == PHSIM_PIN         ? "SIM card locked: tap to type the PIN"
             : m->sim == PHSIM_PUK         ? "SIM card blocked"
             : m->reg == 1 || m->reg == 5  ? (m->oper[0] ? m->oper : "Connected")
             : m->reg == 3                 ? "The network refuses this SIM card"
                                           : "Searching for a network\xE2\x80\xA6");
}

static const uint32_t C_CALL = 0xFF1E8E3Eu, C_END = 0xFFD93025u;

static void d_phone_log(surface_t *s, int top, int bot)
{
    char sub[120], w[32], st[100];
    pg_begin(s, 0, W, top, bot);
    const ph_sim_t *m = &PHN.sim[PHN.use];
    if (!PHN.there || m->radio < 1 || m->sim != PHSIM_READY || (m->reg != 1 && m->reg != 5)) {
        sim_line(st, sizeof st, PHN.use);
        item(s, (it_t){ .icon = IC_SIM_CARD, .ibg = P.econt, .ifg = P.onecont, .title = st, .action = A_D_SIM, .arg = 9 }, 1, 1);
        pg.y += S(8);
    }
    /* favourites */
    int nc, star = 0, x = S(16);
    const ph_contact_t *c = phone_contacts(&nc);
    for (int i = 0; i < nc && star < 5; i++)
        if (c[i].star) {
            if (pg_vis(S(92))) {
                avatar(s, x + S(28), pg.y + S(30), 52, c[i].name);
                text_center(s, 0, 12, x + S(28), pg.y + S(61), P.text, c[i].name, S(62));
                hit_pg(x - S(4), pg.y, S(64), S(84), A_D_CONTACT, i);
            }
            x += S(66);
            star++;
        }
    pg.y += star ? S(88) : 0;
    int n = phone_log_count();
    for (int i = 0; i < n && i < 400; i++) {
        const ph_log_t *l = phone_log(i), *pv = phone_log(i - 1), *nx = phone_log(i + 1);
        time_t now = time(NULL), t = (time_t)l->t, tp = pv ? (time_t)pv->t : 0, tn = nx ? (time_t)nx->t : 0;
        struct tm a, b;
        localtime_r(&t, &a);
        localtime_r(&now, &b);
        int today = a.tm_yday == b.tm_yday && a.tm_year == b.tm_year, ptoday = 0, ntoday = 0;
        if (pv)
            localtime_r(&tp, &a), ptoday = a.tm_yday == b.tm_yday && a.tm_year == b.tm_year;
        if (nx)
            localtime_r(&tn, &a), ntoday = a.tm_yday == b.tm_yday && a.tm_year == b.tm_year;
        int first = !pv || ptoday != today, last = !nx || i == 399 || ntoday != today;
        if (first)
            head(s, today ? "Today" : "Older");
        when(w, sizeof w, l->t);
        char len[24] = "";
        if (l->secs)
            snprintf(len, sizeof len, l->secs >= 60 ? " \xC2\xB7 %d min" : " \xC2\xB7 %d s", l->secs >= 60 ? l->secs / 60 : l->secs);
        snprintf(sub, sizeof sub, "%s \xC2\xB7 %s%s", l->kind == LOG_MISSED ? "Missed" : l->kind == LOG_OUT ? "Outgoing" : "Incoming",
                 w, len);
        const char *nm = phone_name(l->num);
        item(s, (it_t){ .person = nm, .title = nm, .sub = sub, .danger = l->kind == LOG_MISSED, .action = A_D_LOG, .arg = i,
                        .act2 = IC_CALL, .action2 = A_D_NUMBER }, first, last);
    }
    if (!n && !star)
        empty(s, IC_CALL, "No calls yet", "The calls you make and get appear here.");
    pg_end(s);
}

static const char *const key_letters[12] = { "", "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ", "", "+", "" };
static const char key_chars[13] = "123456789*0#";

static void keypad(surface_t *s, int x, int y, int w, int kh, uint32_t bg, uint32_t fg, int layer)
{
    int g = S(8), kw = (w - 2 * g) / 3;
    for (int i = 0; i < 12; i++) {
        int kx = x + (i % 3) * (kw + g), ky = y + (i / 3) * (kh + g), down = pressed(A_D_KEY, key_chars[i]);
        char c[2] = { key_chars[i], 0 };
        draw_rrect(s, kx, ky, kw, kh, down ? S(14) : kh / 2, lit(bg, down));
        const char *l = key_letters[i == 9 || i == 11 ? 0 : i];
        int th = text_h(0, 26), lh = l[0] ? text_h(1, 10) : 0;
        text_center(s, 0, 26, kx + kw / 2, ky + (kh - th - lh) / 2 - S(1), fg, c, 0);
        if (l[0])
            text_center(s, 1, 10, kx + kw / 2, ky + (kh - th - lh) / 2 + th - S(3), P.dim, l, 0);
        hit_add(kx - g / 2, ky - g / 2, kw + g, kh + g, A_D_KEY, key_chars[i], layer);
    }
}

/* contacts that fit what is typed on the keypad: the number, or the name as letters on the keys */
static int t9_match(const char *name, const char *num, const char *q)
{
    char d[64];
    int n = 0;
    for (const char *p = num; *p && n < 63; p++)
        if (*p >= '0' && *p <= '9')
            d[n++] = *p;
    d[n] = 0;
    if (strstr(d, q))
        return 1;
    static const char map[27] = "22233344455566677778889999";
    for (const char *p = name; *p; p++) {
        if (p != name && p[-1] != ' ')
            continue;
        int i = 0;
        for (const char *r = p; q[i]; r++) {
            int c = *r | 32;
            if (*r == ' ')
                continue;
            if (c < 'a' || c > 'z' || map[c - 'a'] != q[i])
                break;
            i++;
        }
        if (!q[i])
            return 1;
    }
    return 0;
}

static void d_phone_keys(surface_t *s, int top, int bot)
{
    const char *d = G.dr.dial;
    int kh = S(50), g = S(8), ky = bot - 4 * (kh + g) - S(66), ny = ky - S(54);
    int nc;
    const ph_contact_t *c = phone_contacts(&nc);
    pg_begin(s, 0, W, top, ny - S(2));
    char st[100];
    sim_line(st, sizeof st, PHN.use);
    if (strlen(d) >= 2 && d[0] != '*' && d[0] != '#') {
        int room = (pg.bot - pg.top) / S(70), k = 0, at[6];
        for (int i = 0; i < nc && k < MIN(room, 6); i++)
            if (t9_match(c[i].name, c[i].num, d))
                at[k++] = i;
        for (int i = 0; i < k; i++)
            item(s, (it_t){ .person = c[at[i]].name, .title = c[at[i]].name, .sub = c[at[i]].num, .action = A_D_PICK, .arg = at[i] },
                 !i, i == k - 1);
        if (!k) {
            int w = btn_w("Add to contacts", 1);
            btn(s, (W - w) / 2, pg.y + S(8), w, S(40), "Add to contacts", IC_PERSON_ADD, B_TONAL, A_D_ADDNUM, 0, HIT_CONTENT);
        }
    } else
        text_center(s, 0, 14, W / 2, pg.top + S(16), P.dim, st, W - S(40));
    gfx_unclip(s);
    G.dr.smax = 0;
    int fs = strlen(d) > 16 ? 20 : strlen(d) > 12 ? 26 : 34;
    text_center(s, 0, fs, W / 2, mid(ny, S(54), 0, fs), P.text, d, W - S(40));
    keypad(s, S(24), ky, W - S(48), kh, P.cont, P.text, HIT_CONTENT);
    int cy = bot - S(33), w = S(128);
    int two = PHN.sim[0].sim == PHSIM_READY && PHN.sim[1].sim == PHSIM_READY;
    if (two) { /* which SIM makes the call */
        char b[16];
        snprintf(b, sizeof b, "SIM %d", PHN.use + 1);
        btn(s, S(24), cy - S(20), S(70), S(40), b, 0, B_TONAL, A_D_SIM, !PHN.use, HIT_CONTENT);
    }
    int down = pressed(A_D_DIAL, 0);
    draw_rrect(s, (W - w) / 2, cy - S(27), w, S(54), down ? S(16) : S(27), lit(C_CALL, down));
    ic(s, IC_CALL, (float)(W / 2 - S(24)), (float)cy, 26, 0xFFFFFFFFu, 1);
    text(s, 1, 17, W / 2 - S(4), cy - text_h(1, 17) / 2, 0xFFFFFFFFu, "Call", 0);
    hit_add((W - w) / 2, cy - S(27), w, S(54), A_D_DIAL, 0, HIT_CONTENT);
    if (d[0])
        ibtn(s, W - S(56), cy, 48, IC_BACKSPACE, 0, P.dim, A_D_KEY, 8, HIT_CONTENT);
}

static int contact_fits(const ph_contact_t *c, const char *q)
{
    return !q[0] || strcasestr(c->name, q) || strstr(c->num, q);
}

/* the contact list; also to choose whom a new message goes to */
static void contact_list(surface_t *s, const char *q, int action)
{
    int n, rh = S(60), shown = 0;
    const ph_contact_t *c = phone_contacts(&n);
    char last = 0;
    int cap = strlen(q) ? 200 : n; /* when searching, the first 200 are plenty */
    for (int i = 0; i < n && shown < cap; i++) {
        if (!contact_fits(&c[i], q))
            continue;
        shown++;
        if (pg_vis(rh)) {
            char l = (char)(c[i].name[0] >= 'a' && c[i].name[0] <= 'z' ? c[i].name[0] - 32 : c[i].name[0]);
            if (pressed(action, i))
                draw_rrect(s, S(40), pg.y, W - S(52), rh, S(16), P.high);
            if (l != last && l >= 'A' && l <= 'Z') {
                char b[2] = { l, 0 };
                text_center(s, 1, 16, S(22), mid(pg.y, rh, 1, 16), P.prim, b, 0);
            }
            last = l;
            avatar(s, S(64), pg.y + rh / 2, 40, c[i].name);
            text(s, 0, 16, S(96), pg.y + S(10), P.text, c[i].name, W - S(140));
            text(s, 0, 13, S(96), pg.y + S(32), P.dim, c[i].num, W - S(140));
            if (c[i].star)
                ic(s, IC_STAR, (float)(W - S(28)), (float)(pg.y + rh / 2), 20, P.prim, 1);
            hit_pg(0, pg.y, W, rh, action, i);
        } else if (pg.y > pg.bot + S(200) && q[0])
            break;
        pg.y += rh;
    }
    if (!shown && !q[0])
        empty(s, IC_CONTACTS, "No contacts", "Type a number on the keypad and tap \xE2\x80\x9C" "Add to contacts\xE2\x80\x9D.");
    else if (!shown)
        empty(s, IC_SEARCH, "Nobody found", "Try another name.");
}

static void d_phone(surface_t *s)
{
    if (G.dr.sheet) { /* the page of a number */
        const char *num = G.dr.sheet_num, *nm = phone_name(num);
        int top = d_bar(s, "", 1), nc, ci = -1, w = (W - S(24) - 2 * S(8)) / 3;
        const ph_contact_t *c = phone_contacts(&nc);
        for (int i = 0; i < nc && ci < 0; i++)
            if (phone_same(c[i].num, num) && !strcmp(c[i].name, nm))
                ci = i;
        if (ci >= 0) {
            ibtn(s, W - S(74), top - S(28), 40, IC_STAR, 0, c[ci].star ? P.prim : P.dim, A_D_STAR, ci, HIT_CONTENT);
            if (c[ci].star)
                ic(s, IC_STAR, (float)(W - S(74)), (float)(top - S(28)), 24, P.prim, 1);
            ibtn(s, W - S(30), top - S(28), 40, IC_DELETE, 0, P.dim, A_D_DIALOG, DLG_CONTACT_DELETE, HIT_CONTENT);
        }
        pg_begin(s, 0, W, top, H - D_NAV);
        avatar(s, W / 2, pg.y + S(52), 96, nm);
        text_center(s, 1, 24, W / 2, pg.y + S(112), P.text, nm, W - S(32));
        if (strcmp(nm, num))
            text_center(s, 0, 15, W / 2, pg.y + S(144), P.dim, num, W - S(32));
        pg.y += S(176);
        static const struct { uint32_t i; const char *t; int a; } b[3] = { { IC_CALL, "Call", A_D_DIAL }, { IC_CHAT, "Message", A_D_MESSAGE },
                                                                         { IC_PERSON_ADD, "Save", A_D_ADDNUM } };
        for (int k = 0; k < (ci >= 0 ? 2 : 3); k++) {
            int bw = ci >= 0 ? (W - S(24) - S(8)) / 2 : w;
            int x = S(12) + k * (bw + S(8)), down = pressed(b[k].a, 1);
            draw_rrect(s, x, pg.y, bw, S(64), down ? S(14) : S(24), lit(k ? P.scont : C_CALL, down));
            uint32_t fg = k ? P.onscont : 0xFFFFFFFFu;
            ic(s, b[k].i, (float)(x + bw / 2), (float)(pg.y + S(24)), 24, fg, 1);
            text_center(s, 1, 13, x + bw / 2, pg.y + S(40), fg, b[k].t, bw);
            hit_pg(x, pg.y, bw, S(64), b[k].a, 1);
        }
        pg.y += S(72);
        int shown = 0, all = 0;
        for (int i = 0; phone_log(i) && all < 20; i++)
            all += phone_same(phone_log(i)->num, num);
        for (int i = 0; phone_log(i) && shown < all; i++) {
            const ph_log_t *l = phone_log(i);
            if (!phone_same(l->num, num))
                continue;
            if (!shown++)
                head(s, "Recent calls");
            char t[40];
            when(t, sizeof t, l->t);
            item(s, (it_t){ .icon = l->kind == LOG_MISSED ? IC_CALL_MISSED : l->kind == LOG_OUT ? IC_CALL_MADE : IC_CALL_RECEIVED,
                            .ifg = l->kind == LOG_MISSED ? P.err : P.prim,
                            .title = l->kind == LOG_MISSED ? "Missed call" : l->kind == LOG_OUT ? "Outgoing call" : "Incoming call", .right = t },
                 shown == 1, shown == all);
        }
        pg_end(s);
        return;
    }
    int miss = phone_missed() > 0;
    const tab_t t[3] = { { IC_HISTORY, "Recents", A_D_TAB, 0, G.dr.tab == 0, miss && G.dr.tab }, { IC_DIALPAD, "Keypad", A_D_TAB, 1, G.dr.tab == 1, 0 },
                         { IC_CONTACTS, "Contacts", A_D_TAB, 2, G.dr.tab == 2, 0 } };
    int bot = tabs(s, t, 3);
    if (G.dr.tab == 1) {
        d_phone_keys(s, D_STATUS + S(4), bot);
        return;
    }
    if (G.dr.tab == 0) {
        d_phone_log(s, d_bar(s, "Phone", 0), bot);
        return;
    }
    int y = D_STATUS + S(6);
    field(s, S(16), y, W - S(32), S(50), FD_CONTACT, "Search contacts", IC_SEARCH, P.high);
    pg_begin(s, 0, W, y + S(56), bot);
    contact_list(s, G.dr.text[FD_CONTACT], A_D_CONTACT);
    pg_end(s);
}

/* the screen of a call */
static void d_call(surface_t *s)
{
    const ph_call_t *c = phone_front();
    char t[64], st[64];
    if (!c)
        return;
    int ring = c->state == PH_INCOMING || c->state == PH_WAITING, held = 0;
    for (int i = 0; i < PHN.ncalls; i++)
        held |= PHN.call[i].state == PH_HOLDING && &PHN.call[i] != c;
    d_wallpaper(s);
    draw_rect(s, 0, 0, W, H, (P.low & 0xFFFFFF) | 0x80000000u);
    const char *nm = phone_name(c->num);
    if (c->since)
        fmt_time(t, sizeof t, (double)((now_ms() - c->since) / 1000));
    str_copy(st, sizeof st,
             ring                       ? "Incoming call"
             : c->state == PH_DIALING   ? "Calling\xE2\x80\xA6"
             : c->state == PH_ALERTING  ? "Ringing\xE2\x80\xA6"
             : c->state == PH_HOLDING   ? "On hold"
                                        : t);
    int y = D_STATUS + S(20);
    if (PHN.sim[0].sim == PHSIM_READY && PHN.sim[1].sim == PHSIM_READY) {
        char b[80];
        snprintf(b, sizeof b, "%s \xC2\xB7 SIM %d", st, c->slot + 1);
        str_copy(st, sizeof st, b);
    }
    text_center(s, 1, 15, W / 2, y, P.dim, st, 0);
    text_center(s, 1, 30, W / 2, y + S(24), P.text, nm, W - S(32));
    if (strcmp(nm, c->num))
        text_center(s, 0, 15, W / 2, y + S(64), P.dim, c->num, W - S(32));
    if (ring) {
        avatar(s, W / 2, H / 2 - S(50), 128, nm);
        int by = H - D_NAV - S(108), w = (W - S(56)) / 2;
        for (int k = 0; k < 2; k++) {
            int x = S(20) + k * (w + S(16)), a = k ? A_D_ANSWER : A_D_HANGUP, down = pressed(a, 0);
            draw_rrect(s, x, by, w, S(76), down ? S(20) : S(38), lit(k ? C_CALL : C_END, down));
            ic(s, k ? IC_CALL : IC_CALL_END, (float)(x + w / 2), (float)(by + S(28)), 30, 0xFFFFFFFFu, 1);
            text_center(s, 1, 14, x + w / 2, by + S(48), 0xFFFFFFFFu, k ? "Answer" : "Decline", 0);
            hit_add(x, by, w, S(76), a, 0, HIT_CONTENT);
        }
        return;
    }
    int ey = H - D_NAV - S(78), g = S(10), bw = (W - S(32) - 3 * g) / 4, bh = S(60), by = ey - bh - S(40);
    if (G.dr.call_keys) {
        int kh = S(48), ky = by - S(8) - 4 * (kh + S(8));
        text_center(s, 0, 24, W / 2, ky - S(36), P.text, G.dr.dial, W - S(40));
        keypad(s, S(40), ky, W - S(80), kh, P.high, P.text, HIT_CONTENT);
    } else
        avatar(s, W / 2, (y + S(90) + by) / 2, 120, nm);
    const struct { uint32_t i; const char *n; int on, arg; } b[4] = {
        { IC_DIALPAD, "Keypad", G.dr.call_keys, 0 },
        { PHN.mute ? IC_MIC_OFF : IC_MIC, "Mute", PHN.mute, 1 },
        { PHN.route == PH_BLUETOOTH ? IC_BLUETOOTH : PHN.headset && PHN.route == PH_HEADSET ? IC_HEADPHONES : IC_VOLUME_UP,
          PHN.route == PH_BLUETOOTH ? "Bluetooth" : BT.headset && PHN.route != PH_SPEAKER ? "Phone" : "Speaker",
          PHN.route == PH_SPEAKER || PHN.route == PH_BLUETOOTH, 2 },
        { held ? IC_SWAP_CALLS : c->state == PH_HOLDING ? IC_PLAY_ARROW : IC_PAUSE, held ? "Swap" : "Hold", c->state == PH_HOLDING, 3 },
    };
    for (int k = 0; k < 4; k++) {
        int x = S(16) + k * (bw + g), down = pressed(A_D_CALLBTN, k), on = b[k].on;
        draw_rrect(s, x, by, bw, bh, on || down ? S(18) : bh / 2, lit(on ? P.prim : P.highest, down));
        ic(s, b[k].i, (float)(x + bw / 2), (float)(by + bh / 2), 26, on ? P.onprim : P.text, 1);
        text_center(s, 1, 12, x + bw / 2, by + bh + S(6), P.text, b[k].n, bw);
        hit_add(x - g / 2, by, bw + g, bh + S(24), A_D_CALLBTN, k, HIT_CONTENT);
    }
    int ew = S(160), down = pressed(A_D_HANGUP, 0);
    draw_rrect(s, (W - ew) / 2, ey, ew, S(62), down ? S(18) : S(31), lit(C_END, down));
    ic(s, IC_CALL_END, W / 2.0f, (float)(ey + S(31)), 32, 0xFFFFFFFFu, 1);
    hit_add((W - ew) / 2, ey, ew, S(62), A_D_HANGUP, 0, HIT_CONTENT);
    if (held && PHN.ncalls > 1)
        btn(s, W - S(84), ey + S(11), S(72), S(40), "Merge", 0, B_TONAL, A_D_CALLBTN, 4, HIT_CONTENT);
}

/* ---------------- messages ---------------- */

static void d_thread(surface_t *s)
{
    const char *num = G.dr.thread, *nm = phone_name(num);
    int top = d_bar(s, "", 1), n;
    avatar(s, S(74), top - S(28), 34, nm);
    text(s, 1, 17, S(100), top - S(28) - text_h(1, 17) / 2, P.text, nm, W - S(200));
    hit_add(S(54), D_STATUS, W - S(160), S(56), A_D_SHEET, 0, HIT_CONTENT);
    int real = num[0] == '+' || (num[0] >= '0' && num[0] <= '9');
    if (real)
        ibtn(s, W - S(70), top - S(28), 40, IC_CALL, 0, P.text, A_D_NUMBER, -1, HIT_CONTENT);
    ibtn(s, W - S(28), top - S(28), 40, IC_DELETE, 0, P.dim, A_D_DIALOG, DLG_THREAD_DELETE, HIT_CONTENT);
    /* the line to write on; it grows to three rows */
    int bot = d_bottom(), lh = text_h(0, 16) + S(2), lines = 1;
    const char *d = G.dr.text[FD_DRAFT];
    char wl[40][WRAP_LEN];
    int room = W - S(24) - S(56) - S(36);
    if (real) {
        int k = wrap_lines(0, 16, d, room, wl, 40);
        lines = CLAMP(k, 1, 3);
        int h = S(28) + lines * lh, y = bot - h - S(6), on = G.dr.field == FD_DRAFT, bw = W - S(24) - S(56);
        draw_rrect(s, S(12), y, bw, h, S(24), P.high);
        int tx = S(30), ty = y + (h - lines * lh) / 2, ex = tx;
        for (int i = MAX(0, k - 3); i < k; i++, ty += lh)
            ex = tx + text(s, 0, 16, tx, ty, P.text, wl[i], room + S(8));
        if (!k)
            text(s, 0, 16, tx + S(on ? 4 : 0), ty, P.dim, "Text message", 0);
        if (on)
            draw_rect(s, ex + S(1), (k ? ty - lh : ty), S(2), lh, P.prim);
        hit_add(S(12), y, bw, h, A_D_FIELD, FD_DRAFT, HIT_CONTENT);
        ibtn(s, W - S(36), y + h - S(24), 48, IC_SEND, d[0] ? P.prim : P.high, d[0] ? P.onprim : P.dim, A_D_SEND, 0, HIT_CONTENT);
        bot = y - S(6);
    }
    /* the messages, from the newest at the bottom upwards */
    const ph_msg_t *m = phone_msgs(&n);
    int *sc = droid_scroll(), y = bot - S(4) + *sc, maxw = W * 72 / 100;
    gfx_clip(s, 0, top, W, bot - top);
    int seen = 0, newer = -1;
    for (int i = n - 1; i >= 0; i--) {
        if (!phone_same(m[i].num, num))
            continue;
        static char ln[40][WRAP_LEN];
        int k = wrap_lines(0, 15, m[i].text, maxw - S(28), ln, 40), lh2 = text_h(0, 15) + S(2), h = MAX(k, 1) * lh2 + S(18);
        int w = 0, same = newer >= 0 && m[newer].out == m[i].out && m[newer].t - m[i].t < 300;
        for (int j = 0; j < k; j++)
            w = MAX(w, text_w(0, 15, ln[j]));
        w += S(28);
        char note_[64] = "";
        int last_out = !seen && m[i].out;
        if (m[i].state == MSG_FAILED)
            str_copy(note_, sizeof note_, "Not sent. Tap to try again");
        else if (m[i].state == MSG_SENDING)
            str_copy(note_, sizeof note_, "Sending\xE2\x80\xA6");
        else if (!same || last_out)
            when(note_, sizeof note_, m[i].t);
        if (note_[0]) {
            y -= S(20);
            if (m[i].out)
                text_right(s, 0, 11, W - S(20), y + S(3), m[i].state == MSG_FAILED ? P.err : P.dim, note_);
            else
                text(s, 0, 11, S(20), y + S(3), P.dim, note_, 0);
        }
        y -= h;
        if (y < bot && y + h > top) {
            int x = m[i].out ? W - S(12) - w : S(12);
            uint32_t bg = m[i].state == MSG_FAILED ? P.econt : m[i].out ? P.prim : P.high,
                     fg = m[i].state == MSG_FAILED ? P.onecont : m[i].out ? P.onprim : P.text;
            card(s, x, y, w, h, S(18), same ? S(18) : S(18), bg);
            if (!same) /* the newest of a group points to its side */
                draw_rrect(s, m[i].out ? x + w - S(20) : x, y + h - S(20), S(20), S(20), S(4), bg);
            for (int j = 0; j < k; j++)
                text(s, 0, 15, x + S(14), y + S(9) + j * lh2, fg, ln[j], 0);
            if (m[i].state == MSG_FAILED)
                hit_add(x, MAX(y, top), w, MIN(y + h, bot) - MAX(y, top), A_D_RESEND, i, HIT_CONTENT);
        }
        y -= S(same ? 2 : 4);
        newer = i;
        seen++;
    }
    gfx_unclip(s);
    G.dr.smax = MAX(0, top - (y - *sc) + S(8));
    G.dr.supside = 1;
    if (*sc > G.dr.smax) {
        *sc = G.dr.smax;
        G.dr.again = 1;
    }
    if (!seen)
        text_center(s, 0, 14, W / 2, top + S(30), P.dim, "Write the first message", 0);
}

static void d_messages(surface_t *s)
{
    if (G.dr.newmsg) {
        int top = d_bar(s, "New conversation", 1);
        field(s, S(12), top, W - S(24), S(50), FD_TO, "Type a name or a number", IC_PERSON, P.high);
        const char *q = G.dr.text[FD_TO];
        pg_begin(s, 0, W, top + S(56), d_bottom());
        int digits = 0, other = 0;
        for (const char *p = q; *p; p++)
            (*p >= '0' && *p <= '9') ? digits++ : (*p != '+' && *p != ' ') ? other++ : 0;
        if (digits >= 3 && !other) {
            char t[80];
            snprintf(t, sizeof t, "Send to %s", q);
            item(s, (it_t){ .icon = IC_SEND, .ibg = P.pcont, .ifg = P.onpcont, .title = t, .action = A_D_PICK, .arg = -1 }, 1, 1);
            pg.y += S(6);
        }
        int n;
        phone_contacts(&n);
        if (!(digits >= 3 && !other) || n)
            contact_list(s, q, A_D_PICK);
        pg_end(s);
        return;
    }
    if (G.dr.thread[0]) {
        d_thread(s);
        return;
    }
    int top = d_bar(s, "Messages", 0), n, nm;
    const ph_thread_t *t = phone_threads(&n);
    const ph_msg_t *m = phone_msgs(&nm);
    pg_begin(s, 0, W, top, H - D_NAV);
    for (int i = 0; i < n; i++) {
        const ph_msg_t *k = &m[t[i].last];
        if (!pg_vis(S(68))) { /* skip the work, not the space */
            pg.y += S(70);
            continue;
        }
        char b[200], w[32];
        snprintf(b, sizeof b, "%s%.150s", k->out ? "You: " : "", k->text);
        for (char *p = b; *p; p++)
            if (*p == '\n')
                *p = ' ';
        when(w, sizeof w, k->t);
        const char *who = phone_name(k->num);
        item(s, (it_t){ .person = who, .title = who, .sub = b, .right = w, .on = t[i].unread > 0, .action = A_D_THREAD, .arg = i }, !i,
             i == n - 1);
    }
    if (n)
        pg.y += S(72); /* the last one stays clear of the button */
    else
        empty(s, IC_CHAT, "No messages", "Tap \xE2\x80\x9CStart chat\xE2\x80\x9D to write one.");
    pg_end(s);
    int fw = S(134), fx = W - fw - S(16), fy = H - D_NAV - S(68);
    draw_rrect(s, fx, fy, fw, S(56), S(18), lit(P.pcont, pressed(A_D_NEWMSG, 0)));
    ic(s, IC_CHAT, (float)(fx + S(28)), (float)(fy + S(28)), 24, P.onpcont, 1);
    text(s, 1, 15, fx + S(50), mid(fy, S(56), 1, 15), P.onpcont, "Start chat", 0);
    hit_add(fx, fy, fw, S(56), A_D_NEWMSG, 0, HIT_CONTENT);
}

static void yt_none(surface_t *s, const yt_results_t *r, int kind)
{
    if (G.phone && G.appliance && !yt_installed())
        empty(s, IC_SCHEDULE, "Not ready on this phone yet", "YouTube comes with one of the next updates.");
    else if (!NET.online)
        empty(s, IC_WIFI_OFF, "Not connected", "Connect to a network in Internet.");
    else if (r->busy)
        empty(s, IC_SEARCH, "Searching\xE2\x80\xA6", YT.version[0] ? "" : "The first search takes a little longer.");
    else if (r->error[0])
        empty(s, IC_ERROR, "The search did not work", r->error);
    else if (r->query[0])
        empty(s, IC_SEARCH, "Nothing found", "Try other words.");
    else
        empty(s, kind == YT_MUSIC ? IC_MUSIC_VIDEO : IC_SMART_DISPLAY, kind == YT_MUSIC ? "Find a song" : "Find a video", "Tap the search field and type.");
}

#include "droid_music.h"

static void d_eq(surface_t *s)
{
    int top = d_bar(s, "Equalizer", 1), on = G.set.eq_on, x = S(12), w = W - S(24), bot = H - D_NAV - S(8);
    pg_begin(s, 0, W, top, bot);
    pg.y = top;
    item(s, (it_t){ .title = on ? "Equalizer on" : "Equalizer off", .sw = on ? 2 : 1, .action = A_EQ_TOGGLE }, 1, 1);
    gfx_unclip(s);
    int cy = pg.y + S(12), cx = x + S(2);
    for (int p = 0; p < eq_npresets; p++) { /* the sounds, in as many rows as they need */
        int cw = text_w(1, 13, eq_presets[p].name) + S(p == G.set.eq_preset ? 46 : 28);
        if (cx + cw > x + w) {
            cx = x + S(2);
            cy += S(42);
        }
        cx = chip(s, cx, cy, eq_presets[p].name, p == G.set.eq_preset, A_EQ_PRESET, p);
    }
    cy += S(46);
    draw_rrect(s, x, cy, w, bot - cy, S(24), P.cont);
    int t0 = cy + S(36), th = bot - S(34) - t0, cw = (w - S(12)) / EQ_BANDS;
    G.eq_track_y = t0;
    G.eq_track_h = MAX(th, S(40));
    for (int b = 0; b < EQ_BANDS; b++) {
        int g = G.set.eq_gains[b], cxx = x + S(6) + cw * b + cw / 2, hw = S(12), zy = t0 + th / 2;
        int ky = t0 + (int)((int64_t)th * (EQ_MAX_DB - g) / (2 * EQ_MAX_DB));
        uint32_t c = on ? P.prim : P.outline;
        draw_rrect(s, cxx - hw / 2, t0, hw, th, hw / 2, on ? P.scont : P.highest);
        if (abs(ky - zy) > S(6))
            draw_rrect(s, cxx - hw / 2, MIN(ky, zy), hw, abs(ky - zy), S(4), c);
        draw_rrect(s, cxx - S(11), ky - S(2), S(22), S(5), S(2), c);
        char v[8];
        snprintf(v, sizeof v, g > 0 ? "+%d" : "%d", g);
        text_center(s, 1, 11, cxx, cy + S(12), b == G.eq_band ? P.prim : P.text, v, 0);
        text_center(s, 0, 10, cxx, bot - S(24), P.dim, eq_labels[b], cw);
        hit_add(cxx - cw / 2, t0 - S(14), cw, th + S(28), A_EQ_BAND, b, HIT_CONTENT);
    }
    G.dr.smax = 0;
}

/* ---------------- pictures in a grid: videos, YouTube, games ---------------- */

static void pic_badge(surface_t *s, int xr, int yb, const char *t, uint32_t c)
{
    int w = text_w(1, 11, t) + S(12), h = S(20);
    draw_rrect(s, xr - w - S(6), yb - h - S(6), w, h, S(6), c);
    text_center(s, 1, 11, xr - w / 2 - S(6), yb - h - S(6) + (h - text_h(1, 11)) / 2, 0xFFFFFFFFu, t, 0);
}

static void d_videos(surface_t *s)
{
    int top = d_bar(s, "Videos", 1), n = G.vfn, x = S(12);
    for (int c = 0; c <= G.nchips + 1 && x < W; c++) {
        /* "Continue watching" comes second: the folders may go off the edge */
        int k = c == 0 ? 0 : c == 1 ? G.nchips + 1 : c - 1;
        x = chip(s, x, top + S(2), k == 0 ? "All" : k > G.nchips ? "Continue" : G.chips[k - 1], k == G.vchip, A_V_CHIP, k);
    }
    pg_begin(s, 0, W, top + S(44), H - D_NAV);
    int cols = W > S(560) ? 3 : 2, g = S(10), cw = (W - S(24) - g * (cols - 1)) / cols, th = cw * 9 / 16, rh = th + S(56);
    G.vid_cols = cols;
    for (int i = 0; i < n; i++) {
        int px = S(12) + (i % cols) * (cw + g);
        if (pg_vis(rh)) {
            const track_t *t = G.vidv[G.vf[i]];
            const uint32_t *img = thumb_get(t, cw, th);
            if (img)
                draw_image(s, img, cw, th, px, pg.y);
            else {
                draw_rect(s, px, pg.y, cw, th, P.cont);
                ic(s, IC_MOVIE, (float)(px + cw / 2), (float)(pg.y + th / 2), 36, P.dim, 1);
            }
            double vd = 0, vp = vpos_get(t->path, &vd);
            vd = vd > 0 ? vd : t->duration;
            if (vp > 0 && vd > 0)
                draw_rect(s, px, pg.y + th - S(4), (int)(cw * CLAMP(vp / vd, 0.02, 1.0)), S(4), P.prim);
            round_off(s, px, pg.y, cw, th, S(16), C_BG);
            char d[64];
            if (t->duration > 0) {
                fmt_time(d, sizeof d, t->duration);
                pic_badge(s, px + cw, pg.y + th, d, 0xC0000000u);
            }
            text(s, 1, 14, px + S(2), pg.y + th + S(6), P.text, track_title(t), cw - S(4));
            video_meta(t, d, sizeof d);
            text(s, 0, 12, px + S(2), pg.y + th + S(26), P.dim, d, cw - S(4));
            hit_pg(px, pg.y, cw, rh, A_D_ROW, i);
        }
        if (i % cols == cols - 1 || i == n - 1)
            pg.y += rh;
    }
    if (!n)
        empty(s, IC_MOVIE, G.vchip == G.nchips + 1 ? "Nothing to continue" : "No videos found",
              G.vchip == G.nchips + 1 ? "Videos you stop before the end appear here." : "Copy videos to the phone or a memory card.");
    pg_end(s);
}

static void d_youtube(surface_t *s)
{
    int y = D_STATUS + S(6);
    field_search(s, S(12), y, W - S(24), YT_VIDEO, "Search YouTube");
    pg_begin(s, 0, W, y + S(56), d_bottom());
    yt_lock();
    yt_results_t *r = &YT.res[YT_VIDEO];
    int cols = W > S(560) ? 2 : 1, cw = W / cols, th = cw * 9 / 16, rh = th + S(66);
    G.yt_cols = cols;
    char tb[256], d[16];
    for (int i = 0; i < r->n; i++) {
        int px = (i % cols) * cw;
        if (pg_vis(rh)) {
            const yt_item_t *it = &r->v[i];
            const uint32_t *img = thumb_file(yt_thumb(it->id, tb, sizeof tb), cw, th);
            if (img)
                draw_image(s, img, cw, th, px, pg.y);
            else
                draw_rect(s, px, pg.y, cw, th, P.cont);
            if (it->dur > 0)
                fmt_time(d, sizeof d, it->dur);
            else
                str_copy(d, sizeof d, "LIVE");
            pic_badge(s, px + cw, pg.y + th, d, it->dur > 0 ? 0xC0000000u : 0xE0C02020u);
            avatar(s, px + S(30), pg.y + th + S(30), 36, it->channel);
            text(s, 1, 15, px + S(58), pg.y + th + S(10), P.text, it->title, cw - S(70));
            text(s, 0, 13, px + S(58), pg.y + th + S(32), P.dim, it->channel, cw - S(70));
            hit_pg(px, pg.y, cw, rh, A_D_ROW, i);
        }
        if (i % cols == cols - 1 || i == r->n - 1)
            pg.y += rh;
    }
    if (!r->n)
        yt_none(s, r, YT_VIDEO);
    yt_unlock();
    pg_end(s);
}

static void d_games(surface_t *s)
{
    int y = D_STATUS + S(6), x = S(12), own = 0, dcn = 0, n = G.gfn;
    field_search(s, S(12), y, W - S(24), SEARCH_GAMES, "Search games");
    y += S(60);
    for (int i = 0; i < GL.n; i++) {
        own += GL.v[i].own;
        dcn += GL.v[i].platform == GP_DC;
    }
    for (int c = 0; c < GCHIP_COUNT && x < W; c++) {
        if ((c == GCHIP_OWN && !own) || (c == GCHIP_DC && !dcn))
            continue;
        x = chip(s, x, y, c == GCHIP_GBC ? "Color" : gchip_name(c), c == G.gchip, A_G_CHIP, c);
    }
    pg_begin(s, 0, W, y + S(42), d_bottom());
    int cols = W > S(560) ? 4 : 2, g = S(10), cw = (W - S(24) - g * (cols - 1)) / cols, th = cw * 9 / 10, rh = th + S(54);
    G.game_cols = cols;
    for (int i = 0; i < n; i++) {
        int px = S(12) + (i % cols) * (cw + g);
        if (pg_vis(rh)) {
            const game_t *k = &GL.v[G.gf[i]];
            game_picture(s, k, px, pg.y, cw, th, S(8));
            round_off(s, px, pg.y, cw, th, S(18), C_BG);
            const char *b = k->platform == GP_NATIVE ? "Arcade" : k->platform == GP_DC ? "Dreamcast" : k->platform == GP_GBC ? "Color" : "Game Boy";
            pic_badge(s, px + cw, pg.y + th, b, 0xC0000000u);
            text(s, 1, 14, px + S(2), pg.y + th + S(6), P.text, k->title, cw - S(4));
            text(s, 0, 12, px + S(2), pg.y + th + S(26), P.dim, k->dev && k->dev[0] ? k->dev : k->platform == GP_NATIVE ? "Built in" : "Your file", cw - S(4));
            hit_pg(px, pg.y, cw, rh, A_D_ROW, i);
        }
        if (i % cols == cols - 1 || i == n - 1)
            pg.y += rh;
    }
    if (!games_library_count() && !G.search[SEARCH_GAMES][0] && G.gchip == GCHIP_ALL) {
        gsync_t st;
        games_sync_status(&st);
        pg.y += S(6);
        item(s, (it_t){ .icon = st.running ? IC_CLOSE : IC_DOWNLOAD, .ibg = P.pcont, .ifg = P.onpcont,
                        .title = st.running ? "Downloading games: tap to stop" : "Get 1,300 free Game Boy games", .sub = NET.online ? "From the internet" : "Needs an internet connection",
                        .action = A_G_SYNC }, 1, 1);
    }
    if (!n)
        empty(s, IC_SPORTS_ESPORTS, "No games here", "Try another group or another word.");
    pg_end(s);
}

/* ---------------- files, storage ---------------- */

static void d_files(surface_t *s)
{
    int top = d_bar(s, G.cwd ? path_basename(G.cwd) : "Files", 1), n = G.fen;
    pg_begin(s, 0, W, top, H - D_NAV);
    if (!G.cwd)
        head(s, "Storage");
    for (int i = 0; i < n; i++) {
        fentry_t *e = &G.fe[i];
        int dir = e->kind == FE_DIR || e->kind == FE_VOLUME, on = e->kind == FE_AUDIO && is_active_path(e->path);
        item(s, (it_t){ .icon = e->kind == FE_DIR ? IC_FOLDER : e->kind == FE_VOLUME ? IC_SD_CARD : e->kind == FE_PLAYLIST ? IC_PLAYLIST_PLAY : IC_MUSIC_NOTE,
                        .ibg = dir ? P.scont : P.pcont, .ifg = dir ? P.onscont : P.onpcont, .title = e->name, .chev = dir, .on = on,
                        .action = A_D_ROW, .arg = i }, !i, i == n - 1);
    }
    if (!n)
        empty(s, IC_FOLDER, G.cwd ? "This folder is empty" : "No storage found", "");
    pg_end(s);
}

static const char *bytes_text(char *b, size_t n, int64_t v)
{
    double m = (double)v / 1e6;
    if (m >= 995)
        snprintf(b, n, m < 99500 ? "%.1f GB" : "%.0f GB", m / 1000);
    else
        snprintf(b, n, m < 9.95 && v ? "%.1f MB" : "%.0f MB", m);
    return b;
}
typedef struct { const char *name; int64_t v; uint32_t c; } part_t;
/* a card: what is free, a bar of its parts, and each of them with its size */
static void usage_card(surface_t *s, uint32_t icon, const char *title, int64_t free_, int64_t total, const part_t *p, int n, const char *note)
{
    char a[96], b[32], c[32];
    int x = S(12), w = W - S(24), rows = 0, in = x + S(18), iw = w - S(36);
    for (int i = 0; i < n; i++)
        rows += p[i].v > 0;
    int h = S(118) + rows * S(26) + S(note[0] ? 26 : 4);
    if (pg_vis(h)) {
        int y = pg.y;
        draw_rrect(s, x, y, w, h, S(24), P.cont);
        ic(s, icon, (float)(in + S(12)), (float)(y + S(26)), 24, P.prim, 1);
        text(s, 1, 16, in + S(34), y + S(16), P.text, title, iw - S(34));
        snprintf(a, sizeof a, "%s free", bytes_text(b, sizeof b, free_));
        text(s, 1, 24, in, y + S(44), P.text, a, 0);
        snprintf(a, sizeof a, "%s of %s used", bytes_text(b, sizeof b, MAX(total - free_, 0)), bytes_text(c, sizeof c, total));
        text_right(s, 0, 13, in + iw, y + S(54), P.dim, a);
        int by = y + S(82), bh = S(18);
        draw_rrect(s, in, by, iw, bh, bh / 2, P.highest);
        double at = 0;
        int x0 = s->cx0, x1 = s->cx1, y0 = s->cy0, y1 = s->cy1;
        for (int i = 0; i < n && total > 0; i++) {
            int l = in + (int)(at / (double)total * iw), r;
            at += (double)p[i].v;
            r = MIN(in + (int)(at / (double)total * iw), in + iw);
            if (r <= l)
                continue;
            s->cx0 = MAX(x0, l), s->cx1 = MIN(x1, i < n - 1 ? MAX(r - S(1), l + 1) : r);
            if (s->cx1 > s->cx0)
                draw_rrect(s, in, by, iw, bh, bh / 2, p[i].c);
        }
        s->cx0 = x0, s->cx1 = x1, s->cy0 = y0, s->cy1 = y1;
        y = by + bh + S(10);
        for (int i = 0; i < n; i++) {
            if (p[i].v <= 0)
                continue;
            draw_circle(s, (float)(in + S(6)), (float)(y + S(13)), (float)S(5), p[i].c);
            text(s, 0, 14, in + S(22), mid(y, S(26), 0, 14), P.text, p[i].name, iw - S(110));
            text_right(s, 0, 14, in + iw, mid(y, S(26), 0, 14), P.dim, bytes_text(b, sizeof b, p[i].v));
            y += S(26);
        }
        if (note[0])
            text(s, 0, 13, in, y + S(1), P.dim, note, iw);
    }
    pg.y += h + S(10);
}

/* all memory of the device: disks and working memory */
static void storage_cards(surface_t *s)
{
    static const float hue[] = { 4.6f, 0.45f, 2.5f, 5.5f, 1.45f };
    static const char *const nm[] = { "Music", "Videos", "Photos and pictures", "BSPlayer's own data", "Other files" };
    uint32_t c[ST_KINDS], grey = P.outline;
    for (int i = 0; i < ST_KINDS; i++)
        c[i] = tone(hue[i], 0.13f, G.set.light ? 55 : 72);
    disk_t d[8];
    int n = storage_disks(d, (int)ARRAY_LEN(d));
    for (int i = 0; i < n; i++) {
        part_t p[ST_KINDS + 1];
        int k = 0;
        int64_t rest = d[i].used;
        for (int j = 0; j < ST_KINDS; j++) {
            int64_t v = d[i].ready ? MIN(d[i].kind[j], rest) : 0;
            rest -= v;
            p[k++] = (part_t){ nm[j], v, c[j] };
        }
        p[k++] = (part_t){ d[i].system ? "Android's files" : d[i].ready ? "System and the rest" : "Used", rest + MAX(d[i].total - d[i].used - d[i].free, 0), grey };
        char t[160] = "Storage";
        if (d[i].system)
            str_copy(t, sizeof t, "System partition");
        else
            for (int j = 0; j < MAX_VOLUMES; j++) {
                volume_t v;
                if (!nth_volume(j, &v))
                    break;
                if (!strcmp(v.mnt, d[i].mnt))
                    str_copy(t, sizeof t, v.name);
            }
        usage_card(s, d[i].system ? IC_ANDROID : IC_STORAGE, t, d[i].free, d[i].total, p, k, d[i].ready ? "" : "Counting the files\xE2\x80\xA6");
    }
    ram_t r;
    storage_ram(&r);
    if (r.total > 0) {
        char note[96] = "", b[32], e[32];
        if (r.swap)
            snprintf(note, sizeof note, "Swap: %s of %s used", bytes_text(b, sizeof b, r.swap_used), bytes_text(e, sizeof e, r.swap));
        part_t p[] = { { "BSPlayer", MIN(r.own, r.used), c[0] },
                       { "System and other programs", r.used - MIN(r.own, r.used), grey },
                       { "Cache (can be freed)", r.cache, c[2] } };
        usage_card(s, IC_MEMORY, "Working memory (RAM)", r.free + r.cache, r.total, p, 3, note);
    }
}

static void storage_rows(surface_t *s)
{
    storage_cards(s);
    head(s, "Music and videos on them");
    int n = list_count(V_DEVICES);
    for (int i = 0; i < n; i++) {
        volume_t v;
        char sub[200];
        if (!nth_volume(i, &v))
            break;
        if (v.scanning || v.needs_scan)
            snprintf(sub, sizeof sub, "Looking for music and videos\xE2\x80\xA6 %d", v.ntracks);
        else
            snprintf(sub, sizeof sub, "%d songs \xC2\xB7 %d videos", v.ntracks - v.nvideos, v.nvideos);
        item(s, (it_t){ .icon = IC_SD_CARD, .ibg = P.scont, .ifg = P.onscont, .title = v.name, .sub = sub, .chev = 1, .action = A_D_GRID, .arg = i }, !i,
             i == n - 1);
    }
    if (!n)
        item(s, (it_t){ .icon = IC_SD_CARD, .title = "No storage found" }, 1, 1);
}

/* ---------------- connections ---------------- */

static void d_bt(surface_t *s)
{
    int top = d_bar(s, "Bluetooth", 1);
    pg_begin(s, 0, W, top, H - D_NAV);
    if (!G.bt_ok || !BT.available) {
        empty(s, IC_BLUETOOTH, G.bt_ok ? "Bluetooth is starting\xE2\x80\xA6" : "Bluetooth is not ready yet",
              G.phone ? "Its service has not started. Switch the phone off and on." : "This device has no Bluetooth.");
        pg_end(s);
        return;
    }
    item(s, (it_t){ .title = "Use Bluetooth", .sw = BT.powered ? 2 : 1, .action = A_BT_POWER }, 1, 1);
    pg.y += S(10);
    item(s, (it_t){ .icon = IC_ADD, .ibg = P.pcont, .ifg = P.onpcont, .title = BT.discovering ? "Searching\xE2\x80\xA6" : "Pair new device", .action = A_BT_SCAN }, 1, 0);
    item(s, (it_t){ .icon = IC_VISIBILITY, .title = "Visible to other devices", .sw = BT.discoverable ? 2 : 1, .action = A_BT_VISIBLE }, 0, 1);
    for (int pass = 0; pass < 2; pass++) { /* known ones, then those found */
        int n = 0, k = 0;
        for (int i = 0; i < G.bt_n; i++)
            n += (BT.dev[G.bt_order[i]].paired || BT.dev[G.bt_order[i]].connected) == !pass;
        if (n)
            head(s, pass ? "Available devices" : "Saved devices");
        for (int i = 0; i < G.bt_n; i++) {
            const bt_dev_t *d = &BT.dev[G.bt_order[i]];
            if ((d->paired || d->connected) == pass)
                continue;
            item(s, (it_t){ .icon = d->audio_sink ? IC_HEADPHONES : IC_MOBILE_OFF, .ibg = P.scont, .ifg = P.onscont, .title = d->name[0] ? d->name : d->addr,
                            .sub = d->busy ? "Working\xE2\x80\xA6" : d->connected ? "Connected" : d->paired ? "Saved" : bt_kind(d), .on = d->connected,
                            .action = A_D_ROW, .arg = i, .act2 = pass ? 0 : IC_DELETE, .action2 = A_BT_FORGET }, !k, k == n - 1);
            k++;
        }
    }
    pg_end(s);
}

static void d_network(surface_t *s)
{
    int top = d_bar(s, "Internet", 1);
    pg_begin(s, 0, W, top, H - D_NAV);
    if (G.phone) {
        char t[100];
        sim_line(t, sizeof t, PHN.use);
        item(s, (it_t){ .icon = IC_NETWORK_CELL, .ibg = P.scont, .ifg = P.onscont, .title = "Mobile network", .sub = t, .action = A_D_SIM, .arg = 9 }, 1, 0);
        char u[160], a[100];
        str_copy(u, sizeof u, !G.set.data_on ? "Off" : PHN.data == 3 ? "Connected" : PHN.data == 2 ? "Connecting\xE2\x80\xA6" : PHN.data_why[0] ? PHN.data_why : "Waiting");
        if (PHN.data == 3) {
            long long v[2] = { 0, 0 };
            static const char *const way[2] = { "rx", "tx" };
            for (int i = 0; i < 2; i++)
                for (int k = 0; k < 2; k++) {
                    char p[80], b[32];
                    snprintf(p, sizeof p, "/sys/class/net/rmnet%d/statistics/%s_bytes", k, way[i]);
                    v[i] += read_small_file(p, b, sizeof b) > 0 ? atoll(b) : 0;
                }
            snprintf(u, sizeof u, "Connected%s%s \xC2\xB7 %.1f MB since the start", PHN.data_kind[0] ? " \xC2\xB7 " : "", PHN.data_kind, (double)(v[0] + v[1]) / 1e6);
        }
        item(s, (it_t){ .icon = IC_LANGUAGE, .title = "Mobile data", .sub = u, .sw = G.set.data_on ? 2 : 1, .action = A_D_OPT, .arg = OPT_DATA }, 0, 0);
        item(s, (it_t){ .icon = IC_MAP, .title = "Mobile data when roaming", .sub = "Foreign networks can be expensive", .sw = G.set.data_roam ? 2 : 1, .action = A_D_OPT, .arg = OPT_ROAM }, 0, 0);
        if (G.set.apn[0])
            snprintf(a, sizeof a, "%.*s", (int)strcspn(G.set.apn, " "), G.set.apn);
        else
            snprintf(a, sizeof a, "Automatic%s%.64s%s", PHN.data_apn[0] ? " (" : "", PHN.data_apn, PHN.data_apn[0] ? ")" : "");
        item(s, (it_t){ .icon = IC_SETTINGS, .title = "Access point", .sub = a, .action = A_D_OPT, .arg = OPT_APN }, 0, 1);
        pg.y += S(8);
        item(s, (it_t){ .icon = G.wifi_off ? IC_WIFI_OFF : IC_WIFI, .title = "Wi-Fi", .sw = G.wifi_off ? 1 : 2, .action = A_D_OPT, .arg = OPT_WIFI }, 1, 1);
        pg.y += S(8);
    }
    int n = 0;
    for (int i = 0; i < NET.nifs; i++)
        n += !NET.ifs[i].mobile && (!NET.ifs[i].wifi || NET.ifs[i].ip[0]);
    for (int i = 0, k = 0; i < NET.nifs; i++) {
        const net_if_t *f = &NET.ifs[i];
        if (f->mobile || (f->wifi && !f->ip[0]))
            continue;
        item(s, (it_t){ .icon = f->wifi ? IC_WIFI : IC_LAN, .title = f->wifi ? (NET.ssid[0] ? NET.ssid : "Wi-Fi") : "Network cable",
                        .sub = f->ip[0] ? f->ip : f->carrier ? "Getting an address\xE2\x80\xA6" : "Not plugged in", .on = f->ip[0] != 0 }, !k, k == n - 1);
        k++;
    }
    if (!NET.wifi_if[0]) {
        if (G.phone)
            para(s, G.wifi_off ? "Wi-Fi is off." : "Starting\xE2\x80\xA6", P.dim);
        else
            para(s, "No Wi-Fi adapter. Use a network cable, or plug in a USB Wi-Fi adapter.", P.dim);
    } else {
        head(s, NET.scanning ? "Searching for networks\xE2\x80\xA6" : "Networks");
        for (int i = 0; i < NET.naps; i++) {
            const net_ap_t *a = &NET.aps[i];
            int join = NET.connecting[0] && !strcmp(NET.connecting, a->ssid);
            item(s, (it_t){ .icon = IC_WIFI, .title = a->ssid, .sub = a->current ? "Connected" : join ? "Connecting\xE2\x80\xA6" : a->saved ? "Saved" : a->secure ? "Secured" : "Open",
                            .on = a->current, .action = A_D_ROW, .arg = i, .act2 = a->saved ? IC_DELETE : a->secure ? IC_LOCK : 0,
                            .action2 = a->saved ? A_NET_FORGET : A_D_ROW }, !i, 0);
        }
        item(s, (it_t){ .icon = IC_REFRESH, .title = "Search again", .action = A_NET_SCAN }, !NET.naps, 1);
    }
    pg_end(s);
}

static void d_aauto(surface_t *s)
{
    int top = d_bar(s, "Android Auto", 1);
    const aa_status_t *a = &G.aa;
    pg_begin(s, 0, W, top, H - D_NAV);
    int run = a->state == AA_PROJECTING;
    item(s, (it_t){ .icon = IC_DIRECTIONS_CAR, .ibg = P.pcont, .ifg = P.onpcont,
                    .title = !a->available ? "Not installed in this image" : run ? "Open Android Auto" : a->state == AA_CONNECTING ? "Connecting\xE2\x80\xA6" : "Waiting for a phone on USB",
                    .sub = a->state == AA_ERROR ? a->error : a->phone[0] ? a->phone : "Connect an Android phone with a data cable", .chev = run,
                    .action = run ? A_AA_OPEN : 0 }, 1, 1);
    para(s, "Maps, music and messages of the phone appear on this screen. The first time, unlock the phone and allow Android Auto when it asks.", P.dim);
    pg_end(s);
}

/* ---------------- wallpaper and style ---------------- */

static void d_style(surface_t *s)
{
    int top = d_bar(s, "Wallpaper & style", 1);
    pg_begin(s, 0, W, top, H - D_NAV);
    int pw = S(128), ph = S(150), px = (W - pw) / 2;
    if (pg_vis(ph)) { /* a small home screen */
        uint32_t *w = wall && wall_key == P.key && wall_w == W ? image_scale(wall, W, H, pw, ph) : NULL;
        if (w)
            draw_pixels(s, w, pw, ph, pw, px, pg.y);
        else
            draw_rect(s, px, pg.y, pw, ph, P.wall[1]);
        free(w);
        for (int i = 0; i < 8; i++)
            draw_circle(s, (float)(px + S(19) + (i % 4) * S(30)), (float)(pg.y + S(72) + (i / 4) * S(28)), (float)S(10), i % 3 ? P.scont : P.prim);
        draw_rrect(s, px + S(10), pg.y + ph - S(22), pw - S(20), S(13), S(6), P.high);
        text(s, 1, 13, px + S(12), pg.y + S(12), P.text, "12:30", 0);
        round_off(s, px, pg.y, pw, ph, S(18), C_BG);
    }
    pg.y += ph + S(12);
    item(s, (it_t){ .icon = IC_DARK_MODE, .title = "Dark theme", .sw = G.set.light ? 1 : 2, .action = A_D_OPT, .arg = OPT_LIGHT }, 1, 1);
    head(s, "Colors");
    int cols = MAX(5, W / S(66)), cw = (W - S(24)) / cols;
    G.theme_cols = cols;
    for (int i = 0; i < nthemes; i++) { /* the dot pattern Android shows for a palette */
        int cx = S(12) + (i % cols) * cw + cw / 2, cy = pg.y + S(30), on = i == G.theme_idx;
        if (pg_vis(S(62))) {
            float h = hue_rgb(themes[i].accent);
            if (on)
                draw_rrect(s, cx - S(29), cy - S(29), S(58), S(58), S(18), P.prim);
            draw_rrect(s, cx - S(26), cy - S(26), S(52), S(52), S(16), P.high);
            draw_circle(s, (float)cx, (float)cy, (float)S(19), tone(h, 0.125f, G.set.light ? 50 : 75));
            gfx_clip(s, cx, MAX(cy - S(20), pg.top), S(20), MIN(cy + S(20), pg.bot) - MAX(cy - S(20), pg.top));
            draw_circle(s, (float)cx, (float)cy, (float)S(19), tone(h + 1.05f, 0.08f, G.set.light ? 75 : 50));
            gfx_clip(s, 0, pg.top, W, pg.bot - pg.top);
            if (on)
                ic(s, IC_CHECK, (float)cx, (float)cy, 24, 0xFFFFFFFFu, 0);
            hit_pg(cx - cw / 2, cy - S(31), cw, S(62), A_THEME, i);
        }
        if (i % cols == cols - 1 || i == nthemes - 1)
            pg.y += S(64);
    }
    pg_end(s);
}

/* ---------------- settings ---------------- */

/* a row of the list all layouts share: what it says now */
static void set_row(surface_t *s, int kind, int first, int last)
{
    char v[260] = "", nm[64];
    const char *t = "";
    it_t i = { .action = A_D_SETROW, .arg = kind };
    switch (kind) {
    case SET_LAYOUT: t = "Layout", i.icon = IC_DOCK_TO_BOTTOM, str_copy(v, sizeof v, "Android"); break;
    case SET_ARROWS: t = "Arrow keys move the list", i.icon = IC_KEYBOARD, i.sw = G.set.arrow_nav ? 2 : 1; break;
    case SET_TOUCH: t = "Touch orientation", i.icon = IC_SCREEN_ROTATION, str_copy(v, sizeof v, touch_orient_names[CLAMP(G.set.touch_orient, 0, 7)]); break;
    case SET_V_RESUME: t = "Resume videos", i.icon = IC_REPLAY, str_copy(v, sizeof v, G.set.v_resume == 0 ? "Ask" : G.set.v_resume == 1 ? "Continue" : "Start over"); break;
    case SET_V_NEXT: t = "Play the next video", i.icon = IC_SKIP_NEXT, i.sw = G.set.v_next ? 2 : 1; break;
    case SET_V_SUBS: {
        static const char *const n[4] = { "Off", "Small", "Medium", "Large" };
        t = "Subtitles", i.icon = IC_SUBTITLES, str_copy(v, sizeof v, n[CLAMP(G.set.v_subs, 0, 3)]);
        break;
    }
    case SET_V_FIT: {
        static const char *const n[VFIT_COUNT] = { "Fit", "Fill", "Stretch" };
        t = "Picture size", i.icon = IC_ASPECT_RATIO, str_copy(v, sizeof v, n[CLAMP(G.set.v_fit, 0, VFIT_COUNT - 1)]);
        break;
    }
    case SET_V_HW: t = "Hardware decoding", i.icon = IC_MEMORY, i.sw = G.set.v_hw ? 2 : 1; break;
    case SET_V_DELAY:
        t = "Bluetooth sound delay", i.icon = IC_SCHEDULE;
        G.set.v_delay_ms < 0 ? str_copy(v, sizeof v, "Automatic") : (void)snprintf(v, sizeof v, "%d ms", G.set.v_delay_ms);
        break;
    case SET_YT_QUALITY:
        t = "YouTube quality", i.icon = IC_HIGH_QUALITY;
        G.set.yt_maxh > 0 ? (void)snprintf(v, sizeof v, "Up to %dp", G.set.yt_maxh) : str_copy(v, sizeof v, "Automatic");
        break;
    case SET_YT_AUDIO: t = "YouTube Music quality", i.icon = IC_GRAPHIC_EQ, str_copy(v, sizeof v, yt_audio_quality_name(G.set.yt_aq)); break;
    case SET_YT_UPDATE:
        t = "Update YouTube support", i.icon = IC_UPDATE;
        yt_lock();
        str_copy(v, sizeof v, YT.update_msg[0] ? YT.update_msg : YT.version);
        yt_unlock();
        break;
    case SET_RESCAN: t = "Search for new music and videos", i.icon = IC_REFRESH; break;
    case SET_STATS: t = "System statistics on screen", i.icon = IC_SPEED, i.sw = G.set.stats ? 2 : 1; break;
    case SET_PADMAP: {
        int mapped = 0;
        t = "Game controller buttons", i.icon = IC_GAMEPAD;
        str_copy(v, sizeof v, input_pad_info(0, nm, sizeof nm, NULL, NULL, &mapped) == 0 ? nm : "Not connected");
        break;
    }
    case SET_DIAG: t = "Save a report for problems", i.icon = IC_BUG_REPORT; break;
    case SET_ABOUT: t = "About " TM_PLAYER_NAME, i.icon = IC_INFO, i.chev = 1; break;
    case SET_BOX_BACKUP: t = "Back up the box's system", i.icon = IC_SAVE; break;
    case SET_BOX_INSTALL: t = "Install to the internal memory", i.icon = IC_DOWNLOAD, i.danger = 1; break;
    case SET_BOX_RESTORE: t = "Restore the box's system", i.icon = IC_RESTART_ALT, i.danger = 1; break;
    case SET_BOX_USBPC: t = "Connect to a computer", i.icon = IC_USB, str_copy(v, sizeof v, G.usbpc[0] ? G.usbpc : "off"); break;
    case SET_REBOOT: t = "Restart", i.icon = IC_RESTART_ALT; break;
    case SET_SHUTDOWN: t = "Power off", i.icon = IC_POWER_SETTINGS_NEW, i.danger = 1; break;
    }
    i.title = t;
    i.right = v;
    if (strlen(v) > 16) { /* long values go under the name */
        i.sub = v;
        i.right = NULL;
    }
    item(s, i, first, last);
}

static const char *const sp_names[SP_COUNT] = { "Settings", "Connected devices", "Sound & vibration", "Display & touch", "Storage",
                                                "Battery", "System", "Videos", "YouTube", "About phone", "Calls & SIM", "System update" };

static void slider_card(surface_t *s, uint32_t icon, const char *t, double f, int action, int first, int last)
{
    int h = S(92), x = S(12), w = W - S(24);
    if (pg_vis(h)) {
        card(s, x, pg.y, w, h, first ? S(22) : S(5), last ? S(22) : S(5), P.cont);
        text(s, 0, 16, x + S(16), pg.y + S(10), P.text, t, w);
        d_slider(s, x + S(16), pg.y + S(42), w - S(32), S(36), f, icon);
        hit_pg(x + S(16), pg.y + S(34), w - S(32), S(54), action, 0);
    }
    pg.y += h + (last ? 0 : S(2));
}

static int set_hidden(int action, int page)
{
    return action == A_D_SETPAGE &&
           ((page == SP_PHONE && !G.phone) || (page == SP_BATTERY && G.dr.batt < 0) || (page == SP_UPDATE && !G.sysup));
}

static void d_sysupdate(surface_t *s)
{
    char a[200], b[100];
    int st = G.sysup_state, x = S(12), w = W - S(24), h = S(252), run = st == SU_RUNNING;
    const char *t, *sub = "", *bt = "Check for updates";
    switch (st) {
    case SU_RUNNING: t = G.sysup_pct >= 0 ? "Downloading" : "One moment"; sub = G.sysup_text; break;
    case SU_NONE: t = "Your system is up to date"; break;
    case SU_NEW:
        snprintf(b, sizeof b, TM_PLAYER_NAME " %s", G.sysup_ver);
        snprintf(a, sizeof a, "A new version is available, %d MB.", MAX(G.sysup_mb, 1));
        t = b, sub = a, bt = "Download and install";
        break;
    case SU_READY:
        snprintf(b, sizeof b, TM_PLAYER_NAME " %s is ready", G.sysup_ver);
        t = b, sub = "It starts with the next restart.", bt = "Restart now";
        break;
    case SU_FAILED: t = "That did not work"; sub = G.sysup_text; bt = "Try again"; break;
    default: t = TM_PLAYER_NAME " " TM_VERSION; sub = "Installed on this phone"; break;
    }
    draw_rrect(s, x, pg.y, w, h, S(28), P.pcont);
    ic(s, st == SU_FAILED ? IC_ERROR : st == SU_NONE || st == SU_READY ? IC_CHECK_CIRCLE : IC_SYSTEM_UPDATE, (float)(W / 2), (float)(pg.y + S(50)), 48, P.onpcont, 1);
    text_center(s, 1, 22, W / 2, pg.y + S(84), P.onpcont, t, w - S(30));
    if (sub[0] && !(run && G.sysup_pct >= 0))
        text_wrap(s, 0, 14, W / 2, pg.y + S(118), P.onpcont, sub, w - S(48), 3, 1);
    if (run) {
        int bw = w - S(60), by = pg.y + S(196);
        draw_rrect(s, x + S(30), by, bw, S(10), S(5), P.cont);
        if (G.sysup_pct >= 0) {
            draw_rrect(s, x + S(30), by, MAX(bw * G.sysup_pct / 100, S(10)), S(10), S(5), P.prim);
            snprintf(a, sizeof a, "%d %%", G.sysup_pct);
            text_center(s, 1, 30, W / 2, pg.y + S(130), P.onpcont, a, 0);
        }
    } else {
        int bw = btn_w(bt, 0) + S(20);
        btn(s, (W - bw) / 2, pg.y + h - S(66), bw, S(46), bt, 0, B_FILLED, A_D_OPT, OPT_UPDATE, HIT_CONTENT);
    }
    pg.y += h + S(6);
    para(s, "Your music, messages, contacts and settings stay. The version before is kept: when a new one does not start, the phone goes back to it by itself.", P.dim);
    item(s, (it_t){ .icon = IC_INFO, .title = "Installed", .right = TM_VERSION }, 1, 1);
    if (!NET.online && !run)
        para(s, "Needs the internet: connect to Wi-Fi first.", P.dim);
}

static void d_settings(surface_t *s)
{
    char a[200], b[100];
    int p = G.dr.set_page, top = d_bar(s, p ? sp_names[p] : "", 1);
    pg_begin(s, 0, W, top, H - D_NAV);
    switch (p) {
    case SP_HOME: {
        text(s, 1, 34, S(22), pg.y, P.text, "Settings", 0);
        pg.y += S(54);
        static const struct { uint32_t ic; float hue; const char *t, *sub; int a, arg, grp; } m[] = {
            { IC_WIFI, 4.3f, "Network & internet", "Wi-Fi, mobile network", A_VIEW, V_NETWORK, 0 },
            { IC_BLUETOOTH, 4.3f, "Connected devices", "Bluetooth, pairing", A_VIEW, V_BT, 0 },
            { IC_CALL, 2.5f, "Calls & SIM", "SIM cards, ringtone", A_D_SETPAGE, SP_PHONE, 0 },
            { IC_VOLUME_UP, 5.9f, "Sound & vibration", "Volume, output, equalizer", A_D_SETPAGE, SP_SOUND, 1 },
            { IC_BRIGHTNESS_6, 1.2f, "Display & touch", "Brightness, dark theme, screen timeout", A_D_SETPAGE, SP_DISPLAY, 1 },
            { IC_PALETTE, 5.2f, "Wallpaper & style", "Colors", A_VIEW, V_THEMES, 1 },
            { IC_MOVIE, 0.5f, "Videos", "Subtitles, resume, picture", A_D_SETPAGE, SP_VIDEO, 2 },
            { IC_SMART_DISPLAY, 0.4f, "YouTube", "Quality, updates", A_D_SETPAGE, SP_ONLINE, 2 },
            { IC_SD_CARD, 3.4f, "Storage and memory", "How much is used and free", A_D_SETPAGE, SP_STORAGE, 3 },
            { IC_BATTERY_FULL, 2.5f, "Battery", "", A_D_SETPAGE, SP_BATTERY, 3 },
            { IC_SYSTEM_UPDATE, 4.6f, "System update", "", A_D_SETPAGE, SP_UPDATE, 4 },
            { IC_SETTINGS, 4.6f, "System", "Layout, controller, restart", A_D_SETPAGE, SP_SYSTEM, 4 },
            { IC_INFO, 4.0f, "About phone", "", A_D_SETPAGE, SP_ABOUT, 4 },
        };
        int n = (int)ARRAY_LEN(m), last_g = -1;
        for (int i = 0; i < n; i++) {
            if (set_hidden(m[i].a, m[i].arg))
                continue;
            int nx = i + 1;
            while (nx < n && set_hidden(m[nx].a, m[nx].arg))
                nx++;
            const char *sub = m[i].sub;
            if (m[i].arg == SP_BATTERY && m[i].a == A_D_SETPAGE)
                snprintf(a, sizeof a, G.dr.charging ? "%d%% \xC2\xB7 charging" : "%d%%", G.dr.batt), sub = a;
            if (m[i].arg == SP_UPDATE && m[i].a == A_D_SETPAGE)
                sub = G.sysup_state == SU_READY ? "Restart to finish" : G.sysup_state == SU_NEW ? "A new version is available" : G.sysup_state == SU_RUNNING ? "Working\xE2\x80\xA6" : "Look for a new version";
            if (m[i].arg == SP_ABOUT && m[i].a == A_D_SETPAGE)
                sub = TM_PLAYER_NAME " " TM_VERSION;
            if (last_g >= 0 && m[i].grp != last_g)
                pg.y += S(10);
            item(s, (it_t){ .icon = m[i].ic, .ibg = tone(m[i].hue, 0.11f, G.set.light ? 85 : 75), .ifg = tone(m[i].hue, 0.11f, 25), .title = m[i].t, .sub = sub,
                            .action = m[i].a, .arg = m[i].arg }, m[i].grp != last_g, nx >= n || m[nx].grp != m[i].grp);
            last_g = m[i].grp;
        }
        break;
    }
    case SP_SOUND:
        slider_card(s, G.set.muted ? IC_VOLUME_OFF : IC_VOLUME_UP, "Media volume", G.set.muted ? 0 : G.set.volume / 100.0, A_VOLBAR, 1, !G.phone);
        if (G.phone) {
            slider_card(s, IC_NOTIFICATIONS, "Ring & notification volume", G.set.ring_vol / 100.0, A_D_RINGVOL, 0, 0);
            item(s, (it_t){ .icon = IC_VIBRATION, .title = "Vibrate for calls and messages", .sw = G.set.vibrate ? 2 : 1, .action = A_D_OPT, .arg = OPT_VIBRATE }, 0, 1);
        }
        head(s, "Sound goes to");
        for (int i = 0; i < G.nouts; i++)
            item(s, (it_t){ .radio = strcmp(G.outs[i].id, G.set.output) ? 1 : 2, .title = G.outs[i].label, .action = A_D_SETROW, .arg = 1000 + i }, !i, i == G.nouts - 1);
        pg.y += S(10);
        item(s, (it_t){ .icon = IC_EQUALIZER, .title = "Equalizer", .right = G.set.eq_on ? "On" : "Off", .chev = 1, .action = A_VIEW, .arg = V_EQ }, 1, 1);
        break;
    case SP_DISPLAY:
        slider_card(s, IC_LIGHT_MODE, "Brightness", (G.set.brightness - GFX_BRIGHT_MIN) / (100.0 - GFX_BRIGHT_MIN), A_D_BRIGHT, 1, 0);
        item(s, (it_t){ .icon = IC_DARK_MODE, .title = "Dark theme", .sw = G.set.light ? 1 : 2, .action = A_D_OPT, .arg = OPT_LIGHT }, 0, !G.phone);
        if (G.phone) {
            if (!G.set.screen_off)
                str_copy(b, sizeof b, "Never");
            else
                snprintf(b, sizeof b, G.set.screen_off < 60 ? "%d seconds" : G.set.screen_off == 60 ? "%d minute" : "%d minutes", G.set.screen_off < 60 ? G.set.screen_off : G.set.screen_off / 60);
            item(s, (it_t){ .icon = IC_MOBILE_OFF, .title = "Screen timeout", .right = b, .action = A_D_OPT, .arg = OPT_SCREENOFF }, 0, 1);
        }
        if (!G.phone) { /* its own screen: another direction only locks the user out */
            pg.y += S(10);
            set_row(s, SET_TOUCH, 1, 1);
        }
        break;
    case SP_VIDEO:
        set_row(s, SET_V_RESUME, 1, 0);
        set_row(s, SET_V_NEXT, 0, 0);
        set_row(s, SET_V_SUBS, 0, 0);
        set_row(s, SET_V_FIT, 0, 0);
        set_row(s, SET_V_HW, 0, 0);
        set_row(s, SET_V_DELAY, 0, 1);
        break;
    case SP_ONLINE:
        set_row(s, SET_YT_QUALITY, 1, 0);
        set_row(s, SET_YT_AUDIO, 0, 0);
        set_row(s, SET_YT_UPDATE, 0, 1);
        break;
    case SP_STORAGE:
        storage_rows(s);
        pg.y += S(10);
        set_row(s, SET_RESCAN, 1, 1);
        break;
    case SP_BATTERY: {
        int w = W - S(24), h = S(110);
        snprintf(a, sizeof a, "%d%%", G.dr.batt);
        draw_rrect(s, S(12), pg.y, w, h, S(24), P.pcont);
        text(s, 1, 44, S(30), pg.y + S(10), P.onpcont, a, 0);
        draw_rrect(s, S(30), pg.y + S(74), w - S(36), S(18), S(9), P.cont);
        draw_rrect(s, S(30), pg.y + S(74), MAX((w - S(36)) * G.dr.batt / 100, S(18)), S(18), S(9), P.prim);
        text_right(s, 1, 14, W - S(30), pg.y + S(36), P.onpcont, G.dr.charging ? "Charging" : "Not charging");
        pg.y += h;
        para(s, "The screen uses most of it: a lower brightness and a short screen timeout help.", P.dim);
        break;
    }
    case SP_PHONE: {
        for (int k = 0; k < 2; k++) {
            char t[16];
            snprintf(t, sizeof t, "SIM %d", k + 1);
            sim_line(a, sizeof a, k);
            item(s, (it_t){ .icon = IC_SIM_CARD, .ibg = P.scont, .ifg = P.onscont, .title = t, .sub = a, .on = k == PHN.use && PHN.sim[k].sim == PHSIM_READY,
                            .right = k == PHN.use && PHN.sim[k].sim == PHSIM_READY ? "In use" : "", .action = A_D_SIM, .arg = PHN.sim[k].sim == PHSIM_PIN ? 9 : k }, !k, k);
        }
        pg.y += S(10);
        item(s, (it_t){ .icon = IC_AIRPLANEMODE_ACTIVE, .title = "Airplane mode", .sw = PHN.sim[0].radio == 0 ? 2 : 1, .action = A_D_OPT, .arg = OPT_AIRPLANE }, 1, 1);
        pg.y += S(10);
        slider_card(s, IC_NOTIFICATIONS, "Ring & notification volume", G.set.ring_vol / 100.0, A_D_RINGVOL, 1, 0);
        item(s, (it_t){ .icon = IC_VIBRATION, .title = "Vibrate for calls and messages", .sw = G.set.vibrate ? 2 : 1, .action = A_D_OPT, .arg = OPT_VIBRATE }, 0, 1);
        break;
    }
    case SP_SYSTEM:
        set_row(s, SET_LAYOUT, 1, 0);
        set_row(s, SET_ARROWS, 0, 0);
        set_row(s, SET_PADMAP, 0, 0);
        set_row(s, SET_STATS, 0, 0);
        set_row(s, SET_DIAG, 0, 1);
        if (G.box) {
            pg.y += S(10);
            set_row(s, SET_BOX_BACKUP, 1, 0);
            set_row(s, SET_BOX_INSTALL, 0, 0);
            set_row(s, SET_BOX_RESTORE, 0, 0);
            set_row(s, SET_BOX_USBPC, 0, 1);
        }
        pg.y += S(10);
        set_row(s, SET_REBOOT, 1, 0);
        if (G.phone)
            item(s, (it_t){ .icon = IC_ANDROID, .title = "Start Android", .action = A_D_OPT, .arg = OPT_ANDROID }, 0, 0);
        set_row(s, SET_SHUTDOWN, 0, 1);
        break;
    case SP_UPDATE: d_sysupdate(s); break;
    case SP_ABOUT: {
        struct utsname u;
        memset(&u, 0, sizeof u);
        uname(&u);
        sample_cpu();
        long tot = read_meminfo("MemTotal:"), av = read_meminfo("MemAvailable:");
        if (av < 0)
            av = read_meminfo("MemFree:") + read_meminfo("Cached:");
        double up = 0;
        char ub[64];
        if (read_small_file("/proc/uptime", ub, sizeof ub) > 0)
            up = atof(ub);
        item(s, (it_t){ .icon = IC_INFO, .ibg = P.pcont, .ifg = P.onpcont, .title = TM_PLAYER_NAME, .sub = "Version " TM_VERSION }, 1, 0);
        os_release("BSPLAYER_BOARD_NAME", b, sizeof b);
        item(s, (it_t){ .title = "Device", .right = b[0] ? b : G.phone ? "GT-I9082" : "BSPlayer" }, 0, 0);
        snprintf(a, sizeof a, "%s %s", u.sysname, u.release);
        item(s, (it_t){ .title = "Kernel", .sub = a }, 0, 0);
        snprintf(b, sizeof b, "%ld of %ld MB used", (tot - av) / 1024, tot / 1024);
        item(s, (it_t){ .title = "Memory", .right = b }, 0, 0);
        snprintf(a, sizeof a, "%d%%", G.cpu_pct);
        item(s, (it_t){ .title = "Processor used by BSPlayer", .right = a }, 0, 0);
        snprintf(a, sizeof a, "%ld h %ld min", (long)up / 3600, (long)up / 60 % 60);
        item(s, (it_t){ .title = "On since", .right = a }, 0, 0);
        snprintf(ub, sizeof ub, "%d x %d, %s", W, H, gfx_backend());
        item(s, (it_t){ .title = "Screen", .right = ub }, 0, 1);
        break;
    }
    }
    pg_end(s);
}

/* ---------------- on top of everything ---------------- */

static void d_toast(surface_t *s)
{
    if (!G.toast[0] || now_ms() > G.toast_until)
        return;
    char l[6][WRAP_LEN];
    int n = wrap_lines(0, 14, G.toast, W - S(100), l, 3), lh = text_h(0, 14) + S(2), w = 0;
    for (int i = 0; i < n; i++)
        w = MAX(w, text_w(0, 14, l[i]));
    w += S(44);
    int h = n * lh + S(20), y = d_bottom() - h - S(osk_visible() ? 10 : 84), x = (W - w) / 2;
    draw_rrect(s, x, y, w, h, MIN(h / 2, S(24)), P.highest);
    for (int i = 0; i < n; i++)
        text_center(s, 0, 14, W / 2, y + S(10) + i * lh, P.text, l[i], 0);
}

/* beside the volume keys: the number, and a bar that fills from below and can be dragged */
static void d_volume(surface_t *s)
{
    if (now_ms() > G.dr.vol_until)
        return;
    int call = PHN.ncalls > 0, m = S(8), tw = S(48), w = tw + 2 * m, h = S(256), x = W - w - S(10), y = (H - h) / 2 - S(40);
    int v = call ? G.dr.call_vol * 20 : G.set.muted ? 0 : CLAMP(G.set.volume, 0, 100), ty = y + S(40), th = y + h - m - ty;
    int fill = tw + (th - tw) * v / 100, layer = G.dialog ? HIT_DIALOG : HIT_CONTENT;
    char n[12];
    snprintf(n, sizeof n, "%d", v);
    draw_rrect(s, x - S(1), y - S(1), w + 2 * S(1), h + 2 * S(1), w / 2 + S(1), P.line);
    draw_rrect(s, x, y, w, h, w / 2, P.cont);
    text_center(s, 1, 16, x + w / 2, mid(y + S(4), S(36), 1, 16), P.text, n, 0);
    draw_rrect(s, x + m, ty, tw, th, tw / 2, P.scont);
    draw_rrect(s, x + m, ty + th - fill, tw, fill, tw / 2, P.prim);
    ic(s, call ? IC_CALL : !v ? IC_VOLUME_OFF : v < 50 ? IC_VOLUME_DOWN : IC_VOLUME_UP, (float)(x + w / 2), (float)(ty + th - tw / 2), 24, P.onprim, 1);
    hit_add(x, y, w, h, A_NONE, 0, layer); /* nothing under the panel is touched */
    G.dr.vol_y0 = ty + tw / 2, G.dr.vol_y1 = ty + th - tw / 2;
    hit_add(x, ty, w, th - tw, A_D_VOLUME, 0, layer);
    hit_add(x, ty + th - tw, w, tw + m, A_D_VOLUME, 1, layer);
}

static int droid_osk_height(void)
{
    return MIN(5 * S(50) + S(26), H * 11 / 20);
}

static void d_osk(surface_t *s)
{
    int kh = osk_height(), ky = H - kh, layer = G.dialog ? HIT_DIALOG : HIT_CONTENT, pad = S(4), rh = (kh - S(24)) / OSK_ROWS;
    int bw = MIN(W - 2 * pad, (int)((float)rh * 1.5f * OSK_UNITS)), bx = (W - bw) / 2;
    float unit = (float)bw / OSK_UNITS;
    draw_rect(s, 0, ky, W, kh, P.low);
    hit_add(0, ky, W, kh, A_NONE, 0, layer);
    for (int r = 0; r < OSK_ROWS; r++) {
        const osk_key_t *k;
        float ind;
        int n = osk_row(G.osk_page, r, &k, &ind);
        float x = (float)bx + ind * unit;
        for (int c = 0; c < n; c++) {
            int x0 = (int)x + S(2), w = (int)(k[c].w * unit) - S(4), y = ky + S(6) + r * rh, h = rh - S(6), arg = r * 32 + c;
            x += k[c].w * unit;
            int plain = k[c].code == OSK_CHAR || k[c].code == OSK_SPACE, enter = k[c].code == OSK_ENTER, down = G.osk_down == arg + 1;
            uint32_t bg = enter ? P.prim : plain ? P.high : P.scont, fg = enter ? P.onprim : plain ? P.text : P.onscont, icon = 0;
            if (k[c].code == OSK_SHIFT && G.osk_shift)
                bg = P.prim, fg = P.onprim;
            draw_rrect(s, x0, y, w, h, enter ? h / 2 : S(8), down ? P.prim : bg);
            if (down)
                fg = P.onprim;
            if (enter)
                icon = G.dr.field == FD_DRAFT ? IC_SEND : G.dialog ? IC_CHECK : IC_SEARCH;
            else if (k[c].code == OSK_SHIFT)
                icon = G.osk_shift == 2 ? IC_SHIFT_LOCK : IC_SHIFT;
            else if (k[c].code == OSK_BKSP)
                icon = IC_BACKSPACE;
            else if (k[c].code == OSK_HIDE)
                icon = IC_KEYBOARD_HIDE;
            if (icon)
                ic(s, icon, (float)(x0 + w / 2), (float)(y + h / 2), 22, fg, G.osk_shift && k[c].code == OSK_SHIFT);
            else {
                const char *l = k[c].code == OSK_SPACE ? "English" : k[c].code == OSK_CHAR && G.osk_shift && k[c].hi ? k[c].hi : k[c].lo;
                int sz = k[c].code == OSK_CHAR ? 21 : 13;
                text_center(s, 0, sz, x0 + w / 2, mid(y, h, 0, sz), k[c].code == OSK_SPACE ? P.dim : fg, l, w);
            }
            hit_add(x0 - S(2), y - S(3), w + S(4), rh, A_OSK, arg, layer);
        }
    }
}

static void d_dialog(surface_t *s)
{
    char m[700];
    dlg_t d;
    hits_clear(HIT_DIALOG);
    if (G.dialog == DLG_POWER) { /* Android's power menu */
        d_blur(s, (P.low & 0xFFFFFF) | 0x90000000u);
        hit_add(0, 0, W, H, A_DLG_CLOSE, 0, HIT_DIALOG);
        static const struct { uint32_t i; const char *t; int a, arg; } b[3] = { { IC_POWER_SETTINGS_NEW, "Power off", A_DLG_YES, 0 }, { IC_RESTART_ALT, "Restart", A_DLG_NO, 0 },
                                                                              { IC_LOCK, "Screen off", A_D_OPT, OPT_LOCK } };
        int w = S(128), h = S(96), g = S(10), n = G.phone ? 3 : 2, x = (W - w) / 2, y = (H - n * (h + g)) / 2;
        for (int i = 0; i < n; i++, y += h + g) {
            int down = pressed(b[i].a, b[i].arg);
            draw_rrect(s, x, y, w, h, down ? S(22) : S(36), lit(i == 1 ? P.scont : i == 0 ? P.pcont : P.highest, down));
            uint32_t fg = i == 1 ? P.onscont : i == 0 ? P.onpcont : P.text;
            ic(s, b[i].i, (float)(x + w / 2), (float)(y + S(36)), 32, fg, 0);
            text_center(s, 1, 14, x + w / 2, y + S(62), fg, b[i].t, 0);
            hit_add(x, y, w, h, b[i].a, b[i].arg, HIT_DIALOG);
        }
        text_wrap(s, 0, 13, W / 2, y + S(4), P.dim, G.phone ? "To start again: connect a charger and hold Home for 3 seconds." : "", W - S(60), 3, 1);
        return;
    }
    dialog_texts(&d, m);
    draw_rect(s, 0, 0, W, H, 0x90000000u);
    hit_add(0, 0, W, H, A_NONE, 0, HIT_DIALOG);
    if (G.dialog == DLG_SHUTDOWN && G.phone)
        d.msg = "To start again: connect a charger and hold Home for 3 seconds.";
    const char *code = G.dialog == DLG_BT_PAIR ? BT.prompt.code : "";
    int fld = G.dialog == DLG_CONTACT_ADD ? FD_NAME : G.dialog == DLG_PIN ? FD_PIN : G.dialog == DLG_APN ? FD_APN : 0, wifi = G.dialog == DLG_WIFI_PASS;
    char about[500];
    if (G.dialog == DLG_ABOUT) {
        os_release("BSPLAYER_SUMMARY", m, sizeof m);
        snprintf(about, sizeof about, "Version %s\n%.380s\ngithub.com/bhagu99/BSPlayer", TM_VERSION, m);
        d.msg = about;
    } else if (G.dialog == DLG_PADMAP) {
        static const char *const role[PAD_ROLES] = { "A", "B", "X", "Y", "L", "R", "Select", "Start" };
        int st = CLAMP(G.padmap_step, 0, PAD_ROLES - 1);
        snprintf(about, sizeof about, "Press the button marked %s on the controller.\nButton %d of %d. A button it does not have is skipped after a moment.", role[st], st + 1, PAD_ROLES);
        d.msg = about;
    }
    if (!strncmp(d.no, "Cancel", 6))
        d.no = "Cancel";
    int w = MIN(W - S(40), S(400)), in = S(24), x = (W - w) / 2;
    static char ln[14][WRAP_LEN];
    int n = wrap_lines(0, 15, d.msg, w - 2 * in, ln, 14), lh = text_h(0, 15) + S(3);
    int h = S(70) + n * lh + (code[0] ? S(56) : 0) + (fld || wifi ? S(66) : 0) + (wifi ? S(30) : 0) + S(74);
    int y = MAX(S(20), (d_bottom() - h) / 2);
    draw_rrect(s, x, y, w, h, S(28), P.high);
    hit_add(x, y, w, h, A_NONE, 0, HIT_DIALOG);
    text(s, 1, 22, x + in, y + S(24), P.text, d.title, w - 2 * in);
    int ty = y + S(62);
    for (int i = 0; i < n; i++, ty += lh)
        text(s, 0, 15, x + in, ty, P.dim, ln[i], 0);
    if (code[0]) {
        text_center(s, 1, 38, x + w / 2, ty + S(6), P.prim, code, w - S(30));
        ty += S(56);
    }
    if (fld == FD_PIN) { /* dots instead of the digits */
        char keep[16], dots[64] = "";
        str_copy(keep, sizeof keep, G.dr.text[FD_PIN]);
        for (size_t i = 0; i < strlen(keep); i++)
            strcat(dots, "\xE2\x80\xA2");
        str_copy(G.dr.text[FD_PIN], sizeof G.dr.text[0], dots);
        field(s, x + in, ty + S(8), w - 2 * in, S(50), FD_PIN, "PIN", IC_PIN, P.highest);
        str_copy(G.dr.text[FD_PIN], sizeof G.dr.text[0], keep);
    } else if (fld)
        field(s, x + in, ty + S(8), w - 2 * in, S(50), fld, fld == FD_APN ? "Automatic" : "Name", fld == FD_APN ? IC_LANGUAGE : IC_PERSON, P.highest);
    if (wifi) {
        int fy = ty + S(8), fw = w - 2 * in, k = 0;
        char t[420] = "";
        draw_rrect(s, x + in, fy, fw, S(50), S(14), P.highest);
        for (const char *p = G.wifi_pass; *p && k + 4 < (int)sizeof t; p++)
            if (G.wifi_show)
                t[k++] = *p, t[k] = 0;
            else
                strcpy(t + k, "\xE2\x80\xA2"), k += 3;
        const char *v = t;
        while (*v && text_w(0, 17, v) > fw - S(70))
            utf8_next(&v);
        int tw = text(s, 0, 17, x + in + S(16), mid(fy, S(50), 0, 17), P.text, v, fw - S(60));
        draw_rect(s, x + in + S(17) + tw, fy + S(14), S(2), S(22), P.prim);
        ibtn(s, x + w - in - S(26), fy + S(25), 40, G.wifi_show ? IC_VISIBILITY_OFF : IC_VISIBILITY, 0, P.dim, A_WIFI_SHOW, 0, HIT_DIALOG);
    }
    int by = y + h - S(60), yw = btn_w(d.yes, 0), nw = btn_w(d.no, 0), bx = x + w - in - yw + S(4);
    btn(s, bx, by, yw, S(42), d.yes, 0, d.danger ? B_DANGER : B_FILLED, A_DLG_YES, 0, HIT_DIALOG);
    if (G.dialog != DLG_ABOUT && G.dialog != DLG_USSD)
        btn(s, bx - nw - S(6), by, nw, S(42), d.no, 0, B_TEXT, A_DLG_NO, 0, HIT_DIALOG);
}

/* ---------------- the frame ---------------- */

static uint32_t *from_px, *to_px;
static size_t anim_cap;

static void grab(surface_t *s, uint32_t **to)
{
    size_t need = (size_t)W * H;
    if (anim_cap < need) {
        from_px = xrealloc(from_px, need * 4);
        to_px = xrealloc(to_px, need * 4);
        anim_cap = need;
    }
    for (int y = 0; y < H; y++)
        memcpy(*to + (size_t)y * W, s->px + (size_t)y * s->stride, (size_t)W * 4);
}

static void put_rows(surface_t *s, const uint32_t *p, int sy, int dy, int n)
{
    if (dy < 0)
        sy -= dy, n += dy, dy = 0;
    n = MIN(n, MIN(H - dy, H - sy));
    for (int y = 0; y < n; y++)
        memcpy(s->px + (size_t)(dy + y) * s->stride, p + (size_t)(sy + y) * W, (size_t)W * 4);
}

/* the new picture comes in over the old one: 180 ms, as many steps as the screen manages */
static void droid_anim(surface_t *s, int kind)
{
    int64_t t0 = now_ms();
    for (;;) {
        float t = (float)(now_ms() - t0) / 180.0f, e = ease_out(t);
        if (t >= 1)
            break;
        int k = (int)((float)H * e);
        switch (kind) {
        case DA_UP: /* the drawer comes up */
            put_rows(s, from_px, 0, 0, H - k);
            put_rows(s, to_px, 0, H - k, k);
            break;
        case DA_DOWN: /* and goes down */
            put_rows(s, to_px, 0, 0, k);
            put_rows(s, from_px, 0, k, H - k);
            break;
        case DA_SHADE:
            put_rows(s, to_px, 0, 0, k);
            put_rows(s, from_px, k, k, H - k);
            break;
        case DA_SHADE_UP:
            put_rows(s, from_px, 0, 0, H - k);
            put_rows(s, to_px, H - k, H - k, k);
            break;
        default: { /* a step to the side while one fades into the other */
            int a = (int)(256 * e), dx = (int)((1 - e) * (float)S(36)) * (kind == DA_CLOSE ? -1 : 1);
            for (int y = 0; y < H; y++) {
                uint32_t *d = s->px + (size_t)y * s->stride;
                const uint32_t *f = from_px + (size_t)y * W, *g = to_px + (size_t)y * W;
                for (int x = 0; x < W; x++) {
                    uint32_t q = g[CLAMP(x - dx, 0, W - 1)], p = f[x];
                    uint32_t rb = (((p & 0xFF00FF) * (uint32_t)(256 - a) + (q & 0xFF00FF) * (uint32_t)a) >> 8) & 0xFF00FF,
                             gg = (((p & 0x00FF00) * (uint32_t)(256 - a) + (q & 0x00FF00) * (uint32_t)a) >> 8) & 0x00FF00;
                    d[x] = rb | gg;
                }
            }
        }
        }
        gfx_present(0, 0, W, H);
    }
    put_rows(s, to_px, 0, 0, H);
}

/* the picture of the open app, for the recent apps */
static void droid_shot(surface_t *s)
{
    if (G.view == V_HOME || !G.dr.nrecent || G.dr.recent[0] != G.view)
        return;
    int w = W / 2, h = H / 2;
    if (!G.dr.shot[0])
        G.dr.shot[0] = xmalloc((size_t)w * h * 4);
    for (int y = 0; y < h; y++) {
        const uint32_t *p = s->px + (size_t)(2 * y) * s->stride;
        for (int x = 0; x < w; x++)
            G.dr.shot[0][y * w + x] = p[2 * x];
    }
}

static void droid_scale(surface_t *s);
#include "droid_map.h"
#include "droid_apps.h"

static void droid_view(surface_t *s)
{
    for (int i = 0; i < 2; i++)
        G.dr.strip[i].y0 = G.dr.strip[i].y1 = 0;
    switch (G.view) {
    case V_HOME: d_home(s); return;
    case V_NOW: d_now(s); break;
    case V_LIBRARY: case V_QUEUE: case V_PLAYLISTS: d_music(s); break;
    case V_VIDEOS: d_videos(s); break;
    case V_GAMES: d_games(s); break;
    case V_YOUTUBE: d_youtube(s); break;
    case V_YTMUSIC: d_ytmusic(s); break;
    case V_AAUTO: d_aauto(s); break;
    case V_FOLDERS: d_files(s); break;
    case V_DEVICES: {
        int top = d_bar(s, "Storage", 1);
        pg_begin(s, 0, W, top, H - D_NAV);
        storage_rows(s);
        pg_end(s);
        break;
    }
    case V_BT: d_bt(s); break;
    case V_NETWORK: d_network(s); break;
    case V_EQ: d_eq(s); break;
    case V_THEMES: d_style(s); break;
    case V_SETTINGS: d_settings(s); break;
    case V_PHONE: d_phone(s); break;
    case V_MESSAGES: d_messages(s); break;
    case V_CAMERA: d_camera(s); break;
    case V_PHOTOS: d_photos(s); break;
    case V_MAP: d_map(s); break;
    }
}

static void droid_scale(surface_t *s)
{
    frame_begin(s);
    CAR = TV = 0;
    /* a phone is 360 dp wide, a tablet or a television 600 dp high */
    int lo = MIN(W, H);
    SC = W <= H && lo < 600 ? W / 360.0f : MAX(lo / 600.0f, 0.8f);
}

/* the frame of a remote or a keyboard */
static void d_focus(surface_t *s)
{
    const hit_t *h = G.dr.focus ? ui_hit_test(G.dr.fx, G.dr.fy) : NULL;
    if (!h || !h->action)
        return;
    int t = S(3);
    draw_rect(s, h->x, h->y, h->w, t, P.prim);
    draw_rect(s, h->x, h->y + h->h - t, h->w, t, P.prim);
    draw_rect(s, h->x, h->y, t, h->h, P.prim);
    draw_rect(s, h->x + h->w - t, h->y, t, h->h, P.prim);
}

static uint32_t *haze; /* the blurred screen behind the open quick settings */
static int haze_key = -1;

static void droid_layers(surface_t *s)
{
    gfx_unclip(s);
    hits_clear(HIT_CONTENT);
    hits_clear(HIT_BAR);
    hits_clear(HIT_DIALOG);
    int call = PHN.ncalls > 0 && !G.dr.call_small, keys = osk_visible(), shade = G.dr.shade && !call && !G.dr.lock;
    int dark = dark_view(G.view), music = (dark || mu_view(G.view)) && !call && !G.dr.lock && !G.dr.recents && !G.dr.drawer, light = G.set.light;
    struct pal keep = P;
    if (!shade || haze_key != P.key)
        haze_key = -1;
    if (haze_key < 0)
        draw_rect(s, 0, 0, W, H, C_BG);
    if (haze_key >= 0)
        draw_pixels(s, haze, W, H, W, 0, 0);
    else if (call)
        d_call(s);
    else if (G.dr.lock)
        d_lock(s);
    else if (G.dr.recents)
        d_recents(s);
    else if (G.dr.drawer)
        d_drawer(s);
    else {
        if (music) { /* its own colours, also of the two bars */
            P = MP;
            G.set.light = 0;
            if (!dark)
                mu_ground(s, G.view == V_NOW);
        }
        droid_view(s);
        if (music && !shade) {
            if (G.view != V_PHOTOS || G.dr.ph_bars)
                d_status(s, P.text);
            if (!keys)
                d_navbar(s, 0xA0FFFFFFu);
        }
        P = keep;
        G.set.light = light;
    }
    if (!call && !G.dr.lock && !G.dr.recents && !G.dr.drawer && !G.dr.shade && !G.dialog && !keys)
        droid_shot(s);
    if (shade) {
        if (haze_key < 0) {
            d_blur(s, (P.low & 0xFFFFFF) | 0xA0000000u);
            haze = xrealloc(haze, (size_t)W * H * 4);
            for (int y = 0; y < H; y++)
                memcpy(haze + (size_t)y * W, s->px + (size_t)y * s->stride, (size_t)W * 4);
            haze_key = P.key;
        }
        hits_clear(HIT_CONTENT);
        d_shade(s);
    } else if (!music)
        d_status(s, P.text);
    if (!keys && (!music || shade))
        d_navbar(s, P.dim);
    d_volume(s);
    if (G.dialog)
        d_dialog(s);
    if (keys)
        d_osk(s);
    d_focus(s);
    d_toast(s);
    draw_stats(s);
}

static void droid_render(surface_t *s, int full)
{
    droid_scale(s);
    if (live_bt()) {
        str_copy(G.as.album, sizeof G.as.album, BT.album);
        G.as.dur = BT.duration_ms / 1000.0;
        G.as.pos = bt_position_ms() / 1000.0;
    }
    /* the time of a song moves every second: only where it is seen */
    static int covers;
    if (!covers) {
        covers = 1;
        lib_set_covers(1);
    }
    int player = G.view == V_NOW || G.view == V_HOME || G.dr.shade || G.dr.lock || G.drag;
    if (!full && !player && !PHN.ncalls)
        return;
    int anim = G.dr.anim;
    G.dr.anim = DA_NONE;
    if (anim)
        grab(s, &from_px);
    G.dr.again = 0;
    droid_layers(s);
    if (G.dr.again)
        droid_layers(s);
    leave_video_planes();
    if (anim && gfx_ready()) {
        grab(s, &to_px);
        droid_anim(s, anim);
    }
    gfx_present(0, 0, W, H);
}

int droid_shade_max(void)
{
    return H;
}

/* the shade follows the finger: the screen as it is, and the open shade, are
 * drawn once when it starts; then only rows are copied */
void droid_shade_drag(int y, int start)
{
    surface_t *s = gfx_surface();
    if (!s)
        return;
    droid_scale(s);
    if (start) {
        int was = G.dr.shade;
        for (int k = 0; k < 2; k++) { /* an open one first: its background is still there */
            G.dr.shade = was ? !k : k;
            droid_layers(s);
            grab(s, G.dr.shade ? &to_px : &from_px);
        }
        G.dr.shade = was;
    }
    y = CLAMP(y, 0, H);
    put_rows(s, to_px, 0, 0, y);
    put_rows(s, from_px, y, y, H - y);
    gfx_present(0, 0, W, H);
}
