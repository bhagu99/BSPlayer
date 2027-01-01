/* gfx.c - display output and software drawing.
 *
 * DRM/KMS is driven with raw kernel ioctls (no libdrm): find a connected
 * connector, pick its preferred mode capped at 1920x1080, allocate one dumb
 * buffer and scan it out. All drawing happens in a cached shadow buffer in
 * normal RAM; only changed regions are copied to the (write-combined) scanout
 * buffer, which keeps CPU use low on the Pi 3. */
#include "gfx.h"
#include "turn.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <pthread.h>
#include <unistd.h>

#include "drmcompat.h" /* <drm/drm.h>, <drm/drm_mode.h> */
#include <linux/fb.h>

enum { BK_NONE, BK_MEM, BK_DRM, BK_FB };

static struct {
    int backend;
    surface_t s;
    int fd;
    uint8_t *map;
    size_t map_size;
    int pitch, bpp;
    int roff, goff, boff; /* fbdev 32 bpp channel offsets */
    int mtk;                       /* a vendor's framebuffer that blends its layer and wants to hear of
                                    * changes: MediaTek's mtkfb (see fb_mtk_mode()), Broadcom's vc_fb */
    struct fb_var_screeninfo var; /* its mode, for FBIOPAN_DISPLAY */
    int npan;
    double pan_ms;
    uint32_t fb_id, crtc_id, conn_id, handle;
    int crtc_idx;
    int card;     /* /dev/dri/card<card> */
    int released; /* another program has the display (gfx_release) */
    struct drm_mode_modeinfo mode;
    int cur_x, cur_y, cur_vis, cur_drawn, cur_dx, cur_dy, cur_scale;
    int bright;      /* percent, gfx_set_brightness() */
    int dimq;        /* 256 = pictures are copied as they are; less: every colour times dimq / 256 */
    int front_alpha; /* the front buffer is the overlay over a video: its alpha byte counts */
    char backlight[300]; /* /sys/class/backlight/<name> when the panel has one */
} X = { .fd = -1, .bright = 100, .dimq = 256 };

static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do
        r = ioctl(fd, req, arg);
    while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}

/* ---------------- DRM ---------------- */

static void kms_probe(void);
static void vlayer_cursor(int visible);

static int pick_mode(const struct drm_mode_modeinfo *m, int n)
{
    int best = -1;
    int64_t best_score = -1;
    for (int i = 0; i < n; i++) {
        if (m[i].hdisplay > 1920 || m[i].vdisplay > 1080)
            continue;
        if (m[i].flags & DRM_MODE_FLAG_INTERLACE)
            continue;
        int64_t score = (int64_t)m[i].hdisplay * m[i].vdisplay * 128;
        score += m[i].vrefresh <= 60 ? m[i].vrefresh : 0;
        if (m[i].type & DRM_MODE_TYPE_PREFERRED)
            score += (int64_t)1 << 40;
        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    return best >= 0 ? best : 0;
}

static int drm_try(const char *dev)
{
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    uint32_t *conns = NULL, *crtcs = NULL, *encs = NULL, *fbs = NULL;
    struct drm_mode_modeinfo *modes = NULL;
    uint32_t *cenc = NULL, *props = NULL;
    uint64_t *pvals = NULL;
    int ok = 0;

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof res);
    if (xioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0 || !res.count_connectors ||
        !res.count_crtcs)
        goto out;
    conns = xcalloc(res.count_connectors, 4);
    crtcs = xcalloc(res.count_crtcs, 4);
    encs = xcalloc(res.count_encoders + 1, 4);
    fbs = xcalloc(res.count_fbs + 1, 4);
    uint32_t ncon = res.count_connectors, ncrtc = res.count_crtcs, nenc = res.count_encoders;
    res.connector_id_ptr = (uintptr_t)conns;
    res.crtc_id_ptr = (uintptr_t)crtcs;
    res.encoder_id_ptr = (uintptr_t)encs;
    res.fb_id_ptr = (uintptr_t)fbs;
    if (xioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0)
        goto out;
    ncon = MIN(ncon, res.count_connectors);
    ncrtc = MIN(ncrtc, res.count_crtcs);
    nenc = MIN(nenc, res.count_encoders);

    for (uint32_t i = 0; i < ncon && !ok; i++) {
        struct drm_mode_get_connector gc;
        memset(&gc, 0, sizeof gc);
        gc.connector_id = conns[i];
        if (xioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &gc) < 0)
            continue;
        if (gc.connection != 1 || gc.count_modes == 0)
            continue;
        uint32_t nm = gc.count_modes, ne = gc.count_encoders, np = gc.count_props;
        free(modes);
        free(cenc);
        free(props);
        free(pvals);
        modes = xcalloc(nm, sizeof *modes);
        cenc = xcalloc(ne + 1, 4);
        props = xcalloc(np + 1, 4);
        pvals = xcalloc(np + 1, 8);
        gc.modes_ptr = (uintptr_t)modes;
        gc.encoders_ptr = (uintptr_t)cenc;
        gc.props_ptr = (uintptr_t)props;
        gc.prop_values_ptr = (uintptr_t)pvals;
        if (xioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &gc) < 0 || gc.count_modes > nm)
            continue;
        int mi = pick_mode(modes, (int)gc.count_modes);
        struct drm_mode_modeinfo mode = modes[mi];

        /* find a CRTC for this connector */
        uint32_t crtc = 0;
        if (gc.encoder_id) {
            struct drm_mode_get_encoder ge;
            memset(&ge, 0, sizeof ge);
            ge.encoder_id = gc.encoder_id;
            if (xioctl(fd, DRM_IOCTL_MODE_GETENCODER, &ge) == 0)
                crtc = ge.crtc_id;
        }
        for (uint32_t e = 0; e < MIN(ne, gc.count_encoders) && !crtc; e++) {
            struct drm_mode_get_encoder ge;
            memset(&ge, 0, sizeof ge);
            ge.encoder_id = cenc[e];
            if (xioctl(fd, DRM_IOCTL_MODE_GETENCODER, &ge) < 0)
                continue;
            for (uint32_t c = 0; c < ncrtc; c++)
                if (ge.possible_crtcs & (1u << c)) {
                    crtc = crtcs[c];
                    break;
                }
        }
        if (!crtc)
            continue;

        struct drm_mode_create_dumb cd;
        memset(&cd, 0, sizeof cd);
        cd.width = mode.hdisplay;
        cd.height = mode.vdisplay;
        cd.bpp = 32;
        if (xioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0)
            continue;
        struct drm_mode_fb_cmd fb;
        memset(&fb, 0, sizeof fb);
        fb.width = cd.width;
        fb.height = cd.height;
        fb.pitch = cd.pitch;
        fb.bpp = 32;
        fb.depth = 24;
        fb.handle = cd.handle;
        if (xioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb) < 0)
            goto destroy;
        struct drm_mode_map_dumb md;
        memset(&md, 0, sizeof md);
        md.handle = cd.handle;
        if (xioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0)
            goto rmfb;
        void *map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)md.offset);
        if (map == MAP_FAILED)
            goto rmfb;
        memset(map, 0, cd.size);
        struct drm_mode_crtc sc;
        memset(&sc, 0, sizeof sc);
        sc.crtc_id = crtc;
        sc.fb_id = fb.fb_id;
        sc.set_connectors_ptr = (uintptr_t)&conns[i];
        sc.count_connectors = 1;
        sc.mode = mode;
        sc.mode_valid = 1;
        if (xioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc) < 0) {
            LOG("gfx: SETCRTC failed on %s: %s", dev, strerror(errno));
            munmap(map, cd.size);
            goto rmfb;
        }
        X.fd = fd;
        X.map = map;
        X.map_size = cd.size;
        X.pitch = (int)cd.pitch;
        X.bpp = 32;
        X.roff = 16;
        X.goff = 8;
        X.boff = 0;
        X.fb_id = fb.fb_id;
        X.crtc_id = crtc;
        X.crtc_idx = 0;
        for (uint32_t c = 0; c < ncrtc; c++)
            if (crtcs[c] == crtc)
                X.crtc_idx = (int)c;
        X.conn_id = conns[i];
        X.mode = mode;
        X.handle = cd.handle;
        X.s.w = mode.hdisplay;
        X.s.h = mode.vdisplay;
        X.backend = BK_DRM;
        LOG("gfx: DRM %s connector %u, mode %s (%ux%u@%u)", dev, conns[i], mode.name,
            mode.hdisplay, mode.vdisplay, mode.vrefresh);
        ok = 1;
        kms_probe();
        break;
    rmfb:
        xioctl(fd, DRM_IOCTL_MODE_RMFB, &fb.fb_id);
    destroy: {
        struct drm_mode_destroy_dumb dd = { .handle = cd.handle };
        xioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    }
    }
out:
    free(conns);
    free(crtcs);
    free(encs);
    free(fbs);
    free(modes);
    free(cenc);
    free(props);
    free(pvals);
    if (!ok)
        close(fd);
    return ok ? 0 : -1;
}

/* ---------------- fbdev ---------------- */

/* MediaTek's vendor framebuffer (UbiSlate 7DC Star, Linux 3.4). Read from
 * mediatek/kernel/drivers/video/mtkfb.c of the public MT6572 kernel tree
 * github.com/drsami/mt6572_kernel:
 *  - it starts with 16 bits a pixel; a recovery boot changes that to 32, and
 *    shows the second of its buffers (yoffset = yres);
 *  - 32 bpp is only right as red 16, green 8, blue 0, alpha 24: panning always
 *    selects that byte order, whatever the mode says;
 *  - the alpha byte counts (premultiplied), so it has to be 255;
 *  - FBIOPAN_DISPLAY sets the address and starts an update. A panel with its
 *    own memory shows nothing new without it; one that is refreshed all the
 *    time (RGB, as here) only needs the address once. It is sent after every
 *    change: it waits for the next refresh, which also keeps the pace. */
static void fb_mtk_mode(int fd, struct fb_var_screeninfo *v)
{
    LOG("gfx: mtkfb found at %d bpp, red %u green %u blue %u alpha %u, yoffset %u of %u", (int)v->bits_per_pixel,
        v->red.offset, v->green.offset, v->blue.offset, v->transp.offset, v->yoffset, v->yres_virtual);
    v->bits_per_pixel = 32;
    v->red.offset = 16;
    v->green.offset = 8;
    v->blue.offset = 0;
    v->transp.offset = 24;
    v->red.length = v->green.length = v->blue.length = v->transp.length = 8;
    v->xoffset = v->yoffset = 0;
    v->activate = FB_ACTIVATE_NOW;
    if (xioctl(fd, FBIOPUT_VSCREENINFO, v) < 0)
        LOG("gfx: mtkfb refuses 32 bpp: %s", strerror(errno));
}

