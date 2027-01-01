/* yuvpx.c - see yuvpx.h. Every step is there twice, with and without the vector unit, with the same result to the bit. */
#include "yuvpx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define VEC 1
#endif

enum { PAD = 32 };
typedef struct {
    int base;                /* first source pixel of these eight */
    uint8_t a[8], b[8], f[8]; /* left and right one from there, share of the right one, 0..127 */
} eight_t;
typedef struct {
    int sw, sh, dw, dh;
    eight_t *x; /* (dw + 7) / 8 */
} plane_t;
struct yuvpx {
    plane_t y, c;
    uint8_t *mid, *row[3];
    int plain; /* test: without the vector unit */
};

/* where in the source the middle of a pixel is, in 1/128 */
static int from(int i, int s, int d, int *f)
{
    int64_t p = (int64_t)(2 * i + 1) * s * 64 / d - 64;
    int n = p < 0 ? 0 : (int)(p >> 7);
    *f = p < 0 ? 0 : (int)(p & 127);
    if (n >= s - 1) {
        n = s - 1;
        *f = 0;
    }
    return n;
}

static int plane_set(plane_t *p, int sw, int sh, int dw, int dh)
{
    *p = (plane_t){ sw, sh, dw, dh, calloc((size_t)(dw + 7) / 8, sizeof(eight_t)) };
    if (!p->x)
        return -1;
    for (int i = 0; i < (dw + 7) / 8 * 8; i++) {
        eight_t *e = &p->x[i / 8];
        int f, n = from(MIN(i, dw - 1), sw, dw, &f);
        if (i % 8 == 0)
            e->base = n;
        e->a[i % 8] = (uint8_t)(n - e->base);
        e->b[i % 8] = (uint8_t)(MIN(n + 1, sw - 1) - e->base);
        e->f[i % 8] = (uint8_t)f;
    }
    return 0;
}

yuvpx_t *yuvpx_new(int sw, int sh, int dw, int dh)
{
    if (sw < 2 || sh < 2 || dw < 2 || dh < 2 || (dw | dh) & 1 || sw > dw * 2 || sh > dh * 2 || sw > 8192 || sh > 8192 || dw > 8192 || dh > 8192)
        return NULL;
    yuvpx_t *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    int bad = plane_set(&t->y, sw, sh, dw, dh) | plane_set(&t->c, (sw + 1) / 2, (sh + 1) / 2, dw / 2, dh / 2);
    bad |= !(t->mid = calloc((size_t)sw + PAD, 1));
    for (int i = 0; i < 3; i++)
        bad |= !(t->row[i] = calloc((size_t)dw + PAD, 1));
    if (bad) {
        yuvpx_free(t);
        return NULL;
    }
    return t;
}
void yuvpx_free(yuvpx_t *t)
{
    if (!t)
        return;
    free(t->y.x);
    free(t->c.x);
    free(t->mid);
    for (int i = 0; i < 3; i++)
        free(t->row[i]);
    free(t);
}

/* row y of the new size: between two rows, then between two pixels of that */
static void scale_row(const plane_t *p, const uint8_t *src, int pitch, int y, uint8_t *mid, uint8_t *out, int plain)
{
    int f, n = from(y, p->sh, p->dh, &f), i = 0;
    const uint8_t *a = src + (ptrdiff_t)n * pitch, *b = n + 1 < p->sh ? a + pitch : a;
#ifdef VEC
    if (!plain) {
        uint8x8_t k = vdup_n_u8((uint8_t)f), j = vdup_n_u8((uint8_t)(128 - f));
        for (; i + 16 <= p->sw; i += 16) {
            __builtin_prefetch(a + i + 128);
            __builtin_prefetch(b + i + 128);
            uint8x16_t u = vld1q_u8(a + i), v = vld1q_u8(b + i);
            vst1q_u8(mid + i, vcombine_u8(vrshrn_n_u16(vmlal_u8(vmull_u8(vget_low_u8(u), j), vget_low_u8(v), k), 7),
                                          vrshrn_n_u16(vmlal_u8(vmull_u8(vget_high_u8(u), j), vget_high_u8(v), k), 7)));
        }
    }
#endif
    for (; i < p->sw; i++)
        mid[i] = (uint8_t)((a[i] * (128 - f) + b[i] * f + 64) >> 7);
    for (i = 0; i < (p->dw + 7) / 8; i++, out += 8) {
        const eight_t *e = &p->x[i];
        const uint8_t *m = mid + e->base;
#ifdef VEC
        if (!plain) {
            uint8x8x3_t t = { { vld1_u8(m), vld1_u8(m + 8), vld1_u8(m + 16) } };
            uint8x8_t k = vld1_u8(e->f);
            vst1_u8(out, vrshrn_n_u16(vmlal_u8(vmull_u8(vtbl3_u8(t, vld1_u8(e->a)), vsub_u8(vdup_n_u8(128), k)), vtbl3_u8(t, vld1_u8(e->b)), k), 7));
            continue;
        }
#endif
        for (int x = 0; x < 8; x++)
            out[x] = (uint8_t)((m[e->a[x]] * (128 - e->f[x]) + m[e->b[x]] * e->f[x] + 64) >> 7);
    }
}

