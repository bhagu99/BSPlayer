/* yuvpx.h - a planar YUV 4:2:0 picture to BGRA pixels of another size, in one pass.
 *
 * FFmpeg's scaler does this on a 32-bit ARM mostly without its vector unit: two threads, half of one core for a
 * 1080p video on the GT-I9082, whose two cores have nothing to spare then. */
#ifndef TM_YUVPX_H
#define TM_YUVPX_H
#include <stdint.h>

#if defined(__arm__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
#define YUVPX_FAST 1 /* worth using instead of FFmpeg's */
#else
#define YUVPX_FAST 0
#endif

typedef struct yuvpx yuvpx_t;
/* up to half the size and up to any larger one; dw and dh even. NULL = not possible */
yuvpx_t *yuvpx_new(int sw, int sh, int dw, int dh);
void yuvpx_free(yuvpx_t *t);
/* full: the brightness goes from 0 to 255, not from 16 to 235. stride in pixels */
void yuvpx_run(yuvpx_t *t, const uint8_t *const p[3], const int pitch[3], int full, uint32_t *dst, int stride);
int yuvpx_selftest(void);

#endif
