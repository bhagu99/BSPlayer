/* camera.h - the phone's two cameras, through the helper bsp-cam (Galaxy Grand Duos GT-I9082) */
#ifndef TM_CAMERA_H
#define TM_CAMERA_H

#include <stdint.h>

enum { CAM_OFF, CAM_STARTING, CAM_ON, CAM_FAILED };
typedef struct {
    int state;    /* CAM_ */
    int front;    /* the camera beside the screen */
    int flash;    /* 0 off, 1 automatic, 2 on */
    int turned;   /* the sensor's place in the phone, degrees */
    int w, h;     /* the picture as it stands upright in the phone, 0 = none yet */
    int shooting; /* a photo is being taken */
    int saved;    /* photos saved so far */
    char last[600]; /* the newest one */
    char err[120];
} camera_t;
extern camera_t CAM;

int cam_there(void);
void cam_open(int front);
void cam_close(void);
void cam_flash(int f);
void cam_focus(void);
/* takes a photo into the folder dir; side = how the phone is held, degrees clockwise. -1 = not now */
int cam_shoot(const char *dir, int side);
int cam_fd(void);
enum { CAM_PICTURE = 1, CAM_CHANGED = 2, CAM_SAVED = 4 };
int cam_take(void); /* what is new: CAM_ bits */
int cam_tick(void); /* a helper that does not answer */
/* the newest picture, upright, over the whole of a w x h box */
int cam_draw(uint32_t *dst, int stride, int w, int h);
int cam_side(void); /* how the phone is held, degrees clockwise: 0, 90, 180, 270 */
void cam_demo(int on); /* a made-up picture (render test) */

#endif
