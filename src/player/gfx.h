/* gfx.h - display output (DRM/KMS dumb buffer, fbdev fallback, or memory)
 *         and software drawing primitives on a 0x00RRGGBB shadow buffer. */
#ifndef TM_GFX_H
#define TM_GFX_H

#include <stddef.h>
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
/* The picture on its side (a video on an upright phone): 90, 180 or 270 degrees
 * clockwise, 0 = as the screen is. gfx_surface() is then a surface of the turned
 * size, which gfx_present() turns onto the screen. Without the video layer. */
void gfx_set_turn(int deg);
int gfx_turn(void);
/* a point of the screen (0..65535 both ways) on the turned picture */
void gfx_turn_point(int *x, int *y);

/* Copies a region of the shadow buffer to the screen. */
void gfx_present(int x, int y, int w, int h);
int gfx_turn_test(void); /* pixels that turning puts in the wrong place: 0 */
/* a video's picture (no space between its lines) in the middle of the screen, black around it, without the
 * surface: -1 = not possible on this screen, draw it there. The surface does not hold what is shown then. all: the black too,
 * which is otherwise only drawn when it is not there yet. */
int gfx_show_picture(const uint32_t *px, int w, int h, int all);
/* the same with the surface over it: that holds only what is drawn over the picture, on draw_clear(), and can
 * stay as it is for the next pictures. changed: something else is drawn on it now */
int gfx_can_show_over(int w, int h); /* is that possible on this screen? */
int gfx_show_picture_over(const uint32_t *px, int w, int h, int changed);
int gfx_surface_behind(void); /* 1 = a picture went to the screen beside the surface: draw it all before a pointer moves over it */
void gfx_set_cursor(int x, int y, int visible);
int gfx_save_ppm(const char *path);
/* hands the display to another program (Flycast): the DRM master is dropped
 * and nothing is drawn until gfx_reacquire(); -1 = no display to hand over */
int gfx_release(void);
void gfx_reacquire(void);
int gfx_card(void); /* DRM card index of the display (0 = /dev/dri/card0; 0 without DRM) */
/* screen brightness in percent: the panel's backlight when it has one (1),
 * else darker colours from this program (0) */
#define GFX_BRIGHT_MIN 20
int gfx_set_brightness(int pct);
/* a phone's screen: 0 = its backlight off, 1 = back to the brightness set */
void gfx_backlight(int on);
void gfx_keylight(int on); /* the light behind a phone's touch buttons */
int gfx_brightness(void);
int gfx_dim_check(void); /* render test */

/* ---- video layer: a YUV picture on a hardware overlay plane, scaled by the
 *      display controller, with the shadow surface on a transparent
 *      (premultiplied ARGB) plane above it. DRM/KMS with atomic planes only. */
typedef struct {
    uint32_t fb_id, handle, fourcc;
    uint8_t *map;
    size_t size;
    uint8_t *plane[3]; /* Y, U (or interleaved UV), V */
    int pitch[3];
    int w, h;
    int imported; /* gfx_vbuf_import(): another device's memory, no map */
} vbuf_t;

/* DRM fourcc of the pictures the video plane takes (YUV420 or NV12), 0 when
 * there is no usable video plane. Thread-safe. */
uint32_t gfx_vlayer_format(void);
/* Picture buffers: any thread. */
int gfx_vbuf_create(vbuf_t *b, int w, int h);
void gfx_vbuf_destroy(vbuf_t *b);
/* A picture that already lies in another device's memory (a hardware video
 * decoder's buffer, given as its dma-buf file) becomes a video layer picture
 * without being copied: n planes of the DRM format fourcc at offsets[] with
 * pitches[] in that one buffer. The file may be closed afterwards; the
 * picture keeps the memory until gfx_vbuf_destroy(). -1 = not possible (no
 * video layer, another picture format than gfx_vlayer_format(), refused by
 * the display driver). Any thread. */
int gfx_vbuf_import(vbuf_t *b, int w, int h, uint32_t fourcc, int fd, const uint32_t *pitches,
                    const uint32_t *offsets, int n);
/* Shows (s* = crop of b) at (d*) on the screen, b NULL = no picture, and the
 * shadow surface above it when osd is set. The first call switches the
 * display to the video layer. Blocks until the screen shows it; -1 = the
 * display refused it (the caller goes back to drawing pictures itself). */
int gfx_vlayer_show(const vbuf_t *b, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh, int bt709,
                    int osd);
void gfx_vlayer_hide(void); /* back to the normal screen */
int gfx_vlayer_active(void);
/* makes a region fully transparent (for the video layer's surface) */
void draw_clear(surface_t *s, int x, int y, int w, int h);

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
