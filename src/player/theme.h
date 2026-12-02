/* theme.h - colour themes for the BSPlayer interface */
#ifndef TM_THEME_H
#define TM_THEME_H

#include <stdint.h>

typedef struct {
    const char *id;   /* stable id saved in settings */
    const char *name; /* shown in the Themes menu */
    int light;
    /* 0xRRGGBB */
    uint32_t bg, sidebar, panel, panel2, sel, line, accent, text, dim, faint, barbg, on_accent, danger;
} theme_t;

extern const theme_t themes[];
extern const int nthemes;

/* index of the theme with this id (0 = default when unknown) */
int theme_find(const char *id);

#endif
