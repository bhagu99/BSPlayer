/* osk.c - the on-screen keyboard's layout. */
#include "osk.h"

#include <stddef.h>

#define C1(lo, hi) { OSK_CHAR, lo, hi, 1.0f }
#define S1(ch) { OSK_CHAR, ch, NULL, 1.0f }

/* ---- letters ---- */
static const osk_key_t l0[] = { S1("1"), S1("2"), S1("3"), S1("4"), S1("5"),
                                S1("6"), S1("7"), S1("8"), S1("9"), S1("0") };
static const osk_key_t l1[] = { C1("q", "Q"), C1("w", "W"), C1("e", "E"), C1("r", "R"), C1("t", "T"),
                                C1("y", "Y"), C1("u", "U"), C1("i", "I"), C1("o", "O"), C1("p", "P") };
static const osk_key_t l2[] = { C1("a", "A"), C1("s", "S"), C1("d", "D"), C1("f", "F"), C1("g", "G"),
                                C1("h", "H"), C1("j", "J"), C1("k", "K"), C1("l", "L") };
static const osk_key_t l3[] = { { OSK_SHIFT, "\xE2\x87\xA7", NULL, 1.5f }, /* ⇧ */
                                C1("z", "Z"), C1("x", "X"), C1("c", "C"), C1("v", "V"),
                                C1("b", "B"), C1("n", "N"), C1("m", "M"),
                                { OSK_BKSP, "\xE2\x8C\xAB", NULL, 1.5f } }; /* ⌫ */
static const osk_key_t l4[] = { { OSK_PAGE, "?123", NULL, 1.5f }, S1(","),
                                { OSK_SPACE, "space", NULL, 4.0f }, S1("."),
                                { OSK_HIDE, "\xE2\x8C\xA8", NULL, 1.0f }, /* ⌨: hide the keyboard */
                                { OSK_ENTER, "Search", NULL, 1.5f } };

/* ---- symbols (with the digits, every printable ASCII character) ---- */
static const osk_key_t s1[] = { S1("@"), S1("#"), S1("$"), S1("%"), S1("&"),
                                S1("*"), S1("-"), S1("+"), S1("("), S1(")") };
static const osk_key_t s2[] = { S1("!"), S1("\""), S1("'"), S1(":"), S1(";"),
                                S1("/"), S1("?"), S1("_"), S1("="), S1("~") };
static const osk_key_t s3[] = { { OSK_CHAR, "`", NULL, 0.8f }, { OSK_CHAR, "^", NULL, 0.8f },
                                { OSK_CHAR, "<", NULL, 0.8f }, { OSK_CHAR, ">", NULL, 0.8f },
                                { OSK_CHAR, "[", NULL, 0.8f }, { OSK_CHAR, "]", NULL, 0.8f },
                                { OSK_CHAR, "{", NULL, 0.8f }, { OSK_CHAR, "}", NULL, 0.8f },
                                { OSK_CHAR, "\\", NULL, 0.8f }, { OSK_CHAR, "|", NULL, 0.8f },
                                { OSK_BKSP, "\xE2\x8C\xAB", NULL, 2.0f } };
static const osk_key_t s4[] = { { OSK_PAGE, "ABC", NULL, 1.5f }, S1(","),
                                { OSK_SPACE, "space", NULL, 4.0f }, S1("."),
                                { OSK_HIDE, "\xE2\x8C\xA8", NULL, 1.0f },
                                { OSK_ENTER, "Search", NULL, 1.5f } };

#define ROW(a, ind) { a, (int)(sizeof a / sizeof a[0]), ind }
static const struct {
    const osk_key_t *k;
    int n;
    float indent;
} pages[2][OSK_ROWS] = {
    { ROW(l0, 0), ROW(l1, 0), ROW(l2, 0.5f), ROW(l3, 0), ROW(l4, 0) },
    { ROW(l0, 0), ROW(s1, 0), ROW(s2, 0), ROW(s3, 0), ROW(s4, 0) },
};

int osk_row(int page, int row, const osk_key_t **keys, float *indent)
{
    if (page < 0 || page > 1 || row < 0 || row >= OSK_ROWS)
        return 0;
    *keys = pages[page][row].k;
    *indent = pages[page][row].indent;
    return pages[page][row].n;
}

const osk_key_t *osk_key(int page, int row, int col)
{
    const osk_key_t *k;
    float ind;
    int n = osk_row(page, row, &k, &ind);
    return col >= 0 && col < n ? &k[col] : NULL;
}
