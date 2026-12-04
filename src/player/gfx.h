/* gfx.h - display output (DRM/KMS dumb buffer, fbdev fallback, or memory)
 *         and software drawing primitives on a 0x00RRGGBB shadow buffer. */
#ifndef TM_GFX_H
#define TM_GFX_H

#include <stdint.h>

typedef struct {
    uint32_t *px;
    int w, h, stride; /* stride in pixels */
    int cx0, cy0, cx1, cy1; /* clip rectangle (x1/y1 exclusive) */
} surface_t;

/* mem_w/mem_h > 0: off-screen surface only (tests, screenshots).
 * Returns 0 when a display (or memory surface) is ready. */
int gfx_init(int mem_w, int mem_h);
void gfx_shutdown(void);
int gfx_ready(void);
const char *gfx_backend(void);
surface_t *gfx_surface(void);

/* Copies a region of the shadow buffer to the screen. */
void gfx_present(int x, int y, int w, int h);
void gfx_set_cursor(int x, int y, int visible);
int gfx_save_ppm(const char *path);

void gfx_clip(surface_t *s, int x, int y, int w, int h);
void gfx_unclip(surface_t *s);

/* colours are 0xAARRGGBB; alpha < 255 blends */
void draw_rect(surface_t *s, int x, int y, int w, int h, uint32_t c);
void draw_rrect(surface_t *s, int x, int y, int w, int h, int r, uint32_t c);
void draw_circle(surface_t *s, float cx, float cy, float r, uint32_t c);
void draw_tri(surface_t *s, float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c);
void draw_image(surface_t *s, const uint32_t *src, int sw, int sh, int dx, int dy);
void draw_alpha_mask(surface_t *s, const uint8_t *mask, int mw, int mh, int pitch, int dx, int dy,
                     uint32_t c);

/* Area-averaging resize (malloc'd result, caller frees). */
uint32_t *image_scale(const uint32_t *src, int sw, int sh, int dw, int dh);
/* Rotates w x h pixels clockwise by 90/180/270 degrees into dst (h x w for
 * 90/270). Any other angle copies. */
void px_rotate(const uint32_t *src, int w, int h, int rot, uint32_t *dst);
/* Copies a w x h picture (stride sstride) to (dx, dy), clipped to the surface. */
void draw_pixels(surface_t *s, const uint32_t *src, int w, int h, int sstride, int dx, int dy);

#endif
