/* taxi.c - Cab Rush, the built-in arcade taxi game (see taxi.h) */
#include "taxi.h"
#include "audio.h"
#include "games.h"
#include "util.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* the city                                                             */
/* ------------------------------------------------------------------ */

#define GRID_W 12
#define GRID_H 8
#define PITCH 150               /* block to block, including one road */
#define ROAD 40                 /* road width (two lanes) */
#define BLK (PITCH - ROAD)      /* a block, kerb included */
#define KERB 8                  /* the pavement around a block */
#define LANE 10                 /* lane centre from the road centre */
#define WX (ROAD + GRID_W * PITCH)
#define WY (ROAD + GRID_H * PITCH)

#define NTRAFFIC 18
#define NPAX 5
#define NPOP 24
#define NSKID 600
#define NVOICE 12
#define CAR_R 10.0f             /* collision radius */

#define RATE 48000
#define AFRAMES (RATE / TAXI_FPS)
#define DT (1.0f / TAXI_FPS)
#define START_TIME 60.0f

enum { BT_BUILDING, BT_PARK, BT_LAND };
enum { ST_TITLE, ST_PLAY, ST_TIMEUP, ST_RESULTS };
enum { IC_LETTER, IC_CROSS, IC_OVAL, IC_TREES, IC_WAVES };
enum { W_SINE, W_SQUARE, W_NOISE, W_SAW };

typedef struct {
    const char *name;
    uint32_t col;
    int icon;
    int bx, by; /* block */
} land_t;

#define NLAND 11
static const land_t LAND[NLAND] = {
    { "HOSPITAL", 0xE9E9EC, IC_CROSS, 2, 1 },  { "STATION", 0x8C7A66, IC_LETTER, 6, 0 },
    { "MUSEUM", 0xB9B3A1, IC_LETTER, 10, 0 },   { "STADIUM", 0x4C8A5E, IC_OVAL, 10, 3 },
    { "MARKET", 0xD5634F, IC_LETTER, 4, 2 },    { "MALL", 0xE09A4E, IC_LETTER, 7, 4 },
    { "SCHOOL", 0xD9B84F, IC_LETTER, 1, 4 },    { "HOTEL", 0x9A66B5, IC_LETTER, 3, 6 },
    { "CINEMA", 0x6A6AD6, IC_LETTER, 8, 7 },    { "HARBOUR", 0x4A8DBF, IC_WAVES, 5, 7 },
    { "CITY PARK", 0x3F8F4F, IC_TREES, 11, 6 },
};
static const int PARKS[][2] = { { 0, 1 }, { 8, 2 }, { 5, 5 }, { 0, 7 }, { 2, 3 } };

static const uint32_t ROOFS[] = { 0x7E6E66, 0x8A8A90, 0x6E7C86, 0x9C8878, 0x76867A, 0x8B7D8E, 0xA09282, 0x6F7F8F,
                                  0x9A8A6A, 0x7A7A7A };
static const uint32_t CAR_COLS[] = { 0xC94040, 0x3F6FCF, 0xE6E6E6, 0x3A3A3F, 0x5FAF5F, 0xD08A30, 0x8A4FB0,
                                     0x40B0B0, 0xB0B0B8, 0x7A4A2A };
static const uint32_t PAX_COLS[] = { 0xE05A7A, 0x5A8AE0, 0x6AC06A, 0xE0A040, 0xB070E0, 0x40C0C0, 0xF0F0F0 };
static const uint32_t TIER_COL[3] = { 0x4FD67F, 0xF2C53D, 0xF25A4A };

typedef struct {
    int type, land;
    uint32_t col;
    uint8_t deco[8];
} block_t;

typedef struct {
    float qx, qy;   /* on the road's centre line */
    int dir;        /* 0 +x, 1 +y, 2 -x, 3 -y */
    int ci, cj;     /* the next crossing */
    float speed, want, stun, honk_cd, vis_ang;
    uint32_t col;
    int near;       /* a near miss was counted; cleared when far again */
} car_t;

typedef struct {
    int on;
    float x, y, wait;
    int blk_i, blk_j, dest, tier;
    uint32_t col;
} pax_t;

typedef struct {
    int on, screen, scale;
    float x, y, vy, t, life;
    uint32_t col;
    char s[28];
} pop_t;

typedef struct {
    int type;
    float f0, f1, t, dur, vol, ph;
} voice_t;

typedef struct {
    float x, y, age;
} skid_t;

typedef struct {
    uint32_t rng;
    block_t blk[GRID_H][GRID_W];
    /* the cab */
    float px, py, ang, vx, vy, vf, vl;
    int gas, brake, drifting, on_kerb;
    float drift_t, shake, kerb_t;
    /* camera */
    float cx, cy;
    int cw, ch; /* picture size */
    car_t cars[NTRAFFIC];
    pax_t pax[NPAX];
    int riding, ride_dest, ride_tier;
    float ride_limit, ride_left, ride_d0;
    int money, money_shown, rides, combo, best, best_rides, new_best;
    float time_left;
    int last_sec;
    int state;
    float state_t, t;
    pop_t pops[NPOP];
    skid_t skid[NSKID];
    int skid_head, nskid;
    /* sound */
    voice_t voices[NVOICE];
    float eng_ph, eng_lp, sk_ph1, sk_ph2, sk_env;
    uint32_t nrng;
    float sound_level; /* RMS of the last tick (self-test) */
    /* input */
    unsigned btn, prev_btn, pressed;
    char best_path[640];
    long frames;
} taxi_t;

typedef struct {
    uint32_t *px;
    int w, h;
} canvas_t;

/* ------------------------------------------------------------------ */
/* little helpers                                                       */
/* ------------------------------------------------------------------ */

static uint32_t rnd(taxi_t *g)
{
    uint32_t x = g->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g->rng = x ? x : 0x9E3779B9u;
    return g->rng;
}

static float rndf(taxi_t *g) /* 0..1 */
{
    return (float)(rnd(g) >> 8) / 16777216.0f;
}

static int rndi(taxi_t *g, int n) /* 0..n-1 */
{
    return n <= 1 ? 0 : (int)(rnd(g) % (uint32_t)n);
}

static float wrap_pi(float a)
{
    while (a > (float)M_PI)
        a -= 2 * (float)M_PI;
    while (a < -(float)M_PI)
        a += 2 * (float)M_PI;
    return a;
}

static uint32_t shade(uint32_t c, int d) /* lighter (d > 0) or darker */
{
    int r = (int)((c >> 16) & 255) + d, gg = (int)((c >> 8) & 255) + d, b = (int)(c & 255) + d;
    return ((uint32_t)CLAMP(r, 0, 255) << 16) | ((uint32_t)CLAMP(gg, 0, 255) << 8) | (uint32_t)CLAMP(b, 0, 255);
}

static inline uint32_t blend(uint32_t dst, uint32_t src, int a)
{
    if (a >= 255)
        return 0xFF000000u | (src & 0xFFFFFF);
    uint32_t dr = (dst >> 16) & 255, dg = (dst >> 8) & 255, db = dst & 255;
    uint32_t sr = (src >> 16) & 255, sg = (src >> 8) & 255, sb = src & 255;
    dr += ((sr - dr) * (uint32_t)a) >> 8;
    dg += ((sg - dg) * (uint32_t)a) >> 8;
    db += ((sb - db) * (uint32_t)a) >> 8;
    return 0xFF000000u | (dr << 16) | (dg << 8) | db;
}

/* ---- block geometry (world pixels) ---- */

static void block_rect(int i, int j, int *x, int *y)
{
    *x = ROAD + i * PITCH;
    *y = ROAD + j * PITCH;
}

/* where a landmark's passengers are let out: the kerb on the road side */
static void land_point(int l, float *x, float *y)
{
    int bx, by;
    block_rect(LAND[l].bx, LAND[l].by, &bx, &by);
    *x = (float)bx + BLK / 2.0f;
    *y = LAND[l].by < GRID_H - 1 ? (float)by + BLK - KERB / 2.0f : (float)by + KERB / 2.0f;
}

/* ------------------------------------------------------------------ */
/* drawing into the picture                                             */
/* ------------------------------------------------------------------ */

static void c_rect(canvas_t *c, int x, int y, int w, int h, uint32_t col, int a)
{
    int x0 = MAX(x, 0), y0 = MAX(y, 0), x1 = MIN(x + w, c->w), y1 = MIN(y + h, c->h);
    if (x0 >= x1 || y0 >= y1)
        return;
    uint32_t v = 0xFF000000u | (col & 0xFFFFFF);
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = c->px + (size_t)yy * c->w;
        if (a >= 255) {
            for (int xx = x0; xx < x1; xx++)
                row[xx] = v;
        } else {
            for (int xx = x0; xx < x1; xx++)
                row[xx] = blend(row[xx], col, a);
        }
    }
}

static void c_span(canvas_t *c, int y, float xa, float xb, uint32_t col, int a)
{
    if (y < 0 || y >= c->h)
        return;
    int x0 = (int)ceilf(xa - 0.5f), x1 = (int)ceilf(xb - 0.5f);
    x0 = MAX(x0, 0);
    x1 = MIN(x1, c->w);
    if (x0 >= x1)
        return;
    uint32_t *row = c->px + (size_t)y * c->w;
    uint32_t v = 0xFF000000u | (col & 0xFFFFFF);
    if (a >= 255) {
        for (int x = x0; x < x1; x++)
            row[x] = v;
    } else {
        for (int x = x0; x < x1; x++)
            row[x] = blend(row[x], col, a);
    }
}

static void c_circle(canvas_t *c, float cx, float cy, float r, uint32_t col, int a)
{
    int y0 = (int)floorf(cy - r), y1 = (int)ceilf(cy + r);
    for (int y = MAX(y0, 0); y <= y1 && y < c->h; y++) {
        float dy = (float)y + 0.5f - cy;
        float d = r * r - dy * dy;
        if (d <= 0)
            continue;
        float hw = sqrtf(d);
        c_span(c, y, cx - hw, cx + hw, col, a);
    }
}

static void c_ring(canvas_t *c, float cx, float cy, float r, float th, uint32_t col, int a)
{
    float ri = r - th;
    int y0 = (int)floorf(cy - r), y1 = (int)ceilf(cy + r);
    for (int y = MAX(y0, 0); y <= y1 && y < c->h; y++) {
        float dy = (float)y + 0.5f - cy;
        float d = r * r - dy * dy;
        if (d <= 0)
            continue;
        float ow = sqrtf(d), di = ri * ri - dy * dy;
        if (di <= 0) {
            c_span(c, y, cx - ow, cx + ow, col, a);
        } else {
            float iw = sqrtf(di);
            c_span(c, y, cx - ow, cx - iw, col, a);
            c_span(c, y, cx + iw, cx + ow, col, a);
        }
    }
}

