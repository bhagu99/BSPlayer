/* settings.c - persistent player preferences.
 *
 * The file is tiny and rewritten atomically (write temp, fsync, rename), so a
 * power cut leaves either the old or the new version on disk, never a mix. */
#include "settings.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void settings_defaults(settings_t *s)
{
    memset(s, 0, sizeof *s);
    s->volume = 70;
    s->repeat = REPEAT_ALL;
    s->queue_index = -1;
    str_copy(s->output, sizeof s->output, "analog");
}

int settings_load(settings_t *s, const char *file)
{
    FILE *f = fopen(file, "r");
    if (!f)
        return -1;
    char line[4300];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#')
            continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "volume"))
            s->volume = CLAMP(atoi(v), 0, 100);
        else if (!strcmp(k, "muted"))
            s->muted = atoi(v) != 0;
        else if (!strcmp(k, "shuffle"))
            s->shuffle = atoi(v) != 0;
        else if (!strcmp(k, "repeat"))
            s->repeat = CLAMP(atoi(v), 0, 2);
        else if (!strcmp(k, "arrow_nav"))
            s->arrow_nav = atoi(v) != 0;
        else if (!strcmp(k, "output"))
            str_copy(s->output, sizeof s->output, v);
        else if (!strcmp(k, "resume_path"))
            str_copy(s->resume_path, sizeof s->resume_path, v);
        else if (!strcmp(k, "resume_pos"))
            s->resume_pos = atof(v);
        else if (!strcmp(k, "resume_playing"))
            s->resume_playing = atoi(v) != 0;
        else if (!strcmp(k, "queue_index"))
            s->queue_index = atoi(v);
    }
    fclose(f);
    if (s->resume_pos < 0)
        s->resume_pos = 0;
    return 0;
}

int settings_save(const settings_t *s, const char *file)
{
    strbuf_t sb = { 0 };
    sb_printf(&sb, "# TinyMusic settings (rewritten automatically)\n");
    sb_printf(&sb, "volume=%d\nmuted=%d\nshuffle=%d\nrepeat=%d\narrow_nav=%d\n", s->volume,
              s->muted, s->shuffle, s->repeat, s->arrow_nav);
    sb_printf(&sb, "output=%s\n", s->output);
    sb_printf(&sb, "resume_path=%s\nresume_pos=%.1f\nresume_playing=%d\nqueue_index=%d\n",
              s->resume_path, s->resume_pos, s->resume_playing, s->queue_index);
    int r = write_file_atomic(file, sb.data, sb.len);
    sb_free(&sb);
    return r;
}
