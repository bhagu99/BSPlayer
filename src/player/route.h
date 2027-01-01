/* route.h - places by name, and the way there: search, route and guidance for the map */
#ifndef TM_ROUTE_H
#define TM_ROUTE_H

#include <stdint.h>

/* Both are free services for everybody, asked only when the user searches or wants a route:
 * photon.komoot.io gets the words and about where the map is, routing.openstreetmap.de (FOSSGIS) both ends. */
enum { ROUTE_CAR, ROUTE_BIKE, ROUTE_FOOT, ROUTE_WAYS };
enum { TURN_NONE, TURN_STRAIGHT, TURN_SLIGHT_LEFT, TURN_LEFT, TURN_SHARP_LEFT, TURN_SLIGHT_RIGHT, TURN_RIGHT, TURN_SHARP_RIGHT,
       TURN_BACK, TURN_ROUND, TURN_ARRIVE };

typedef struct {
    char name[96], where[128];
    double lat, lon;
} spot_t;
typedef struct {
    int kind, exit;  /* TURN_; exit of a roundabout, 0 = not known */
    float at, t;     /* metres and seconds from the start of the route */
    char road[96];   /* the one it leads to */
} turn_t;

typedef struct {
    /* search */
    int searching, search_failed, asked; /* asked: there is an answer to the last search */
    spot_t *found;
    int nfound, found_gen; /* found_gen: another list */
    /* route */
    int routing, route_failed; /* route_failed: 1 no answer, 2 there is no way */
    int way;                   /* ROUTE_ of this route */
    int n;                     /* points of the line, 0 = no route */
    float *pt;                 /* x, y: 0..1 over the whole world, as float pairs around ox, oy */
    double ox, oy;
    float *at;                 /* metres from the start at each point */
    turn_t *turn;
    int nturn;
    float len, secs;
    float start, gap;          /* metres to the first road, and from the end of the last one to the place */
    spot_t dest;
    /* guidance */
    int go, arrived;
    float done, off;           /* metres along the route, and beside it */
    int next;                  /* index of the next turn */
    int lost;                  /* positions in a row away from it */
    int fix;                   /* there was one on this route */
    int offline;               /* tests: nobody is asked */
} route_t;
extern route_t RT;

void route_search(const char *words, double lat, double lon);
void route_find(const spot_t *to, double lat, double lon, int way);
void route_clear(void); /* no route, no answers on their way */
int route_fd(void);
int route_take(void);   /* 1 = an answer has come */
/* a position during guidance: where on the route it is. 1 = the next turn has changed */
int route_follow(double lat, double lon, double acc);
float route_left(float *secs); /* metres to the end, and the time it takes */
/* "Turn left" and the like */
const char *turn_words(const turn_t *t, char *b, int n);
void route_demo(void); /* render test: made-up places and a route */
int route_selftest(void);

#endif