/* convex polygon, points x0 y0 x1 y1 ... */
static void c_poly(canvas_t *c, const float *p, int n, uint32_t col, int a)
{
    float ymin = p[1], ymax = p[1];
    for (int i = 1; i < n; i++) {
        ymin = fminf(ymin, p[2 * i + 1]);
        ymax = fmaxf(ymax, p[2 * i + 1]);
    }
    int y0 = MAX((int)floorf(ymin), 0), y1 = MIN((int)ceilf(ymax), c->h - 1);
    for (int y = y0; y <= y1; y++) {
        float sy = (float)y + 0.5f, xa = 1e9f, xb = -1e9f;
        for (int i = 0; i < n; i++) {
            float ax = p[2 * i], ay = p[2 * i + 1], bx = p[2 * ((i + 1) % n)], by = p[2 * ((i + 1) % n) + 1];
            if ((sy >= ay && sy < by) || (sy >= by && sy < ay)) {
                float x = ax + (sy - ay) * (bx - ax) / (by - ay);
                xa = fminf(xa, x);
                xb = fmaxf(xb, x);
            }
        }
        if (xa < xb)
            c_span(c, y, xa, xb, col, a);
    }
}

/* a rectangle hw x hh (half sizes) turned by ang, centred at (cx, cy) moved
 * by (ox, oy) in its own frame */
static void c_quad(canvas_t *c, float cx, float cy, float hw, float hh, float ang, float ox, float oy, uint32_t col,
                   int a)
{
    float ca = cosf(ang), sa = sinf(ang);
    float mx = cx + ox * ca - oy * sa, my = cy + ox * sa + oy * ca;
    float p[8] = { mx + hw * ca - hh * sa, my + hw * sa + hh * ca, mx - hw * ca - hh * sa, my - hw * sa + hh * ca,
                   mx - hw * ca + hh * sa, my - hw * sa - hh * ca, mx + hw * ca + hh * sa, my + hw * sa - hh * ca };
    c_poly(c, p, 4, col, a);
}

static void c_tri(canvas_t *c, float cx, float cy, float r, float ang, uint32_t col, int a)
{
    float p[6];
    for (int i = 0; i < 3; i++) {
        float t = ang + (float)i * 2.0944f;
        p[2 * i] = cx + cosf(t) * r;
        p[2 * i + 1] = cy + sinf(t) * r;
    }
    c_poly(c, p, 3, col, a);
}

/* ---- the 5 x 7 pixel font ---- */

static const struct {
    char ch;
    const char *rows; /* 7 rows of 5 */
} FONT[] = {
    { '0', ".###." "#...#" "#..##" "#.#.#" "##..#" "#...#" ".###." },
    { '1', "..#.." ".##.." "..#.." "..#.." "..#.." "..#.." ".###." },
    { '2', ".###." "#...#" "....#" "...#." "..#.." ".#..." "#####" },
    { '3', "#####" "...#." "..#.." "...#." "....#" "#...#" ".###." },
    { '4', "...#." "..##." ".#.#." "#..#." "#####" "...#." "...#." },
    { '5', "#####" "#...." "####." "....#" "....#" "#...#" ".###." },
    { '6', "..##." ".#..." "#...." "####." "#...#" "#...#" ".###." },
    { '7', "#####" "....#" "...#." "..#.." ".#..." ".#..." ".#..." },
    { '8', ".###." "#...#" "#...#" ".###." "#...#" "#...#" ".###." },
    { '9', ".###." "#...#" "#...#" ".####" "....#" "...#." ".##.." },
    { 'A', ".###." "#...#" "#...#" "#####" "#...#" "#...#" "#...#" },
    { 'B', "####." "#...#" "#...#" "####." "#...#" "#...#" "####." },
    { 'C', ".###." "#...#" "#...." "#...." "#...." "#...#" ".###." },
    { 'D', "###.." "#..#." "#...#" "#...#" "#...#" "#..#." "###.." },
    { 'E', "#####" "#...." "#...." "####." "#...." "#...." "#####" },
    { 'F', "#####" "#...." "#...." "####." "#...." "#...." "#...." },
    { 'G', ".###." "#...#" "#...." "#.###" "#...#" "#...#" ".####" },
    { 'H', "#...#" "#...#" "#...#" "#####" "#...#" "#...#" "#...#" },
    { 'I', ".###." "..#.." "..#.." "..#.." "..#.." "..#.." ".###." },
    { 'J', "..###" "...#." "...#." "...#." "...#." "#..#." ".##.." },
    { 'K', "#...#" "#..#." "#.#.." "##..." "#.#.." "#..#." "#...#" },
    { 'L', "#...." "#...." "#...." "#...." "#...." "#...." "#####" },
    { 'M', "#...#" "##.##" "#.#.#" "#.#.#" "#...#" "#...#" "#...#" },
    { 'N', "#...#" "#...#" "##..#" "#.#.#" "#..##" "#...#" "#...#" },
    { 'O', ".###." "#...#" "#...#" "#...#" "#...#" "#...#" ".###." },
    { 'P', "####." "#...#" "#...#" "####." "#...." "#...." "#...." },
    { 'Q', ".###." "#...#" "#...#" "#...#" "#.#.#" "#..#." ".##.#" },
    { 'R', "####." "#...#" "#...#" "####." "#.#.." "#..#." "#...#" },
    { 'S', ".####" "#...." "#...." ".###." "....#" "....#" "####." },
    { 'T', "#####" "..#.." "..#.." "..#.." "..#.." "..#.." "..#.." },
    { 'U', "#...#" "#...#" "#...#" "#...#" "#...#" "#...#" ".###." },
    { 'V', "#...#" "#...#" "#...#" "#...#" "#...#" ".#.#." "..#.." },
    { 'W', "#...#" "#...#" "#...#" "#.#.#" "#.#.#" "##.##" "#...#" },
    { 'X', "#...#" "#...#" ".#.#." "..#.." ".#.#." "#...#" "#...#" },
    { 'Y', "#...#" "#...#" ".#.#." "..#.." "..#.." "..#.." "..#.." },
    { 'Z', "#####" "....#" "...#." "..#.." ".#..." "#...." "#####" },
    { '$', "..#.." ".####" "#.#.." ".###." "..#.#" "####." "..#.." },
    { '+', "....." "..#.." "..#.." "#####" "..#.." "..#.." "....." },
    { '-', "....." "....." "....." "#####" "....." "....." "....." },
    { ':', "....." "..#.." "..#.." "....." "..#.." "..#.." "....." },
    { '!', "..#.." "..#.." "..#.." "..#.." "..#.." "....." "..#.." },
    { '.', "....." "....." "....." "....." "....." ".##.." ".##.." },
    { ',', "....." "....." "....." "....." ".##.." "..#.." ".#..." },
    { '\'', ".##.." "..#.." ".#..." "....." "....." "....." "....." },
    { '/', "....#" "...#." "...#." "..#.." ".#..." ".#..." "#...." },
    { '%', "##..#" "##.#." "...#." "..#.." ".#..." "#.##." "#..##" },
    { '>', ".#..." "..#.." "...#." "....#" "...#." "..#.." ".#..." },
    { '?', ".###." "#...#" "....#" "...#." "..#.." "....." "..#.." },
};

static const char *glyph(char ch)
{
    if (ch >= 'a' && ch <= 'z')
        ch = (char)(ch - 'a' + 'A');
    for (size_t i = 0; i < ARRAY_LEN(FONT); i++)
        if (FONT[i].ch == ch)
            return FONT[i].rows;
    return NULL;
}

static int ptext_w(int sc, const char *s)
{
    int n = (int)strlen(s);
    return n ? n * 6 * sc - sc : 0;
}

static void ptext(canvas_t *c, int x, int y, int sc, uint32_t col, int a, const char *s)
{
    for (; *s; s++, x += 6 * sc) {
        const char *g = glyph(*s);
        if (!g)
            continue;
        for (int r = 0; r < 7; r++)
            for (int k = 0; k < 5; k++)
                if (g[r * 5 + k] == '#')
                    c_rect(c, x + k * sc, y + r * sc, sc, sc, col, a);
    }
}

/* with a dark shadow; returns the width */
static int ptext_sh(canvas_t *c, int x, int y, int sc, uint32_t col, int a, const char *s)
{
    int d = MAX(1, sc / 2);
    ptext(c, x + d, y + d, sc, 0x000000, a * 3 / 4, s);
    ptext(c, x, y, sc, col, a, s);
    return ptext_w(sc, s);
}

static void ptext_c(canvas_t *c, int cx, int y, int sc, uint32_t col, int a, const char *s)
{
    ptext_sh(c, cx - ptext_w(sc, s) / 2, y, sc, col, a, s);
}

/* ------------------------------------------------------------------ */
/* sound                                                                */
/* ------------------------------------------------------------------ */

static void voice(taxi_t *g, int type, float f0, float f1, float dur, float vol, float delay)
{
    int at = -1;
    for (int i = 0; i < NVOICE; i++)
        if (g->voices[i].dur <= 0) {
            at = i;
            break;
        }
    if (at < 0) { /* the oldest goes */
        at = 0;
        for (int i = 1; i < NVOICE; i++)
            if (g->voices[i].t > g->voices[at].t)
                at = i;
    }
    g->voices[at] = (voice_t){ type, f0, f1, -delay, dur, vol, 0 };
}

static void snd_pickup(taxi_t *g)
{
    voice(g, W_SINE, 523, 523, 0.09f, 0.22f, 0);
    voice(g, W_SINE, 659, 659, 0.09f, 0.22f, 0.08f);
    voice(g, W_SINE, 784, 784, 0.16f, 0.22f, 0.16f);
}

static void snd_cash(taxi_t *g, int rating)
{
    voice(g, W_NOISE, 0, 0, 0.05f, 0.25f, 0);
    voice(g, W_SQUARE, 1046, 1046, 0.07f, 0.12f, 0.03f);
    voice(g, W_SINE, 1568, 1568, 0.22f, 0.2f, 0.1f);
    if (rating >= 1) {
        voice(g, W_SINE, 784, 784, 0.08f, 0.16f, 0.3f);
        voice(g, W_SINE, 988, 988, 0.08f, 0.16f, 0.38f);
        voice(g, W_SINE, 1175, 1175, 0.08f, 0.16f, 0.46f);
        voice(g, W_SINE, 1568, 1568, 0.25f, 0.18f, 0.54f);
    }
    if (rating >= 2)
        voice(g, W_SINE, 2093, 2093, 0.3f, 0.14f, 0.7f);
}

static void snd_crash(taxi_t *g, float strength)
{
    float v = CLAMP(strength, 0.2f, 1.0f);
    voice(g, W_NOISE, 0, 0, 0.14f, 0.45f * v, 0);
    voice(g, W_SINE, 110, 40, 0.25f, 0.5f * v, 0);
}

