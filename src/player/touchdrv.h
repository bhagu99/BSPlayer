/* touchdrv.h - which kernel driver runs a USB touch controller, and trying others
 *
 * HDMI touch screens send touch over a separate USB cable. Linux picks a driver
 * for it (hid-multitouch, hid-generic, usbtouchscreen, ...); with some cheap
 * controllers the automatic choice reports nothing usable. The touch test in
 * Settings switches the driver of one controller at run time through sysfs:
 *
 *   hid-multitouch   /sys/bus/hid/drivers/hid-multitouch/new_id "3 VID PID CLASS"
 *   hid-generic      bind with hid.ignore_special_drivers=1 for that moment
 *   usbtouchscreen   unbind the interface from usbhid, new_id "VID PID" (eGalax protocol)
 *
 * A kept choice is saved in <data>/touch-drivers.txt and applied again whenever
 * the controller appears (boot, replug). TM_SYSFS=<dir> runs against a fake
 * sysfs tree (host tests); writes are then also printed.
 */
#ifndef TOUCHDRV_H
#define TOUCHDRV_H

#include <stddef.h>

enum { TD_AUTO, TD_MULTITOUCH, TD_MT_WIN8, TD_MT_EGALAX, TD_GENERIC, TD_USBTOUCH, TD_COUNT };

#define TD_MAX 8

typedef struct {
    char iface[32];  /* USB interface, e.g. 1-1.3:1.0 */
    char hid[40];    /* its HID device, e.g. 0003:0EEF:0005.0001 ("" while on usbtouchscreen) */
    unsigned vid, pid;
    char name[96];   /* manufacturer + product */
    char driver[32]; /* the driver it has now: hid-multitouch, hid-generic, usbtouchscreen, none, ... */
    char events[48]; /* its input nodes, e.g. "event3 event4" */
    int digitizer;   /* the HID report descriptor declares a touch screen / digitizer */
    int saved;       /* TD_* kept by the user (TD_AUTO: none) */
} tdev_t;

void touchdrv_init(const char *data_dir); /* NULL: choices are not saved */
int touchdrv_scan(tdev_t *out, int max);  /* touch controllers first */
/* switch now; keep=1 also saves the choice. Returns 0, or -1 with msg set */
int touchdrv_set(const tdev_t *d, int choice, int keep, char *msg, size_t n);
void touchdrv_keep(unsigned vid, unsigned pid, int choice); /* save only (TD_AUTO: forget) */
int touchdrv_choice_of_driver(const char *driver); /* the TD_* that gives this driver */
void touchdrv_tick(void);                          /* apply saved choices to controllers that (re)appeared */
const char *touchdrv_choice_name(int c);
const char *touchdrv_choice_help(int c);
int touchdrv_selftest(void); /* --touch-driver-test (with TM_SYSFS) */

#endif
