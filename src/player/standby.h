/* standby.h - a phone that sleeps while nobody uses it (kernels with Android's wake locks) */
#ifndef TM_STANDBY_H
#define TM_STANDBY_H
#include <stdint.h>

void standby_init(void); /* without it all others do nothing */
/* the screen goes on: the phone is awake and its display can be drawn on when this returns */
void standby_wake(void);
/* called before every wait. dark: the screen is off for a while, not only at the ear; busy: music, a call, ... */
int standby_tick(int dark, int busy); /* ms until it wants to be called again, at most 60000 */
void standby_stay(int ms); /* something has happened: awake for so long at least */

#endif
