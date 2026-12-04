/* gfx.c - display output and software drawing.
 *
 * DRM/KMS is driven with raw kernel ioctls (no libdrm): find a connected
 * connector, pick its preferred mode capped at 1920x1080, allocate one dumb
 * buffer and scan it out. All drawing happens in a cached shadow buffer in
 * normal RAM; only changed regions are copied to the (write-combined) scanout
 * buffer, which keeps CPU use low on the Pi 3. */
#include "gfx.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm/drm.h>
#include <drm/drm_mode.h>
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
    uint32_t fb_id, crtc_id, conn_id, handle;
    int cur_x, cur_y, cur_vis, cur_drawn, cur_dx, cur_dy, cur_scale;
} X = { .fd = -1 };

static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do
        r = ioctl(fd, req, arg);
    while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}

/* ---------------- DRM ---------------- */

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
        X.conn_id = conns[i];
        X.handle = cd.handle;
        X.s.w = mode.hdisplay;
        X.s.h = mode.vdisplay;
        X.backend = BK_DRM;
        LOG("gfx: DRM %s connector %u, mode %s (%ux%u@%u)", dev, conns[i], mode.name,
            mode.hdisplay, mode.vdisplay, mode.vrefresh);
        ok = 1;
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

static int fb_try(const char *dev)
{
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    if (xioctl(fd, FBIOGET_VSCREENINFO, &v) < 0)
        goto fail;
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
    LOG("gfx: fbdev %s %dx%d %d bpp", dev, X.s.w, X.s.h, X.bpp);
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
            drm_try(dev);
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
                    fb_try(dev);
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

void gfx_shutdown(void)
{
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

surface_t *gfx_surface(void)
{
    return X.backend != BK_NONE ? &X.s : NULL;
}

static inline void front_put(int x, int y, uint32_t c)
{
    if (x < 0 || y < 0 || x >= X.s.w || y >= X.s.h)
        return;
    uint8_t *row = X.map + (size_t)y * X.pitch;
    if (X.bpp == 32) {
        uint32_t v = ((uint32_t)((c >> 16) & 255) << X.roff) | ((uint32_t)((c >> 8) & 255) << X.goff) |
                     ((uint32_t)(c & 255) << X.boff);
        ((uint32_t *)row)[x] = v;
    } else {
        uint16_t v = (uint16_t)((((c >> 19) & 31) << 11) | (((c >> 10) & 63) << 5) | ((c >> 3) & 31));
        ((uint16_t *)row)[x] = v;
    }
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
        if (fast) {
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

void gfx_present(int x, int y, int w, int h)
{
    if (!X.map)
        return;
    copy_rect(x, y, w, h);
    if (X.cur_vis) {
        cursor_erase();
        cursor_draw();
    }
}

void gfx_set_cursor(int x, int y, int visible)
{
    if (!X.map)
        return;
    if (X.cur_drawn && (x != X.cur_dx || y != X.cur_dy || !visible))
        cursor_erase();
    X.cur_x = x;
    X.cur_y = y;
    X.cur_vis = visible;
    if (visible && !X.cur_drawn)
        cursor_draw();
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
    return rb | g;
}

static inline void put_px(surface_t *s, int x, int y, uint32_t c, unsigned a)
{
    if (x < s->cx0 || y < s->cy0 || x >= s->cx1 || y >= s->cy1 || !a)
        return;
    uint32_t *p = s->px + (size_t)y * s->stride + x;
    *p = a >= 255 ? (c & 0xFFFFFF) : blend(*p, c, a);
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
            uint32_t v = c & 0xFFFFFF;
            for (int i = x0; i < x1; i++)
                p[i] = v;
        } else {
            for (int i = x0; i < x1; i++)
                p[i] = blend(p[i], c, a);
        }
    }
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
            *dp++ = *sp++ & 0xFFFFFF;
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
            p[x] = a >= 255 ? (c & 0xFFFFFF) : blend(p[x], c, a);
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
