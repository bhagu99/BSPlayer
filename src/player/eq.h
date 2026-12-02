/* eq.h - 10-band graphic equalizer (peaking biquads, RBJ cookbook) */
#ifndef TM_EQ_H
#define TM_EQ_H

#include <stddef.h>
#include <stdint.h>

#define EQ_BANDS  10
#define EQ_MAX_DB 12

extern const int eq_freqs[EQ_BANDS];
extern const char *const eq_labels[EQ_BANDS];

typedef struct {
    const char *name;
    signed char g[EQ_BANDS]; /* dB */
} eq_preset_t;

extern const eq_preset_t eq_presets[];
extern const int eq_npresets;

typedef struct {
    double b0, b1, b2, a1, a2; /* normalised coefficients */
    double z1[2], z2[2];       /* transposed direct form II state, per channel */
    int active;
} eq_biquad_t;

typedef struct {
    eq_biquad_t bq[EQ_BANDS];
    float pre;  /* linear preamp that prevents clipping */
    int rate;
    int any;    /* at least one band != 0 dB */
} eq_state_t;

/* Recomputes coefficients; keeps filter state unless the rate changed. */
void eq_design(eq_state_t *e, const int *gains_db, int rate);
void eq_reset(eq_state_t *e);
/* In-place on interleaved stereo S16; `gain` is the linear volume. */
void eq_process(eq_state_t *e, int16_t *buf, size_t frames, float gain);

/* Index of the preset whose gains equal `g`, or -1 (custom). */
int eq_match_preset(const int *g);

/* Measures the real response of every band; prints a report. 0 = pass. */
int eq_selftest(void);

#endif
