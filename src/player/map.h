/* map.h - the map (OpenStreetMap) and the phone's satellite receiver, through the helper bsp-gps */
#ifndef TM_MAP_H
#define TM_MAP_H

#include <stdint.h>

#define MAP_ZMIN 2
#define MAP_ZMAX 18

/* ---- the map's squares. Main thread. */
void map_init(const char *dir); /* where they are kept, and the last place looked at */
typedef struct {
    double lat, lon; /* the middle of the screen */
    int z;
    int failed; /* squares could not be fetched: no Internet */
    int busy;   /* some are on their way */
    int offline; /* render test: nothing is fetched */
} map_t;
extern map_t MAP;
void map_save(void);
/* draws the map around MAP.lat/lon into a box; one square is ts pixels wide */
void map_draw(uint32_t *dst, int stride, int w, int h, int ts, uint32_t empty);
/* where a place is in that box, pixels from its middle */
void map_xy(double lat, double lon, int ts, double *x, double *y);
void map_pan(double dx, double dy, int ts); /* pixels: the middle moves there */
void map_zoom(int d, double dx, double dy, int ts); /* around a point dx, dy from the middle */
double map_metre(int ts); /* pixels for one metre in the middle */
int map_fd(void);
int map_take(void); /* 1 = new squares */
int map_selftest(void);
int map_put_tile(int z, int x, int y, const uint32_t *px); /* render test: a made-up square of 256 pixels */

/* ---- where the phone is */
typedef struct {
    int on;   /* the receiver runs */
    int have; /* a position, maybe an old one */
    double lat, lon, alt;       /* metres; -1 = unknown, also below */
    float speed, bearing, acc;  /* m/s, degrees, metres */
    int64_t at;                 /* now_ms() of the newest position */
    int64_t since;              /* of the switching on */
    int seen, used, best;       /* satellites; the best signal, dB */
    int fails;
} gps_t;
extern gps_t GPS;
int gps_there(void);
void gps_on(int on);
int gps_fd(void);
int gps_take(void); /* 1 = something new */

#endif