/* the engine, the tyres and the one-shot sounds of one tick, stereo S16 */
static void synth(taxi_t *g, int16_t *out)
{
    float speed = fabsf(g->vf);
    int idle = g->state != ST_PLAY && g->state != ST_TIMEUP;
    float ef = 48.0f + fminf(speed, 300.0f) * 0.52f;
    float ev = idle ? 0.025f : g->gas ? 0.11f : 0.065f;
    float slip = fabsf(g->vl);
    float sk_target = slip > 35 && speed > 60 ? fminf(1.0f, (slip - 35) / 60.0f) : 0.0f;
    float acc2 = 0;
    for (int i = 0; i < AFRAMES; i++) {
        /* engine: a buzzy pulse through a low-pass */
        g->eng_ph += ef / RATE;
        if (g->eng_ph >= 1)
            g->eng_ph -= 1;
        float e = (g->eng_ph < 0.5f ? 1.0f : -1.0f) * 0.6f + (g->eng_ph * 2 - 1) * 0.4f;
        g->eng_lp += (e - g->eng_lp) * 0.09f;
        float s = g->eng_lp * ev;
        /* tyres */
        g->sk_env += (sk_target - g->sk_env) * 0.002f;
        if (g->sk_env > 0.002f) {
            g->nrng = g->nrng * 1664525u + 1013904223u;
            float n = (float)(int32_t)g->nrng / 2147483648.0f;
            g->sk_ph1 += 870.0f / RATE;
            g->sk_ph2 += 1310.0f / RATE;
            if (g->sk_ph1 >= 1)
                g->sk_ph1 -= 1;
            if (g->sk_ph2 >= 1)
                g->sk_ph2 -= 1;
            float sq = sinf(g->sk_ph1 * 6.2832f) * 0.6f + sinf(g->sk_ph2 * 6.2832f) * 0.4f;
            s += sq * (0.7f + 0.3f * n) * 0.16f * g->sk_env;
        }
        /* kerb rumble */
        if (g->on_kerb && speed > 20) {
            g->nrng = g->nrng * 1664525u + 1013904223u;
            s += ((float)(int32_t)g->nrng / 2147483648.0f) * 0.05f;
        }
        /* one-shot voices */
        for (int v = 0; v < NVOICE; v++) {
            voice_t *vc = &g->voices[v];
            if (vc->dur <= 0)
                continue;
            vc->t += 1.0f / RATE;
            if (vc->t < 0)
                continue;
            if (vc->t >= vc->dur) {
                vc->dur = 0;
                continue;
            }
            float k = vc->t / vc->dur;
            float env = k < 0.08f ? k / 0.08f : 1.0f - (k - 0.08f) / 0.92f;
            float f = vc->f0 + (vc->f1 - vc->f0) * k;
            float w;
            if (vc->type == W_NOISE) {
                g->nrng = g->nrng * 1664525u + 1013904223u;
                w = (float)(int32_t)g->nrng / 2147483648.0f;
            } else {
                vc->ph += f / RATE;
                if (vc->ph >= 1)
                    vc->ph -= 1;
                w = vc->type == W_SINE     ? sinf(vc->ph * 6.2832f)
                    : vc->type == W_SQUARE ? (vc->ph < 0.5f ? 0.6f : -0.6f)
                                           : vc->ph * 2 - 1;
            }
            s += w * env * vc->vol;
        }
        s = CLAMP(s, -1.0f, 1.0f);
        acc2 += s * s;
        int16_t o = (int16_t)(s * 0.75f * 32767.0f);
        out[2 * i] = o;
        out[2 * i + 1] = o;
    }
    g->sound_level = sqrtf(acc2 / AFRAMES);
}

/* ------------------------------------------------------------------ */
/* the world                                                            */
/* ------------------------------------------------------------------ */

static void pop_world(taxi_t *g, float x, float y, int scale, uint32_t col, const char *s)
{
    int at = 0;
    for (int i = 0; i < NPOP; i++)
        if (!g->pops[i].on) {
            at = i;
            break;
        }
    pop_t *p = &g->pops[at];
    *p = (pop_t){ .on = 1, .screen = 0, .scale = scale, .x = x, .y = y, .vy = -22, .t = 0, .life = 1.4f, .col = col };
    str_copy(p->s, sizeof p->s, s);
}

static void pop_screen(taxi_t *g, float fy, int scale, uint32_t col, const char *s)
{
    /* the newer messages push the older ones up */
    for (int i = 0; i < NPOP; i++)
        if (g->pops[i].on && g->pops[i].screen)
            g->pops[i].y -= (float)(9 * scale);
    int at = 0;
    for (int i = 0; i < NPOP; i++)
        if (!g->pops[i].on) {
            at = i;
            break;
        }
    pop_t *p = &g->pops[at];
    *p = (pop_t){ .on = 1, .screen = 1, .scale = scale, .x = (float)g->cw / 2, .y = fy * (float)g->ch, .vy = -6,
                  .t = 0, .life = 1.6f, .col = col };
    str_copy(p->s, sizeof p->s, s);
}

static void build_city(taxi_t *g)
{
    g->rng = 0xC0FFEE42u;
    for (int j = 0; j < GRID_H; j++)
        for (int i = 0; i < GRID_W; i++) {
            block_t *b = &g->blk[j][i];
            b->type = BT_BUILDING;
            b->land = -1;
            b->col = ROOFS[rndi(g, (int)ARRAY_LEN(ROOFS))];
            for (int k = 0; k < 8; k++)
                b->deco[k] = (uint8_t)rndi(g, 256);
        }
    for (size_t k = 0; k < ARRAY_LEN(PARKS); k++)
        g->blk[PARKS[k][1]][PARKS[k][0]].type = BT_PARK;
    for (int l = 0; l < NLAND; l++) {
        block_t *b = &g->blk[LAND[l].by][LAND[l].bx];
        b->type = BT_LAND;
        b->land = l;
        b->col = LAND[l].col;
    }
}

static int dir_dx(int d)
{
    return d == 0 ? 1 : d == 2 ? -1 : 0;
}

static int dir_dy(int d)
{
    return d == 1 ? 1 : d == 3 ? -1 : 0;
}

static void car_place(taxi_t *g, car_t *c)
{
    for (int tries = 0; tries < 50; tries++) {
        int ci = rndi(g, GRID_W + 1), cj = rndi(g, GRID_H + 1), d = rndi(g, 4);
        int ni = ci + dir_dx(d), nj = cj + dir_dy(d);
        if (ni < 0 || ni > GRID_W || nj < 0 || nj > GRID_H)
            continue;
        float f = rndf(g);
        c->qx = (float)(ci * PITCH + ROAD / 2) + (float)dir_dx(d) * f * PITCH;
        c->qy = (float)(cj * PITCH + ROAD / 2) + (float)dir_dy(d) * f * PITCH;
        c->dir = d;
        c->ci = ni;
        c->cj = nj;
        float dx = c->qx - g->px, dy = c->qy - g->py;
        if (dx * dx + dy * dy < 120 * 120)
            continue;
        c->want = 55 + rndf(g) * 45;
        c->speed = c->want;
        c->stun = 0;
        c->honk_cd = 0;
        c->near = 0;
        c->vis_ang = atan2f((float)dir_dy(d), (float)dir_dx(d));
        c->col = CAR_COLS[rndi(g, (int)ARRAY_LEN(CAR_COLS))];
        return;
    }
}

static void car_pos(const car_t *c, float *x, float *y)
{
    *x = c->qx - (float)dir_dy(c->dir) * LANE;
    *y = c->qy + (float)dir_dx(c->dir) * LANE;
}

static int pax_count(const taxi_t *g)
{
    int n = 0;
    for (int i = 0; i < NPAX; i++)
        n += g->pax[i].on;
    return n;
}

static int tier_of(float d)
{
    return d < 500 ? 0 : d < 900 ? 1 : 2;
}

/* a new passenger at a kerb, min_d..max_d from the cab */
static void pax_spawn(taxi_t *g, float min_d, float max_d)
{
    int at = -1;
    for (int i = 0; i < NPAX; i++)
        if (!g->pax[i].on) {
            at = i;
            break;
        }
    if (at < 0)
        return;
    for (int tries = 0; tries < 60; tries++) {
        int i = rndi(g, GRID_W), j = rndi(g, GRID_H), edge = rndi(g, 4);
        int bx, by;
        block_rect(i, j, &bx, &by);
        float along = 18 + rndf(g) * (BLK - 36);
        float x, y;
        switch (edge) {
        case 0: x = (float)bx + along; y = (float)by + KERB / 2.0f; break;
        case 1: x = (float)bx + along; y = (float)by + BLK - KERB / 2.0f; break;
        case 2: x = (float)bx + KERB / 2.0f; y = (float)by + along; break;
        default: x = (float)bx + BLK - KERB / 2.0f; y = (float)by + along; break;
        }
        float dx = x - g->px, dy = y - g->py, d = sqrtf(dx * dx + dy * dy);
        if (d < min_d || d > max_d)
            continue;
        int clash = 0;
        for (int k = 0; k < NPAX; k++)
            if (g->pax[k].on && g->pax[k].blk_i == i && g->pax[k].blk_j == j)
                clash = 1;
        if (clash)
            continue;
        /* a destination at least 300 away, not this block */
        int dest = -1;
        for (int t = 0; t < 20 && dest < 0; t++) {
            int l = rndi(g, NLAND);
            if (LAND[l].bx == i && LAND[l].by == j)
                continue;
            float lx, ly;
            land_point(l, &lx, &ly);
            float ddx = lx - x, ddy = ly - y;
            if (ddx * ddx + ddy * ddy >= 300 * 300)
                dest = l;
        }
        if (dest < 0)
            continue;
        float lx, ly;
        land_point(dest, &lx, &ly);
        pax_t *p = &g->pax[at];
        p->on = 1;
        p->x = x;
        p->y = y;
        p->blk_i = i;
        p->blk_j = j;
        p->dest = dest;
        p->tier = tier_of(hypotf(lx - x, ly - y));
        p->wait = 28 + rndf(g) * 16;
        p->col = PAX_COLS[rndi(g, (int)ARRAY_LEN(PAX_COLS))];
        return;
    }
}

static void load_best(taxi_t *g)
{
    g->best = g->best_rides = 0;
    if (!g->best_path[0])
        return;
    char buf[200];
    if (read_small_file(g->best_path, buf, sizeof buf) < 0)
        return;
    int b = 0, r = 0;
    if (sscanf(buf, "best %d rides %d", &b, &r) >= 1) {
        g->best = MAX(b, 0);
        g->best_rides = MAX(r, 0);
    }
}

static void save_best(taxi_t *g)
{
    if (!g->best_path[0])
        return;
    char buf[80];
    int n = snprintf(buf, sizeof buf, "best %d rides %d\n", g->best, g->best_rides);
    if (write_file_atomic(g->best_path, buf, (size_t)n) < 0)
        LOG("cab rush: cannot save %s", g->best_path);
}

static void reset_cab(taxi_t *g)
{
    g->px = 6 * PITCH + ROAD / 2.0f;
    g->py = 4 * PITCH + ROAD / 2.0f + LANE;
    g->ang = 0;
    g->vx = g->vy = g->vf = g->vl = 0;
    g->gas = g->brake = g->drifting = g->on_kerb = 0;
    g->drift_t = g->shake = g->kerb_t = 0;
    g->cx = g->px;
    g->cy = g->py;
}

static void new_world(taxi_t *g)
{
    build_city(g);
    g->rng ^= (uint32_t)time(NULL);
    reset_cab(g);
    for (int i = 0; i < NTRAFFIC; i++)
        car_place(g, &g->cars[i]);
    memset(g->pax, 0, sizeof g->pax);
    memset(g->pops, 0, sizeof g->pops);
    memset(g->voices, 0, sizeof g->voices);
    g->nskid = g->skid_head = 0;
    g->riding = 0;
    g->money = g->money_shown = g->rides = g->combo = 0;
    g->new_best = 0;
    g->time_left = START_TIME;
    g->last_sec = (int)START_TIME;
    g->state = ST_TITLE;
    g->state_t = 0;
}