static void fb_pan(void)
{
    int64_t t0 = now_ms();
    X.var.xoffset = X.var.yoffset = 0;
    X.var.activate = FB_ACTIVATE_NOW;
    int r = xioctl(X.fd, FBIOPAN_DISPLAY, &X.var);
    X.pan_ms += (double)(now_ms() - t0);
    X.npan++;
    if (r < 0 && X.npan <= 3)
        LOG("gfx: FBIOPAN_DISPLAY: %s", strerror(errno));
    if (X.npan == 100)
        LOG("gfx: FBIOPAN_DISPLAY takes %.1f ms on average", X.pan_ms / X.npan);
}

/* a thread that waits for the screen while the next picture of a video is made ready */
static struct {
    pthread_mutex_t lk;
    pthread_cond_t cv;
    int started, want, busy;
} PAN = { .lk = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

static void *pan_main(void *u)
{
    (void)u;
    pthread_mutex_lock(&PAN.lk);
    for (;;) {
        while (!PAN.want)
            pthread_cond_wait(&PAN.cv, &PAN.lk);
        PAN.want = 0;
        PAN.busy = 1;
        pthread_mutex_unlock(&PAN.lk);
        fb_pan();
        pthread_mutex_lock(&PAN.lk);
        PAN.busy = 0;
        pthread_cond_broadcast(&PAN.cv);
    }
    return NULL;
}
static void pan_wait(void)
{
    if (!PAN.started)
        return;
    pthread_mutex_lock(&PAN.lk);
    while (PAN.want || PAN.busy)
        pthread_cond_wait(&PAN.cv, &PAN.lk);
    pthread_mutex_unlock(&PAN.lk);
}

/* shows what was written to the framebuffer */
static void fb_flush(void)
{
    if (!X.mtk)
        return;
    pan_wait();
    fb_pan();
}
/* the same, without waiting for the screen */
static void fb_flush_later(void)
{
    if (!X.mtk)
        return;
    if (!PAN.started) {
        pthread_t t;
        PAN.started = pthread_create(&t, NULL, pan_main, NULL) == 0;
        if (PAN.started)
            pthread_detach(t);
        else {
            fb_pan();
            return;
        }
    }
    pthread_mutex_lock(&PAN.lk);
    PAN.want = 1;
    pthread_cond_broadcast(&PAN.cv);
    pthread_mutex_unlock(&PAN.lk);
}

static int fb_try(const char *dev)
{
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    if (xioctl(fd, FBIOGET_VSCREENINFO, &v) < 0)
        goto fail;
    int mtk = xioctl(fd, FBIOGET_FSCREENINFO, &f) == 0 && !strncmp(f.id, "mtkfb", 5);
    if (mtk) {
        fb_mtk_mode(fd, &v);
        if (xioctl(fd, FBIOGET_VSCREENINFO, &v) < 0)
            goto fail;
    }
    if (v.bits_per_pixel != 32 && v.bits_per_pixel != 16) {
        v.bits_per_pixel = 32;
        xioctl(fd, FBIOPUT_VSCREENINFO, &v);
        if (xioctl(fd, FBIOGET_VSCREENINFO, &v) < 0)
            goto fail;
    }
    if ((v.bits_per_pixel != 32 && v.bits_per_pixel != 16) || xioctl(fd, FBIOGET_FSCREENINFO, &f) < 0)
        goto fail;
    void *map = mmap(NULL, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED)
        goto fail;
    X.fd = fd;
    X.map = map;
    X.map_size = f.smem_len;
    X.pitch = (int)f.line_length;
    X.bpp = (int)v.bits_per_pixel;
    X.roff = (int)v.red.offset;
    X.goff = (int)v.green.offset;
    X.boff = (int)v.blue.offset;
    X.s.w = (int)v.xres;
    X.s.h = (int)v.yres;
    X.backend = BK_FB;
    /* Broadcom's VideoCore framebuffer (Galaxy Grand Duos, Linux 3.0) is a layer with alpha, too */
    X.mtk = mtk || !strncmp(f.id, "vc_fb", 5);
    X.var = v;
    LOG("gfx: fbdev %s %dx%d %d bpp", dev, X.s.w, X.s.h, X.bpp);
    if (mtk)
        LOG("gfx: mtkfb red %d green %d blue %d, %d bytes a line, yoffset %u", X.roff, X.goff, X.boff, X.pitch,
            v.yoffset);
    return 0;
fail:
    close(fd);
    return -1;
}

/* ---------------- common ---------------- */

int gfx_init(int mem_w, int mem_h)
{
    if (X.backend != BK_NONE)
        return 0;
    if (mem_w > 0 && mem_h > 0) {
        X.backend = BK_MEM;
        X.s.w = mem_w;
        X.s.h = mem_h;
    } else {
        char dev[32];
        for (int i = 0; i < 4 && X.backend == BK_NONE; i++) {
            snprintf(dev, sizeof dev, "/dev/dri/card%d", i);
            if (drm_try(dev) == 0)
                X.card = i;
        }
        if (X.backend == BK_NONE && !getenv("TINYMUSIC_NO_FBDEV")) {
            /* No connected DRM display: prefer a dedicated panel framebuffer
             * (e.g. a 3.5" SPI LCD = fb_ili9486) over the HDMI emulation fb. */
            const char *forced = getenv("TINYMUSIC_FBDEV");
            if (forced)
                fb_try(forced);
            for (int pass = 0; pass < 2 && X.backend == BK_NONE; pass++) {
                for (int i = 0; i < 4 && X.backend == BK_NONE; i++) {
                    char sys[64], name[64] = "";
                    snprintf(sys, sizeof sys, "/sys/class/graphics/fb%d/name", i);
                    if (read_small_file(sys, name, sizeof name) < 0)
                        continue;
                    int emu = strstr(name, "drm") || strstr(name, "vc4") || strstr(name, "BCM2708");
                    if (emu != pass)
                        continue;
                    snprintf(dev, sizeof dev, "/dev/fb%d", i);
                    if (fb_try(dev) < 0) { /* where Android's ueventd puts it */
                        snprintf(dev, sizeof dev, "/dev/graphics/fb%d", i);
                        fb_try(dev);
                    }
                }
            }
            if (X.backend == BK_NONE)
                fb_try("/dev/fb0");
        }
        if (X.backend == BK_NONE)
            return -1;
    }
    X.s.stride = X.s.w;
    X.s.px = xcalloc((size_t)X.s.w * X.s.h, 4);
    gfx_unclip(&X.s);
    X.cur_scale = X.s.h >= 900 ? 2 : 1;
    return 0;
}

static void vlayer_shutdown(void);

void gfx_shutdown(void)
{
    if (X.backend == BK_DRM)
        vlayer_shutdown();
    pan_wait();
    if (X.map)
        munmap(X.map, X.map_size);
    if (X.fd >= 0)
        close(X.fd);
    free(X.s.px);
    memset(&X, 0, sizeof X);
    X.fd = -1;
}

int gfx_ready(void)
{
    return X.backend != BK_NONE;
}

const char *gfx_backend(void)
{
    switch (X.backend) {
    case BK_DRM: return "DRM/KMS";
    case BK_FB: return "fbdev";
    case BK_MEM: return "memory";
    default: return "none";
    }
}

static struct {
    int deg;
    surface_t s;
} TURN;

surface_t *gfx_surface(void)
{
    return X.backend == BK_NONE ? NULL : TURN.deg ? &TURN.s : &X.s;
}

int gfx_turn(void)
{
    return TURN.deg;
}

void gfx_set_turn(int deg)
{
    if (X.backend == BK_NONE || (deg != 90 && deg != 180 && deg != 270))
        deg = 0;
    int w = deg % 180 ? X.s.h : X.s.w, h = deg % 180 ? X.s.w : X.s.h;
    if (deg == TURN.deg && (!deg || (TURN.s.w == w && TURN.s.h == h)))
        return;
    TURN.deg = deg;
    free(TURN.s.px);
    memset(&TURN.s, 0, sizeof TURN.s);
    if (!deg)
        return;
    TURN.s.w = TURN.s.stride = w;
    TURN.s.h = h;
    TURN.s.px = xcalloc((size_t)w * h, 4);
    gfx_unclip(&TURN.s);
}

void gfx_turn_point(int *x, int *y)
{
    int a = *x, b = *y;
    switch (TURN.deg) {
    case 90: *x = b, *y = 65535 - a; break;
    case 180: *x = 65535 - a, *y = 65535 - b; break;
    case 270: *x = 65535 - b, *y = a; break;
    }
}

static inline uint32_t dim_px(uint32_t p);

static inline void front_put(int x, int y, uint32_t c)
{
    if (x < 0 || y < 0 || x >= X.s.w || y >= X.s.h)
        return;
    uint8_t *row = X.map + (size_t)y * X.pitch;
    if (X.dimq < 256)
        c = dim_px(c | 0xFF000000u);
    if (X.bpp == 32) {
        uint32_t v = ((uint32_t)((c >> 16) & 255) << X.roff) | ((uint32_t)((c >> 8) & 255) << X.goff) |
                     ((uint32_t)(c & 255) << X.boff);
        if (X.backend == BK_DRM || X.mtk)
            v |= 0xFF000000u; /* opaque on the video overlay */
        ((uint32_t *)row)[x] = v;
    } else {
        uint16_t v = (uint16_t)((((c >> 19) & 31) << 11) | (((c >> 10) & 63) << 5) | ((c >> 3) & 31));
        ((uint16_t *)row)[x] = v;
    }
}

/* Brightness without a backlight (HDMI): every colour is made darker on its
 * way to the screen. Over a video the overlay does it for the picture below
 * too: a place that lets the picture through lets dimq / 256 of it through. */
static inline uint32_t dim_px(uint32_t p)
{
    uint32_t q = (uint32_t)X.dimq;
    uint32_t c = ((((p & 0xFF00FFu) * q) >> 8) & 0xFF00FFu) | ((((p & 0x00FF00u) * q) >> 8) & 0x00FF00u);
    if (!X.front_alpha)
        return c | (p & 0xFF000000u);
    return c | ((255u - (((255u - (p >> 24)) * q) >> 8)) << 24);
}

static void copy_rect(int x, int y, int w, int h)
{
    if (!X.map)
        return;
    int x0 = MAX(x, 0), y0 = MAX(y, 0), x1 = MIN(x + w, X.s.w), y1 = MIN(y + h, X.s.h);
    if (x0 >= x1 || y0 >= y1)
        return;
    int fast = X.bpp == 32 && X.roff == 16 && X.goff == 8 && X.boff == 0;
    for (int j = y0; j < y1; j++) {
        const uint32_t *src = X.s.px + (size_t)j * X.s.stride;
        if (fast && X.mtk) { /* the alpha byte counts, the drawing leaves it at 0 */
            uint32_t *dst = (uint32_t *)(void *)(X.map + (size_t)j * X.pitch);
            for (int i = x0; i < x1; i++)
                dst[i] = (X.dimq < 256 ? dim_px(src[i]) : src[i]) | 0xFF000000u;
        } else if (fast && X.dimq < 256) {
            uint32_t *dst = (uint32_t *)(void *)(X.map + (size_t)j * X.pitch);
            for (int i = x0; i < x1; i++)
                dst[i] = dim_px(src[i]);
        } else if (fast) {
            memcpy(X.map + (size_t)j * X.pitch + (size_t)x0 * 4, src + x0, (size_t)(x1 - x0) * 4);
        } else {
            for (int i = x0; i < x1; i++)
                front_put(i, j, src[i]);
        }
    }
}

/* classic arrow pointer: X = outline, O = fill */
static const char *cursor_shape[] = {
    "X...........", "XX..........", "XOX.........", "XOOX........", "XOOOX.......",
    "XOOOOX......", "XOOOOOX.....", "XOOOOOOX....", "XOOOOOOOX...", "XOOOOOOOOX..",
    "XOOOOOOOOOX.", "XOOOOOOXXXXX", "XOOOXOOX....", "XOOXXOOX....", "XOX..XOOX...",
    "XX...XOOX...", "X.....XOOX..", "......XOOX..", ".......XX...",
};
#define CUR_W 12
#define CUR_H ((int)ARRAY_LEN(cursor_shape))

static void cursor_erase(void)
{
    if (X.cur_drawn) {
        copy_rect(X.cur_dx, X.cur_dy, CUR_W * X.cur_scale, CUR_H * X.cur_scale);
        X.cur_drawn = 0;
    }
}

static void cursor_draw(void)
{
    if (!X.map || !X.cur_vis)
        return;
    int sc = X.cur_scale;
    for (int j = 0; j < CUR_H; j++)
        for (int i = 0; i < CUR_W; i++) {
            char ch = cursor_shape[j][i];
            if (ch == '.')
                continue;
            uint32_t c = ch == 'X' ? 0x000000 : 0xFFFFFF;
            for (int a = 0; a < sc; a++)
                for (int b = 0; b < sc; b++)
                    front_put(X.cur_x + i * sc + b, X.cur_y + j * sc + a, c);
        }
    X.cur_drawn = 1;
    X.cur_dx = X.cur_x;
    X.cur_dy = X.cur_y;
}

/* the picture of a video on the screen without the surface between */
static struct {
    int on, w, h, deg;
} DIRECT;

/* the screen's memory takes the surface's pixels as they are, and nothing is drawn over them */
static int direct_ok(void)
{
    return X.backend == BK_FB && X.map && !X.released && X.bpp == 32 && X.roff == 16 && X.goff == 8 &&
           X.boff == 0 && X.pitch % 4 == 0 && X.dimq >= 256 && !X.cur_vis && !X.cur_drawn;
}

static int behind; /* the surface does not hold what is on the screen */

int gfx_surface_behind(void)
{
    return behind;
}

/* the pixels of a picture have 255 in the alpha byte */
int gfx_show_picture(const uint32_t *px, int w, int h, int all)
{
    int deg = TURN.deg, q = deg == 90 || deg == 270;
    int pw = q ? h : w, ph = q ? w : h; /* on the screen */
    if (!direct_ok() || !px || w < 1 || h < 1 || pw > X.s.w || ph > X.s.h)
        return -1;
    int ds = X.pitch / 4, sw = q ? X.s.h : X.s.w, sh = q ? X.s.w : X.s.h;
    int lx = (sw - w) / 2, ly = (sh - h) / 2; /* where the surface would have it */
    int dx = deg == 90 ? sh - h - ly : deg == 270 ? ly : deg == 180 ? sw - w - lx : lx;
    int dy = deg == 90 ? lx : deg == 270 ? sw - w - lx : deg == 180 ? sh - h - ly : ly;
    static int told;
    if (!told && X.fd >= 0) {
        told = 1;
        LOG("gfx: the pictures of videos go straight to the screen while nothing is drawn over them");
    }
    uint32_t *m = (uint32_t *)(void *)X.map;
    if (all || !DIRECT.on || DIRECT.w != w || DIRECT.h != h || DIRECT.deg != deg) /* black around it, once */
        for (int y = 0; y < X.s.h; y++) {
            uint32_t *o = m + (size_t)y * ds;
            int in = y >= dy && y < dy + ph, l = in ? dx : X.s.w, r = in ? dx + pw : X.s.w;
            for (int x = 0; x < l; x++)
                o[x] = 0xFF000000u;
            for (int x = r; x < X.s.w; x++)
                o[x] = 0xFF000000u;
        }
    m += (size_t)dy * ds + dx;
    if (deg)
        turn_px(px, w, w, h, deg, m, ds);
    else
        for (int y = 0; y < h; y++)
            memcpy(m + (size_t)y * ds, px + (size_t)y * w, (size_t)w * 4);
    DIRECT.on = 1, DIRECT.w = w, DIRECT.h = h, DIRECT.deg = deg;
    behind = 1;
    fb_flush_later();
    return 0;
}

/* n pixels of a picture under a line of the surface, whose colours are multiplied by their alpha already */
static void over_line(const uint32_t *p, const uint32_t *o, int n, uint32_t *d)
{
    int i = 0;
#ifdef TURN_NEON
    for (; i + 8 <= n; i += 8) {
        uint8x8x4_t v = vld4_u8((const uint8_t *)(o + i)), b = vld4_u8((const uint8_t *)(p + i));
        uint8x8_t k = vmvn_u8(v.val[3]);
        for (int c = 0; c < 3; c++)
            v.val[c] = vqadd_u8(v.val[c], vshrn_n_u16(vaddw_u8(vmull_u8(b.val[c], k), b.val[c]), 8));
        v.val[3] = vdup_n_u8(255);
        vst4_u8((uint8_t *)(d + i), v);
    }
#endif
    for (; i < n; i++) {
        uint32_t k = 256 - (o[i] >> 24), v = 0xFF000000u;
        for (int c = 0; c < 24; c += 8) {
            uint32_t a = ((o[i] >> c) & 255) + ((((p[i] >> c) & 255) * k) >> 8);
            v |= MIN(a, 255u) << c;
        }
        d[i] = v;
    }
}

int gfx_can_show_over(int w, int h)
{
    const surface_t *s = gfx_surface();
    return s && direct_ok() && w > 0 && h > 0 && w <= s->w && h <= s->h;
}

int gfx_show_picture_over(const uint32_t *px, int w, int h, int changed)
{
    enum { B = 8 }; /* lines at a time: they stay in the processor's first cache until they are turned */
    static struct {
        int w, h;
        uint8_t *any; /* is there something on this line of the surface? */
        uint32_t *band;
    } O;
    const surface_t *s = gfx_surface();
    int deg = TURN.deg;
    if (!px || !gfx_can_show_over(w, h))
        return -1;
    int sw = s->w, sh = s->h, ds = X.pitch / 4, lx = (sw - w) / 2, ly = (sh - h) / 2;
    if (O.w != sw || O.h != sh) {
        free(O.any);
        free(O.band);
        O.any = xcalloc((size_t)sh, 1);
        O.band = xcalloc((size_t)sw * B, 4);
        O.w = sw, O.h = sh;
        changed = 1;
    }
    if (changed)
        for (int y = 0; y < sh; y++) {
            const uint32_t *o = s->px + (size_t)y * s->stride;
            uint32_t a = 0;
            for (int x = 0; x < sw; x++)
                a |= o[x];
            O.any[y] = a != 0;
        }
    uint32_t *m = (uint32_t *)(void *)X.map;
    for (int y0 = 0; y0 < sh; y0 += B) {
        int n = MIN(B, sh - y0), whole = deg && w == sw && y0 >= ly && y0 + n <= ly + h; /* nothing but the picture */
        for (int y = y0; y < y0 + n && whole; y++)
            whole = !O.any[y];
        for (int y = y0; y < y0 + n && !whole; y++) {
            const uint32_t *o = s->px + (size_t)y * s->stride, *p = px + (ptrdiff_t)(y - ly) * w;
            uint32_t *d = deg ? O.band + (size_t)(y - y0) * sw : m + (size_t)y * ds;
            int l = y >= ly && y < ly + h ? lx : sw, r = l == sw && lx != sw ? sw : lx + w;
            for (int x = 0; x < l; x++)
                d[x] = o[x] | 0xFF000000u; /* over black */
            if (l < sw && O.any[y])
                over_line(p, o + l, w, d + l);
            else if (l < sw)
                memcpy(d + l, p, (size_t)w * 4);
            for (int x = r; x < sw; x++)
                d[x] = o[x] | 0xFF000000u;
        }
        if (deg)
            turn_px(whole ? px + (ptrdiff_t)(y0 - ly) * w : O.band, sw, sw, n, deg,
                    deg == 90 ? m + (sh - y0 - n) : deg == 270 ? m + y0 : m + (ptrdiff_t)(sh - y0 - n) * ds, ds);
    }
    DIRECT.on = 0; /* what is over it has to go again */
    behind = 1;
    fb_flush_later();
    return 0;
}

void gfx_present(int x, int y, int w, int h)
{
    DIRECT.on = 0;
    behind = 0;
    if (TURN.deg && !X.mtk && direct_ok()) { /* onto the screen at once; the alpha byte has to be right on the others */
        turn_px(TURN.s.px, TURN.s.stride, TURN.s.w, TURN.s.h, TURN.deg, (uint32_t *)(void *)X.map, X.pitch / 4);
        behind = 1; /* X.s has not got it */
        fb_flush();
        return;
    }
    if (TURN.deg) {
        turn_px(TURN.s.px, TURN.s.stride, TURN.s.w, TURN.s.h, TURN.deg, X.s.px, X.s.stride);
        x = y = 0, w = X.s.w, h = X.s.h;
    }
    if (!X.map || X.released)
        return;
    copy_rect(x, y, w, h);
    if (X.cur_vis) {
        cursor_erase();
        cursor_draw();
    }
    fb_flush();
}

/* turning by itself, then a picture sent straight to the screen against the
 * same one drawn on the surface and presented, every way round */
int gfx_turn_test(void)
{
    int bad = turn_test(), pitch = X.s.w * 4 + 64;
    if (X.backend != BK_MEM)
        return bad;
    uint32_t *m[2];
    for (int k = 0; k < 2; k++)
        m[k] = xcalloc((size_t)pitch / 4 * X.s.h, 4);
    int bpp = X.bpp, pit = X.pitch, ro = X.roff, go = X.goff, bo = X.boff, old = TURN.deg;
    int dim = X.dimq, cv = X.cur_vis, cd = X.cur_drawn; /* as on the phone: a backlight and no pointer */
    X.dimq = 256, X.cur_vis = X.cur_drawn = 0;
    X.backend = BK_FB, X.bpp = 32, X.pitch = pitch, X.roff = 16, X.goff = 8, X.boff = 0;
    for (int deg = 0; deg < 360; deg += 90)
        for (int k = 0; k < 2; k++) {
            X.map = (uint8_t *)m[0];
            gfx_set_turn(deg);
            surface_t *s = gfx_surface();
            int w = k ? s->w : s->w - 37, h = k ? s->h - 51 : s->h;
            uint32_t *p = xcalloc((size_t)w * h, 4);
            for (int i = 0; i < w * h; i++)
                p[i] = ((uint32_t)i * 2654435761u) | 0xFF000000u;
            memset(m[0], 0x55, (size_t)pitch * X.s.h);
            memset(m[1], 0x55, (size_t)pitch * X.s.h);
            if (gfx_show_picture(p, w, h, 0) < 0)
                bad++;
            for (int way = 0; way < 2; way++) { /* turned onto the surface's memory, and straight to the screen */
                draw_rect(s, 0, 0, s->w, s->h, 0xFF000000u);
                draw_pixels(s, p, w, h, w, (s->w - w) / 2, (s->h - h) / 2);
                X.map = (uint8_t *)m[1];
                int q = X.dimq;
                X.dimq = way ? q : 255; /* not direct; the surface itself is not dimmed */
                gfx_present(0, 0, s->w, s->h);
                X.dimq = q;
                if (!way) /* the surface as it is, for the comparison */
                    copy_rect(0, 0, X.s.w, X.s.h);
                bad += memcmp(m[0], m[1], (size_t)pitch * X.s.h) != 0;
            }
            /* with something over it: shading, a button, an edge; against the sum done pixel by pixel */
            draw_clear(s, 0, 0, s->w, s->h);
            draw_rect(s, 0, 0, s->w, s->h / 4, 0x80000000u);
            draw_circle(s, s->w / 2.0f, s->h / 2.0f, 40, 0x90FF8040u);
            draw_circle(s, 5, s->h - 9.0f, 30, 0xFFFFFFFFu);
            memset(m[0], 0x55, (size_t)pitch * X.s.h);
            memset(m[1], 0x55, (size_t)pitch * X.s.h);
            X.map = (uint8_t *)m[0];
            bad += gfx_show_picture_over(p, w, h, 1) < 0 || !gfx_surface_behind();
            for (int y = 0; y < s->h; y++)
                for (int x = 0; x < s->w; x++) {
                    int ix = x - (s->w - w) / 2, iy = y - (s->h - h) / 2, in = ix >= 0 && iy >= 0 && ix < w && iy < h;
                    uint32_t o = s->px[y * s->stride + x], b = in ? p[iy * w + ix] : 0, v = 0xFF000000u;
                    for (int c = 0; c < 24; c += 8)
                        v |= MIN(((o >> c) & 255) + ((((b >> c) & 255) * (256 - (o >> 24))) >> 8), 255u) << c;
                    *turn_at(m[1], pitch / 4, s->w, s->h, deg, x, y) = v;
                }
            bad += memcmp(m[0], m[1], (size_t)pitch * X.s.h) != 0;
            free(p);
        }
    gfx_set_turn(0);
    X.dimq = dim, X.cur_vis = cv, X.cur_drawn = cd;
    X.backend = BK_MEM, X.map = NULL, X.bpp = bpp, X.pitch = pit, X.roff = ro, X.goff = go, X.boff = bo;
    DIRECT.on = 0;
    gfx_set_turn(old);
    for (int k = 0; k < 2; k++)
        free(m[k]);
    return bad;
}

void gfx_set_cursor(int x, int y, int visible)
{
    if (!X.map || X.released)
        return;
    if (TURN.deg) {
        int a = x, b = y;
        x = TURN.deg == 90 ? X.s.w - 1 - b : TURN.deg == 270 ? b : X.s.w - 1 - a;
        y = TURN.deg == 90 ? a : TURN.deg == 270 ? X.s.h - 1 - a : X.s.h - 1 - b;
    }
    int was = X.cur_drawn;
    if (X.cur_drawn && (x != X.cur_dx || y != X.cur_dy || !visible))
        cursor_erase();
    X.cur_x = x;
    X.cur_y = y;
    X.cur_vis = visible;
    vlayer_cursor(visible);
    if (visible && !X.cur_drawn)
        cursor_draw();
    if (was || X.cur_drawn)
        fb_flush();
}

/* ---------------- handing the display to another program ---------------- */

int gfx_release(void)
{
    if (X.backend == BK_NONE || X.released)
        return -1;
    if (X.backend == BK_DRM) {
        gfx_vlayer_hide();
        if (X.cur_drawn)
            cursor_erase();
        if (xioctl(X.fd, DRM_IOCTL_DROP_MASTER, NULL) < 0)
            LOG("gfx: cannot drop the DRM master: %s", strerror(errno));
    }
    X.released = 1;
    LOG("gfx: display handed over");
    return 0;
}

void gfx_reacquire(void)
{
    if (!X.released)
        return;
    X.released = 0;
    if (X.backend != BK_DRM) {
        if (X.map) {
            copy_rect(0, 0, X.s.w, X.s.h);
            fb_flush();
        }
        return;
    }
    if (xioctl(X.fd, DRM_IOCTL_SET_MASTER, NULL) < 0)
        LOG("gfx: cannot take the DRM master back: %s", strerror(errno));
    /* the other program set its own mode: put our buffer back on the screen */
    struct drm_mode_crtc sc;
    memset(&sc, 0, sizeof sc);
    sc.crtc_id = X.crtc_id;
    sc.fb_id = X.fb_id;
    sc.set_connectors_ptr = (uintptr_t)&X.conn_id;
    sc.count_connectors = 1;
    sc.mode = X.mode;
    sc.mode_valid = 1;
    if (xioctl(X.fd, DRM_IOCTL_MODE_SETCRTC, &sc) < 0)
        LOG("gfx: SETCRTC after the hand-over failed: %s", strerror(errno));
    X.cur_drawn = 0;
    copy_rect(0, 0, X.s.w, X.s.h);
    LOG("gfx: display back");
}

int gfx_card(void)
{
    return X.card;
}

/* ---------------- KMS planes: the video layer ----------------
 *
 * While a video plays, the picture goes on an overlay plane as YUV and the
 * display controller scales it (no per-pixel work for the processor), and
 * the shadow surface (controls, subtitles, cursor) goes on a second overlay
 * plane above it, as premultiplied ARGB with transparent pixels. The normal
 * (primary) plane is switched off, which leaves black around the picture. */

#define FOURCC(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define FMT_YUV420 FOURCC('Y', 'U', '1', '2')
#define FMT_NV12   FOURCC('N', 'V', '1', '2')
#define FMT_ARGB   FOURCC('A', 'R', '2', '4')
enum { PT_OVERLAY = 0, PT_PRIMARY = 1, PT_CURSOR = 2 }; /* the "type" property */

enum {
    P_FB_ID, P_CRTC_ID, P_SRC_X, P_SRC_Y, P_SRC_W, P_SRC_H, P_CRTC_X, P_CRTC_Y, P_CRTC_W, P_CRTC_H,
    P_ZPOS, P_ENC, P_RANGE, P_TYPE, P_COUNT
};
static const char *const pnames[P_COUNT] = { "FB_ID",  "CRTC_ID", "SRC_X",  "SRC_Y",  "SRC_W",
                                             "SRC_H",  "CRTC_X",  "CRTC_Y", "CRTC_W", "CRTC_H",
                                             "zpos",   "COLOR_ENCODING", "COLOR_RANGE", "type" };

typedef struct {
    uint32_t id;
    uint32_t prop[P_COUNT];
    uint64_t val[P_COUNT];
    int64_t zmin, zmax;
    int zmut;
    int64_t enc601, enc709, limited; /* enum values, -1 = not offered */
} kplane_t;

#define MAX_CAND 6

static struct {
    pthread_mutex_t lk; /* vfmt is read by the video thread */
    uint32_t vfmt;
    kplane_t pri, vid[MAX_CAND], osd[MAX_CAND];
    int nvid, nosd;
    int vi, oi;      /* the planes in use */
    int64_t vz, oz;  /* zpos to set, -1 = leave as is */
    int active, osd_on, pri_off;
    vbuf_t osdb;
    uint8_t *pri_map;
    int pri_pitch;
    vbuf_t last; /* the picture on screen (for cursor changes) */
    int last_ok, ls[4], ld[4], last709;
} K = { .lk = PTHREAD_MUTEX_INITIALIZER };

static int prop_info(int fd, uint32_t id, struct drm_mode_get_property *gp, uint64_t *vals, int nv,
                     struct drm_mode_property_enum *en, int ne)
{
    memset(gp, 0, sizeof *gp);
    gp->prop_id = id;
    if (xioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, gp) < 0)
        return -1;
    uint32_t cv = gp->count_values, ce = gp->count_enum_blobs;
    if (cv > (uint32_t)nv || ce > (uint32_t)ne) {
        gp->count_values = gp->count_enum_blobs = 0;
        return 0; /* name and flags only */
    }
    gp->values_ptr = (uintptr_t)vals;
    gp->enum_blob_ptr = (uintptr_t)en;
    return xioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, gp);
}

