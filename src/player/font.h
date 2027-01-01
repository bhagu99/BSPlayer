/* font.h - anti-aliased text via FreeType with a per-size glyph cache */
#ifndef TM_FONT_H
#define TM_FONT_H

#include "gfx.h"

typedef struct font font_t;

int font_init(void);
font_t *font_get(int bold, int px);
/* The text face font_get() gives: 0 = DejaVu Sans, 1 = the one of the Android
 * layout (DejaVu when it is not installed). */
void font_family(int family);
/* an icon font (icons.h), plain or filled; NULL when it is not installed.
 * An icon fills a square of px: draw it with font_icon(). */
font_t *font_icons(int fill, int px);
void font_icon(surface_t *s, font_t *f, float cx, float cy, uint32_t icon, uint32_t color);
int font_height(const font_t *f);
int font_ascent(const font_t *f);
int font_width(font_t *f, const char *utf8);
/* Draws text with its line box starting at (x, y). If maxw > 0 the text is
 * shortened with an ellipsis to fit. Returns the drawn width. */
int font_draw(surface_t *s, font_t *f, int x, int y, uint32_t color, const char *utf8, int maxw);

#endif