static void start_game(taxi_t *g)
{
    reset_cab(g);
    for (int i = 0; i < NTRAFFIC; i++) {
        float x, y;
        car_pos(&g->cars[i], &x, &y);
        if (hypotf(x - g->px, y - g->py) < 140)
            car_place(g, &g->cars[i]);
    }
    memset(g->pax, 0, sizeof g->pax);
    memset(g->pops, 0, sizeof g->pops);
    g->nskid = g->skid_head = 0;
    g->riding = 0;
    g->money = g->money_shown = g->rides = g->combo = 0;
    g->new_best = 0;
    g->time_left = START_TIME;
    g->last_sec = (int)START_TIME;
    g->state = ST_PLAY;
    g->state_t = 0;
    pax_spawn(g, 220, 480);
    pax_spawn(g, 300, 700);
    pax_spawn(g, 300, 1200);
    pop_screen(g, 0.42f, 5, 0xFFFFFF, "GO!");
    voice(g, W_SQUARE, 660, 660, 0.1f, 0.15f, 0);
    voice(g, W_SQUARE, 880, 880, 0.25f, 0.15f, 0.12f);
}

static void end_game(taxi_t *g)
{
    g->state = ST_TIMEUP;
    g->state_t = 0;
    g->riding = 0;
    g->gas = g->brake = 0;
    voice(g, W_SQUARE, 440, 330, 0.5f, 0.2f, 0);
    voice(g, W_SQUARE, 330, 220, 0.7f, 0.2f, 0.45f);
    if (g->money > g->best) {
        g->best = g->money;
        g->best_rides = g->rides;
        g->new_best = 1;
        save_best(g);
    }
}

/* ---- the cab's physics ---- */

static void push_out_rect(taxi_t *g, float x0, float y0, float x1, float y1)
{
    float qx = CLAMP(g->px, x0, x1), qy = CLAMP(g->py, y0, y1);
    float dx = g->px - qx, dy = g->py - qy, d2 = dx * dx + dy * dy;
    if (d2 >= CAR_R * CAR_R)
        return;
    float nx, ny, d;
    if (d2 < 0.0001f) { /* the centre is inside: leave by the nearest side */
        float l = g->px - x0, r = x1 - g->px, t = g->py - y0, b = y1 - g->py;
        float m = fminf(fminf(l, r), fminf(t, b));
        nx = m == l ? -1 : m == r ? 1 : 0;
        ny = m == t ? -1 : m == b ? 1 : 0;
        d = -m;
    } else {
        d = sqrtf(d2);
        nx = dx / d;
        ny = dy / d;
    }
    g->px += nx * (CAR_R - d);
    g->py += ny * (CAR_R - d);
    float vn = g->vx * nx + g->vy * ny;
    if (vn < 0) {
        g->vx -= 1.3f * vn * nx;
        g->vy -= 1.3f * vn * ny;
        g->vx *= 0.8f;
        g->vy *= 0.8f;
        if (-vn > 70) {
            snd_crash(g, -vn / 260.0f);
            g->shake = fminf(6, -vn / 40);
        } else if (-vn > 25) {
            voice(g, W_NOISE, 0, 0, 0.05f, 0.12f, 0);
        }
    }
}

static void step_cab(taxi_t *g, int control)
{
    unsigned b = control ? g->btn : 0;
    int gas = (b & (GB_UP | GB_A)) != 0, brake = (b & (GB_DOWN | GB_B)) != 0;
    float steer = ((b & GB_RIGHT) ? 1.0f : 0.0f) - ((b & GB_LEFT) ? 1.0f : 0.0f);
    float fx = cosf(g->ang), fy = sinf(g->ang);
    float vf = g->vx * fx + g->vy * fy, vl = -g->vx * fy + g->vy * fx;
    g->gas = gas && !brake;
    g->brake = brake;
    if (gas && !brake) {
        vf += (vf < 0 ? 320.0f : vf < 120 ? 190.0f : 150.0f) * DT;
        vf = fminf(vf, 265.0f);
    } else if (brake) {
        if (vf > 4)
            vf = fmaxf(0, vf - 330.0f * DT);
        else
            vf = fmaxf(-75.0f, vf - 110.0f * DT);
    } else {
        float f = fminf(fabsf(vf), 65.0f * DT);
        vf -= vf > 0 ? f : -f;
    }
    if (g->on_kerb) {
        vf *= powf(0.35f, DT);
        vl *= powf(0.35f, DT);
    }
    float sp = fabsf(vf);
    float turn = steer * 3.1f * fminf(1.0f, sp / 105.0f) * (vf < 0 ? -1.0f : 1.0f);
    g->ang += turn * DT;
    /* grip: braking hard at speed lets the tail slide (a drift) */
    float keep = brake && sp > 110 ? 0.3f : 0.012f;
    vl *= powf(keep, DT);
    fx = cosf(g->ang);
    fy = sinf(g->ang);
    g->vx = fx * vf - fy * vl;
    g->vy = fy * vf + fx * vl;
    g->vf = vf;
    g->vl = vl;
    g->px += g->vx * DT;
    g->py += g->vy * DT;

    /* skid marks and the drift bonus */
    int drifting = fabsf(vl) > 40 && sp > 70;
    if (drifting) {
        g->drift_t += DT;
        skid_t *s = &g->skid[g->skid_head];
        float lx = -fy, ly = fx;
        s->x = g->px - fx * 7 + lx * 5;
        s->y = g->py - fy * 7 + ly * 5;
        s->age = 0;
        g->skid_head = (g->skid_head + 1) % NSKID;
        s = &g->skid[g->skid_head];
        s->x = g->px - fx * 7 - lx * 5;
        s->y = g->py - fy * 7 - ly * 5;
        s->age = 0;
        g->skid_head = (g->skid_head + 1) % NSKID;
        g->nskid = MIN(g->nskid + 2, NSKID);
    } else if (g->drift_t > 0) {
        if (g->drift_t > 0.5f && g->state == ST_PLAY) {
            int bonus = g->drift_t > 1.2f ? 4 : 2;
            g->money += bonus;
            char s[24];
            snprintf(s, sizeof s, "DRIFT +$%d", bonus);
            pop_world(g, g->px, g->py - 16, 2, 0xF2C53D, s);
        }
        g->drift_t = 0;
    }
    g->drifting = drifting;

    /* the world's edge, and the buildings around the cab */
    float r = CAR_R;
    if (g->px < r) {
        g->px = r;
        if (g->vx < 0) {
            g->vx = -g->vx * 0.3f;
            if (fabsf(g->vx) > 25)
                snd_crash(g, fabsf(g->vx) / 300.0f);
        }
    }
    if (g->px > WX - r) {
        g->px = WX - r;
        if (g->vx > 0) {
            g->vx = -g->vx * 0.3f;
            if (fabsf(g->vx) > 25)
                snd_crash(g, fabsf(g->vx) / 300.0f);
        }
    }
    if (g->py < r) {
        g->py = r;
        if (g->vy < 0) {
            g->vy = -g->vy * 0.3f;
            if (fabsf(g->vy) > 25)
                snd_crash(g, fabsf(g->vy) / 300.0f);
        }
    }
    if (g->py > WY - r) {
        g->py = WY - r;
        if (g->vy > 0) {
            g->vy = -g->vy * 0.3f;
            if (fabsf(g->vy) > 25)
                snd_crash(g, fabsf(g->vy) / 300.0f);
        }
    }
    int bi = (int)floorf((g->px - ROAD) / PITCH), bj = (int)floorf((g->py - ROAD) / PITCH);
    int kerb = 0;
    for (int j = bj - 1; j <= bj + 1; j++)
        for (int i = bi - 1; i <= bi + 1; i++) {
            if (i < 0 || j < 0 || i >= GRID_W || j >= GRID_H)
                continue;
            int bx, by;
            block_rect(i, j, &bx, &by);
            push_out_rect(g, (float)(bx + KERB), (float)(by + KERB), (float)(bx + BLK - KERB), (float)(by + BLK - KERB));
            if (g->px > bx && g->px < bx + BLK && g->py > by && g->py < by + BLK)
                kerb = 1;
        }
    if (kerb && !g->on_kerb && sp > 40)
        voice(g, W_NOISE, 0, 0, 0.06f, 0.18f, 0);
    g->on_kerb = kerb;
    g->vf = g->vx * cosf(g->ang) + g->vy * sinf(g->ang);
    g->vl = -g->vx * sinf(g->ang) + g->vy * cosf(g->ang);
}

/* ---- traffic ---- */

static void step_traffic(taxi_t *g)
{
    for (int n = 0; n < NTRAFFIC; n++) {
        car_t *c = &g->cars[n];
        float dx = (float)dir_dx(c->dir), dy = (float)dir_dy(c->dir);
        float x, y;
        car_pos(c, &x, &y);
        float want = c->want;
        if (c->stun > 0) {
            c->stun -= DT;
            want = 0;
        }
        c->honk_cd -= DT;
        /* a car ahead in the same lane */
        for (int m = 0; m < NTRAFFIC; m++) {
            if (m == n || g->cars[m].dir != c->dir)
                continue;
            float ox, oy;
            car_pos(&g->cars[m], &ox, &oy);
            float along = (ox - x) * dx + (oy - y) * dy, lat = fabsf((ox - x) * dy - (oy - y) * dx);
            if (along > 0 && along < 48 && lat < 6) {
                want = fminf(want, g->cars[m].speed * 0.9f);
                if (along < 26)
                    want = 0;
            }
        }
        /* the cab ahead */
        float along = (g->px - x) * dx + (g->py - y) * dy, lat = fabsf((g->px - x) * dy - (g->py - y) * dx);
        if (along > 0 && along < 60 && lat < 15) {
            want = 0;
            if (c->honk_cd <= 0 && along < 45 && g->state == ST_PLAY) {
                c->honk_cd = 2.5f + rndf(g) * 2;
                voice(g, W_SQUARE, 300 + (float)(n % 4) * 40, 300 + (float)(n % 4) * 40, 0.18f, 0.07f, 0);
            }
        }
        c->speed += CLAMP(want - c->speed, -260.0f * DT, 70.0f * DT);
        c->qx += dx * c->speed * DT;
        c->qy += dy * c->speed * DT;
        /* the crossing ahead: passed it? */
        float ccx = (float)(c->ci * PITCH + ROAD / 2), ccy = (float)(c->cj * PITCH + ROAD / 2);
        float over = (c->qx - ccx) * dx + (c->qy - ccy) * dy;
        if (over >= 0) {
            int opts[3] = { c->dir, (c->dir + 1) % 4, (c->dir + 3) % 4 }, ok[3], nok = 0;
            for (int k = 0; k < 3; k++) {
                int ni = c->ci + dir_dx(opts[k]), nj = c->cj + dir_dy(opts[k]);
                ok[k] = ni >= 0 && ni <= GRID_W && nj >= 0 && nj <= GRID_H;
                nok += ok[k];
            }
            int pick = c->dir;
            if (nok) {
                float r = rndf(g);
                int want_k = r < 0.55f ? 0 : r < 0.78f ? 1 : 2;
                for (int k = 0; k < 3; k++) {
                    int kk = (want_k + k) % 3;
                    if (ok[kk]) {
                        pick = opts[kk];
                        break;
                    }
                }
            } else {
                pick = (c->dir + 2) % 4; /* a dead end: turn round */
            }
            c->dir = pick;
            c->qx = ccx + (float)dir_dx(pick) * over;
            c->qy = ccy + (float)dir_dy(pick) * over;
            c->ci += dir_dx(pick);
            c->cj += dir_dy(pick);
        }
        float ta = atan2f((float)dir_dy(c->dir), (float)dir_dx(c->dir));
        c->vis_ang += wrap_pi(ta - c->vis_ang) * fminf(1.0f, 9.0f * DT);

        /* hitting the cab, or just missing it */
        car_pos(c, &x, &y);
        float ddx = g->px - x, ddy = g->py - y, d = sqrtf(ddx * ddx + ddy * ddy);
        if (d < 2 * CAR_R && d > 0.01f) {
            float nx = ddx / d, ny = ddy / d;
            g->px = x + nx * 2 * CAR_R;
            g->py = y + ny * 2 * CAR_R;
            float cvx = dx * c->speed, cvy = dy * c->speed;
            float vn = (g->vx - cvx) * nx + (g->vy - cvy) * ny;
            if (vn < 0) {
                g->vx -= 1.4f * vn * nx;
                g->vy -= 1.4f * vn * ny;
                g->vx *= 0.65f;
                g->vy *= 0.65f;
                if (-vn > 50) {
                    snd_crash(g, -vn / 220.0f);
                    g->shake = fminf(6, -vn / 35);
                }
            }
            c->stun = 1.3f;
            c->speed = 0;
        } else if (d < 2 * CAR_R + 11 && !c->near && c->stun <= 0 && fabsf(g->vf) > 150 && g->state == ST_PLAY) {
            c->near = 1;
            g->money += 2;
            pop_world(g, g->px, g->py - 16, 2, 0xF2C53D, "CLOSE! +$2");
            voice(g, W_NOISE, 0, 0, 0.09f, 0.1f, 0);
        } else if (d > 70) {
            c->near = 0;
        }
    }
}