static int plane_props(int fd, kplane_t *p)
{
    struct drm_mode_obj_get_properties op;
    memset(&op, 0, sizeof op);
    op.obj_id = p->id;
    op.obj_type = DRM_MODE_OBJECT_PLANE;
    if (xioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) < 0 || !op.count_props)
        return -1;
    uint32_t n = op.count_props;
    uint32_t *ids = xcalloc(n, 4);
    uint64_t *vals = xcalloc(n, 8);
    op.props_ptr = (uintptr_t)ids;
    op.prop_values_ptr = (uintptr_t)vals;
    if (xioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) < 0) {
        free(ids);
        free(vals);
        return -1;
    }
    n = MIN(n, op.count_props);
    p->enc601 = p->enc709 = p->limited = -1;
    for (uint32_t i = 0; i < n; i++) {
        struct drm_mode_get_property gp;
        uint64_t pv[16];
        struct drm_mode_property_enum en[16];
        if (prop_info(fd, ids[i], &gp, pv, 16, en, 16) < 0)
            continue;
        for (int k = 0; k < P_COUNT; k++) {
            if (strcmp(gp.name, pnames[k]))
                continue;
            p->prop[k] = ids[i];
            p->val[k] = vals[i];
            if (k == P_ZPOS) {
                p->zmut = !(gp.flags & DRM_MODE_PROP_IMMUTABLE);
                p->zmin = p->zmax = (int64_t)vals[i];
                if (gp.count_values >= 2) {
                    p->zmin = (int64_t)pv[0];
                    p->zmax = (int64_t)pv[1];
                }
            }
            for (uint32_t e = 0; e < gp.count_enum_blobs && (k == P_ENC || k == P_RANGE); e++) {
                if (k == P_ENC && strstr(en[e].name, "601"))
                    p->enc601 = (int64_t)en[e].value;
                else if (k == P_ENC && strstr(en[e].name, "709"))
                    p->enc709 = (int64_t)en[e].value;
                else if (k == P_RANGE && strstr(en[e].name, "limited"))
                    p->limited = (int64_t)en[e].value;
            }
        }
    }
    free(ids);
    free(vals);
    int need[] = { P_FB_ID, P_CRTC_ID, P_SRC_X, P_SRC_Y, P_SRC_W, P_SRC_H, P_CRTC_X, P_CRTC_Y, P_CRTC_W, P_CRTC_H, P_TYPE };
    for (size_t k = 0; k < ARRAY_LEN(need); k++)
        if (!p->prop[need[k]])
            return -1;
    return 0;
}

