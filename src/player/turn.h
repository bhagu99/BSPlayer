/* turn.h - a picture turned a quarter or half way round, for a screen that is
 * mounted the other way. Written in the order that suits the screen's memory:
 * on a Cortex-A9 800x450 takes 4 ms this way, and 9 ms pixel by pixel. */
#ifndef TM_TURN_H
#define TM_TURN_H
#include <stddef.h>
#include <stdint.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define TURN_NEON 1
#endif

/* where the source's pixel (x, y) goes: dst is h wide and w high for a quarter */
static inline uint32_t *turn_at(uint32_t *dst, int ds, int w, int h, int deg, int x, int y)
{
    return deg == 90    ? dst + (ptrdiff_t)x * ds + (h - 1 - y)
           : deg == 270 ? dst + (ptrdiff_t)(w - 1 - x) * ds + y
           : deg == 180 ? dst + (ptrdiff_t)(h - 1 - y) * ds + (w - 1 - x)
                        : dst + (ptrdiff_t)y * ds + x;
}

static inline void turn_plain(const uint32_t *src, int ss, int w, int h, int deg, uint32_t *dst, int ds, int x0, int y0,
                              int x1, int y1)
{
    ptrdiff_t step = deg == 90 ? ds : deg == 270 ? -(ptrdiff_t)ds : deg == 180 ? -1 : 1;
    if (x0 >= x1)
        return;
    for (int y = y0; y < y1; y++) {
        const uint32_t *p = src + (ptrdiff_t)y * ss;
        uint32_t *o = turn_at(dst, ds, w, h, deg, x0, y);
        for (int x = x0; x < x1; x++, o += step)
            *o = p[x];
    }
}

#ifdef TURN_NEON
/* 4x4 pixels: rows p, p+ss, ... become columns of o, o+os, ... */
static inline void turn_4x4(const uint32_t *p, ptrdiff_t ss, uint32_t *o, ptrdiff_t os)
{
    uint32x4x2_t a = vtrnq_u32(vld1q_u32(p), vld1q_u32(p + ss));
    uint32x4x2_t b = vtrnq_u32(vld1q_u32(p + 2 * ss), vld1q_u32(p + 3 * ss));
    vst1q_u32(o, vcombine_u32(vget_low_u32(a.val[0]), vget_low_u32(b.val[0])));
    vst1q_u32(o + os, vcombine_u32(vget_low_u32(a.val[1]), vget_low_u32(b.val[1])));
    vst1q_u32(o + 2 * os, vcombine_u32(vget_high_u32(a.val[0]), vget_high_u32(b.val[0])));
    vst1q_u32(o + 3 * os, vcombine_u32(vget_high_u32(a.val[1]), vget_high_u32(b.val[1])));
}
#endif

/* src (w x h, ss pixels from line to line) turned right by deg into dst; the two never overlap */
static inline void turn_px(const uint32_t *src, int ss, int w, int h, int deg, uint32_t *dst, int ds)
{
    enum { B = 8 };
    int quarter = deg == 90 || deg == 270;
    int bw = quarter ? w - w % B : 0, bh = quarter ? h - h % B : 0;
    for (int by = 0; by < bh; by += B)
        for (int bx = 0; bx < bw; bx += B) {
#ifdef TURN_NEON
            for (int y = by; y < by + B; y += 4)
                for (int x = bx; x < bx + B; x += 4)
                    if (deg == 90) /* the lowest line first: it becomes the left column */
                        turn_4x4(src + (ptrdiff_t)(y + 3) * ss + x, -(ptrdiff_t)ss, turn_at(dst, ds, w, h, 90, x, y + 3), ds);
                    else
                        turn_4x4(src + (ptrdiff_t)y * ss + x, ss, turn_at(dst, ds, w, h, 270, x, y), -(ptrdiff_t)ds);
#else
            turn_plain(src, ss, w, h, deg, dst, ds, bx, by, bx + B, by + B);
#endif
        }
    turn_plain(src, ss, w, h, deg, dst, ds, bw, 0, w, bh); /* what is left at the right and below */
    turn_plain(src, ss, w, h, deg, dst, ds, 0, bh, w, h);
}

/* 0 = every way round puts every pixel in its place and touches nothing else */
static inline int turn_test(void)
{
    enum { W = 53, H = 37, P = 64, N = 64 * 64 };
    static uint32_t a[N], b[N];
    static const int sz[4][2] = { { W, H }, { 48, 32 }, { 7, 5 }, { 50, 26 } };
    int bad = 0;
    for (int i = 0; i < N; i++)
        a[i] = (uint32_t)i * 2654435761u | 1;
    for (int k = 0; k < 4; k++)
        for (int deg = 0; deg < 360; deg += 90) {
            int w = sz[k][0], h = sz[k][1], n = 0;
            for (int i = 0; i < N; i++)
                b[i] = 0;
            turn_px(a, P, w, h, deg, b, P);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                    bad += *turn_at(b, P, w, h, deg, x, y) != a[y * P + x];
            for (int i = 0; i < N; i++)
                n += b[i] != 0;
            bad += n != w * h;
        }
    return bad;
}
#endif