/* ---- passengers and rides ---- */

static void step_rides(taxi_t *g)
{
    float sp = fabsf(g->vf);
    for (int i = 0; i < NPAX; i++) {
        pax_t *p = &g->pax[i];
        if (!p->on)
            continue;
        p->wait -= DT;
        if (p->wait <= 0 && hypotf(p->x - g->px, p->y - g->py) > 200) {
            p->on = 0; /* gave up; someone else appears elsewhere */
            continue;
        }
        if (!g->riding && sp < 45 && hypotf(p->x - g->px, p->y - g->py) < 32) {
            float lx, ly;
            land_point(p->dest, &lx, &ly);
            g->riding = 1;
            g->ride_dest = p->dest;
            g->ride_tier = p->tier;
            g->ride_d0 = hypotf(lx - g->px, ly - g->py);
            g->ride_limit = 5.0f + g->ride_d0 / 105.0f;
            g->ride_left = g->ride_limit;
            p->on = 0;
            snd_pickup(g);
            char s[40];
            snprintf(s, sizeof s, "TO THE %s!", LAND[p->dest].name);
            pop_screen(g, 0.3f, 3, TIER_COL[p->tier], s);
        }
    }
    if (g->riding) {
        g->ride_left -= DT;
        float lx, ly;
        land_point(g->ride_dest, &lx, &ly);
        float d = hypotf(lx - g->px, ly - g->py);
        if (d < 36 && sp < 45) {
            float f = g->ride_left / g->ride_limit;
            int rating = f >= 0.45f ? 2 : f >= 0.2f ? 1 : 0;
            float fare = 2.0f + g->ride_d0 * 0.022f;
            fare *= rating == 2 ? 1.5f : rating == 1 ? 1.2f : 1.0f;
            if (rating >= 1)
                g->combo++;
            else
                g->combo = 0;
            fare *= 1.0f + 0.1f * (float)MIN(g->combo, 10);
            int fi = (int)(fare + 0.5f);
            int tb = rating == 2 ? 5 : rating == 1 ? 3 : 1;
            g->money += fi;
            g->rides++;
            g->time_left += (float)tb;
            g->riding = 0;
            snd_cash(g, rating);
            char s[40];
            snprintf(s, sizeof s, "+$%d", fi);
            pop_world(g, g->px, g->py - 18, 3, 0x4FD67F, s);
            snprintf(s, sizeof s, "%s +%dS", rating == 2 ? "SPEEDY!" : rating == 1 ? "GOOD!" : "OK", tb);
            pop_screen(g, 0.3f, 3, rating == 2 ? 0x4FD67F : rating == 1 ? 0xF2C53D : 0xFFFFFF, s);
            if (g->combo >= 2) {
                snprintf(s, sizeof s, "COMBO X%d", g->combo);
                pop_screen(g, 0.3f, 2, 0xFF9F43, s);
            }
        } else if (g->ride_left <= 0) {
            g->riding = 0;
            g->combo = 0;
            pop_screen(g, 0.3f, 3, 0xF25A4A, "TOO SLOW! THEY GOT OUT");
            voice(g, W_SQUARE, 420, 300, 0.25f, 0.15f, 0);
            voice(g, W_SQUARE, 300, 200, 0.35f, 0.15f, 0.22f);
        }
    }
    if (pax_count(g) < NPAX && rndf(g) < 0.9f * DT)
        pax_spawn(g, 160, 1400);
}

static void step(taxi_t *g)
{
    g->pressed = g->btn & ~g->prev_btn;
    g->prev_btn = g->btn;
    g->t += DT;
    g->state_t += DT;
    g->frames++;
    int play = g->state == ST_PLAY;

    switch (g->state) {
    case ST_TITLE:
        if (g->pressed & (GB_A | GB_START))
            start_game(g);
        break;
    case ST_PLAY:
        g->time_left -= DT;
        if (g->time_left <= 0) {
            g->time_left = 0;
            end_game(g);
        } else {
            int sec = (int)ceilf(g->time_left);
            if (sec != g->last_sec && sec <= 10) {
                voice(g, W_SINE, sec <= 3 ? 1400 : 1100, sec <= 3 ? 1400 : 1100, 0.05f, 0.14f, 0);
            }
            g->last_sec = sec;
        }
        if (g->pressed & GB_SELECT) {
            voice(g, W_SQUARE, 392, 392, 0.22f, 0.12f, 0);
            voice(g, W_SQUARE, 494, 494, 0.22f, 0.12f, 0);
        }
        break;
    case ST_TIMEUP:
        if (g->state_t > 2.2f) {
            g->state = ST_RESULTS;
            g->state_t = 0;
        }
        break;
    case ST_RESULTS:
        if (g->state_t > 0.8f && (g->pressed & (GB_A | GB_START)))
            start_game(g);
        break;
    }

    step_cab(g, play);
    step_traffic(g);
    if (play)
        step_rides(g);
    else if (g->state == ST_TITLE && pax_count(g) < 3 && rndf(g) < 0.5f * DT)
        pax_spawn(g, 0, 3000);

    /* money rolls up */
    if (g->money_shown < g->money)
        g->money_shown += MAX(1, (g->money - g->money_shown) / 6);
    if (g->money_shown > g->money)
        g->money_shown = g->money;

    for (int i = 0; i < NPOP; i++) {
        pop_t *p = &g->pops[i];
        if (!p->on)
            continue;
        p->t += DT;
        p->y += p->vy * DT;
        if (p->t > p->life)
            p->on = 0;
    }
    for (int i = 0; i < g->nskid; i++)
        g->skid[i].age += DT;
    g->shake = fmaxf(0, g->shake - 14 * DT);

    /* camera: a little ahead of the cab, or touring the city on the title */
    float tx, ty;
    if (g->state == ST_TITLE) {
        tx = WX / 2.0f + cosf(g->t * 0.13f) * (WX / 2.0f - 300);
        ty = WY / 2.0f + sinf(g->t * 0.09f) * (WY / 2.0f - 220);
    } else {
        float sp = fminf(fabsf(g->vf), 265.0f);
        tx = g->px + cosf(g->ang) * sp * 0.3f * (g->vf < 0 ? -1 : 1);
        ty = g->py + sinf(g->ang) * sp * 0.3f * (g->vf < 0 ? -1 : 1);
    }
    float k = g->state == ST_TITLE ? 0.03f : 0.14f;
    g->cx += (tx - g->cx) * k;
    g->cy += (ty - g->cy) * k;
    float hw = (float)g->cw / 2, hh = (float)g->ch / 2;
    if (g->cw < WX)
        g->cx = CLAMP(g->cx, hw - 30, WX - hw + 30);
    if (g->ch < WY)
        g->cy = CLAMP(g->cy, hh - 30, WY - hh + 30);
}

/* ------------------------------------------------------------------ */
/* drawing the world                                                    */
/* ------------------------------------------------------------------ */

static void draw_car(canvas_t *c, float x, float y, float ang, uint32_t col, int taxi, int brake, float sc)
{
    c_quad(c, x + 3 * sc, y + 3 * sc, 11 * sc, 6 * sc, ang, 0, 0, 0x000000, 70); /* shadow */
    c_quad(c, x, y, 11 * sc, 6 * sc, ang, 0, 0, shade(col, -40), 255);
    c_quad(c, x, y, 10 * sc, 5 * sc, ang, 0, 0, col, 255);
    c_quad(c, x, y, 2.2f * sc, 4.6f * sc, ang, 4 * sc, 0, 0x2A2E38, 255); /* windscreen */
    c_quad(c, x, y, 1.4f * sc, 4.6f * sc, ang, -5.2f * sc, 0, 0x2A2E38, 255);
    c_quad(c, x, y, 3.2f * sc, 4.2f * sc, ang, -1.0f * sc, 0, shade(col, 22), 255); /* roof */
    if (taxi) {
        c_quad(c, x, y, 2.4f * sc, 1.2f * sc, ang, -1.0f * sc, 0, 0xFFFFFF, 255); /* roof sign */
        for (int i = 0; i < 4; i++) /* chequered side stripes */
            c_quad(c, x, y, 1.2f * sc, 0.9f * sc, ang, (-5.0f + (float)i * 3.4f) * sc,
                   (i & 1) ? 5.0f * sc : -5.0f * sc, 0x1A1A1A, 255);
    }
    c_quad(c, x, y, 0.9f * sc, 1.2f * sc, ang, 10.2f * sc, 3.6f * sc, 0xFFF4C0, 255); /* lights */
    c_quad(c, x, y, 0.9f * sc, 1.2f * sc, ang, 10.2f * sc, -3.6f * sc, 0xFFF4C0, 255);
    uint32_t tl = brake ? 0xFF3030 : 0x8A2020;
    c_quad(c, x, y, 0.8f * sc, 1.3f * sc, ang, -10.3f * sc, 3.6f * sc, tl, 255);
    c_quad(c, x, y, 0.8f * sc, 1.3f * sc, ang, -10.3f * sc, -3.6f * sc, tl, 255);
}