static void kms_probe(void)
{
    int fd = X.fd;
    pthread_mutex_lock(&K.lk);
    K.vfmt = 0;
    K.nvid = K.nosd = 0;
    pthread_mutex_unlock(&K.lk);
    if (getenv("TINYMUSIC_NO_VLAYER")) {
        LOG("gfx: video layer turned off (TINYMUSIC_NO_VLAYER)");
        return;
    }
    struct drm_set_client_cap cap = { DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1 };
    if (xioctl(fd, DRM_IOCTL_SET_CLIENT_CAP, &cap) < 0)
        return;
    cap.capability = DRM_CLIENT_CAP_ATOMIC;
    if (xioctl(fd, DRM_IOCTL_SET_CLIENT_CAP, &cap) < 0) {
        LOG("gfx: no atomic modesetting, videos are drawn by the processor");
        return;
    }
    struct drm_mode_get_plane_res pr;
    memset(&pr, 0, sizeof pr);
    if (xioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) < 0 || !pr.count_planes)
        return;
    uint32_t np = pr.count_planes;
    uint32_t *ids = xcalloc(np, 4);
    pr.plane_id_ptr = (uintptr_t)ids;
    if (xioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) < 0)
        np = 0;
    np = MIN(np, pr.count_planes);
    kplane_t pri, vid[MAX_CAND], osd[MAX_CAND], cur[MAX_CAND];
    int nvid = 0, nosd = 0, ncur = 0, yu12 = 0;
    int vyu[MAX_CAND];
    memset(&pri, 0, sizeof pri);
    for (uint32_t i = 0; i < np; i++) {
        struct drm_mode_get_plane gp;
        memset(&gp, 0, sizeof gp);
        gp.plane_id = ids[i];
        if (xioctl(fd, DRM_IOCTL_MODE_GETPLANE, &gp) < 0 || !(gp.possible_crtcs & (1u << X.crtc_idx)))
            continue;
        uint32_t nf = gp.count_format_types;
        uint32_t *fmts = xcalloc(nf + 1, 4);
        gp.format_type_ptr = (uintptr_t)fmts;
        int has_yu12 = 0, has_nv12 = 0, has_argb = 0;
        if (xioctl(fd, DRM_IOCTL_MODE_GETPLANE, &gp) == 0)
            for (uint32_t f = 0; f < MIN(nf, gp.count_format_types); f++) {
                has_yu12 |= fmts[f] == FMT_YUV420;
                has_nv12 |= fmts[f] == FMT_NV12;
                has_argb |= fmts[f] == FMT_ARGB;
            }
        free(fmts);
        kplane_t p;
        memset(&p, 0, sizeof p);
        p.id = ids[i];
        if (plane_props(fd, &p) < 0)
            continue;
        int type = (int)p.val[P_TYPE];
        if (type == PT_PRIMARY) {
            if (!pri.id || p.val[P_CRTC_ID] == X.crtc_id)
                pri = p;
        } else if (type == PT_OVERLAY) {
            /* the same plane may be a candidate for both */
            if ((has_yu12 || has_nv12) && nvid < MAX_CAND) {
                vyu[nvid] = has_yu12;
                yu12 |= has_yu12;
                vid[nvid++] = p;
            }
            if (has_argb && nosd < MAX_CAND)
                osd[nosd++] = p;
        } else if (type == PT_CURSOR && has_argb && ncur < MAX_CAND) {
            cur[ncur++] = p;
        }
    }
    free(ids);
    /* A "cursor" plane that takes ARGB can carry the interface too. Rockchip's
     * VOP (RK3328) has just one overlay plane and one such cursor plane, both
     * full windows: the picture goes on the overlay, the interface on the
     * cursor plane above it. Tried after the real overlay planes. */
    for (int i = 0; i < ncur && nosd < MAX_CAND; i++)
        osd[nosd++] = cur[i];
    /* one picture format for all: YUV420 (what the decoders give) where offered */
    int nv = 0;
    for (int i = 0; i < nvid; i++)
        if (!yu12 || vyu[i])
            vid[nv++] = vid[i];
    nvid = nv;
    if (!pri.id || !nvid || !nosd) {
        LOG("gfx: no overlay planes for video (%d YUV, %d ARGB), videos are drawn by the processor", nvid, nosd);
        return;
    }
    pthread_mutex_lock(&K.lk);
    K.pri = pri;
    memcpy(K.vid, vid, sizeof vid);
    memcpy(K.osd, osd, sizeof osd);
    K.nvid = nvid;
    K.nosd = nosd;
    K.vfmt = yu12 ? FMT_YUV420 : FMT_NV12;
    pthread_mutex_unlock(&K.lk);
    LOG("gfx: video layer available: %d video plane(s) (%s), %d overlay plane(s)", nvid, yu12 ? "YUV420" : "NV12",
        nosd);
    LOG("gfx: planes: main %u, picture %u, overlay %u%s%s", pri.id, vid[0].id, osd[0].id,
        nosd > 1 ? " and others" : "", pri.prop[P_ZPOS] ? "" : " (no zpos)");
}