static int sat(int v) { return CLAMP(v, -32768, 32767); }
static uint32_t byte(int v) { return (uint32_t)CLAMP((v + 32) >> 6, 0, 255); }

/* BT.601 as FFmpeg takes it here, in 1/64 */
static void colours(uint8_t *const r[3], int n, int full, uint32_t *d, int plain)
{
    static const int16_t k[2][5] = { { 149, 102, 25, 52, 129 }, { 128, 90, 22, 46, 113 } }; /* Y * 2, V to R, U and V to G, U to B */
    const int16_t *c = k[full != 0];
    int lo = full ? 0 : 16, i = 0;
#ifdef VEC
    if (!plain)
        for (; i < n; i += 16) { /* there is room for whole sixteens in the rows, not behind the picture */
            uint32_t last[16], *o = i + 16 <= n ? d + i : last;
            uint8x16_t y = vqsubq_u8(vld1q_u8(r[0] + i), vdupq_n_u8((uint8_t)lo));
            uint8x8_t m = vdup_n_u8((uint8_t)c[0]);
            int16x8_t y0 = vreinterpretq_s16_u16(vshrq_n_u16(vmull_u8(vget_low_u8(y), m), 1));
            int16x8_t y1 = vreinterpretq_s16_u16(vshrq_n_u16(vmull_u8(vget_high_u8(y), m), 1));
            int16x8_t u = vreinterpretq_s16_u16(vsubl_u8(vld1_u8(r[1] + i / 2), vdup_n_u8(128)));
            int16x8_t v = vreinterpretq_s16_u16(vsubl_u8(vld1_u8(r[2] + i / 2), vdup_n_u8(128)));
            int16x8x2_t R = { { vmulq_n_s16(v, c[1]), vmulq_n_s16(v, c[1]) } }, B = { { vmulq_n_s16(u, c[4]), vmulq_n_s16(u, c[4]) } };
            int16x8_t g = vmlaq_n_s16(vmulq_n_s16(u, c[2]), v, c[3]);
            int16x8x2_t G = vzipq_s16(g, g);
            R = vzipq_s16(R.val[0], R.val[1]);
            B = vzipq_s16(B.val[0], B.val[1]);
            uint8x16x4_t q;
            q.val[0] = vcombine_u8(vqrshrun_n_s16(vqaddq_s16(y0, B.val[0]), 6), vqrshrun_n_s16(vqaddq_s16(y1, B.val[1]), 6));
            q.val[1] = vcombine_u8(vqrshrun_n_s16(vqsubq_s16(y0, G.val[0]), 6), vqrshrun_n_s16(vqsubq_s16(y1, G.val[1]), 6));
            q.val[2] = vcombine_u8(vqrshrun_n_s16(vqaddq_s16(y0, R.val[0]), 6), vqrshrun_n_s16(vqaddq_s16(y1, R.val[1]), 6));
            q.val[3] = vdupq_n_u8(255);
            vst4q_u8((uint8_t *)o, q);
            if (o == last)
                memcpy(d + i, last, (size_t)(n - i) * 4);
        }
#endif
    for (; i < n; i++) {
        int y = (MAX(r[0][i] - lo, 0) * c[0]) >> 1, u = r[1][i / 2] - 128, v = r[2][i / 2] - 128;
        d[i] = 0xFF000000u | byte(sat(y + v * c[1])) << 16 | byte(sat(y - u * c[2] - v * c[3])) << 8 | byte(sat(y + u * c[4]));
    }
}

