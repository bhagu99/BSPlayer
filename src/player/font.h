/* font.h - anti-aliased text via FreeType with a per-size glyph cache */
#ifndef TM_FONT_H
#define TM_FONT_H

#include "gfx.h"

typedef struct font font_t;

int font_init(void);
font_t *font_get(int bold, int px);
int font_height(const font_t *f);
int font_ascent(const font_t *f);
int font_width(font_t *f, const char *utf8);
/* Draws text with its line box starting at (x, y). If maxw > 0 the text is
 * shortened with an ellipsis to fit. Returns the drawn width. */
int font_draw(surface_t *s, font_t *f, int x, int y, uint32_t color, const char *utf8, int maxw);

#endif
