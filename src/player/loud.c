/* loud.c - see loud.h */
#include "loud.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define CEILING 32000.0f
#define RELEASE 0.00014f /* per frame: back up in about 150 ms at 48 kHz */

void loud_reset(loud_t *l)
{
    memset(l, 0, sizeof *l);
    for (int i = 0; i < LOUD_AHEAD; i++)
        l->need[i] = l->env[i] = 1.0f;
    l->sum = LOUD_AHEAD;
    l->cur = 1.0f;
    l->ready = 1;
}

void loud_process(loud_t *l, int16_t *buf, size_t frames, float boost)
{
    if (!l->ready)
        loud_reset(l);
    for (size_t i = 0; i < frames; i++) {
        float a = buf[i * 2] * boost, b = buf[i * 2 + 1] * boost;
        float peak = fmaxf(fabsf(a), fabsf(b));
        int p = l->pos, old = (p + 1) % LOUD_AHEAD;
        l->late[p][0] = a;
        l->late[p][1] = b;
        l->need[p] = peak > CEILING ? CEILING / peak : 1.0f;
        /* low enough for everything that waits */
        float low = 1.0f;
        for (int k = 0; k < LOUD_AHEAD; k++)
            low = fminf(low, l->need[k]);
        l->cur += (1.0f - l->cur) * RELEASE;
        if (l->cur > low)
            l->cur = low;
        l->sum += (double)l->cur - l->env[p];
        l->env[p] = l->cur;
        float g = (float)(l->sum / LOUD_AHEAD);
        for (int c = 0; c < 2; c++)
            buf[i * 2 + c] = (int16_t)lrintf(fmaxf(-32767.0f, fminf(32767.0f, l->late[old][c] * g)));
        l->pos = old;
    }
}

/* a sine through the boost: level change in dB, highest sample, what is not the sine in % */
static void sine(double level, double freq, float boost, double *db, int *top, double *dist)
{
    static int16_t buf[96000 * 2];
    const int n = 96000;
    loud_t l;
    loud_reset(&l);
    for (int i = 0; i < n; i++)
        buf[i * 2] = buf[i * 2 + 1] = (int16_t)lrint(level * 32767.0 * sin(2.0 * M_PI * freq * i / 48000.0));
    for (int i = 0; i < n; i += 1000) /* in pieces, as the player does it */
        loud_process(&l, buf + i * 2, 1000, boost);
    double s = 0, c = 0, all = 0;
    *top = 0;
    for (int i = 0; i < n; i++) {
        int v = buf[i * 2] < 0 ? -buf[i * 2] : buf[i * 2];
        if (v > *top)
            *top = v;
    }
    for (int i = n / 2; i < n; i++) { /* the second second */
        double w = 2.0 * M_PI * freq * i / 48000.0, v = buf[i * 2];
        s += v * sin(w);
        c += v * cos(w);
        all += v * v;
    }
    double amp = 2.0 * sqrt(s * s + c * c) / (n / 2), tone = amp * amp / 2.0 * (n / 2);
    *db = 20.0 * log10(amp / (level * 32767.0));
    *dist = 100.0 * sqrt(fmax(0.0, all - tone) / all);
}

int loud_selftest(void)
{
    static const struct {
        double level, freq, lo, hi, dist;
    } t[] = { { 0.1, 1000, 3.9, 4.1, 0.1 }, { 0.5, 1000, 3.9, 4.1, 0.1 }, { 1.0, 1000, -0.4, 0.1, 1.0 },
              { 1.0, 150, -0.4, 0.4, 3.0 }, { 0.8, 5000, 1.5, 1.9, 1.0 } };
    int fails = 0;
    printf("Loudspeaker boost self-test (+4 dB)\n");
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        double db, dist;
        int top;
        sine(t[i].level, t[i].freq, 1.585f, &db, &top, &dist);
        int ok = db >= t[i].lo && db <= t[i].hi && top <= 32050 && dist <= t[i].dist;
        fails += !ok;
        printf("  %s sine %3.0f %% at %4.0f Hz: %+5.2f dB, highest sample %5d, distortion %.2f %%\n", ok ? "OK  " : "FAIL",
               t[i].level * 100, t[i].freq, db, top, dist);
    }
    printf("%s\n", fails ? "LOUDSPEAKER SELF-TEST FAILED" : "loudspeaker self-test passed");
    return fails != 0;
}