void yuvpx_run(yuvpx_t *t, const uint8_t *const p[3], const int pitch[3], int full, uint32_t *dst, int stride)
{
    for (int y = 0; y < t->y.dh; y++) {
        scale_row(&t->y, p[0], pitch[0], y, t->mid, t->row[0], t->plain);
        if (!(y & 1))
            for (int i = 1; i < 3; i++)
                scale_row(&t->c, p[i], pitch[i], y / 2, t->mid, t->row[i], t->plain);
        colours(t->row, t->y.dw, full, dst + (ptrdiff_t)y * stride, t->plain);
    }
}

int yuvpx_selftest(void)
{
    static const int size[][4] = { { 960, 540, 800, 450 }, { 960, 540, 480, 270 }, { 640, 360, 800, 450 }, { 854, 480, 800, 448 }, { 321, 181, 322, 202 }, { 37, 21, 20, 12 }, { 2, 2, 6, 4 } };
    int bad = 0;
    unsigned rnd = 1;
    for (size_t i = 0; i < ARRAY_LEN(size); i++) {
        int sw = size[i][0], sh = size[i][1], dw = size[i][2], dh = size[i][3], cw = (sw + 1) / 2, ch = (sh + 1) / 2;
        int pitch[3] = { sw, cw, cw };
        uint8_t *m = xcalloc((size_t)sw * sh + 2 * (size_t)cw * ch, 1); /* just so large: the address checks see a step too far */
        const uint8_t *p[3] = { m, m + sw * sh, m + sw * sh + cw * ch };
        uint32_t *o[2] = { xcalloc((size_t)dw * dh, 4), xcalloc((size_t)dw * dh, 4) };
        yuvpx_t *t = yuvpx_new(sw, sh, dw, dh);
        bad += !t;
        for (int full = 0; t && full < 2; full++) {
            for (int k = 0; k < sw * sh + 2 * cw * ch; k++)
                m[k] = (uint8_t)((rnd = rnd * 1103515245u + 12345u) >> 16);
            for (int k = 0; k < 2; k++) {
                t->plain = k;
                yuvpx_run(t, p, pitch, full, o[k], dw);
            }
            bad += memcmp(o[0], o[1], (size_t)dw * dh * 4) != 0;
        }
        /* a slope from left to right and from top to bottom stays one, in its place; grey stays grey */
        memset(m, 128, (size_t)sw * sh + 2 * (size_t)cw * ch);
        for (int y = 0; y < sh; y++)
            for (int x = 0; x < sw; x++)
                m[y * sw + x] = (uint8_t)((x + 0.5) * 120 / sw + (y + 0.5) * 120 / sh);
        t->plain = 0;
        yuvpx_run(t, p, pitch, 1, o[0], dw);
        for (int y = dh / 8; y < dh * 7 / 8; y++)
            for (int x = dw / 8; x < dw * 7 / 8; x++) {
                uint32_t v = o[0][y * dw + x];
                double want = (x + 0.5) * 120 / dw + (y + 0.5) * 120 / dh - 0.5;
                bad += sw > 30 && (fabs((double)(v & 255) - want) > 2.5 || (v & 255) != (v >> 8 & 255) || (v & 255) != (v >> 16 & 255) || v >> 24 != 255);
            }
        yuvpx_free(t);
        free(m);
        free(o[0]);
        free(o[1]);
    }
    /* colours: white, black, red, green and blue as a television has them */
    static const struct { uint8_t y, u, v; uint32_t px; } c[] = { { 235, 128, 128, 0xFFFFFF }, { 16, 128, 128, 0 }, { 81, 90, 240, 0xFF0000 }, { 145, 54, 34, 0x00FF00 }, { 41, 240, 110, 0x0000FF } };
    for (size_t i = 0; i < ARRAY_LEN(c); i++) {
        uint8_t y[PAD], u[PAD], v[PAD], *r[3] = { y, u, v };
        uint32_t d[16];
        memset(y, c[i].y, PAD);
        memset(u, c[i].u, PAD);
        memset(v, c[i].v, PAD);
        colours(r, 16, 0, d, 0);
        for (int k = 0; k < 24; k += 8)
            bad += abs((int)(d[7] >> k & 255) - (int)(c[i].px >> k & 255)) > 3;
    }
    bad += yuvpx_new(1920, 1080, 800, 450) != NULL;
    printf("video: own scaler, %s: %s\n",
#ifdef VEC
           "with the vector unit"
#else
           "without a vector unit"
#endif
           , bad ? "WRONG" : "ok");
    return bad != 0;
}
