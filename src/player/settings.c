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
    s->eq_preset = 0; /* Flat */
    str_copy(s->theme, sizeof s->theme, "emerald-dark");
    str_copy(s->output, sizeof s->output, "analog");
    s->v_resume = VRESUME_ASK;
    s->v_next = 1;
    s->v_subs = 0;
    s->brightness = 100;
    s->screen_off = 60;
    s->ring_vol = 80;
    s->vibrate = 1;
    s->v_fit = 0;
    s->v_turn = 0;
    s->v_hw = 1;
    s->v_delay_ms = -1;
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
        else if (!strcmp(k, "theme"))
            str_copy(s->theme, sizeof s->theme, v);
        else if (!strcmp(k, "touch_orient"))
            s->touch_orient = CLAMP(atoi(v), 0, 7);
        else if (!strcmp(k, "video_resume"))
            s->v_resume = CLAMP(atoi(v), 0, 2);
        else if (!strcmp(k, "video_next"))
            s->v_next = atoi(v) != 0;
        else if (!strcmp(k, "video_subtitles"))
            s->v_subs = CLAMP(atoi(v), 0, 3);
        else if (!strcmp(k, "brightness"))
            s->brightness = CLAMP(atoi(v), 20, 100);
        else if (!strcmp(k, "light"))
            s->light = atoi(v) != 0;
        else if (!strcmp(k, "screen_off"))
            s->screen_off = CLAMP(atoi(v), 0, 3600);
        else if (!strcmp(k, "ring_vol"))
            s->ring_vol = CLAMP(atoi(v), 0, 100);
        else if (!strcmp(k, "vibrate"))
            s->vibrate = atoi(v) != 0;
        else if (!strcmp(k, "bt_on"))
            s->bt_on = atoi(v) != 0;
        else if (!strcmp(k, "data_on"))
            s->data_on = atoi(v) != 0;
        else if (!strcmp(k, "data_roam"))
            s->data_roam = atoi(v) != 0;
        else if (!strcmp(k, "airplane"))
            s->airplane = atoi(v) != 0;
        else if (!strcmp(k, "apn"))
            str_copy(s->apn, sizeof s->apn, v);
        else if (!strcmp(k, "android_once"))
            s->android_once = atoi(v) != 0;
        else if (!strcmp(k, "layout"))
            s->layout = CLAMP(atoi(v), 0, LAYOUT_COUNT - 1);
        else if (!strcmp(k, "video_fit"))
            s->v_fit = CLAMP(atoi(v), 0, 2);
        else if (!strcmp(k, "video_turn"))
            s->v_turn = CLAMP(atoi(v), 0, 270) / 90 * 90;
        else if (!strcmp(k, "video_hw"))
            s->v_hw = atoi(v) != 0;
        else if (!strcmp(k, "video_delay_ms"))
            s->v_delay_ms = CLAMP(atoi(v), -1, 500);
        else if (!strcmp(k, "youtube_quality"))
            s->yt_maxh = CLAMP(atoi(v), 0, 1080);
        else if (!strcmp(k, "youtube_audio_quality"))
            s->yt_aq = CLAMP(atoi(v), 0, 2);
        else if (!strcmp(k, "show_statistics"))
            s->stats = atoi(v) != 0;
        else if (!strcmp(k, "eq_on"))
            s->eq_on = atoi(v) != 0;
        else if (!strcmp(k, "eq_preset"))
            s->eq_preset = CLAMP(atoi(v), -1, eq_npresets - 1);
        else if (!strcmp(k, "eq_gains")) {
            const char *p = v;
            for (int b = 0; b < EQ_BANDS && *p; b++) {
                char *end;
                long g = strtol(p, &end, 10);
                if (end == p)
                    break;
                s->eq_gains[b] = (int)CLAMP(g, -EQ_MAX_DB, EQ_MAX_DB);
                p = *end == ',' ? end + 1 : end;
            }
        }
    }
    fclose(f);
    if (s->resume_pos < 0)
        s->resume_pos = 0;
    return 0;
}

int settings_save(const settings_t *s, const char *file)
{
    strbuf_t sb = { 0 };
    sb_printf(&sb, "# BSPlayer settings (rewritten automatically)\n");
    sb_printf(&sb, "volume=%d\nmuted=%d\nshuffle=%d\nrepeat=%d\narrow_nav=%d\n", s->volume,
              s->muted, s->shuffle, s->repeat, s->arrow_nav);
    sb_printf(&sb, "output=%s\ntheme=%s\ntouch_orient=%d\n", s->output, s->theme, s->touch_orient);
    sb_printf(&sb, "resume_path=%s\nresume_pos=%.1f\nresume_playing=%d\nqueue_index=%d\n",
              s->resume_path, s->resume_pos, s->resume_playing, s->queue_index);
    sb_printf(&sb, "video_resume=%d\nvideo_next=%d\nvideo_subtitles=%d\nvideo_fit=%d\nvideo_turn=%d\nvideo_hw=%d\n"
                   "video_delay_ms=%d\nyoutube_quality=%d\nyoutube_audio_quality=%d\nshow_statistics=%d\n",
              s->v_resume, s->v_next, s->v_subs, s->v_fit, s->v_turn, s->v_hw, s->v_delay_ms, s->yt_maxh,
              s->yt_aq, s->stats);
    sb_printf(&sb, "brightness=%d\nlayout=%d\n", s->brightness, s->layout);
    sb_printf(&sb, "light=%d\nscreen_off=%d\nring_vol=%d\nvibrate=%d\nandroid_once=%d\n", s->light, s->screen_off, s->ring_vol, s->vibrate,
              s->android_once);
    sb_printf(&sb, "bt_on=%d\ndata_on=%d\ndata_roam=%d\nairplane=%d\napn=%s\n", s->bt_on, s->data_on, s->data_roam, s->airplane, s->apn);
    sb_printf(&sb, "eq_on=%d\neq_preset=%d\neq_gains=", s->eq_on, s->eq_preset);
    for (int b = 0; b < EQ_BANDS; b++)
        sb_printf(&sb, b ? ",%d" : "%d", s->eq_gains[b]);
    sb_printf(&sb, "\n");
    int r = write_file_atomic(file, sb.data, sb.len);
    sb_free(&sb);
    return r;
}
