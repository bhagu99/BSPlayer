/* dc.h - Dreamcast and NAOMI games through Flycast (Orange Pi 5 Plus image).
 *
 * Flycast is a separate program. The player hands it the display (DRM
 * master), the input devices (no grab) and the sound card, waits for it to
 * end, then takes everything back. The game file comes from the user's own
 * drive; nothing from Sega is in the image. */
#ifndef TM_DC_H
#define TM_DC_H

#include <stddef.h>

/* the Flycast program (TM_FLYCAST overrides it; tests point it at a script) */
const char *dc_program(void);
int dc_available(void); /* Flycast is installed */

/* 0 = not a game file, DC_DISC = disc image (chd/gdi/cdi/cue), DC_ARCADE = a
 * NAOMI / Atomiswave ROM set (zip/7z in a folder called naomi, arcade, ...) */
enum { DC_DISC = 1, DC_ARCADE = 2 };
int dc_file_kind(const char *path);

/* Starts Flycast on a game. data_dir: the player's data directory (Flycast's
 * settings, VMU files and save states go under <data>/games/dreamcast).
 * pcm: the ALSA device the player uses ("" = let Flycast choose). card: the
 * DRM card index of the display. 0 = it runs; -1 = err says why. */
int dc_launch(const char *file, const char *data_dir, const char *pcm, int card, char *err, size_t n);
int dc_running(void);
int dc_fd(void); /* poll this (-1 = nothing runs): Flycast's output, EOF = it ended */
/* reads the output; 1 = Flycast ended (status and the last line via dc_result) */
int dc_poll(void);
void dc_stop(void);     /* asks it to end (SIGTERM, then SIGKILL after 2 s) */
void dc_shutdown(void); /* the player exits: end it and wait a moment */
/* after dc_poll() returned 1: the exit code (or 128 + signal) and the last
 * line it printed ("" = none) */
int dc_result(const char **last_line);

#endif
