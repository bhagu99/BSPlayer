/* eq.c - 10-band graphic equalizer.
 *
 * One peaking biquad per octave band (Q = 1.41), designed with the RBJ Audio
 * EQ Cookbook formulas and run in transposed direct form II. Bands at
 * 0 dB are skipped, and the whole stage is bypassed when every band is flat,
 * so the equalizer costs nothing when unused. Double precision keeps the
 * low bands (poles very close to the unit circle) free of rounding noise. A preamp equal to the largest
 * boost keeps the output from clipping. Cost when active: about 10 biquads x
 * 2 channels x 48 kHz, roughly 1-2 % of one Cortex-A53 core. */
#include "eq.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

const int eq_freqs[EQ_BANDS] = { 31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
const char *const eq_labels[EQ_BANDS] = { "31", "62", "125", "250", "500",
                                          "1k", "2k", "4k", "8k", "16k" };

const eq_preset_t eq_presets[] = {
    { "Flat",       { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
    { "Bass boost", { 7, 6, 5, 3, 1, 0, 0, 0, 0, 0 } },
    { "Treble",     { 0, 0, 0, 0, 0, 1, 3, 5, 6, 7 } },
    { "Vocal",      { -2, -2, -1, 1, 3, 4, 4, 3, 1, 0 } },
    { "Rock",       { 5, 4, 3, 1, -1, -1, 1, 3, 4, 5 } },
    { "Pop",        { -1, 1, 3, 4, 3, 1, -1, -1, 1, 2 } },
    { "Jazz",       { 3, 2, 1, 2, -1, -1, 0, 1, 2, 3 } },
    { "Classical",  { 3, 2, 1, 0, 0, 0, -1, 1, 2, 3 } },
    { "Electronic", { 6, 5, 2, 0, -2, 1, 0, 2, 4, 5 } },
    { "Loudness",   { 6, 4, 2, 0, -1, -1, 0, 2, 4, 5 } },
};
const int eq_npresets = (int)(sizeof eq_presets / sizeof eq_presets[0]);

#define EQ_Q 1.41f

void eq_reset(eq_state_t *e)
{
    for (int b = 0; b < EQ_BANDS; b++)
        for (int c = 0; c < 2; c++)
            e->bq[b].z1[c] = e->bq[b].z2[c] = 0;
}

void eq_design(eq_state_t *e, const int *g, int rate)
{
    if (rate != e->rate) {
        eq_reset(e);
        e->rate = rate;
    }
    int maxboost = 0;
    e->any = 0;
    for (int b = 0; b < EQ_BANDS; b++) {
        eq_biquad_t *q = &e->bq[b];
        int db = g[b] < -EQ_MAX_DB ? -EQ_MAX_DB : g[b] > EQ_MAX_DB ? EQ_MAX_DB : g[b];
        q->active = db != 0 && rate > 0 && eq_freqs[b] < 0.45 * rate;
        if (!q->active) {
            q->z1[0] = q->z1[1] = q->z2[0] = q->z2[1] = 0;
            continue;
        }
        if (db > maxboost)
            maxboost = db;
        e->any = 1;
        double A = pow(10.0, db / 40.0);
        double w0 = 2.0 * M_PI * eq_freqs[b] / rate;
        double alpha = sin(w0) / (2.0 * EQ_Q);
        double cw = cos(w0);
        double a0 = 1.0 + alpha / A;
        q->b0 = ((1.0 + alpha * A) / a0);
        q->b1 = ((-2.0 * cw) / a0);
        q->b2 = ((1.0 - alpha * A) / a0);
        q->a1 = ((-2.0 * cw) / a0);
        q->a2 = ((1.0 - alpha / A) / a0);
    }
    e->pre = (float)pow(10.0, -maxboost / 20.0);
}

void eq_process(eq_state_t *e, int16_t *buf, size_t frames, float gain)
{
    const double in_scale = 1.0 / 32768.0;
    const double out_scale = 32767.0 * gain * e->pre;
    const double anti_denormal = 1e-20;
    for (size_t i = 0; i < frames; i++) {
        for (int c = 0; c < 2; c++) {
            double x = buf[i * 2 + c] * in_scale + anti_denormal;
            for (int b = 0; b < EQ_BANDS; b++) {
                eq_biquad_t *q = &e->bq[b];
                if (!q->active)
                    continue;
                double y = q->b0 * x + q->z1[c];
                q->z1[c] = q->b1 * x - q->a1 * y + q->z2[c];
                q->z2[c] = q->b2 * x - q->a2 * y;
                x = y;
            }
            double v = x * out_scale;
            if (v > 32767.0)
                v = 32767.0;
            else if (v < -32768.0)
                v = -32768.0;
            buf[i * 2 + c] = (int16_t)lrint(v);
        }
    }
}

int eq_match_preset(const int *g)
{
    for (int p = 0; p < eq_npresets; p++) {
        int same = 1;
        for (int b = 0; b < EQ_BANDS; b++)
            if (eq_presets[p].g[b] != g[b])
                same = 0;
        if (same)
            return p;
    }
    return -1;
}

/* RMS level change (dB) of a sine at `freq` through the given EQ, preamp excluded */
static double measure(const int *g, int rate, double freq)
{
    static int16_t buf[48000 * 2];
    eq_state_t e;
    memset(&e, 0, sizeof e);
    eq_design(&e, g, rate);
    e.pre = 1.0f;
    int n = rate; /* one second */
    for (int i = 0; i < n; i++) {
        int16_t s = (int16_t)lrint(4096.0 * sin(2.0 * M_PI * freq * i / rate));
        buf[i * 2] = buf[i * 2 + 1] = s;
    }
    double in = 0, out = 0;
    for (int i = n / 4; i < n; i++)
        in += (double)buf[i * 2] * buf[i * 2];
    if (e.any)
        eq_process(&e, buf, (size_t)n, 1.0f);
    for (int i = n / 4; i < n; i++)
        out += (double)buf[i * 2] * buf[i * 2];
    return 10.0 * log10(out / in);
}

int eq_selftest(void)
{
    int fails = 0;
    const int rates[2] = { 44100, 48000 };
    printf("Equalizer self-test (sine through each band, preamp excluded)\n");
    for (int r = 0; r < 2; r++) {
        int rate = rates[r];
        for (int b = 0; b < EQ_BANDS; b++) {
            int g[EQ_BANDS] = { 0 };
            g[b] = 6;
            double boost = measure(g, rate, eq_freqs[b]);
            g[b] = -6;
            double cut = measure(g, rate, eq_freqs[b]);
            /* two octaves away the band should have little effect */
            double far = eq_freqs[b] * (b < EQ_BANDS / 2 ? 4.0 : 0.25);
            g[b] = 6;
            double off = measure(g, rate, far);
            int ok = fabs(boost - 6) < 0.6 && fabs(cut + 6) < 0.6 && fabs(off) < 1.5;
            fails += !ok;
            printf("  %s %5d Hz @ %d: +6 dB -> %+5.2f, -6 dB -> %+5.2f, at %5.0f Hz -> %+5.2f\n",
                   ok ? "OK  " : "FAIL", eq_freqs[b], rate, boost, cut, far, off);
        }
    }
    int flat[EQ_BANDS] = { 0 };
    double f = measure(flat, 48000, 1000);
    int ok = fabs(f) < 0.01;
    fails += !ok;
    printf("  %s flat response at 1 kHz: %+0.3f dB\n", ok ? "OK  " : "FAIL", f);
    printf("%s\n", fails ? "EQUALIZER SELF-TEST FAILED" : "equalizer self-test passed");
    return fails ? 1 : 0;
}