static void draw_person(canvas_t *c, float x, float y, uint32_t col, float t)
{
    c_circle(c, x + 1, y + 2, 4, 0x000000, 60);
    c_rect(c, (int)x - 2, (int)y + 1, 2, 3, 0x2A2A30, 255);
    c_rect(c, (int)x + 1, (int)y + 1, 2, 3, 0x2A2A30, 255);
    c_rect(c, (int)x - 3, (int)y - 5, 7, 7, col, 255);
    float wave = sinf(t * 9) * 2;
    c_rect(c, (int)x + 4, (int)(y - 9 + wave), 2, 5, col, 255); /* the arm up */
    c_circle(c, x + 0.5f, y - 7.5f, 3.2f, 0xE8B890, 255);
    c_rect(c, (int)x - 2, (int)y - 11, 6, 2, 0x3A2A1A, 255);
}

static void draw_block(taxi_t *g, canvas_t *c, int i, int j, float ox, float oy)
{
    block_t *b = &g->blk[j][i];
    int wx, wy;
    block_rect(i, j, &wx, &wy);
    int x = (int)floorf((float)wx - ox), y = (int)floorf((float)wy - oy);
    c_rect(c, x, y, BLK, BLK, 0x8F8F8A, 255); /* the pavement */
    c_rect(c, x, y, BLK, 1, 0xA6A6A0, 255);
    c_rect(c, x, y, 1, BLK, 0xA6A6A0, 255);
    int ix = x + KERB, iy = y + KERB, iw = BLK - 2 * KERB;
    if (b->type == BT_PARK || (b->type == BT_LAND && LAND[b->land].icon == IC_TREES)) {
        c_rect(c, ix, iy, iw, iw, 0x3F8F4F, 255);
        c_rect(c, ix + iw / 2 - 4, iy, 8, iw, 0xC9B98A, 255); /* paths */
        c_rect(c, ix, iy + iw / 2 - 4, iw, 8, 0xC9B98A, 255);
        for (int k = 0; k < 6; k++) {
            float tx = (float)ix + 10 + (float)(b->deco[k] % 70) + (float)((k & 1) * 10);
            float ty = (float)iy + 10 + (float)((b->deco[(k + 3) % 8] * 7) % 70);
            if (fabsf(tx - (float)(ix + iw / 2)) < 9 || fabsf(ty - (float)(iy + iw / 2)) < 9)
                continue;
            c_circle(c, tx + 2, ty + 2, 7, 0x000000, 60);
            c_circle(c, tx, ty, 7, 0x2C6E38, 255);
            c_circle(c, tx - 2, ty - 2, 4, 0x4FA85C, 255);
        }
        if (b->type == BT_PARK)
            return;
    } else {
        /* a building: shadow, a dark edge, the roof and what is on it */
        c_rect(c, ix + 5, iy + 5, iw, iw, 0x000000, 90);
        c_rect(c, ix, iy, iw, iw, shade(b->col, -45), 255);
        c_rect(c, ix + 2, iy + 2, iw - 4, iw - 4, b->col, 255);
        if (b->type == BT_BUILDING) {
            int n = 2 + b->deco[0] % 3;
            for (int k = 0; k < n; k++) {
                int rw = 8 + b->deco[k + 1] % 26, rh = 8 + b->deco[k + 2] % 26;
                int rx = ix + 6 + (b->deco[k + 3] % (iw - 12 - rw)), ry = iy + 6 + (b->deco[k + 4] % (iw - 12 - rh));
                c_rect(c, rx, ry, rw, rh, shade(b->col, (k & 1) ? 18 : -22), 255);
                c_rect(c, rx, ry, rw, 1, shade(b->col, 40), 255);
            }
            if (b->deco[5] & 1) /* a water tank */
                c_circle(c, (float)ix + 20 + (float)(b->deco[6] % 60), (float)iy + 20 + (float)(b->deco[7] % 60), 6,
                         shade(b->col, -60), 255);
        }
    }
    if (b->type != BT_LAND)
        return;
    const land_t *l = &LAND[b->land];
    int cx = ix + iw / 2, cy = iy + iw / 2;
    switch (l->icon) {
    case IC_CROSS:
        c_rect(c, cx - 6, cy - 22, 12, 36, 0xE03030, 255);
        c_rect(c, cx - 18, cy - 10, 36, 12, 0xE03030, 255);
        break;
    case IC_OVAL: {
        c_ring(c, (float)cx, (float)cy - 4, 34, 8, 0xC8C8C8, 255);
        c_circle(c, (float)cx, (float)cy - 4, 26, 0x5BB36A, 255);
        c_rect(c, cx - 14, cy - 5, 28, 2, 0xFFFFFF, 255);
        c_ring(c, (float)cx, (float)cy - 4, 6, 1.5f, 0xFFFFFF, 255);
        break;
    }
    case IC_WAVES:
        c_rect(c, ix + 2, cy - 2, iw - 4, iw / 2 - 2, 0x2E6E9E, 255);
        for (int k = 0; k < 3; k++)
            c_rect(c, ix + 12 + k * 26 + (int)(sinf(g->t * 2 + (float)k) * 4), cy + 8 + k * 9, 14, 2, 0x8FD0F0,
                   255);
        c_quad(c, (float)cx, (float)cy + 16, 14, 4, 0, 0, 0, 0xF0F0F0, 255); /* a boat */
        c_quad(c, (float)cx, (float)cy + 10, 5, 3, 0, 0, 0, 0xC94040, 255);
        break;
    case IC_TREES:
        break;
    default: {
        char ch[2] = { l->name[0], 0 };
        ptext_sh(c, cx - 7, cy - 24, 3, 0xFFFFFF, 255, ch);
        break;
    }
    }
    int sc = strlen(l->name) <= 7 ? 2 : 1;
    ptext_c(c, cx, iy + iw - 8 - 7 * sc, sc, 0xFFFFFF, 255, l->name);
}

static void render_world(taxi_t *g, canvas_t *c)
{
    float ox = g->cx - (float)c->w / 2, oy = g->cy - (float)c->h / 2;
    if (g->shake > 0) {
        ox += sinf(g->t * 97) * g->shake;
        oy += cosf(g->t * 83) * g->shake;
    }
    /* water, then the city's ground */
    int gx = (int)floorf(-ox), gy = (int)floorf(-oy);
    if (gx > 0 || gy > 0 || gx + WX < c->w || gy + WY < c->h) {
        c_rect(c, 0, 0, c->w, c->h, 0x1E5F8E, 255);
        for (int y = ((int)floorf(oy) / 24) * 24; y < (int)oy + c->h + 24; y += 24) {
            int phase = (int)(g->t * 18 + (float)(y / 24) * 37) % 60;
            for (int x = ((int)floorf(ox) / 60) * 60 - 60; x < (int)ox + c->w + 60; x += 60) {
                int sx = x + phase - (int)floorf(ox), sy = y - (int)floorf(oy);
                if (sx + 14 > gx && sx < gx + WX && sy + 2 > gy && sy < gy + WY)
                    continue;
                c_rect(c, sx, sy, 14, 2, 0x4F8FBE, 255);
            }
        }
        c_rect(c, gx - 6, gy - 6, WX + 12, WY + 12, 0x6E6E6A, 255); /* the quay */
    }
    c_rect(c, gx, gy, WX, WY, 0x3A3A40, 255);

    /* lane lines (not through the crossings) and crossings */
    int x0 = MAX(0, (int)ox), x1 = MIN(WX, (int)ox + c->w + 1), y0 = MAX(0, (int)oy), y1 = MIN(WY, (int)oy + c->h + 1);
    for (int k = 0; k <= GRID_H; k++) {
        int ry = k * PITCH + ROAD / 2;
        if (ry < y0 - 2 || ry > y1 + 2)
            continue;
        for (int x = (x0 / 24) * 24; x < x1; x += 24) {
            int m = (x + 12) % PITCH;
            if (m < ROAD + 6 || m > PITCH - 6)
                continue;
            c_rect(c, x - (int)floorf(ox), ry - 1 - (int)floorf(oy), 12, 2, 0xD8C040, 255);
        }
    }
    for (int k = 0; k <= GRID_W; k++) {
        int rx = k * PITCH + ROAD / 2;
        if (rx < x0 - 2 || rx > x1 + 2)
            continue;
        for (int y = (y0 / 24) * 24; y < y1; y += 24) {
            int m = (y + 12) % PITCH;
            if (m < ROAD + 6 || m > PITCH - 6)
                continue;
            c_rect(c, rx - 1 - (int)floorf(ox), y - (int)floorf(oy), 2, 12, 0xD8C040, 255);
        }
    }
    for (int j = MAX(0, y0 / PITCH); j <= MIN(GRID_H, y1 / PITCH); j++)
        for (int i = MAX(0, x0 / PITCH); i <= MIN(GRID_W, x1 / PITCH); i++) {
            int cx = i * PITCH - (int)floorf(ox), cy = j * PITCH - (int)floorf(oy);
            /* zebra crossings on each approach */
            for (int s = 0; s < 5; s++) {
                int o = 3 + s * 8;
                if (i > 0)
                    c_rect(c, cx - 9, cy + o, 6, 4, 0xC8C8C0, 255);
                if (i < GRID_W)
                    c_rect(c, cx + ROAD + 3, cy + o, 6, 4, 0xC8C8C0, 255);
                if (j > 0)
                    c_rect(c, cx + o, cy - 9, 4, 6, 0xC8C8C0, 255);
                if (j < GRID_H)
                    c_rect(c, cx + o, cy + ROAD + 3, 4, 6, 0xC8C8C0, 255);
            }
        }

    /* skid marks */
    for (int i = 0; i < g->nskid; i++) {
        const skid_t *s = &g->skid[i];
        if (s->age > 8)
            continue;
        c_rect(c, (int)(s->x - ox) - 1, (int)(s->y - oy) - 1, 3, 3, 0x141418, s->age < 5 ? 150 : (int)(150 * (8 - s->age) / 3));
    }

    /* the blocks */
    for (int j = MAX(0, (y0 - ROAD) / PITCH); j < MIN(GRID_H, (y1 - ROAD) / PITCH + 1); j++)
        for (int i = MAX(0, (x0 - ROAD) / PITCH); i < MIN(GRID_W, (x1 - ROAD) / PITCH + 1); i++)
            draw_block(g, c, i, j, ox, oy);

    /* where the passenger wants to go */
    if (g->riding) {
        float lx, ly;
        land_point(g->ride_dest, &lx, &ly);
        float sx = lx - ox, sy = ly - oy;
        float pulse = 0.5f + 0.5f * sinf(g->t * 6);
        c_ring(c, sx, sy, 26 + pulse * 6, 3, 0xFFFFFF, 160);
        c_circle(c, sx, sy, 20, 0xFFFFFF, 50);
        float by = sy - 34 - fabsf(sinf(g->t * 4)) * 8;
        c_tri(c, sx, by, 9, 1.5708f, 0xFFFFFF, 255);
        c_tri(c, sx, by - 1, 6, 1.5708f, 0x4FD67F, 255);
        for (int k = 0; k < 4; k++) /* a chequered flag */
            for (int m = 0; m < 2; m++)
                c_rect(c, (int)sx - 8 + k * 4, (int)by - 22 + m * 4, 4, 4, ((k + m) & 1) ? 0xFFFFFF : 0x202020, 255);
    }

    /* people waiting */
    for (int i = 0; i < NPAX; i++) {
        const pax_t *p = &g->pax[i];
        if (!p->on)
            continue;
        float sx = p->x - ox, sy = p->y - oy;
        if (sx < -40 || sy < -60 || sx > c->w + 40 || sy > c->h + 40)
            continue;
        uint32_t tc = TIER_COL[p->tier];
        float near = hypotf(p->x - g->px, p->y - g->py) < 160 ? 1.0f : 0.0f;
        c_ring(c, sx, sy, 15 + near * 3 * sinf(g->t * 7), 2.5f, tc, 150);
        draw_person(c, sx, sy, p->col, g->t + (float)i);
        float by = sy - 22 - fabsf(sinf(g->t * 3.5f + (float)i)) * 5;
        c_tri(c, sx, by, 7, 1.5708f, tc, 255);
        ptext_sh(c, (int)sx - 2, (int)by - 18, 1, tc, 255, "$");
        if (p->tier >= 1)
            ptext_sh(c, (int)sx + 4, (int)by - 18, 1, tc, 255, "$");
        if (p->tier >= 2)
            ptext_sh(c, (int)sx - 8, (int)by - 18, 1, tc, 255, "$");
    }

    /* traffic */
    for (int i = 0; i < NTRAFFIC; i++) {
        const car_t *cr = &g->cars[i];
        float x, y;
        car_pos(cr, &x, &y);
        float sx = x - ox, sy = y - oy;
        if (sx < -30 || sy < -30 || sx > c->w + 30 || sy > c->h + 30)
            continue;
        draw_car(c, sx, sy, cr->vis_ang, cr->col, 0, cr->stun > 0 || cr->speed < cr->want * 0.5f, 1);
    }

    /* the cab */
    if (g->state != ST_TITLE)
        draw_car(c, g->px - ox, g->py - oy, g->ang, 0xF2C318, 1, g->brake, 1);

    /* money and words floating up */
    for (int i = 0; i < NPOP; i++) {
        const pop_t *p = &g->pops[i];
        if (!p->on || p->screen)
            continue;
        int a = p->t > p->life - 0.4f ? (int)(255 * (p->life - p->t) / 0.4f) : 255;
        ptext_c(c, (int)(p->x - ox), (int)(p->y - oy), p->scale, p->col, MAX(a, 0), p->s);
    }
}