uint32_t gfx_vlayer_format(void)
{
    pthread_mutex_lock(&K.lk);
    uint32_t f = K.vfmt;
    pthread_mutex_unlock(&K.lk);
    return f;
}

int gfx_vlayer_active(void)
{
    return K.active;
}

static int dumb_create(int w, int h, int bpp, vbuf_t *b)
{
    memset(b, 0, sizeof *b);
    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof cd);
    cd.width = (uint32_t)w;
    cd.height = (uint32_t)h;
    cd.bpp = (uint32_t)bpp;
    if (X.fd < 0 || xioctl(X.fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0) {
        LOG("gfx: no display buffer %dx%d with %d bits: %s", w, h, bpp, X.fd < 0 ? "no display" : strerror(errno));
        return -1;
    }
    b->handle = cd.handle;
    b->size = cd.size;
    b->pitch[0] = (int)cd.pitch;
    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof md);
    md.handle = cd.handle;
    if (xioctl(X.fd, DRM_IOCTL_MODE_MAP_DUMB, &md) == 0) {
        void *m = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, X.fd, (off_t)md.offset);
        if (m != MAP_FAILED) {
            b->map = m;
            return 0;
        }
    }
    struct drm_mode_destroy_dumb dd = { .handle = cd.handle };
    xioctl(X.fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    memset(b, 0, sizeof *b);
    return -1;
}

