/* taxi.h - Cab Rush: the built-in arcade taxi game.
 *
 * An original game: drive a cab through a city, pick up the people waving at
 * the kerb, drop them where they want to go before their patience runs out,
 * and earn as much as you can before the clock stops. Quick rides add time.
 *
 * Everything is drawn by this file into its own picture (top-down, pixel
 * style), which the player shows scaled up like a retro game; the sound is
 * synthesised and pushed through audio_push(). The game runs in its own
 * thread at TAXI_FPS pictures a second. games.c starts and stops it like the
 * Game Boy emulator, with the same button bits (GB_*):
 *   Up / A = accelerate, Down / B = brake, then reverse; Left / Right = steer;
 *   Start = start a game; Select = horn. */
#ifndef TM_TAXI_H
#define TM_TAXI_H

#include <stddef.h>
#include <stdint.h>

#define TAXI_TITLE "Cab Rush"
#define TAXI_FPS 30

/* The picture size for a screen: the picture is drawn k times larger. */
void taxi_picture_size(int screen_w, int screen_h, int *w, int *h, int *k);

/* Starts the game thread. frame_cb runs in that thread after every picture.
 * data_dir: where the best score is kept ("" or NULL = nowhere). */
int taxi_start(int screen_w, int screen_h, const char *data_dir, void (*frame_cb)(void), char *err, size_t n);
void taxi_stop(void);
int taxi_active(void);
void taxi_pause(int on);
void taxi_set_buttons(unsigned mask); /* GB_* bits held */
void taxi_restart(void);              /* back to the title screen */
void taxi_size(int *w, int *h, int *k);
/* copies the newest picture (w x h, 0xFFRRGGBB); 1 = new since the last call */
int taxi_take_frame(uint32_t *dst);

/* A still of the game (the games list, Home): any size. */
void taxi_render_still(uint32_t *px, int w, int h);

/* --taxi-test: runs the game for some frames with scripted driving, prints a
 * summary, writes the last picture to ppm (NULL = none). 0 = it works. */
int taxi_selftest(const char *ppm);

#endif