static void render_hud(taxi_t *g, canvas_t *c)
{
    int w = c->w, h = c->h;
    int sc = w >= 560 ? 2 : 1; /* small text */
    char s[64];
    /* money, rides */
    snprintf(s, sizeof s, "$%d", g->money_shown);
    c_rect(c, 2, 2, ptext_w(sc + 1, s) + 12, 7 * (sc + 1) + 8, 0x000000, 120);
    ptext_sh(c, 8, 6, sc + 1, 0xFFD24A, 255, s);
    int y2 = 6 + 7 * (sc + 1) + 6;
    snprintf(s, sizeof s, "RIDES %d", g->rides);
    int rw = ptext_sh(c, 8, y2, sc, 0xE6E6E6, 255, s);
    if (g->combo >= 2) {
        snprintf(s, sizeof s, "COMBO X%d", g->combo);
        ptext_sh(c, 8 + rw + 6 * sc, y2, sc, 0xFF9F43, 255, s);
    }
    /* the clock */
    int tsc = sc + 2;
    int sec = (int)ceilf(g->time_left);
    snprintf(s, sizeof s, "%d", sec);
    int tw = ptext_w(tsc, s);
    uint32_t tc = sec <= 5 ? 0xFF4A4A : sec <= 10 ? 0xFFB040 : 0xFFFFFF;
    int blink = sec <= 5 && g->state == ST_PLAY && fmodf(g->t, 0.5f) < 0.12f;
    c_rect(c, w / 2 - tw / 2 - 10, 2, tw + 20, 7 * tsc + 7 * sc + 10, 0x000000, 120);
    ptext_c(c, w / 2, 4, sc, 0xA0A0A8, 255, "TIME");
    if (!blink)
        ptext_c(c, w / 2, 4 + 7 * sc + 2, tsc, tc, 255, s);
    /* the ride */
    if (g->riding) {
        float lx, ly;
        land_point(g->ride_dest, &lx, &ly);
        float dx = lx - g->px, dy = ly - g->py, d = sqrtf(dx * dx + dy * dy);
        snprintf(s, sizeof s, "%s  %dM", LAND[g->ride_dest].name, (int)(d / 2));
        int pw = ptext_w(sc, s) + 14 * sc + 16, py = 4 + 7 * sc + 2 + 7 * tsc + 8;
        int px = w / 2 - pw / 2;
        c_rect(c, px, py, pw, 7 * sc + 10 + 5, 0x000000, 140);
        float arr = atan2f(dy, dx);
        float acx = (float)px + 8 + 5 * (float)sc, acy = (float)py + 5 + 3.5f * (float)sc;
        c_tri(c, acx, acy, 5.5f * (float)sc, arr, TIER_COL[g->ride_tier], 255);
        float ap[6] = { acx + cosf(arr) * 5.5f * sc, acy + sinf(arr) * 5.5f * sc, acx + cosf(arr + 2.4f) * 5 * sc,
                        acy + sinf(arr + 2.4f) * 5 * sc, acx + cosf(arr - 2.4f) * 5 * sc, acy + sinf(arr - 2.4f) * 5 * sc };
        c_poly(c, ap, 3, TIER_COL[g->ride_tier], 255);
        ptext_sh(c, px + 8 + 12 * sc + 4, py + 5, sc, 0xFFFFFF, 255, s);
        float f = CLAMP(g->ride_left / g->ride_limit, 0.0f, 1.0f);
        int bw = pw - 16;
        c_rect(c, px + 8, py + 7 * sc + 10, bw, 3, 0x404048, 255);
        c_rect(c, px + 8, py + 7 * sc + 10, (int)(bw * f), 3, f > 0.45f ? 0x4FD67F : f > 0.2f ? 0xF2C53D : 0xF25A4A,
               255);
    }
    /* the map */
    int ms = sc == 1 ? 4 : 6, mw = GRID_W * ms + 6, mh = GRID_H * ms + 6;
    int mx = w / 2 - mw / 2, my = h - mh - 4;
    c_rect(c, mx, my, mw, mh, 0x000000, 150);
    for (int j = 0; j < GRID_H; j++)
        for (int i = 0; i < GRID_W; i++) {
            const block_t *b = &g->blk[j][i];
            uint32_t col = b->type == BT_PARK ? 0x3F8F4F : b->type == BT_LAND ? LAND[b->land].col : 0x707078;
            c_rect(c, mx + 3 + i * ms, my + 3 + j * ms, ms - 1, ms - 1, col, 255);
        }
    float kx = (float)mw / WX, ky = (float)mh / WY;
    for (int i = 0; i < NPAX; i++)
        if (g->pax[i].on)
            c_rect(c, mx + (int)(g->pax[i].x * kx) - 1, my + (int)(g->pax[i].y * ky) - 1, 3, 3, TIER_COL[g->pax[i].tier],
                   255);
    if (g->riding && fmodf(g->t, 0.5f) < 0.3f) {
        float lx, ly;
        land_point(g->ride_dest, &lx, &ly);
        c_rect(c, mx + (int)(lx * kx) - 2, my + (int)(ly * ky) - 2, 5, 5, 0xFFFFFF, 255);
    }
    c_rect(c, mx + (int)(g->px * kx) - 1, my + (int)(g->py * ky) - 1, 4, 4, 0xF2C318, 255);

    /* messages */
    for (int i = 0; i < NPOP; i++) {
        const pop_t *p = &g->pops[i];
        if (!p->on || !p->screen)
            continue;
        int a = p->t > p->life - 0.4f ? (int)(255 * (p->life - p->t) / 0.4f) : 255;
        ptext_c(c, (int)p->x, (int)p->y, p->scale, p->col, MAX(a, 0), p->s);
    }
}

static void render_screens(taxi_t *g, canvas_t *c)
{
    int w = c->w, h = c->h;
    char s[80];
    int sc = w >= 560 ? 2 : 1;
    if (g->state == ST_TITLE) {
        c_rect(c, 0, 0, w, h, 0x000000, 110);
        int tsc = CLAMP(w / 80, 4, 8);
        int ty = h / 2 - 12 * tsc + (int)(sinf(g->t * 2.2f) * 3);
        ptext_c(c, w / 2 + tsc / 2, ty + tsc / 2, tsc, 0x000000, 180, "CAB RUSH");
        ptext_c(c, w / 2, ty, tsc, 0xF2C318, 255, "CAB RUSH");
        ptext_c(c, w / 2, ty + 8 * tsc + 4, sc, 0xE6E6E6, 255, "PICK UP. DRIVE FAST. GET PAID.");
        float carx = fmodf(g->t * 90, (float)w + 160) - 80;
        draw_car(c, carx, (float)h * 0.64f, 0, 0xF2C318, 1, 0, 2.2f);
        if (g->best) {
            snprintf(s, sizeof s, "BEST $%d IN %d RIDES", g->best, g->best_rides);
            ptext_c(c, w / 2, ty + 8 * tsc + 4 + 10 * sc, sc, 0xA0A0A8, 255, s);
        }
        if (fmodf(g->t, 0.9f) < 0.6f)
            ptext_c(c, w / 2, (int)((float)h * 0.80f), sc, 0xFFFFFF, 255, "PRESS A OR START");
        int hs = w >= 700 ? sc : 1;
        ptext_c(c, w / 2, h - 10 * hs - 4, hs, 0x9A9AA2, 255, "ARROWS STEER  A/UP GAS  B/DOWN BRAKE  SELECT HORN");
        return;
    }
    if (g->state == ST_TIMEUP) {
        float k = fminf(1.0f, g->state_t / 0.3f);
        c_rect(c, 0, 0, w, h, 0x000000, (int)(90 * k));
        int tsc = CLAMP(w / 100, 3, 6);
        ptext_c(c, w / 2, h / 2 - 4 * tsc, tsc, 0xFF4A4A, (int)(255 * k), "TIME UP!");
        return;
    }
    if (g->state == ST_RESULTS) {
        c_rect(c, 0, 0, w, h, 0x000000, 150);
        int pw = MIN(w - 20, 70 * (sc + 1) + 60), ph = 44 * sc + 70 + 16 * sc;
        int px = w / 2 - pw / 2, py = h / 2 - ph / 2;
        c_rect(c, px, py, pw, ph, 0x15151A, 235);
        c_rect(c, px, py, pw, 2, 0xF2C318, 255);
        int y = py + 10;
        ptext_c(c, w / 2, y, sc + 1, 0xFFFFFF, 255, "SHIFT OVER");
        y += 7 * (sc + 1) + 8 * sc;
        snprintf(s, sizeof s, "FARES  $%d", g->money);
        ptext_c(c, w / 2, y, sc + 1, 0xFFD24A, 255, s);
        y += 7 * (sc + 1) + 4 * sc;
        snprintf(s, sizeof s, "RIDES  %d", g->rides);
        ptext_c(c, w / 2, y, sc, 0xE6E6E6, 255, s);
        y += 7 * sc + 6 * sc;
        const char *rank = g->money >= 220 ? "S" : g->money >= 150 ? "A" : g->money >= 100 ? "B" : g->money >= 60 ? "C"
                           : g->money >= 30 ? "D" : "E";
        uint32_t rc = rank[0] == 'S' ? 0xFFD24A : rank[0] == 'A' ? 0x4FD67F : rank[0] == 'B' ? 0x5B9CFF : 0xC0C0C8;
        ptext_c(c, w / 2 - 14 * sc, y + 3 * sc, sc, 0xA0A0A8, 255, "RANK");
        ptext_c(c, w / 2 + 14 * sc, y, sc + 2, rc, 255, rank);
        y += 7 * (sc + 2) + 6 * sc;
        if (g->new_best) {
            if (fmodf(g->t, 0.6f) < 0.4f)
                ptext_c(c, w / 2, y, sc, 0x4FD67F, 255, "NEW BEST!");
        } else {
            snprintf(s, sizeof s, "BEST $%d", g->best);
            ptext_c(c, w / 2, y, sc, 0xA0A0A8, 255, s);
        }
        y += 7 * sc + 8 * sc;
        if (g->state_t > 0.8f && fmodf(g->t, 0.9f) < 0.6f)
            ptext_c(c, w / 2, y, 1, 0xFFFFFF, 255, "PRESS A OR START TO DRIVE AGAIN");
    }
}