void gfx_vbuf_destroy(vbuf_t *b)
{
    if (!b->handle)
        return;
    if (b->fb_id)
        xioctl(X.fd, DRM_IOCTL_MODE_RMFB, &b->fb_id);
    if (b->map)
        munmap(b->map, b->size);
    if (b->imported) {
        struct drm_gem_close gc = { .handle = b->handle };
        xioctl(X.fd, DRM_IOCTL_GEM_CLOSE, &gc);
    } else {
        struct drm_mode_destroy_dumb dd = { .handle = b->handle };
        xioctl(X.fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    }
    memset(b, 0, sizeof *b);
}

int gfx_vbuf_import(vbuf_t *b, int w, int h, uint32_t fourcc, int fd, const uint32_t *pitches,
                    const uint32_t *offsets, int n)
{
    memset(b, 0, sizeof *b);
    if (X.fd < 0 || X.backend != BK_DRM || !fourcc || fourcc != gfx_vlayer_format() || fd < 0 || n < 1 || n > 3 ||
        w < 2 || h < 2)
        return -1;
    struct drm_prime_handle ph;
    memset(&ph, 0, sizeof ph);
    ph.fd = fd;
    if (xioctl(X.fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &ph) < 0)
        return -1;
    struct drm_mode_fb_cmd2 f;
    memset(&f, 0, sizeof f);
    f.width = (uint32_t)w;
    f.height = (uint32_t)h;
    f.pixel_format = fourcc;
    for (int i = 0; i < n; i++) {
        f.handles[i] = ph.handle;
        f.pitches[i] = pitches[i];
        f.offsets[i] = offsets[i];
    }
    if (xioctl(X.fd, DRM_IOCTL_MODE_ADDFB2, &f) < 0) {
        int e = errno;
        struct drm_gem_close gc = { .handle = ph.handle };
        xioctl(X.fd, DRM_IOCTL_GEM_CLOSE, &gc);
        errno = e;
        return -1;
    }
    b->handle = ph.handle;
    b->imported = 1;
    b->fb_id = f.fb_id;
    b->fourcc = fourcc;
    b->w = w;
    b->h = h;
    for (int i = 0; i < n; i++)
        b->pitch[i] = (int)pitches[i];
    return 0;
}

static int add_fb(vbuf_t *b, int w, int h, uint32_t fmt, const uint32_t *pitches, const uint32_t *offsets, int n)
{
    struct drm_mode_fb_cmd2 f;
    memset(&f, 0, sizeof f);
    f.width = (uint32_t)w;
    f.height = (uint32_t)h;
    f.pixel_format = fmt;
    for (int i = 0; i < n; i++) {
        f.handles[i] = b->handle;
        f.pitches[i] = pitches[i];
        f.offsets[i] = offsets[i];
        b->plane[i] = b->map + offsets[i];
        b->pitch[i] = (int)pitches[i];
    }
    if (xioctl(X.fd, DRM_IOCTL_MODE_ADDFB2, &f) < 0)
        return -1;
    b->fb_id = f.fb_id;
    b->fourcc = fmt;
    b->w = w;
    b->h = h;
    return 0;
}

int gfx_vbuf_create(vbuf_t *b, int w, int h)
{
    uint32_t fmt = gfx_vlayer_format();
    memset(b, 0, sizeof *b);
    if (!fmt || w < 2 || h < 2)
        return -1;
    w = (w + 1) & ~1;
    h = (h + 1) & ~1;
    /* one 8-bit buffer for all planes; 64-pixel aligned rows */
    if (dumb_create((w + 63) & ~63, h * 3 / 2, 8, b) < 0)
        return -1;
    uint32_t p = (uint32_t)b->pitch[0], ysz = p * (uint32_t)h;
    uint32_t pitches[3] = { p, p / 2, p / 2 }, offsets[3] = { 0, ysz, ysz + p / 2 * (uint32_t)(h / 2) };
    int n = 3;
    if (fmt == FMT_NV12) {
        pitches[1] = p;
        n = 2;
    }
    if (add_fb(b, w, h, fmt, pitches, offsets, n) < 0) {
        LOG("gfx: video picture buffer %dx%d refused: %s", w, h, strerror(errno));
        gfx_vbuf_destroy(b);
        return -1;
    }
    /* black until the first picture */
    memset(b->map, 16, ysz);
    memset(b->map + ysz, 128, b->size - ysz);
    return 0;
}

/* ---- atomic requests */

typedef struct {
    uint32_t obj[8], cnt[8], prop[96];
    uint64_t val[96];
    uint32_t nobj, nprop;
} areq_t;

static void areq_add(areq_t *r, uint32_t obj, uint32_t prop, uint64_t val)
{
    if (!prop || r->nprop >= ARRAY_LEN(r->prop))
        return;
    if (!r->nobj || r->obj[r->nobj - 1] != obj) {
        if (r->nobj >= ARRAY_LEN(r->obj))
            return;
        r->obj[r->nobj] = obj;
        r->cnt[r->nobj++] = 0;
    }
    r->cnt[r->nobj - 1]++;
    r->prop[r->nprop] = prop;
    r->val[r->nprop++] = val;
}

static int areq_commit(const areq_t *r, uint32_t flags)
{
    struct drm_mode_atomic a;
    memset(&a, 0, sizeof a);
    a.flags = flags;
    a.count_objs = r->nobj;
    a.objs_ptr = (uintptr_t)r->obj;
    a.count_props_ptr = (uintptr_t)r->cnt;
    a.props_ptr = (uintptr_t)r->prop;
    a.prop_values_ptr = (uintptr_t)r->val;
    return xioctl(X.fd, DRM_IOCTL_MODE_ATOMIC, &a);
}

static void plane_on(areq_t *r, const kplane_t *p, uint32_t fb, const int *s, const int *d)
{
    areq_add(r, p->id, p->prop[P_FB_ID], fb);
    areq_add(r, p->id, p->prop[P_CRTC_ID], X.crtc_id);
    areq_add(r, p->id, p->prop[P_SRC_X], (uint64_t)s[0] << 16);
    areq_add(r, p->id, p->prop[P_SRC_Y], (uint64_t)s[1] << 16);
    areq_add(r, p->id, p->prop[P_SRC_W], (uint64_t)s[2] << 16);
    areq_add(r, p->id, p->prop[P_SRC_H], (uint64_t)s[3] << 16);
    areq_add(r, p->id, p->prop[P_CRTC_X], (uint64_t)(uint32_t)d[0]);
    areq_add(r, p->id, p->prop[P_CRTC_Y], (uint64_t)(uint32_t)d[1]);
    areq_add(r, p->id, p->prop[P_CRTC_W], (uint64_t)d[2]);
    areq_add(r, p->id, p->prop[P_CRTC_H], (uint64_t)d[3]);
}

static void plane_off(areq_t *r, const kplane_t *p)
{
    areq_add(r, p->id, p->prop[P_FB_ID], 0);
    areq_add(r, p->id, p->prop[P_CRTC_ID], 0);
}

/* Without a zpos property the planes stack by kind: primary, overlays, cursor
 * (and by id within a kind). Not by id alone: Rockchip's VOP registers its
 * cursor window before its overlay window (RK3328: primary 35, cursor 38,
 * overlay 42), although the cursor window is the top one. */
static int plane_below(const kplane_t *a, const kplane_t *b)
{
    int ra = a->val[P_TYPE] == PT_PRIMARY ? 0 : a->val[P_TYPE] == PT_OVERLAY ? 1 : 2;
    int rb = b->val[P_TYPE] == PT_PRIMARY ? 0 : b->val[P_TYPE] == PT_OVERLAY ? 1 : 2;
    return ra != rb ? ra < rb : a->id < b->id;
}

/* zpos for video below overlay (and above the primary when it stays on) */
static int pick_z(const kplane_t *v, const kplane_t *o, int keep_pri, int64_t *vz, int64_t *oz)
{
    int64_t pz = K.pri.prop[P_ZPOS] ? (int64_t)K.pri.val[P_ZPOS] : -1;
    *vz = *oz = -1;
    if (!v->prop[P_ZPOS] || !o->prop[P_ZPOS])
        return plane_below(v, o) && (!keep_pri || plane_below(&K.pri, v)) ? 0 : -1;
    int64_t a = (int64_t)v->val[P_ZPOS], b = (int64_t)o->val[P_ZPOS];
    if (v->zmut)
        a = MAX(v->zmin, keep_pri ? pz + 1 : v->zmin);
    if (o->zmut)
        b = MAX(o->zmin, a + 1);
    if (a > v->zmax || b > o->zmax || b <= a || (keep_pri && a <= pz))
        return -1;
    *vz = v->zmut ? a : -1;
    *oz = o->zmut ? b : -1;
    return 0;
}

static void video_req(areq_t *r, const kplane_t *v, const kplane_t *o, const vbuf_t *b, const int *s, const int *d,
                      int bt709, int osd, int64_t vz, int64_t oz)
{
    if (b) {
        plane_on(r, v, b->fb_id, s, d);
        if (v->prop[P_ENC] && (bt709 ? v->enc709 : v->enc601) >= 0)
            areq_add(r, v->id, v->prop[P_ENC], (uint64_t)(bt709 ? v->enc709 : v->enc601));
        if (v->prop[P_RANGE] && v->limited >= 0)
            areq_add(r, v->id, v->prop[P_RANGE], (uint64_t)v->limited);
        if (vz >= 0)
            areq_add(r, v->id, v->prop[P_ZPOS], (uint64_t)vz);
    } else {
        plane_off(r, v);
    }
    if (osd) {
        int full[4] = { 0, 0, X.s.w, X.s.h };
        plane_on(r, o, K.osdb.fb_id, full, full);
        if (oz >= 0)
            areq_add(r, o->id, o->prop[P_ZPOS], (uint64_t)oz);
    } else {
        plane_off(r, o);
    }
}

/* The kernel's own words on why it refuses a request go to the kernel log
 * (and so into the diagnostics report) while this is on: driver, mode
 * setting and atomic messages. Only around a failed attempt: it is verbose. */
static void drm_debug(int on)
{
    FILE *f = fopen("/sys/module/drm/parameters/debug", "w");
    if (!f)
        return;
    fputs(on ? "0x16" : "0", f);
    fclose(f);
}

static int vlayer_enter(const vbuf_t *b, const int *s, const int *d, int bt709)
{
    LOG("gfx: video layer: picture %dx%d (part %d,%d %dx%d) shown at %d,%d %dx%d on a %dx%d screen, %s", b->w, b->h, s[0],
        s[1], s[2], s[3], d[0], d[1], d[2], d[3], X.s.w, X.s.h, bt709 ? "BT.709" : "BT.601");
    if (!K.osdb.fb_id) {
        if (dumb_create(X.s.w, X.s.h, 32, &K.osdb) < 0)
            return -1;
        uint32_t pitch = (uint32_t)K.osdb.pitch[0], off = 0;
        if (add_fb(&K.osdb, X.s.w, X.s.h, FMT_ARGB, &pitch, &off, 1) < 0) {
            gfx_vbuf_destroy(&K.osdb);
            return -1;
        }
    }
    /* nothing over the picture yet; dimmed, "nothing" still holds part of it back */
    uint32_t clear = X.dimq < 256 ? (255u - ((255u * (uint32_t)X.dimq) >> 8)) << 24 : 0;
    if (clear)
        for (size_t i = 0; i + 4 <= K.osdb.size; i += 4)
            memcpy(K.osdb.map + i, &clear, 4);
    else
        memset(K.osdb.map, 0, K.osdb.size);
    int tried = 0, err = 0;
    for (int keep = 0; keep < 2; keep++)
        for (int vi = 0; vi < K.nvid; vi++)
            for (int oi = 0; oi < K.nosd; oi++) {
                const kplane_t *v = &K.vid[vi], *o = &K.osd[oi];
                int64_t vz, oz;
                if (v->id == o->id || pick_z(v, o, keep, &vz, &oz) < 0)
                    continue;
                areq_t r;
                memset(&r, 0, sizeof r);
                video_req(&r, v, o, b, s, d, bt709, 1, vz, oz);
                if (!keep)
                    plane_off(&r, &K.pri);
                tried++;
                if (areq_commit(&r, DRM_MODE_ATOMIC_TEST_ONLY) < 0) {
                    err = errno;
                    LOG("gfx: picture plane %u with overlay plane %u%s: %s", v->id, o->id,
                        keep ? " (main plane kept)" : "", strerror(err));
                    /* once more, with the kernel saying why */
                    drm_debug(1);
                    areq_commit(&r, DRM_MODE_ATOMIC_TEST_ONLY);
                    drm_debug(0);
                    continue;
                }
                K.vi = vi;
                K.oi = oi;
                K.vz = vz;
                K.oz = oz;
                K.pri_off = !keep;
                if (keep) /* the primary plane stays under the picture: black */
                    memset(X.map, 0, X.map_size);
                else if (areq_commit(&r, 0) < 0) {
                    err = errno;
                    LOG("gfx: picture plane %u with overlay plane %u: passed the test, then refused: %s", v->id, o->id,
                        strerror(err));
                    drm_debug(1);
                    areq_commit(&r, 0);
                    drm_debug(0);
                    continue;
                }
                K.pri_map = X.map;
                K.pri_pitch = X.pitch;
                X.map = K.osdb.map;
                X.pitch = K.osdb.pitch[0];
                X.front_alpha = 1;
                X.cur_drawn = 0;
                K.active = 1;
                LOG("gfx: video layer on: picture plane %u, overlay plane %u%s", v->id, o->id,
                    keep ? " (main plane kept)" : "");
                return 0;
            }
    LOG("gfx: the display refused the video planes (%s), videos are drawn by the processor",
        tried ? strerror(err) : "no pair of planes in the right order");
    pthread_mutex_lock(&K.lk);
    K.vfmt = 0; /* do not try again */
    pthread_mutex_unlock(&K.lk);
    return -1;
}

static int vlayer_commit(const vbuf_t *b, const int *s, const int *d, int bt709, int osd)
{
    areq_t r;
    memset(&r, 0, sizeof r);
    video_req(&r, &K.vid[K.vi], &K.osd[K.oi], b, s, d, bt709, osd, K.vz, K.oz);
    if (areq_commit(&r, 0) < 0)
        return -1;
    K.osd_on = osd;
    K.last_ok = b != NULL;
    if (b) {
        K.last = *b;
        memcpy(K.ls, s, sizeof K.ls);
        memcpy(K.ld, d, sizeof K.ld);
        K.last709 = bt709;
    }
    return 0;
}

int gfx_vlayer_show(const vbuf_t *b, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh, int bt709,
                    int osd)
{
    if (X.backend != BK_DRM || !gfx_vlayer_format() || (b && (sw < 1 || sh < 1 || dw < 1 || dh < 1)))
        return -1;
    int s[4] = { sx, sy, sw, sh }, d[4] = { dx, dy, dw, dh };
    if (!K.active) {
        if (!b || vlayer_enter(b, s, d, bt709) < 0)
            return -1;
    }
    if (X.cur_vis || X.dimq < 256) /* the overlay is what dims the picture */
        osd = 1;
    if (vlayer_commit(b, s, d, bt709, osd) < 0) {
        LOG("gfx: video layer update refused: %s", strerror(errno));
        return -1;
    }
    return 0;
}

void gfx_vlayer_hide(void)
{
    if (!K.active)
        return;
    X.map = K.pri_map;
    X.pitch = K.pri_pitch;
    X.front_alpha = 0;
    X.cur_drawn = 0;
    K.active = 0;
    copy_rect(0, 0, X.s.w, X.s.h); /* what the caller drew for the normal screen */
    areq_t r;
    memset(&r, 0, sizeof r);
    plane_off(&r, &K.vid[K.vi]);
    plane_off(&r, &K.osd[K.oi]);
    if (K.pri_off) {
        int full[4] = { 0, 0, X.s.w, X.s.h };
        plane_on(&r, &K.pri, X.fb_id, full, full);
    }
    if (areq_commit(&r, 0) < 0)
        LOG("gfx: leaving the video layer failed: %s", strerror(errno));
    K.osd_on = 0;
    K.last_ok = 0;
}

/* the cursor lives on the overlay plane: it must be on while the cursor shows */
static void vlayer_cursor(int visible)
{
    if (K.active && visible && !K.osd_on)
        vlayer_commit(K.last_ok ? &K.last : NULL, K.ls, K.ld, K.last709, 1);
}

/* Brightness of the screen in percent (GFX_BRIGHT_MIN..100). A panel with a
 * backlight (DSI, LVDS) gets that set; any other screen (HDMI) gets darker
 * colours from this program. Returns 1 = backlight, 0 = darker colours. */
int gfx_set_brightness(int pct)
{
    pct = CLAMP(pct, GFX_BRIGHT_MIN, 100);
    if (!X.backlight[0] && access("/sys/class/backlight/panel/brightness", W_OK) == 0)
        str_copy(X.backlight, sizeof X.backlight, "/sys/class/backlight/panel"); /* there can be others, for the keys */
    if (!X.backlight[0]) {
        DIR *d = opendir("/sys/class/backlight");
        struct dirent *e;
        X.backlight[0] = '-'; /* looked, none */
        X.backlight[1] = 0;
        while (d && (e = readdir(d)))
            if (e->d_name[0] != '.') {
                snprintf(X.backlight, sizeof X.backlight, "/sys/class/backlight/%s", e->d_name);
                break;
            }
        if (d)
            closedir(d);
        /* MediaTek's vendor kernels have it among the LEDs */
        if (X.backlight[0] == '-' && access("/sys/class/leds/lcd-backlight/brightness", W_OK) == 0)
            str_copy(X.backlight, sizeof X.backlight, "/sys/class/leds/lcd-backlight");
    }
    int max = 0, had = X.bright;
    X.bright = pct;
    if (X.backlight[0] == '/') {
        char p[340];
        snprintf(p, sizeof p, "%s/max_brightness", X.backlight);
        FILE *f = fopen(p, "r");
        if (f) {
            if (fscanf(f, "%d", &max) != 1)
                max = 0;
            fclose(f);
        }
        snprintf(p, sizeof p, "%s/brightness", X.backlight);
        f = max > 0 ? fopen(p, "w") : NULL;
        if (f) {
            fprintf(f, "%d\n", MAX(1, (max * pct + 50) / 100));
            if (fclose(f) == 0) {
                if (had != pct)
                    LOG("gfx: brightness %d %% (backlight %s)", pct, strrchr(X.backlight, '/') + 1);
                return 1;
            }
        }
        LOG("gfx: backlight %s cannot be set (%s), darker colours instead", X.backlight, strerror(errno));
        X.backlight[0] = '-';
    }
    int q = pct >= 100 ? 256 : pct * 256 / 100;
    if (q == X.dimq)
        return 0;
    X.dimq = q;
    LOG("gfx: brightness %d %% (darker colours, no backlight)", pct);
    if (X.map && !X.released) {
        copy_rect(0, 0, X.s.w, X.s.h);
        X.cur_drawn = 0;
        if (X.cur_vis)
            cursor_draw();
        fb_flush();
        if (K.active && !K.osd_on && q < 256)
            vlayer_commit(K.last_ok ? &K.last : NULL, K.ls, K.ld, K.last709, 1);
    }
    return 0;
}

void gfx_backlight(int on)
{
    gfx_set_brightness(X.bright ? X.bright : 100); /* also finds the backlight */
    if (on || X.backlight[0] != '/')
        return;
    char p[340];
    snprintf(p, sizeof p, "%s/brightness", X.backlight);
    FILE *f = fopen(p, "w");
    if (f) {
        fputs("0\n", f);
        fclose(f);
    }
}

void gfx_keylight(int on)
{
#define KEYLED "/sys/class/backlight/touchkey-led/"
    char t[16] = "100";
    int fd;
    if (on && read_small_file(KEYLED "max_brightness", t, sizeof t) <= 0)
        return;
    if ((fd = open(KEYLED "brightness", O_WRONLY | O_CLOEXEC)) < 0)
        return;
    if (write(fd, on ? t : "0", on ? strlen(t) : 1) < 0)
        LOG("gfx: the buttons' light: %s", strerror(errno));
    close(fd);
}

int gfx_brightness(void)
{
    return X.bright;
}

/* the arithmetic of the darker colours, for the render test: 0 = right */
int gfx_dim_check(void)
{
    int q = X.dimq, fa = X.front_alpha, bad = 0;
    X.dimq = 128; /* 50 % */
    X.front_alpha = 0;
    bad |= dim_px(0xFFFFFFFFu) != 0xFF7F7F7Fu; /* normal screen: half the colour */
    bad |= dim_px(0xFF204080u) != 0xFF102040u;
    X.front_alpha = 1;
    bad |= dim_px(0x00000000u) != 0x80000000u; /* over a video: nothing drawn holds half the picture back */
    bad |= dim_px(0xFFFFFFFFu) != 0xFF7F7F7Fu; /* drawn: stays opaque, half the colour */
    X.dimq = 256;
    bad |= dim_px(0x00000000u) != 0 || dim_px(0xFF123456u) != 0xFF123456u; /* full brightness changes nothing */
    X.dimq = q;
    X.front_alpha = fa;
    return bad ? -1 : 0;
}

static void vlayer_shutdown(void)
{
    gfx_vlayer_hide();
    gfx_vbuf_destroy(&K.osdb);
    pthread_mutex_lock(&K.lk);
    K.vfmt = 0;
    K.nvid = K.nosd = 0;
    pthread_mutex_unlock(&K.lk);
}

int gfx_save_ppm(const char *path)
{
    if (!X.s.px)
        return -1;
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    fprintf(f, "P6\n%d %d\n255\n", X.s.w, X.s.h);
    uint8_t *row = xmalloc((size_t)X.s.w * 3);
    for (int y = 0; y < X.s.h; y++) {
        const uint32_t *p = X.s.px + (size_t)y * X.s.stride;
        for (int x = 0; x < X.s.w; x++) {
            row[x * 3] = (uint8_t)(p[x] >> 16);
            row[x * 3 + 1] = (uint8_t)(p[x] >> 8);
            row[x * 3 + 2] = (uint8_t)p[x];
        }
        fwrite(row, 1, (size_t)X.s.w * 3, f);
    }
    free(row);
    return fclose(f);
}

/* ---------------- drawing ---------------- */

void gfx_clip(surface_t *s, int x, int y, int w, int h)
{
    s->cx0 = MAX(x, 0);
    s->cy0 = MAX(y, 0);
    s->cx1 = MIN(x + w, s->w);
    s->cy1 = MIN(y + h, s->h);
}

void gfx_unclip(surface_t *s)
{
    s->cx0 = s->cy0 = 0;
    s->cx1 = s->w;
    s->cy1 = s->h;
}

static inline uint32_t blend(uint32_t d, uint32_t s, unsigned a)
{
    unsigned a2 = a + (a >> 7); /* 0..256 */
    uint32_t rb = (((s & 0xFF00FF) * a2 + (d & 0xFF00FF) * (256 - a2)) >> 8) & 0xFF00FF;
    uint32_t g = (((s & 0x00FF00) * a2 + (d & 0x00FF00) * (256 - a2)) >> 8) & 0x00FF00;
    /* coverage, for the video overlay (premultiplied ARGB; ignored on XRGB) */
    uint32_t oa = a + (((d >> 24) * (256 - a2)) >> 8);
    return rb | g | (oa << 24);
}

static inline void put_px(surface_t *s, int x, int y, uint32_t c, unsigned a)
{
    if (x < s->cx0 || y < s->cy0 || x >= s->cx1 || y >= s->cy1 || !a)
        return;
    uint32_t *p = s->px + (size_t)y * s->stride + x;
    *p = a >= 255 ? (c | 0xFF000000u) : blend(*p, c, a);
}

void draw_rect(surface_t *s, int x, int y, int w, int h, uint32_t c)
{
    int x0 = MAX(x, s->cx0), y0 = MAX(y, s->cy0);
    int x1 = MIN(x + w, s->cx1), y1 = MIN(y + h, s->cy1);
    if (x0 >= x1 || y0 >= y1)
        return;
    unsigned a = c >> 24;
    if (!a)
        return;
    for (int j = y0; j < y1; j++) {
        uint32_t *p = s->px + (size_t)j * s->stride;
        if (a == 255) {
            uint32_t v = c | 0xFF000000u;
            for (int i = x0; i < x1; i++)
                p[i] = v;
        } else {
            for (int i = x0; i < x1; i++)
                p[i] = blend(p[i], c, a);
        }
    }
}

void draw_clear(surface_t *s, int x, int y, int w, int h)
{
    int x0 = MAX(x, s->cx0), y0 = MAX(y, s->cy0);
    int x1 = MIN(x + w, s->cx1), y1 = MIN(y + h, s->cy1);
    for (int j = y0; j < y1; j++)
        memset(s->px + (size_t)j * s->stride + x0, 0, (size_t)(x1 - x0) * 4);
}

void draw_rrect(surface_t *s, int x, int y, int w, int h, int r, uint32_t c)
{
    if (w <= 0 || h <= 0)
        return;
    if (r * 2 > w)
        r = w / 2;
    if (r * 2 > h)
        r = h / 2;
    if (r <= 0) {
        draw_rect(s, x, y, w, h, c);
        return;
    }
    unsigned ca = c >> 24;
    draw_rect(s, x, y + r, w, h - 2 * r, c);
    for (int j = 0; j < r; j++) {
        draw_rect(s, x + r, y + j, w - 2 * r, 1, c);
        draw_rect(s, x + r, y + h - 1 - j, w - 2 * r, 1, c);
        float dy = (float)r - j - 0.5f;
        for (int i = 0; i < r; i++) {
            float dx = (float)r - i - 0.5f;
            float cov = (float)r - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (cov <= 0)
                continue;
            if (cov > 1)
                cov = 1;
            unsigned a = (unsigned)(cov * ca);
            put_px(s, x + i, y + j, c, a);
            put_px(s, x + w - 1 - i, y + j, c, a);
            put_px(s, x + i, y + h - 1 - j, c, a);
            put_px(s, x + w - 1 - i, y + h - 1 - j, c, a);
        }
    }
}

void draw_circle(surface_t *s, float cx, float cy, float r, uint32_t c)
{
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1);
    int y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    unsigned ca = c >> 24;
    for (int y = MAX(y0, s->cy0); y < MIN(y1, s->cy1); y++)
        for (int x = MAX(x0, s->cx0); x < MIN(x1, s->cx1); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float cov = r - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (cov <= 0)
                continue;
            put_px(s, x, y, c, cov >= 1 ? ca : (unsigned)(cov * ca));
        }
}

