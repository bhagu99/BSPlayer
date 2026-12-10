/* gbapu.h - Game Boy sound (APU) for the retro games emulator.
 *
 * Adapted from minigb_apu (https://github.com/deltabeard/Peanut-GB, branch
 * "cgb", examples/sdl2/minigb_apu), MIT licence, see gbapu.c:
 *   - functions renamed gbapu_* (the player has its own audio_*),
 *   - all state in one struct so a save state can store it,
 *   - 48 kHz output (the rate the player's outputs take without resampling). */
#ifndef TM_GBAPU_H
#define TM_GBAPU_H

#include <stddef.h>
#include <stdint.h>

#define GBAPU_RATE 48000
#define GBAPU_CLOCK 4194304.0
#define GBAPU_FRAME_CYCLES 70224.0
#define GBAPU_FPS (GBAPU_CLOCK / GBAPU_FRAME_CYCLES)
/* stereo frames produced per emulated video frame */
#define GBAPU_FRAMES ((unsigned)(GBAPU_RATE / GBAPU_FPS))

void gbapu_init(void);
uint8_t gbapu_read(uint16_t addr);           /* 0xFF10..0xFF3F */
void gbapu_write(uint16_t addr, uint8_t val); /* 0xFF10..0xFF3F */
/* GBAPU_FRAMES interleaved S16 stereo frames (out holds 2 * GBAPU_FRAMES) */
void gbapu_render(int16_t *out);

/* save states */
size_t gbapu_state_size(void);
const void *gbapu_state(void);
void gbapu_set_state(const void *p);

#endif
