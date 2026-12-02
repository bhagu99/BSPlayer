/* font.c - anti-aliased text via FreeType with a per-size glyph cache */
#include "font.h"
#include "util.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ft2build.h>
#include FT_FREETYPE_H

typedef struct glyph {
    uint32_t cp;
    int w, h, left, top, adv;
    uint8_t *bm;
    struct glyph *next;
} glyph_t;

struct font {
    int px, bold, ascent, height;
    glyph_t *bucket[128];
};

#define MAX_FONTS 48

static FT_Library ftlib;
static FT_Face faces[2];
static font_t *fonts[MAX_FONTS];
static int nfonts;

static const char *regular_paths[] = {
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
};
static const char *bold_paths[] = {
    "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
};

static int open_face(const char *env, const char **paths, size_t n, FT_Face *out)
{
    const char *e = getenv(env);
    if (e && FT_New_Face(ftlib, e, 0, out) == 0)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (access(paths[i], R_OK) == 0 && FT_New_Face(ftlib, paths[i], 0, out) == 0)
            return 0;
    return -1;
}

int font_init(void)
{
    if (FT_Init_FreeType(&ftlib))
        return -1;
    if (open_face("TINYMUSIC_FONT", regular_paths, ARRAY_LEN(regular_paths), &faces[0]) < 0) {
        LOG("font: no DejaVuSans.ttf found (set TINYMUSIC_FONT)");
        return -1;
    }
    if (open_face("TINYMUSIC_FONT_BOLD", bold_paths, ARRAY_LEN(bold_paths), &faces[1]) < 0)
        faces[1] = faces[0];
    return 0;
}

font_t *font_get(int bold, int px)
{
    bold = bold ? 1 : 0;
    if (px < 6)
        px = 6;
    for (int i = 0; i < nfonts; i++)
        if (fonts[i]->px == px && fonts[i]->bold == bold)
            return fonts[i];
    if (!faces[0])
        return NULL;
    if (nfonts == MAX_FONTS)
        return fonts[0];
    font_t *f = xcalloc(1, sizeof *f);
    f->px = px;
    f->bold = bold;
    FT_Face fc = faces[bold];
    FT_Set_Pixel_Sizes(fc, 0, (FT_UInt)px);
    f->ascent = (int)((fc->size->metrics.ascender + 63) >> 6);
    f->height = (int)((fc->size->metrics.ascender - fc->size->metrics.descender + 63) >> 6);
    fonts[nfonts++] = f;
    return f;
}

int font_height(const font_t *f)
{
    return f ? f->height : 0;
}

int font_ascent(const font_t *f)
{
    return f ? f->ascent : 0;
}

static glyph_t *glyph_get(font_t *f, uint32_t cp)
{
    unsigned b = cp & 127;
    for (glyph_t *g = f->bucket[b]; g; g = g->next)
        if (g->cp == cp)
            return g;
    glyph_t *g = xcalloc(1, sizeof *g);
    g->cp = cp;
    FT_Face fc = faces[f->bold];
    FT_Set_Pixel_Sizes(fc, 0, (FT_UInt)f->px);
    FT_UInt gi = FT_Get_Char_Index(fc, cp);
    if (gi && FT_Load_Glyph(fc, gi, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0 &&
        FT_Render_Glyph(fc->glyph, FT_RENDER_MODE_LIGHT) == 0) {
        FT_Bitmap *bm = &fc->glyph->bitmap;
        g->w = (int)bm->width;
        g->h = (int)bm->rows;
        g->left = fc->glyph->bitmap_left;
        g->top = fc->glyph->bitmap_top;
        g->adv = (int)((fc->glyph->advance.x + 32) >> 6);
        if (g->w > 0 && g->h > 0) {
            g->bm = xmalloc((size_t)g->w * g->h);
            int pitch = bm->pitch < 0 ? -bm->pitch : bm->pitch;
            for (int y = 0; y < g->h; y++) {
                const uint8_t *src = bm->buffer + (size_t)y * pitch;
                uint8_t *dst = g->bm + (size_t)y * g->w;
                if (bm->pixel_mode == FT_PIXEL_MODE_MONO) {
                    for (int x = 0; x < g->w; x++)
                        dst[x] = (src[x >> 3] & (0x80 >> (x & 7))) ? 255 : 0;
                } else {
                    memcpy(dst, src, (size_t)g->w);
                }
            }
        }
    } else if (cp != 0xFFFD && cp != '?') {
        /* not in the font: show a replacement character instead */
        glyph_t *r = glyph_get(f, gi ? '?' : 0xFFFD);
        g->w = r->w;
        g->h = r->h;
        g->left = r->left;
        g->top = r->top;
        g->adv = r->adv;
        if (r->bm) {
            g->bm = xmalloc((size_t)r->w * r->h);
            memcpy(g->bm, r->bm, (size_t)r->w * r->h);
        }
    } else {
        g->adv = f->px / 3;
    }
    g->next = f->bucket[b];
    f->bucket[b] = g;
    return g;
}

static uint32_t sanitize(uint32_t cp)
{
    if (cp == '\t')
        return ' ';
    if (cp < 32 || (cp >= 0x7F && cp < 0xA0))
        return 0; /* skip control characters */
    return cp;
}

int font_width(font_t *f, const char *s)
{
    if (!f || !s)
        return 0;
    int w = 0;
    uint32_t cp;
    while ((cp = utf8_next(&s)))
        if ((cp = sanitize(cp)))
            w += glyph_get(f, cp)->adv;
    return w;
}

int font_draw(surface_t *s, font_t *f, int x, int y, uint32_t color, const char *text, int maxw)
{
    if (!f || !text || !*text)
        return 0;
    int limit = INT_MAX;
    glyph_t *ell = NULL;
    if (maxw > 0 && font_width(f, text) > maxw) {
        ell = glyph_get(f, 0x2026);
        limit = maxw - ell->adv;
    }
    int pen = 0, base = y + f->ascent;
    const char *p = text;
    uint32_t cp;
    while ((cp = utf8_next(&p))) {
        if (!(cp = sanitize(cp)))
            continue;
        glyph_t *g = glyph_get(f, cp);
        if (pen + g->adv > limit)
            break;
        if (g->bm)
            draw_alpha_mask(s, g->bm, g->w, g->h, g->w, x + pen + g->left, base - g->top, color);
        pen += g->adv;
    }
    if (ell) {
        if (ell->bm)
            draw_alpha_mask(s, ell->bm, ell->w, ell->h, ell->w, x + pen + ell->left, base - ell->top,
                            color);
        pen += ell->adv;
    }
    return pen;
}