void draw_tri(surface_t *s, float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c)
{
    float px[3] = { x0, x1, x2 }, py[3] = { y0, y1, y2 };
    float ea[3], eb[3], ec[3];
    float mx = (x0 + x1 + x2) / 3, my = (y0 + y1 + y2) / 3;
    for (int e = 0; e < 3; e++) {
        int n = (e + 1) % 3;
        float a = py[e] - py[n], b = px[n] - px[e];
        float len = sqrtf(a * a + b * b);
        if (len < 1e-6f)
            return;
        float cc = -(a * px[e] + b * py[e]);
        a /= len;
        b /= len;
        cc /= len;
        if (a * mx + b * my + cc < 0) { /* make "inside" positive */
            a = -a;
            b = -b;
            cc = -cc;
        }
        ea[e] = a;
        eb[e] = b;
        ec[e] = cc;
    }
    int bx0 = (int)floorf(MIN(x0, MIN(x1, x2))) - 1, bx1 = (int)ceilf(MAX(x0, MAX(x1, x2))) + 1;
    int by0 = (int)floorf(MIN(y0, MIN(y1, y2))) - 1, by1 = (int)ceilf(MAX(y0, MAX(y1, y2))) + 1;
    unsigned ca = c >> 24;
    for (int y = MAX(by0, s->cy0); y < MIN(by1, s->cy1); y++)
        for (int x = MAX(bx0, s->cx0); x < MIN(bx1, s->cx1); x++) {
            float fx = x + 0.5f, fy = y + 0.5f;
            float d = 1e9f;
            for (int e = 0; e < 3; e++) {
                float v = ea[e] * fx + eb[e] * fy + ec[e];
                if (v < d)
                    d = v;
            }
            float cov = d + 0.5f;
            if (cov <= 0)
                continue;
            put_px(s, x, y, c, cov >= 1 ? ca : (unsigned)(cov * ca));
        }
}