static void render(taxi_t *g, canvas_t *c)
{
    render_world(g, c);
    if (c->w >= 300 && (g->state == ST_PLAY || g->state == ST_TIMEUP || g->state == ST_RESULTS))
        render_hud(g, c);
    if (c->w >= 300)
        render_screens(g, c);
}

/* ------------------------------------------------------------------ */
/* the thread and the player's view of it                               */
/* ------------------------------------------------------------------ */

static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    pthread_t thr;
    int thr_on, active, paused, quit, restart;
    unsigned buttons;
    taxi_t *g;
    uint32_t *fb[2];
    int back, w, h, k;
    unsigned serial, taken;
    void (*frame_cb)(void);
} T = { .lk = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

void taxi_picture_size(int screen_w, int screen_h, int *w, int *h, int *k)
{
    int kk = screen_w >= 1600 ? 3 : screen_w >= 1000 ? 2 : 1;
    *k = kk;
    *w = MAX(1, screen_w / kk);
    *h = MAX(1, screen_h / kk);
}

static int64_t mono_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void *taxi_main(void *arg)
{
    (void)arg;
    int16_t *samples = xmalloc(sizeof(int16_t) * 2 * AFRAMES);
    const double frame_us = 1e6 / TAXI_FPS;
    int64_t next = mono_us();
    pthread_mutex_lock(&T.lk);
    while (!T.quit) {
        if (T.paused) {
            pthread_cond_wait(&T.cv, &T.lk);
            next = mono_us();
            continue;
        }
        if (T.restart) {
            T.restart = 0;
            new_world(T.g);
        }
        T.g->btn = T.buttons;
        taxi_t *g = T.g;
        canvas_t c = { T.fb[T.back], T.w, T.h };
        pthread_mutex_unlock(&T.lk);

        step(g);
        render(g, &c);
        synth(g, samples);
        int ms = audio_push(samples, AFRAMES, 150);

        pthread_mutex_lock(&T.lk);
        T.back ^= 1;
        T.serial++;
        pthread_mutex_unlock(&T.lk);
        if (T.frame_cb)
            T.frame_cb();

        double us = frame_us;
        if (ms >= 0)
            us *= ms > 90 ? 1.01 : ms < 40 ? 0.99 : 1.0;
        next += (int64_t)us;
        int64_t now = mono_us();
        if (next < now - 100000)
            next = now;
        if (next > now)
            usleep((useconds_t)(next - now));
        pthread_mutex_lock(&T.lk);
    }
    pthread_mutex_unlock(&T.lk);
    free(samples);
    return NULL;
}

int taxi_start(int screen_w, int screen_h, const char *data_dir, void (*frame_cb)(void), char *err, size_t n)
{
    taxi_stop();
    taxi_picture_size(screen_w, screen_h, &T.w, &T.h, &T.k);
    T.fb[0] = xcalloc((size_t)T.w * T.h, 4);
    T.fb[1] = xcalloc((size_t)T.w * T.h, 4);
    T.g = xcalloc(1, sizeof *T.g);
    T.g->cw = T.w;
    T.g->ch = T.h;
    T.g->nrng = 12345;
    if (data_dir && *data_dir)
        snprintf(T.g->best_path, sizeof T.g->best_path, "%s/cab-rush.txt", data_dir);
    load_best(T.g);
    new_world(T.g);
    T.buttons = 0;
    T.paused = T.quit = T.restart = 0;
    T.serial = T.taken = 0;
    T.back = 0;
    T.frame_cb = frame_cb;
    audio_play_push(RATE, TAXI_TITLE);
    if (pthread_create(&T.thr, NULL, taxi_main, NULL) != 0) {
        snprintf(err, n, "cannot start the game thread");
        audio_stop();
        taxi_stop();
        return -1;
    }
    T.thr_on = 1;
    T.active = 1;
    LOG("cab rush: started, %dx%d picture x%d, best $%d", T.w, T.h, T.k, T.g->best);
    return 0;
}

void taxi_stop(void)
{
    if (T.thr_on) {
        pthread_mutex_lock(&T.lk);
        T.quit = 1;
        pthread_cond_broadcast(&T.cv);
        pthread_mutex_unlock(&T.lk);
        pthread_join(T.thr, NULL);
        T.thr_on = 0;
        audio_stop();
    }
    free(T.fb[0]);
    free(T.fb[1]);
    free(T.g);
    T.fb[0] = T.fb[1] = NULL;
    T.g = NULL;
    T.active = 0;
}

int taxi_active(void)
{
    return T.active;
}

void taxi_pause(int on)
{
    pthread_mutex_lock(&T.lk);
    T.paused = on;
    pthread_cond_broadcast(&T.cv);
    pthread_mutex_unlock(&T.lk);
}

void taxi_set_buttons(unsigned mask)
{
    pthread_mutex_lock(&T.lk);
    T.buttons = mask;
    pthread_mutex_unlock(&T.lk);
}

void taxi_restart(void)
{
    pthread_mutex_lock(&T.lk);
    T.restart = 1;
    pthread_mutex_unlock(&T.lk);
}

void taxi_size(int *w, int *h, int *k)
{
    *w = T.w;
    *h = T.h;
    *k = T.k;
}

int taxi_take_frame(uint32_t *dst)
{
    pthread_mutex_lock(&T.lk);
    int fresh = T.serial != T.taken;
    T.taken = T.serial;
    if (T.fb[0])
        memcpy(dst, T.fb[T.back ^ 1], (size_t)T.w * T.h * 4);
    pthread_mutex_unlock(&T.lk);
    return fresh;
}

/* ------------------------------------------------------------------ */

void taxi_render_still(uint32_t *px, int w, int h)
{
    static taxi_t *S;
    if (!S) {
        S = xcalloc(1, sizeof *S);
        S->nrng = 777;
        new_world(S);
        S->rng = 0x5151AAAAu;
        S->state = ST_PLAY;
        S->money = S->money_shown = 86;
        S->rides = 5;
        S->time_left = 42;
        S->px = 6 * PITCH + ROAD / 2.0f + 60;
        S->py = 4 * PITCH + ROAD / 2.0f + LANE;
        S->ang = 0.15f;
        S->vf = 180;
        for (int i = 0; i < NTRAFFIC; i++)
            car_place(S, &S->cars[i]);
        S->pax[0] = (pax_t){ .on = 1, .x = S->px + 90, .y = S->py - 28, .dest = 0, .tier = 1, .col = PAX_COLS[0],
                             .wait = 10 };
        S->pax[1] = (pax_t){ .on = 1, .x = S->px - 60, .y = S->py + 60, .dest = 3, .tier = 2, .col = PAX_COLS[2],
                             .wait = 10 };
        S->t = 1.3f;
    }
    S->cw = w;
    S->ch = h;
    S->cx = S->px + 20;
    S->cy = S->py;
    canvas_t c = { px, w, h };
    render(S, &c);
}

static int write_ppm(const char *path, const canvas_t *c)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    fprintf(f, "P6\n%d %d\n255\n", c->w, c->h);
    for (int i = 0; i < c->w * c->h; i++) {
        uint32_t p = c->px[i];
        fputc((int)((p >> 16) & 255), f);
        fputc((int)((p >> 8) & 255), f);
        fputc((int)(p & 255), f);
    }
    return fclose(f);
}

int taxi_selftest(const char *ppm)
{
    int w = 640, h = 360;
    taxi_t *g = xcalloc(1, sizeof *g);
    g->cw = w;
    g->ch = h;
    g->nrng = 99;
    new_world(g);
    canvas_t c = { xcalloc((size_t)w * h, 4), w, h };
    int16_t *samples = xmalloc(sizeof(int16_t) * 2 * AFRAMES);
    double sound = 0;
    int rc = 0;
    /* the title, then a game: drive, turn, brake, then run the clock down */
    g->btn = 0;
    for (int i = 0; i < 10; i++) {
        step(g);
        render(g, &c);
        synth(g, samples);
    }
    g->btn = GB_START;
    step(g);
    if (g->state != ST_PLAY) {
        printf("cab rush: Start did not start a game\n");
        rc = 1;
    }
    float x0 = g->px, y0 = g->py;
    g->btn = GB_UP;
    for (int i = 0; i < 45; i++) {
        step(g);
        synth(g, samples);
        sound += g->sound_level;
    }
    float moved = hypotf(g->px - x0, g->py - y0);
    float speed = fabsf(g->vf);
    g->btn = GB_UP | GB_RIGHT;
    for (int i = 0; i < 30; i++)
        step(g);
    float turned = fabsf(wrap_pi(g->ang));
    g->btn = GB_B;
    for (int i = 0; i < 40; i++)
        step(g);
    float after_brake = fabsf(g->vf);
    render(g, &c);
    /* how many different colours are in the picture */
    int colours = 0;
    {
        uint32_t seen[4096];
        int n = 0;
        for (int i = 0; i < w * h && n < 4096; i += 97) {
            uint32_t p = c.px[i] & 0xFCFCFC;
            int dup = 0;
            for (int k = 0; k < n; k++)
                if (seen[k] == p) {
                    dup = 1;
                    break;
                }
            if (!dup)
                seen[n++] = p;
        }
        colours = n;
    }
    if (ppm && write_ppm(ppm, &c) < 0) {
        printf("cab rush: cannot write %s\n", ppm);
        rc = 1;
    }
    /* let the clock run out: the results must come */
    g->btn = 0;
    for (int i = 0; i < (int)(START_TIME * TAXI_FPS) + 90 && g->state != ST_RESULTS; i++)
        step(g);
    int ended = g->state == ST_RESULTS;
    int inside = g->px >= 0 && g->px <= WX && g->py >= 0 && g->py <= WY;
    printf("cab rush: %ld frames, drove %.0f px in 1.5 s (%.0f px/s), turned %.2f rad, %.0f px/s after braking, "
           "%d colours, sound %.3f, %s, cab %s the city\n",
           g->frames, moved, speed, turned, after_brake, colours, sound / 45, ended ? "clock ran out" : "NO RESULTS",
           inside ? "inside" : "OUTSIDE");
    if (moved < 80 || speed < 100 || turned < 0.3f || after_brake > speed * 0.6f || colours < 40 || sound / 45 < 0.005 ||
        !ended || !inside)
        rc = 1;
    free(samples);
    free(c.px);
    free(g);
    return rc;
}
