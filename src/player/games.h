/* games.h - Retro Games: the game list, the downloader and the Game Boy /
 * Game Boy Color emulator.
 *
 * Games come from two places on the mounted storage:
 *   <drive>/Games/Homebrew Hub/catalog.tsv   the library gamesync.py
 *                                            downloaded (one folder a game)
 *   <drive>/Games, <drive>/ROMs              the user's own .gb/.gbc files, and
 *                                            Dreamcast discs (.chd/.gdi/.cdi/.cue)
 * Nothing needs a network once they are there.
 *
 * The emulator (Peanut-GB, peanut_gb.h) runs in its own thread at the Game
 * Boy's 59.73 frames a second; its sound goes to the player's output through
 * audio_play_push()/audio_push(). Battery saves and the "continue" state of
 * the most recent games live in <data>/games. */
#ifndef TM_GAMES_H
#define TM_GAMES_H

#include <stddef.h>
#include <stdint.h>

/* platform: Game Boy, Game Boy Color, built into the player (Cab Rush),
 * Dreamcast / NAOMI (runs in Flycast, dc.h; listed only where it is installed) */
enum { GP_GB, GP_GBC, GP_NATIVE, GP_DC };
enum { GK_GAME, GK_DEMO, GK_OTHER }; /* kind: game, demo, tool/music */

typedef struct {
    char *id;    /* catalogue slug, or "file:<file name>" for the user's own files */
    char *title, *dev, *date, *tags;
    char *rom;   /* absolute path */
    char *img;   /* screenshot, NULL = none */
    int platform, kind, own;
    int64_t played; /* last started (Unix time), 0 = never */
} game_t;

typedef struct {
    game_t *v;
    int n;
    unsigned gen; /* changes whenever the list does */
} games_list_t;

extern games_list_t GL; /* main thread only */

typedef struct {
    int running;            /* the downloader runs */
    int done, total, ok, failed;
    int finished;           /* last run: 1 completed, -1 failed, 0 none */
    char msg[200];          /* status line, or why it failed */
    char dest[600];
    unsigned gen;
} gsync_t;

enum { GE_SYNC = 1, GE_FRAME = 2, GE_STOPPED = 4 }; /* games_take_events() */

/* Game Boy buttons (game_set_buttons) */
enum {
    GB_A = 0x01, GB_B = 0x02, GB_SELECT = 0x04, GB_START = 0x08,
    GB_RIGHT = 0x10, GB_LEFT = 0x20, GB_UP = 0x40, GB_DOWN = 0x80,
};

#define GAME_W 160
#define GAME_H 144

void games_init(const char *data_dir);
void games_shutdown(void);
int games_event_fd(void);
unsigned games_take_events(void);

/* Re-reads the catalogues and the user's own files on the mounted drives.
 * The built-in game (GP_NATIVE) is always first in the list. */
void games_rescan(void);
/* games from the library and the user's files, the built-in one not counted */
int games_library_count(void);
/* the display, for the built-in game's picture size (before game_start) */
void games_set_screen(int w, int h);
/* Remembers that a game was started (Recent). */
void games_mark_played(int idx);

/* downloader (gamesync.py) */
int games_sync_dest(char *out, size_t n); /* where it would write; 0 = no drive */
int games_sync_start(char *err, size_t n);
void games_sync_stop(void);
void games_sync_status(gsync_t *st);

/* emulator */
int game_start(const game_t *g, char *err, size_t n); /* continues a saved state when there is one */
void game_stop(void);  /* keeps the battery save and the state to continue from */
int game_active(void);
const char *game_title(void);
int game_is_color(void); /* the game uses Game Boy Color mode */
int game_is_native(void); /* the built-in game runs, not the emulator */
/* the picture's size; k = how many times larger it is drawn (0: as large as fits) */
void game_frame_size(int *w, int *h, int *k);
void game_pause(int on);
int game_paused(void);
void game_set_buttons(unsigned mask); /* GB_* held down */
void game_restart(void);
/* copies the newest picture (game_frame_size() pixels, 0xFFRRGGBB); 1 = new since the last call */
int game_take_frame(uint32_t *dst);
/* why the emulator stopped by itself ("" = it did not) */
const char *game_error(void);

/* --game-test: runs a ROM without a screen, prints a hash of the picture,
 * writes it to ppm (unless NULL). 0 = it ran. */
int game_selftest(const char *rom, int frames, const char *ppm);

#endif
