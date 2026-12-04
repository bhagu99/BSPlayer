/* videopos.h - where each video was stopped (the 200 most recent videos) */
#ifndef TM_VIDEOPOS_H
#define TM_VIDEOPOS_H

#define VPOS_MAX 200

void vpos_load(const char *file);
int vpos_save(void); /* writes the file given to vpos_load (atomically) */
/* position in seconds, -1 = none; *dur (optional) = duration when saved */
double vpos_get(const char *path, double *dur);
void vpos_set(const char *path, double pos, double dur); /* most recent first */
void vpos_remove(const char *path);
unsigned vpos_serial(void); /* changes with every set/remove */
int vpos_count(void);
const char *vpos_path(int i); /* i-th most recent, NULL past the end */

#endif
