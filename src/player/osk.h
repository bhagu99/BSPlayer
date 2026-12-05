/* osk.h - the on-screen keyboard's layout (drawn by ui.c, used by main.c).
 *
 * Two pages: letters (with Shift) and symbols. Together they type every
 * printable ASCII character, which Wi-Fi passwords need. */
#pragma once

enum { OSK_CHAR, OSK_SHIFT, OSK_BKSP, OSK_PAGE, OSK_SPACE, OSK_ENTER, OSK_HIDE };
enum { OSK_ROWS = 5, OSK_MAXCOLS = 12, OSK_UNITS = 10 }; /* every row is 10 units wide */

typedef struct {
    int code;       /* OSK_CHAR or a special key */
    const char *lo; /* the character (OSK_CHAR) or the label */
    const char *hi; /* with Shift (OSK_CHAR on the letters page), else NULL */
    float w;        /* width in key units */
} osk_key_t;

/* the keys of a row: returns the count, *keys the first; *indent in units */
int osk_row(int page, int row, const osk_key_t **keys, float *indent);
/* key by row and column, NULL if there is none */
const osk_key_t *osk_key(int page, int row, int col);
