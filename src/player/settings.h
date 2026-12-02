/* settings.h - persistent player preferences (small key=value file) */
#ifndef TM_SETTINGS_H
#define TM_SETTINGS_H

enum { REPEAT_OFF = 0, REPEAT_ALL = 1, REPEAT_ONE = 2 };

typedef struct {
    int volume;      /* 0..100 */
    int muted;
    int shuffle;
    int repeat;      /* REPEAT_* */
    int arrow_nav;   /* 0: Up/Down = volume (default), 1: Up/Down move list selection */
    char output[64]; /* audio output id: "analog", "hdmi", "card:<id>", "default" */
    char resume_path[4096];
    double resume_pos;
    int resume_playing;
    int queue_index;
} settings_t;

void settings_defaults(settings_t *s);
int settings_load(settings_t *s, const char *file);
int settings_save(const settings_t *s, const char *file);

#endif
