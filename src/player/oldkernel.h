/* oldkernel.h - names that kernel headers older than 4.x do not have.
 *
 * One board (ubislate7dcstar) is built against Linux 3.4 headers, because it
 * runs its vendor's 3.4 kernel. The display code for DRM/KMS and the game pad
 * code are the same there, they only never find such a device. With the newer
 * headers of the other boards nothing in this file takes effect. */
#ifndef TM_OLDKERNEL_H
#define TM_OLDKERNEL_H

#include <linux/input.h>
#include <linux/types.h>

/* <linux/input.h>, 3.11 */
#ifndef BTN_SOUTH
#define BTN_SOUTH 0x130
#define BTN_EAST 0x131
#define BTN_NORTH 0x133
#define BTN_WEST 0x134
#endif

/* An input event exactly as the kernel hands it out: two longs of time, then
 * type, code and value. struct input_event of old headers has a struct timeval
 * there, which on 32-bit ARM with musl is larger than the kernel's. */
typedef struct {
    unsigned long sec, usec;
    __u16 type, code;
    __s32 value;
} raw_event_t;

#endif
