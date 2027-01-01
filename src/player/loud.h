/* loud.h - makes small loudspeakers louder without clipping
 *
 * The sound is raised by a few dB; a limiter that looks one millisecond ahead
 * turns only the peaks down that would not fit. The highest level that reaches
 * the loudspeaker stays what it was: quiet parts and voices get louder. */
#ifndef TM_LOUD_H
#define TM_LOUD_H

#include <stddef.h>
#include <stdint.h>

#define LOUD_AHEAD 48 /* frames: 1 ms at 48 kHz, also the delay */

typedef struct {
    float late[LOUD_AHEAD][2]; /* the sound, waiting */
    float need[LOUD_AHEAD];    /* gain each of these frames needs to fit */
    float env[LOUD_AHEAD];     /* smoothed over as many frames */
    double sum;                /* of env */
    float cur;                 /* gain now: goes down at once, back up slowly */
    int pos, ready;
} loud_t;

void loud_reset(loud_t *l);
/* In place, interleaved stereo S16. boost: linear, >= 1 */
void loud_process(loud_t *l, int16_t *buf, size_t frames, float boost);
/* Measures gain, peaks and distortion; prints a report. 0 = pass. */
int loud_selftest(void);

#endif
