/* videopos.c - where each video was stopped.
 *
 * One line per video, most recent first: "<seconds>\t<duration>\t<path>".
 * At most VPOS_MAX entries (about 40 KB); the file is rewritten atomically. */
#include "videopos.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *path;
    double pos, dur;
} vpos_t;

static vpos_t E[VPOS_MAX];
static int n;
static char *file;
static unsigned serial;

static int find(const char *path)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(E[i].path, path))
            return i;
    return -1;
}

static void take(int i) /* removes entry i (path freed) */
{
    free(E[i].path);
    memmove(&E[i], &E[i + 1], (size_t)(n - i - 1) * sizeof E[0]);
    n--;
}

void vpos_load(const char *f)
{
    free(file);
    file = xstrdup(f);
    while (n)
        take(n - 1);
    FILE *fp = fopen(f, "r");
    if (!fp)
        return;
    char line[4300];
    while (n < VPOS_MAX && fgets(line, sizeof line, fp)) {
        line[strcspn(line, "\r\n")] = 0;
        char *t1 = strchr(line, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t2 || !t2[1])
            continue;
        *t1 = *t2 = 0;
        if (find(t2 + 1) >= 0)
            continue;
        E[n].pos = atof(line);
        E[n].dur = atof(t1 + 1);
        E[n].path = xstrdup(t2 + 1);
        n++;
    }
    fclose(fp);
    serial++;
}

int vpos_save(void)
{
    if (!file)
        return -1;
    strbuf_t sb = { 0 };
    for (int i = 0; i < n; i++)
        sb_printf(&sb, "%.1f\t%.1f\t%s\n", E[i].pos, E[i].dur, E[i].path);
    int r = write_file_atomic(file, sb.data ? sb.data : "", sb.len);
    sb_free(&sb);
    return r;
}

double vpos_get(const char *path, double *dur)
{
    int i = find(path);
    if (dur)
        *dur = i >= 0 ? E[i].dur : 0;
    return i >= 0 ? E[i].pos : -1;
}

void vpos_set(const char *path, double pos, double dur)
{
    int i = find(path);
    if (i >= 0)
        take(i);
    if (n == VPOS_MAX)
        take(n - 1); /* forget the oldest */
    memmove(&E[1], &E[0], (size_t)n * sizeof E[0]);
    E[0].path = xstrdup(path);
    E[0].pos = pos;
    E[0].dur = dur;
    n++;
    serial++;
}

void vpos_remove(const char *path)
{
    int i = find(path);
    if (i >= 0) {
        take(i);
        serial++;
    }
}

unsigned vpos_serial(void)
{
    return serial;
}

int vpos_count(void)
{
    return n;
}

const char *vpos_path(int i)
{
    return i >= 0 && i < n ? E[i].path : NULL;
}