void draw_image(surface_t *s, const uint32_t *src, int sw, int sh, int dx, int dy)
{
    int x0 = MAX(dx, s->cx0), y0 = MAX(dy, s->cy0);
    int x1 = MIN(dx + sw, s->cx1), y1 = MIN(dy + sh, s->cy1);
    if (x0 >= x1 || y0 >= y1)
        return;
    for (int y = y0; y < y1; y++) {
        const uint32_t *sp = src + (size_t)(y - dy) * sw + (x0 - dx);
        uint32_t *dp = s->px + (size_t)y * s->stride + x0;
        for (int x = x0; x < x1; x++)
            *dp++ = *sp++ | 0xFF000000u;
    }
}

void draw_pixels(surface_t *s, const uint32_t *src, int w, int h, int sstride, int dx, int dy)
{
    int x0 = MAX(dx, s->cx0), y0 = MAX(dy, s->cy0);
    int x1 = MIN(dx + w, s->cx1), y1 = MIN(dy + h, s->cy1);
    if (x0 >= x1 || y0 >= y1)
        return;
    for (int y = y0; y < y1; y++)
        memcpy(s->px + (size_t)y * s->stride + x0, src + (size_t)(y - dy) * sstride + (x0 - dx),
               (size_t)(x1 - x0) * 4);
}

void px_rotate(const uint32_t *src, int w, int h, int rot, uint32_t *dst)
{
    switch (rot) {
    case 90: /* dst is h wide, w high */
        for (int y = 0; y < h; y++) {
            const uint32_t *sp = src + (size_t)y * w;
            for (int x = 0; x < w; x++)
                dst[(size_t)x * h + (h - 1 - y)] = sp[x];
        }
        break;
    case 180:
        for (int y = 0; y < h; y++) {
            const uint32_t *sp = src + (size_t)y * w;
            uint32_t *dp = dst + (size_t)(h - 1 - y) * w + (w - 1);
            for (int x = 0; x < w; x++)
                *dp-- = sp[x];
        }
        break;
    case 270:
        for (int y = 0; y < h; y++) {
            const uint32_t *sp = src + (size_t)y * w;
            for (int x = 0; x < w; x++)
                dst[(size_t)(w - 1 - x) * h + y] = sp[x];
        }
        break;
    default:
        memcpy(dst, src, (size_t)w * h * 4);
    }
}

void draw_alpha_mask(surface_t *s, const uint8_t *mask, int mw, int mh, int pitch, int dx, int dy,
                     uint32_t c)
{
    unsigned ca = c >> 24;
    int x0 = MAX(dx, s->cx0), y0 = MAX(dy, s->cy0);
    int x1 = MIN(dx + mw, s->cx1), y1 = MIN(dy + mh, s->cy1);
    for (int y = y0; y < y1; y++) {
        const uint8_t *m = mask + (size_t)(y - dy) * pitch;
        uint32_t *p = s->px + (size_t)y * s->stride;
        for (int x = x0; x < x1; x++) {
            unsigned a = m[x - dx];
            if (!a)
                continue;
            if (ca != 255)
                a = a * ca / 255;
            p[x] = a >= 255 ? (c | 0xFF000000u) : blend(p[x], c, a);
        }
    }
}

uint32_t *image_scale(const uint32_t *src, int sw, int sh, int dw, int dh)
{
    uint32_t *dst = xmalloc((size_t)dw * dh * 4);
    for (int y = 0; y < dh; y++) {
        int sy0 = (int)((int64_t)y * sh / dh), sy1 = (int)((int64_t)(y + 1) * sh / dh);
        if (sy1 <= sy0)
            sy1 = sy0 + 1;
        for (int x = 0; x < dw; x++) {
            int sx0 = (int)((int64_t)x * sw / dw), sx1 = (int)((int64_t)(x + 1) * sw / dw);
            if (sx1 <= sx0)
                sx1 = sx0 + 1;
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int yy = sy0; yy < sy1; yy++)
                for (int xx = sx0; xx < sx1; xx++) {
                    uint32_t p = src[(size_t)yy * sw + xx];
                    r += (p >> 16) & 255;
                    g += (p >> 8) & 255;
                    b += p & 255;
                    n++;
                }
            dst[(size_t)y * dw + x] = 0xFF000000u | ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    }
    return dst;
}
