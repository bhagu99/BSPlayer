/* droid_music.h - the music player of the Android layout: a dark violet look of
 * its own with glass buttons and a violet to blue accent, whatever theme the
 * other screens have. A part of droid_ui.h, which includes it once. What its
 * buttons do is in droid_logic.h. */

/* ---------------- colours ---------------- */

static const struct pal MP = {
    .prim = 0xFF9D7BFFu, .onprim = 0xFFFFFFFFu, .pcont = 0xFF35225Cu, .onpcont = 0xFFFFFFFFu, .scont = 0xFF3A2A63u,
    .onscont = 0xFFFFFFFFu, .tcont = 0xFF2A3E73u, .ontcont = 0xFFFFFFFFu, .low = 0xFF17141Du, .cont = 0xFF1E1A26u,
    .high = 0xFF2A2534u, .highest = 0xFF37313Fu, .text = 0xFFFFFFFFu, .dim = 0xFFA09EA8u, .outline = 0xFF7D7988u,
    .line = 0xFF3A3544u, .err = 0xFFFF8A80u, .onerr = 0xFF3A0A08u, .econt = 0xFF5A1F1Cu, .onecont = 0xFFFFDAD6u, .key = -1,
};
#define MU_A 0xFF8A5BF5u /* the accent runs from the one to the other */
#define MU_B 0xFF4A7CF7u
#define MU_GLASS 0x1AFFFFFFu
#define MU_EDGE 0x26FFFFFFu

static int mu_view(int v)
{
    return v == V_NOW || v == V_LIBRARY || v == V_QUEUE || v == V_PLAYLISTS || v == V_YTMUSIC;
}

/* ---------------- shapes ---------------- */

static inline void mu_px(uint32_t *d, uint32_t c, unsigned a)
{
    a = a * (c >> 24) / 255;
    if (!a)
        return;
    unsigned k = a + (a >> 7), n = 256 - k;
    uint32_t o = *d;
    *d = 0xFF000000u | ((((c & 0xFF00FF) * k + (o & 0xFF00FF) * n) >> 8) & 0xFF00FF) | ((((c & 0xFF00) * k + (o & 0xFF00) * n) >> 8) & 0xFF00);
}

/* how much of pixel (i, j) a w x h box with round corners covers, 0..255 */
static inline unsigned mu_cov(int i, int j, int w, int h, float r)
{
    float x = (float)i + 0.5f, y = (float)j + 0.5f;
    float dx = MAX(r - x, x - ((float)w - r)), dy = MAX(r - y, y - ((float)h - r));
    if (dx <= 0 || dy <= 0)
        return 255;
    float d = r - sqrtf(dx * dx + dy * dy) + 0.5f;
    return d >= 1 ? 255 : d <= 0 ? 0 : (unsigned)(d * 255);
}

static uint32_t mu_mix(uint32_t a, uint32_t b, int t) /* 0..256, with the alpha */
{
    uint32_t o = 0;
    for (int k = 0; k < 32; k += 8)
        o |= (uint32_t)(((int)(a >> k & 255) * (256 - t) + (int)(b >> k & 255) * t) >> 8) << k;
    return o;
}

/* a box with round corners, from colour a at the left to b at the right; edge = the width of an outline, 0 = filled */
static void mu_box(surface_t *s, int x, int y, int w, int h, float r, uint32_t a, uint32_t b, int edge)
{
    if (w <= 0 || h <= 0)
        return;
    r = MIN(r, MIN(w, h) / 2.0f);
    int x0 = MAX(x, s->cx0), x1 = MIN(x + w, s->cx1), y0 = MAX(y, s->cy0), y1 = MIN(y + h, s->cy1);
    for (int i = x0; i < x1; i++) {
        uint32_t c = a == b ? a : mu_mix(a, b, (i - x) * 256 / w);
        uint32_t *p = s->px + (size_t)y0 * s->stride + i;
        for (int j = y0; j < y1; j++, p += s->stride) {
            unsigned v = mu_cov(i - x, j - y, w, h, r);
            if (edge && i - x >= edge && i - x < w - edge && j - y >= edge && j - y < h - edge)
                v -= MIN(v, mu_cov(i - x - edge, j - y - edge, w - 2 * edge, h - 2 * edge, r - (float)edge));
            mu_px(p, c, v);
        }
    }
}

static void mu_glass(surface_t *s, int x, int y, int w, int h, int r, int down)
{
    mu_box(s, x, y, w, h, (float)r, down ? 0x38FFFFFFu : MU_GLASS, down ? 0x38FFFFFFu : MU_GLASS, 0);
    mu_box(s, x, y, w, h, (float)r, MU_EDGE, 0x10FFFFFFu, MAX(1, S(1)));
}

static void mu_grad(surface_t *s, int x, int y, int w, int h, int r, int down)
{
    mu_box(s, x, y, w, h, (float)r, down ? 0xFFA986FFu : MU_A, down ? 0xFF719AFFu : MU_B, 0);
}

static void mu_pic(surface_t *s, const uint32_t *img, int x, int y, int w, int h, int r)
{
    int x0 = MAX(x, s->cx0), x1 = MIN(x + w, s->cx1), y0 = MAX(y, s->cy0), y1 = MIN(y + h, s->cy1);
    for (int j = y0; j < y1; j++) {
        uint32_t *p = s->px + (size_t)j * s->stride;
        const uint32_t *q = img + (size_t)(j - y) * w - x;
        int round = j - y < r || j - y >= h - r;
        for (int i = x0; i < x1; i++)
            if (round)
                mu_px(&p[i], q[i] | 0xFF000000u, mu_cov(i - x, j - y, w, h, (float)r));
            else
                p[i] = q[i] | 0xFF000000u;
    }
}

/* the ground of every page, from above to below */
static void mu_ground(surface_t *s, int player)
{
    for (int y = s->cy0; y < s->cy1; y++) {
        int t = player ? y * 256 / H : MIN(y * 256 / (H * 38 / 100), 256);
        uint32_t c = player ? mu_mix(0xFF4C177Fu, 0xFF27104Cu, t) : mu_mix(0xFF1F0A33u, 0xFF0E0D11u, t);
        draw_rect(s, 0, y, W, 1, c);
    }
}

/* a heart: its distance function */
static void mu_heart(surface_t *s, float cx, float cy, float sz, uint32_t c, int fill)
{
    float u = sz / 1.2f, line = MAX(1.6f, sz * 0.1f);
    for (int j = (int)(cy - sz); j <= (int)(cy + sz); j++)
        for (int i = (int)(cx - sz); i <= (int)(cx + sz); i++) {
            if (i < s->cx0 || i >= s->cx1 || j < s->cy0 || j >= s->cy1)
                continue;
            float x = fabsf((float)i + 0.5f - cx) / u, y = (cy + sz * 0.45f - (float)j - 0.5f) / u, d;
            if (x + y > 1)
                d = sqrtf((x - 0.25f) * (x - 0.25f) + (y - 0.75f) * (y - 0.75f)) - 0.35355f;
            else {
                float m = 0.5f * MAX(x + y, 0.0f), a = x * x + (y - 1) * (y - 1), b = (x - m) * (x - m) + (y - m) * (y - m);
                d = sqrtf(MIN(a, b)) * (x > y ? 1.0f : -1.0f);
            }
            d *= u;
            float v = fill ? 0.5f - d : 0.5f + line / 2 - fabsf(d + line / 2);
            mu_px(s->px + (size_t)j * s->stride + i, c, (unsigned)(CLAMP(v, 0.0f, 1.0f) * 255));
        }
}

/* a round glass button */
static void mu_ibtn(surface_t *s, int cx, int cy, int dp, uint32_t icon, uint32_t fg, int action, int arg)
{
    int d = S(dp), t = MAX(d, S(46));
    mu_glass(s, cx - d / 2, cy - d / 2, d, d, d / 2, pressed(action, arg));
    if (icon)
        ic(s, icon, (float)cx, (float)cy, dp * 54 / 100, fg, 1);
    hit_add(cx - t / 2, cy - t / 2, t, t, action, arg, HIT_CONTENT);
}

static int mu_chip_w(const char *t)
{
    return MIN(text_w(1, 13, t) + S(28), S(170));
}

static void mu_chip(surface_t *s, int x, int y, const char *t, int on, int action, int arg)
{
    int w = mu_chip_w(t), h = S(36);
    if (on)
        mu_grad(s, x, y, w, h, h / 2, pressed(action, arg));
    else
        mu_glass(s, x, y, w, h, h / 2, pressed(action, arg));
    text_center(s, 1, 13, x + w / 2, mid(y, h, 1, 13), on ? 0xFFFFFFFFu : 0xFFC9C6D2u, t, w - S(16));
    hit_add(x, y - S(4), w, h + S(8), action, arg, HIT_CONTENT);
}

/* the cover of a song or an album; without one a tile in a colour made of its name */
static void mu_cover(surface_t *s, const char *file, const char *name, int x, int y, int w, int h, int r)
{
    const uint32_t *img = thumb_file(file, w, h);
    if (img) {
        mu_pic(s, img, x, y, w, h, r);
        return;
    }
    static const uint32_t two[][2] = { { 0xFF7B4DD8u, 0xFF3D2A8Cu }, { 0xFF3F6FD8u, 0xFF23357Fu }, { 0xFFB5489Cu, 0xFF5A2370u },
                                       { 0xFF2F8FA8u, 0xFF1D3F70u }, { 0xFF8A4FF0u, 0xFF4A3BC0u }, { 0xFFC05A6Eu, 0xFF5E2A62u } };
    unsigned k = 7;
    for (const char *p = name ? name : ""; *p; p++)
        k = k * 31 + (unsigned char)*p;
    k %= ARRAY_LEN(two);
    mu_box(s, x, y, w, h, (float)r, two[k][0], two[k][1], 0);
    int m = MIN(w, h);
    font_icon(s, font_icons(1, m * 42 / 100), x + w / 2.0f, y + h / 2.0f, IC_MUSIC_NOTE, 0xB0FFFFFFu);
}

/* ---------------- what there is: albums, artists, the newest songs ---------------- */

typedef struct {
    const char *name, *artist;
    int n, dur, cover, first; /* cover, first: indexes into libv */
    long long mtime;
} mu_album_t;

static struct {
    unsigned gen;
    int libn, valid;
    mu_album_t *al; /* by name */
    int nal, cap;
    int *alof;      /* the album of each song */
    int *fresh;     /* the albums, newest first */
    const char *artist[12];
    int nartist, ncount[12];
    int *list, nlist; /* the songs of the open page, in its order */
} MU;

/* songs without an album go by their folder */
static const char *mu_key(const track_t *t, char *b, size_t n)
{
    if (t->album && t->album[0])
        return t->album;
    const char *e = strrchr(t->path, '/'), *p = e;
    while (p && p > t->path && p[-1] != '/')
        p--;
    snprintf(b, n, "%.*s", p ? (int)(e - p) : 0, p ? p : "");
    return b[0] ? b : "Music";
}

static int mu_cmp_name(const void *a, const void *b)
{
    return natcmp(((const mu_album_t *)a)->name, ((const mu_album_t *)b)->name);
}

static int mu_cmp_fresh(const void *a, const void *b)
{
    const mu_album_t *x = &MU.al[*(const int *)a], *y = &MU.al[*(const int *)b];
    return x->mtime != y->mtime ? (x->mtime < y->mtime ? 1 : -1) : *(const int *)a - *(const int *)b;
}

static int mu_cmp_song(const void *a, const void *b)
{
    const track_t *x = G.libv[*(const int *)a], *y = G.libv[*(const int *)b];
    return x->mtime != y->mtime ? (x->mtime < y->mtime ? 1 : -1) : *(const int *)a - *(const int *)b;
}

static void mu_build(void)
{
    unsigned g = G.libv_gen * 1000003u + L.meta_gen;
    if (MU.valid && MU.gen == g && MU.libn == G.libn)
        return;
    for (int i = 0; i < MU.nal; i++)
        free((char *)MU.al[i].name);
    MU.valid = 1, MU.gen = g, MU.libn = G.libn, MU.nal = 0, MU.nartist = 0;
    MU.alof = xrealloc(MU.alof, (size_t)(G.libn + 1) * sizeof(int));
    MU.list = xrealloc(MU.list, (size_t)(G.libn + 1) * sizeof(int));
    struct { const char *a; int n; } ar[256];
    int nar = 0;
    for (int i = 0; i < G.libn; i++) {
        const track_t *t = G.libv[i];
        char b[256];
        const char *k = mu_key(t, b, sizeof b);
        int a = MU.nal - 1; /* most often the one of the song before */
        while (a >= 0 && strcmp(MU.al[a].name, k))
            a--;
        if (a < 0) {
            if (MU.nal == MU.cap)
                MU.al = xrealloc(MU.al, (size_t)(MU.cap = MU.cap ? MU.cap * 2 : 64) * sizeof *MU.al);
            a = MU.nal++;
            MU.al[a] = (mu_album_t){ xstrdup(k), t->artist, 0, 0, -1, i, 0 };
        }
        mu_album_t *q = &MU.al[a];
        q->n++;
        q->dur += t->duration;
        q->mtime = MAX(q->mtime, t->mtime);
        if (!q->artist)
            q->artist = t->artist;
        else if (t->artist && strcmp(q->artist, t->artist))
            q->artist = "Various artists";
        if (q->cover < 0 && t->thumb)
            q->cover = i;
        if (t->artist && t->artist[0]) {
            int r = 0;
            while (r < nar && strcmp(ar[r].a, t->artist))
                r++;
            if (r == nar && nar < (int)ARRAY_LEN(ar))
                ar[nar].a = t->artist, ar[nar++].n = 0;
            if (r < nar)
                ar[r].n++;
        }
    }
    qsort(MU.al, (size_t)MU.nal, sizeof *MU.al, mu_cmp_name);
    for (int i = 0; i < G.libn; i++) { /* sorted by name now */
        char b[256];
        mu_album_t key = { .name = mu_key(G.libv[i], b, sizeof b) };
        const mu_album_t *q = bsearch(&key, MU.al, (size_t)MU.nal, sizeof *MU.al, mu_cmp_name);
        int a = q ? (int)(q - MU.al) : 0;
        if (q && strcmp(q->name, key.name)) /* names that sort alike */
            for (a = 0; a < MU.nal - 1 && strcmp(MU.al[a].name, key.name);)
                a++;
        MU.alof[i] = a;
    }
    MU.fresh = xrealloc(MU.fresh, (size_t)(MU.nal + 1) * sizeof(int));
    for (int i = 0; i < MU.nal; i++)
        MU.fresh[i] = i;
    qsort(MU.fresh, (size_t)MU.nal, sizeof(int), mu_cmp_fresh);
    while (MU.nartist < (int)ARRAY_LEN(MU.artist)) { /* the artists with the most songs */
        int b = -1;
        for (int r = 0; r < nar; r++)
            if (ar[r].n > 0 && (b < 0 || ar[r].n > ar[b].n))
                b = r;
        if (b < 0)
            break;
        MU.artist[MU.nartist++] = ar[b].a;
        ar[b].n = 0;
    }
}

static int mu_find(const char *path)
{
    for (int i = 0; i < G.libn; i++)
        if (!strcmp(G.libv[i]->path, path))
            return i;
    return -1;
}

static int mu_album_at(void) /* the open album, -1 = none (any more) */
{
    for (int a = 0; G.dr.mu_album[0] && a < MU.nal; a++)
        if (!strcmp(MU.al[a].name, G.dr.mu_album))
            return a;
    return -1;
}

#define MU_RECENT 60

/* the songs of the open page in V_LIBRARY, as indexes into libv: what a tap plays */
int droid_music_list(const int **out)
{
    const char *q = G.dr.text[FD_SONGS];
    mu_build();
    int a = mu_album_at();
    MU.nlist = 0;
    for (int i = 0; i < G.libn; i++) {
        const track_t *t = G.libv[i];
        if (G.dr.mu_album[0]) {
            if (MU.alof[i] != a)
                continue;
        } else if (G.dr.mu_page == MU_HOME) {
            if (G.dr.mu_artist[0] && (!t->artist || strcmp(t->artist, G.dr.mu_artist)))
                continue;
        } else if (q[0] && !strcasestr(track_title(t), q) && !(t->artist && strcasestr(t->artist, q)) && !(t->album && strcasestr(t->album, q)))
            continue;
        MU.list[MU.nlist++] = i;
    }
    if (G.dr.mu_page == MU_HOME && !G.dr.mu_album[0]) {
        qsort(MU.list, (size_t)MU.nlist, sizeof(int), mu_cmp_song);
        MU.nlist = MIN(MU.nlist, MU_RECENT);
    }
    *out = MU.list;
    return MU.nlist;
}

/* the name of album a for its page; NULL = there is none */
const char *droid_music_album(int a)
{
    mu_build();
    return a >= 0 && a < MU.nal ? MU.al[a].name : NULL;
}

const char *droid_music_artist(int a)
{
    mu_build();
    return a >= 0 && a < MU.nartist ? MU.artist[a] : NULL;
}

/* ---------------- lyrics ---------------- */

static struct {
    char path[1024];
    char *text;
    struct { double t; const char *s; } *v; /* t < 0: without times */
    int n, timed, demo;
} LY;

static int ly_cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* "[01:23.45]words", also with more than one time in a line; or lines without times */
static void ly_parse(char *t)
{
    int cap = 0;
    double shift = 0;
    free(LY.v);
    LY.v = NULL;
    LY.n = LY.timed = 0;
    for (char *l = t, *e; l && *l; l = e) {
        e = strchr(l, '\n');
        if (e)
            *e++ = 0;
        l[strcspn(l, "\r")] = 0;
        double at[16];
        int k = 0, m, used;
        double sec;
        while (*l == ' ')
            l++;
        while (*l == '[') {
            used = 0;
            if (sscanf(l, "[%d:%lf]%n", &m, &sec, &used) >= 2 && used) {
                if (k < (int)ARRAY_LEN(at))
                    at[k++] = m * 60 + sec;
                l += used;
            } else if (sscanf(l, "[offset:%lf]", &sec) == 1) {
                shift = sec / 1000;
                break;
            } else
                break;
        }
        if (!k && l[0] == '[' && strchr(l, ':') && strchr(l, ']') == l + strlen(l) - 1)
            continue; /* [ar:...] and the like */
        while (*l == ' ')
            l++;
        if (!k && !*l && !LY.n)
            continue;
        for (int i = 0; i < MAX(k, 1); i++) {
            if (LY.n == cap)
                LY.v = xrealloc(LY.v, (size_t)(cap = cap ? cap * 2 : 64) * sizeof *LY.v);
            LY.v[LY.n].t = k ? MAX(at[i] - shift, 0.0) : -1;
            LY.v[LY.n++].s = l;
        }
        LY.timed += k > 0;
    }
    if (LY.timed) { /* lines without a time among the others are left out */
        int n = 0;
        for (int i = 0; i < LY.n; i++)
            if (LY.v[i].t >= 0)
                LY.v[n++] = LY.v[i];
        LY.n = n;
        qsort(LY.v, (size_t)LY.n, sizeof *LY.v, ly_cmp);
    }
}

static void ly_load(void)
{
    if (LY.demo || !strcmp(LY.path, G.as.path))
        return;
    str_copy(LY.path, sizeof LY.path, G.as.path);
    free(LY.text);
    LY.text = G.as.path[0] && !live_bt() ? media_lyrics(G.as.path) : NULL;
    ly_parse(LY.text ? LY.text : (char[1]){ 0 });
}

void droid_lyrics_demo(const char *t) /* tests; NULL = back to the songs' own */
{
    free(LY.text);
    LY.demo = t != NULL;
    LY.path[0] = 0;
    LY.text = t ? xstrdup(t) : NULL;
    ly_parse(LY.text ? LY.text : (char[1]){ 0 });
}

/* the line sung at pos: -1 = before the first, -2 = lyrics without times */
int droid_lyrics_line(double pos, double *next)
{
    *next = -1;
    if (!LY.timed)
        return -2;
    int i = 0;
    while (i < LY.n && LY.v[i].t <= pos)
        i++;
    if (i < LY.n)
        *next = LY.v[i].t;
    return i - 1;
}

/* ---------------- pieces of the pages ---------------- */

#define MU_PILL_Y (H - S(33) - S(54))

/* the floating bar at the bottom: home, library, my music; and the small player above it.
 * Returns where what is behind it has to end to be seen. */
static int mu_bottom(surface_t *s)
{
    if (osk_visible())
        return d_bottom();
    int playing = G.as.state == AS_PLAYING || G.as.state == AS_PAUSED || G.as.state == AS_LOADING;
    int w = S(214), h = S(54), x = (W - w) / 2, y = MU_PILL_Y, top = playing ? y - S(68) : y;
    /* what scrolls fades out behind them */
    for (int j = MAX(top - S(44), 0); j < H; j++)
        draw_rect(s, 0, j, W, 1, (uint32_t)MIN((j - top + S(44)) * 255 / S(64), 246) << 24 | 0x0E0D11u);
    int on = G.view == V_PLAYLISTS ? 2 : G.view == V_LIBRARY && G.dr.mu_page == MU_HOME ? 0 : 1;
    mu_box(s, x, y, w, h, h / 2.0f, 0xFF25212Eu, 0xFF211F2Cu, 0);
    mu_box(s, x, y, w, h, h / 2.0f, MU_EDGE, 0x14FFFFFFu, MAX(1, S(1)));
    static const uint32_t icon[3] = { IC_HOME, IC_MUSIC_NOTE, IC_PERSON };
    int seg = w / 3;
    for (int i = 0; i < 3; i++) {
        int cx = x + seg * i + seg / 2, a = i == 2 ? A_VIEW : A_D_MUSIC, r = i == 2 ? V_PLAYLISTS : i ? MU_SONGS : MU_HOME;
        if (i == on)
            mu_grad(s, cx - S(70) / 2, y + S(3) + S(1) / 2, S(70), h - S(7), (h - S(7)) / 2, pressed(a, r));
        ic(s, icon[i], (float)cx, (float)(y + h / 2), 24, i == on ? 0xFFFFFFFFu : P.dim, 1);
        hit_add(x + seg * i, y - S(4), seg, h + S(8), a, r, HIT_CONTENT);
    }
    if (playing) {
        int bh = S(60), bx = S(14), bw = W - S(28), by = y - S(8) - bh;
        mu_box(s, bx, by, bw, bh, (float)S(20), 0xFF37205Fu, 0xFF232B57u, 0);
        mu_box(s, bx, by, bw, bh, (float)S(20), MU_EDGE, 0x14FFFFFFu, MAX(1, S(1)));
        hit_add(bx, by, bw, bh, A_VIEW, V_NOW, HIT_CONTENT);
        const uint32_t *a = art_sized(S(44), 0);
        if (a)
            mu_pic(s, a, bx + S(8), by + S(8), S(44), S(44), S(12));
        else
            mu_cover(s, NULL, now_title(), bx + S(8), by + S(8), S(44), S(44), S(12));
        int tw = bw - S(64) - S(104);
        text(s, 1, 14, bx + S(64), by + S(12), P.text, now_title(), tw);
        text(s, 0, 12, bx + S(64), by + S(32), 0xFFC3BFD0u, now_artist(), tw);
        int px = bx + bw - S(76), cy = by + bh / 2, d = S(38);
        mu_grad(s, px - d / 2, cy - d / 2, d, d, d / 2, pressed(A_PLAY, 0));
        ic(s, player_state()[0] ? IC_PAUSE : IC_PLAY_ARROW, (float)px, (float)cy, 24, 0xFFFFFFFFu, 1);
        hit_add(px - S(24), by, S(48), bh, A_PLAY, 0, HIT_CONTENT);
        ic(s, IC_SKIP_NEXT, (float)(bx + bw - S(28)), (float)cy, 26, 0xFFFFFFFFu, 1);
        hit_add(bx + bw - S(52), by, S(52), bh, A_NEXT, 0, HIT_CONTENT);
    }
    return top;
}

/* one song; returns its height */
static void mu_row(surface_t *s, const char *file, const char *title, const char *sub, int on, int arg)
{
    int h = S(73), y = pg.y, c = S(58), x = S(20);
    if (pg_vis(h)) {
        if (pressed(A_D_ROW, arg))
            mu_box(s, S(10), y + S(2), W - S(20), h - S(4), (float)S(18), 0x18FFFFFFu, 0x18FFFFFFu, 0);
        mu_cover(s, file, title, x, y + (h - c) / 2, c, c, S(14));
        int tx = x + c + S(14), d = S(38), bx = W - S(20) - d, cy = y + h / 2;
        text(s, 1, 15, tx, cy - S(21), on ? MP.prim : P.text, title, bx - tx - S(10));
        text(s, 0, 13, tx, cy + S(3), P.dim, sub, bx - tx - S(10));
        int playing = on && player_state()[0];
        if (on)
            mu_grad(s, bx, cy - d / 2, d, d, d / 2, pressed(A_PLAY, 0));
        else
            mu_box(s, bx, cy - d / 2, d, d, d / 2.0f, 0x70FFFFFFu, 0x40FFFFFFu, MAX(1, S(1)));
        ic(s, playing ? IC_PAUSE : IC_PLAY_ARROW, (float)(bx + d / 2), (float)cy, 22, 0xFFFFFFFFu, 1);
        hit_pg(0, y, W, h, A_D_ROW, arg);
        if (on)
            hit_pg(bx - S(8), y, d + S(16), h, A_PLAY, 0);
    }
    pg.y += h;
}

static void mu_song(surface_t *s, int i)
{
    char sub[300];
    const track_t *t = G.libv[i];
    const char *ar = t->artist ? t->artist : "Unknown artist";
    if (t->duration > 0) {
        char d[16];
        fmt_time(d, sizeof d, t->duration);
        snprintf(sub, sizeof sub, "%s \xC2\xB7 %s", ar, d);
    } else
        str_copy(sub, sizeof sub, ar);
    mu_row(s, t->thumb, track_title(t), sub, is_active_path(t->path), i);
}

static int mu_head(surface_t *s, const char *title)
{
    text(s, 1, 22, S(20), mid(D_STATUS, S(56), 1, 22), P.text, title, W - S(130));
    return D_STATUS + S(56);
}

static void mu_section(surface_t *s, const char *t, const char *more, int action, int arg)
{
    if (pg_vis(S(40))) {
        text(s, 1, 17, S(20), pg.y + S(8), P.text, t, W / 2);
        if (more) {
            int w = text_w(1, 13, more);
            text(s, 1, 13, W - S(20) - w, pg.y + S(11), pressed(action, arg) ? P.text : MP.prim, more, 0);
            hit_pg(W - S(36) - w, pg.y, w + S(36), S(38), action, arg);
        }
    }
    pg.y += S(40);
}

/* a strip that moves sideways under the finger; returns its first x */
static int mu_strip(int k, int y, int h, int width)
{
    int y0 = MAX(y, pg.top), y1 = MIN(y + h, pg.bot);
    G.dr.strip[k].y0 = y0;
    G.dr.strip[k].y1 = MAX(y1, y0);
    G.dr.strip[k].max = MAX(0, width - W);
    G.dr.strip[k].x = CLAMP(G.dr.strip[k].x, 0, G.dr.strip[k].max);
    return S(20) - G.dr.strip[k].x;
}

static void mu_album_card(surface_t *s, int a, int x, int y, int w, int h)
{
    const mu_album_t *q = &MU.al[a];
    mu_cover(s, q->cover >= 0 ? G.libv[q->cover]->thumb : NULL, q->name, x, y, w, h, S(16));
    hit_pg(x, y, w, h + S(44), A_D_MUALBUM, a);
    int d = S(34), bx = x + w - d - S(8), by = y + h - d - S(8);
    mu_grad(s, bx, by, d, d, d / 2, pressed(A_D_MUPLAY, a));
    ic(s, IC_PLAY_ARROW, (float)(bx + d / 2), (float)(by + d / 2), 22, 0xFFFFFFFFu, 1);
    hit_pg(bx - S(6), by - S(6), d + S(14), d + S(14), A_D_MUPLAY, a);
    text(s, 1, 14, x + S(2), y + h + S(7), P.text, q->name, w - S(4));
    text(s, 0, 12, x + S(2), y + h + S(26), P.dim, q->artist ? q->artist : "Unknown artist", w - S(4));
}

/* chips of the library; returns where the page begins */
static int mu_lib_chips(surface_t *s, int y)
{
    static const struct { const char *t; int a, arg; } c[] = {
        { "Songs", A_D_MUSIC, MU_SONGS }, { "Albums", A_D_MUSIC, MU_ALBUMS }, { "Queue", A_VIEW, V_QUEUE }, { "YT Music", A_VIEW, V_YTMUSIC } };
    int x = S(20);
    for (size_t i = 0; i < ARRAY_LEN(c); i++) {
        int on = c[i].a == A_VIEW ? G.view == c[i].arg : G.view == V_LIBRARY && G.dr.mu_page == c[i].arg;
        mu_chip(s, x, y + S(4), c[i].t, on, c[i].a, c[i].arg);
        x += mu_chip_w(c[i].t) + S(8);
    }
    return y + S(50);
}

static void mu_none(surface_t *s, uint32_t icon, const char *a, const char *b)
{
    int bot = pg.bot;
    pg.bot = osk_visible() ? bot : MU_PILL_Y;
    empty(s, icon, a, b);
    pg.bot = bot;
}

static void mu_end(surface_t *s) /* the last row can be scrolled out from behind the bar */
{
    int playing = G.as.state == AS_PLAYING || G.as.state == AS_PAUSED || G.as.state == AS_LOADING;
    if (!osk_visible())
        pg.y += H - MU_PILL_Y + (playing ? S(68) : 0) - S(4);
    pg_end(s);
    mu_bottom(s);
}

/* ---------------- pages ---------------- */

static void mu_page_home(surface_t *s)
{
    int top = mu_head(s, "Music");
    mu_ibtn(s, W - S(38), D_STATUS + S(28), 36, IC_EQUALIZER, 0xFFFFFFFFu, A_VIEW, V_EQ);
    mu_ibtn(s, W - S(84), D_STATUS + S(28), 36, IC_SEARCH, 0xFFFFFFFFu, A_D_MUSEARCH, 0);
    const int *v;
    int n = droid_music_list(&v);
    pg_begin(s, 0, W, top, osk_visible() ? d_bottom() : H);
    if (!G.libn) {
        mu_none(s, IC_LIBRARY_MUSIC, "No music found yet", "Copy songs to the phone's Music folder or a memory card.");
        mu_end(s);
        return;
    }
    if (MU.nartist > 1) { /* all, or one of the artists */
        int w = S(40) + mu_chip_w("All");
        for (int i = 0; i < MU.nartist; i++)
            w += S(8) + mu_chip_w(MU.artist[i]);
        int x = mu_strip(0, pg.y, S(52), w);
        if (pg_vis(S(52)))
            for (int i = -1; i < MU.nartist; i++) {
                const char *t = i < 0 ? "All" : MU.artist[i];
                int cw = mu_chip_w(t), on = i < 0 ? !G.dr.mu_artist[0] : !strcmp(t, G.dr.mu_artist);
                if (x + cw > 0 && x < W)
                    mu_chip(s, x, pg.y + S(6), t, on, A_D_MUARTIST, i);
                x += cw + S(8);
            }
        pg.y += S(54);
    }
    if (!G.dr.mu_artist[0] && MU.nal > 0) {
        mu_section(s, "For you", MU.nal > 2 ? "See all" : NULL, A_D_MUSIC, MU_ALBUMS);
        int cw = S(142), ch = S(134), k = MIN(MU.nal, 12), x = mu_strip(1, pg.y, ch + S(50), S(40) + k * (cw + S(14)) - S(14));
        if (pg_vis(ch + S(50)))
            for (int i = 0; i < k; i++, x += cw + S(14))
                if (x + cw > 0 && x < W)
                    mu_album_card(s, MU.fresh[i], x, pg.y, cw, ch);
        pg.y += ch + S(58);
    }
    mu_section(s, G.dr.mu_artist[0] ? G.dr.mu_artist : "Recently added", "All songs", A_D_MUSIC, MU_SONGS);
    for (int i = 0; i < n; i++)
        mu_song(s, v[i]);
    mu_end(s);
}

static void mu_page_library(surface_t *s)
{
    int songs = G.dr.mu_page == MU_SONGS, top = mu_head(s, "Library");
    if (G.libn)
        mu_ibtn(s, W - S(38), D_STATUS + S(28), 36, IC_SHUFFLE, G.set.shuffle ? MP.prim : 0xFFFFFFFFu, A_SHUFFLE, 0);
    top = mu_lib_chips(s, top);
    if (songs) {
        int y = top + S(2), h = S(46);
        field(s, S(20), y, W - S(40), h, FD_SONGS, "Search songs and artists", IC_SEARCH, 0xFF262131u);
        mu_box(s, S(20), y, W - S(40), h, h / 2.0f, MU_EDGE, 0x14FFFFFFu, MAX(1, S(1)));
        top = y + h + S(6);
    }
    const int *v;
    int n = droid_music_list(&v);
    pg_begin(s, 0, W, top, osk_visible() ? d_bottom() : H);
    if (songs) {
        for (int i = 0; i < n; i++)
            mu_song(s, v[i]);
    } else {
        int cols = W > H ? 4 : 2, g = S(14), cw = (W - S(40) - g * (cols - 1)) / cols, ch = cw * 94 / 100, rh = ch + S(56);
        pg.y += S(4);
        for (int i = 0; i < MU.nal; i++) {
            if (pg_vis(rh))
                mu_album_card(s, i, S(20) + i % cols * (cw + g), pg.y, cw, ch);
            if (i % cols == cols - 1 || i == MU.nal - 1)
                pg.y += rh;
        }
    }
    if (!G.libn)
        mu_none(s, IC_LIBRARY_MUSIC, "No music found yet", "Copy songs to the phone's Music folder or a memory card.");
    else if (songs && !n)
        mu_none(s, IC_SEARCH, "Nothing found", "Try other words, or look in YT Music.");
    mu_end(s);
}

static void mu_page_album(surface_t *s)
{
    const int *v;
    char t[96];
    int n = droid_music_list(&v), a = mu_album_at();
    mu_ibtn(s, S(38), D_STATUS + S(28), 36, IC_ARROW_BACK, 0xFFFFFFFFu, A_D_BACK, 0);
    text_center(s, 1, 15, W / 2, mid(D_STATUS, S(56), 1, 15), P.text, "Album", W / 2);
    pg_begin(s, 0, W, D_STATUS + S(56), H);
    if (a >= 0) {
        const mu_album_t *q = &MU.al[a];
        int c = S(190), y = pg.y + S(6);
        if (pg_vis(S(320))) {
            mu_cover(s, q->cover >= 0 ? G.libv[q->cover]->thumb : NULL, q->name, (W - c) / 2, y, c, c, S(22));
            text_center(s, 1, 20, W / 2, y + c + S(14), P.text, q->name, W - S(48));
            snprintf(t, sizeof t, "%d %s \xC2\xB7 %d min", q->n, q->n == 1 ? "song" : "songs", MAX(1, q->dur / 60));
            text_center(s, 0, 13, W / 2, y + c + S(42), P.dim, q->artist ? q->artist : "Unknown artist", W - S(48));
            text_center(s, 0, 13, W / 2, y + c + S(61), P.dim, t, W - S(48));
            int by = y + c + S(88), bh = S(44), bw = S(138), x = (W - 2 * bw - S(12)) / 2;
            mu_grad(s, x, by, bw, bh, bh / 2, pressed(A_D_MUPLAY, a));
            mu_glass(s, x + bw + S(12), by, bw, bh, bh / 2, pressed(A_D_MUSHUFFLE, a));
            static const char *const nm[2] = { "Play", "Shuffle" };
            for (int i = 0; i < 2; i++) {
                int bx = x + i * (bw + S(12)), tw = text_w(1, 14, nm[i]) + S(26), x0 = bx + (bw - tw) / 2;
                ic(s, i ? IC_SHUFFLE : IC_PLAY_ARROW, (float)(x0 + S(9)), (float)(by + bh / 2), 22, 0xFFFFFFFFu, 1);
                text(s, 1, 14, x0 + S(26), mid(by, bh, 1, 14), 0xFFFFFFFFu, nm[i], 0);
                hit_pg(bx, by, bw, bh, i ? A_D_MUSHUFFLE : A_D_MUPLAY, a);
            }
        }
        pg.y += S(6) + c + S(146);
    } else
        mu_none(s, IC_LIBRARY_MUSIC, "This album is gone", "Its songs were removed, or their storage was.");
    for (int i = 0; i < n; i++)
        mu_song(s, v[i]);
    mu_end(s);
}

/* where the cover of a path in the queue is: of the library, or of YouTube */
static const char *mu_path_cover(const char *path, char *b, size_t n)
{
    if (!strncmp(path, YT_MUSIC_PREFIX, sizeof YT_MUSIC_PREFIX - 1))
        return yt_thumb(path + sizeof YT_MUSIC_PREFIX - 1, b, n);
    int i = mu_find(path);
    return i >= 0 ? G.libv[i]->thumb : NULL;
}

static void mu_page_queue(surface_t *s)
{
    int top = mu_head(s, "Queue");
    mu_ibtn(s, W - S(38), D_STATUS + S(28), 36, IC_EQUALIZER, 0xFFFFFFFFu, A_VIEW, V_EQ);
    if (G.qn) {
        mu_ibtn(s, W - S(84), D_STATUS + S(28), 36, IC_CLEAR_ALL, 0xFFFFFFFFu, A_D_DIALOG, DLG_CLEAR_QUEUE);
        mu_ibtn(s, W - S(130), D_STATUS + S(28), 36, IC_SAVE, 0xFFFFFFFFu, A_D_SAVEQ, 0);
    }
    top = mu_lib_chips(s, top);
    pg_begin(s, 0, W, top, H);
    for (int i = 0; i < G.qn; i++) {
        const qitem_t *q = &G.q[i];
        char sub[300] = "", d[16], b[256];
        const char *img = NULL;
        if (pg_vis(S(73))) {
            str_copy(sub, sizeof sub, q->artist && q->artist[0] ? q->artist : "Unknown artist");
            if (q->dur > 0) {
                fmt_time(d, sizeof d, q->dur);
                snprintf(sub, sizeof sub, "%s \xC2\xB7 %s", q->artist && q->artist[0] ? q->artist : "Unknown artist", d);
            }
            img = mu_path_cover(q->path, b, sizeof b);
        }
        mu_row(s, img, q->title ? q->title : path_basename(q->path), sub, i == cur_qi() && G.as.state != AS_STOPPED, i);
    }
    if (!G.qn)
        mu_none(s, IC_QUEUE_MUSIC, "The queue is empty", "Hold a song to add it here.");
    mu_end(s);
}

static void mu_page_mine(surface_t *s)
{
    char t[64];
    int top = mu_head(s, "My music");
    mu_ibtn(s, W - S(38), D_STATUS + S(28), 36, IC_EQUALIZER, 0xFFFFFFFFu, A_VIEW, V_EQ);
    mu_build();
    pg_begin(s, 0, W, top, H);
    const struct { const char *t; int n, a, arg; } k[3] = { { "Songs", G.libn, A_D_MUSIC, MU_SONGS }, { "Albums", MU.nal, A_D_MUSIC, MU_ALBUMS },
                                                            { "Queue", G.qn, A_VIEW, V_QUEUE } };
    int g = S(10), cw = (W - S(40) - 2 * g) / 3, ch = S(84);
    if (pg_vis(ch))
        for (int i = 0; i < 3; i++) {
            int x = S(20) + i * (cw + g), y = pg.y + S(4);
            mu_glass(s, x, y, cw, ch, S(18), pressed(k[i].a, k[i].arg));
            snprintf(t, sizeof t, "%d", k[i].n);
            text_center(s, 1, 24, x + cw / 2, y + S(14), P.text, t, cw);
            text_center(s, 0, 13, x + cw / 2, y + S(50), P.dim, k[i].t, cw);
            hit_pg(x, y, cw, ch, k[i].a, k[i].arg);
        }
    pg.y += ch + S(18);
    mu_section(s, "Playlists", NULL, 0, 0);
    for (int i = 0; i < G.pln; i++) {
        int h = S(73), c = S(58), y = pg.y + (h - c) / 2;
        if (pg_vis(h)) {
            char nm[256];
            str_copy(nm, sizeof nm, G.pl[i]);
            char *dot = strrchr(nm, '.');
            if (dot)
                *dot = 0;
            int fav = !strcmp(nm, FAV_NAME), d = S(38), bx = W - S(20) - d;
            if (pressed(A_D_ROW, i))
                mu_box(s, S(10), pg.y + S(2), W - S(20), h - S(4), (float)S(18), 0x18FFFFFFu, 0x18FFFFFFu, 0);
            if (fav)
                mu_box(s, S(20), y, c, c, (float)S(14), 0xFFE0559Bu, 0xFF8A5BF5u, 0);
            else
                mu_box(s, S(20), y, c, c, (float)S(14), 0xFF4A3A7Cu, 0xFF2C3A70u, 0);
            if (fav)
                mu_heart(s, (float)(S(20) + c / 2), (float)(y + c / 2), (float)S(20), 0xFFFFFFFFu, 1);
            else
                ic(s, IC_QUEUE_MUSIC, (float)(S(20) + c / 2), (float)(y + c / 2), 28, 0xFFFFFFFFu, 1);
            snprintf(t, sizeof t, "%d %s", G.pl_songs[i], G.pl_songs[i] == 1 ? "song" : "songs");
            text(s, 1, 15, S(92), pg.y + h / 2 - S(21), P.text, nm, bx - S(102));
            text(s, 0, 13, S(92), pg.y + h / 2 + S(3), P.dim, t, bx - S(102));
            mu_box(s, bx, pg.y + (h - d) / 2, d, d, d / 2.0f, 0x70FFFFFFu, 0x40FFFFFFu, MAX(1, S(1)));
            ic(s, IC_PLAY_ARROW, (float)(bx + d / 2), (float)(pg.y + h / 2), 22, 0xFFFFFFFFu, 1);
            hit_pg(0, pg.y, W, h, A_D_ROW, i);
        }
        pg.y += h;
    }
    if (!G.pln && pg_vis(S(60)))
        text_wrap(s, 0, 14, S(20), pg.y + S(4), P.dim, "The heart in the player fills \xE2\x80\x9C" FAV_NAME "\xE2\x80\x9D. The save button of the Queue makes a playlist.",
                  W - S(40), 4, 0);
    mu_end(s);
}

static void d_music(surface_t *s)
{
    if (G.view == V_QUEUE)
        mu_page_queue(s);
    else if (G.view == V_PLAYLISTS)
        mu_page_mine(s);
    else if (G.dr.mu_album[0])
        mu_page_album(s);
    else if (G.dr.mu_page == MU_HOME)
        mu_page_home(s);
    else
        mu_page_library(s);
}

static void d_ytmusic(surface_t *s)
{
    int y = D_STATUS + S(6);
    mu_ibtn(s, S(34), y + S(25), 36, IC_ARROW_BACK, 0xFFFFFFFFu, A_D_BACK, 0);
    field_search(s, S(62), y, W - S(76), YT_MUSIC, "Songs and artists");
    mu_box(s, S(62), y, W - S(76), S(50), S(25), MU_EDGE, 0x14FFFFFFu, MAX(1, S(1)));
    pg_begin(s, 0, W, y + S(58), osk_visible() ? d_bottom() : H);
    yt_lock();
    const yt_results_t *r = &YT.res[YT_MUSIC];
    for (int i = 0; i < r->n; i++) {
        const yt_item_t *it = &r->v[i];
        char b[256], d[16], path[32], sub[300] = "";
        const char *img = NULL;
        snprintf(path, sizeof path, YT_MUSIC_PREFIX "%s", it->id);
        if (pg_vis(S(73))) {
            fmt_time(d, sizeof d, it->dur);
            snprintf(sub, sizeof sub, "%s%s%s", it->channel, it->channel[0] && it->dur > 0 ? " \xC2\xB7 " : "", it->dur > 0 ? d : "");
            img = yt_thumb(it->id, b, sizeof b);
        }
        mu_row(s, img, it->title, sub, is_active_path(path), i);
    }
    if (!r->n)
        yt_none(s, r, YT_MUSIC);
    yt_unlock();
    mu_end(s);
}

/* ---------------- the player ---------------- */

static void mu_art(surface_t *s, int x, int y, int sz, int r)
{
    const uint32_t *a = art_sized(sz, 1);
    if (a)
        mu_pic(s, a, x, y, sz, sz, r);
    else
        mu_cover(s, NULL, now_title(), x, y, sz, sz, r);
}

static double mu_frac(void)
{
    return G.as.dur > 0 ? CLAMP(G.drag == A_SEEKBAR ? (double)G.drag_frac : G.as.pos / G.as.dur, 0.0, 1.0) : 0;
}

/* slider and times at y, then the buttons; returns the y after them */
static int mu_controls(surface_t *s, int x, int y, int w)
{
    char a[16], b[16];
    double f = mu_frac();
    int k = (int)(w * f), cy = y + S(10);
    mu_box(s, x, cy - S(2), w, S(4), (float)S(2), 0x38FFFFFFu, 0x38FFFFFFu, 0);
    if (k > S(4))
        mu_box(s, x, cy - S(2), k, S(4), (float)S(2), MU_A, MU_B, 0);
    draw_circle(s, (float)(x + k), (float)cy, (float)S(G.drag == A_SEEKBAR ? 10 : 7), 0xFFFFFFFFu);
    draw_circle(s, (float)(x + k), (float)cy, (float)S(G.drag == A_SEEKBAR ? 6 : 4), 0xFF6F6BF6u);
    if (!live_bt())
        hit_add(x, cy - S(20), w, S(40), A_SEEKBAR, 0, HIT_CONTENT);
    fmt_time(a, sizeof a, G.as.path[0] ? f * G.as.dur : -1);
    fmt_time(b, sizeof b, G.as.dur > 0 ? G.as.dur : -1);
    text(s, 0, 12, x, y + S(22), 0xFFC3BFD0u, a, 0);
    text_right(s, 0, 12, x + w, y + S(22), 0xFFC3BFD0u, b);
    y += S(46);
    int big = S(72), mc = y + big / 2, cx = x + w / 2, play = player_state()[0];
    mu_grad(s, cx - big / 2, y, big, big, big / 2, pressed(A_PLAY, 0));
    ic(s, play ? IC_PAUSE : IC_PLAY_ARROW, (float)cx, (float)mc, 38, 0xFFFFFFFFu, 1);
    hit_add(cx - big / 2, y, big, big, A_PLAY, 0, HIT_CONTENT);
    mu_ibtn(s, cx - S(80), mc, 48, IC_SKIP_PREVIOUS, 0xFFFFFFFFu, A_PREV, 0);
    mu_ibtn(s, cx + S(80), mc, 48, IC_SKIP_NEXT, 0xFFFFFFFFu, A_NEXT, 0);
    const struct { uint32_t i; int on, a, cx; } e[2] = {
        { IC_SHUFFLE, G.set.shuffle, A_SHUFFLE, x + S(14) },
        { G.set.repeat == REPEAT_ONE ? IC_REPEAT_ONE : IC_REPEAT, G.set.repeat != REPEAT_OFF, A_REPEAT, x + w - S(14) } };
    for (int i = 0; i < 2; i++) {
        ic(s, e[i].i, (float)e[i].cx, (float)mc, 24, e[i].on ? 0xFFB79CFFu : 0xB0FFFFFFu, 0);
        if (e[i].on)
            draw_circle(s, (float)e[i].cx, (float)(mc + S(18)), (float)S(2), 0xFFB79CFFu);
        hit_add(e[i].cx - S(24), mc - S(26), S(48), S(52), e[i].a, 0, HIT_CONTENT);
    }
    return y + big;
}

/* queue, sound, where it plays */
static void mu_extras(surface_t *s, int x, int y, int w)
{
    const struct { uint32_t i; const char *t; int a, arg, on; } e[3] = { { IC_QUEUE_MUSIC, "Queue", A_VIEW, V_QUEUE, 0 },
                                                                         { IC_EQUALIZER, "Equalizer", A_VIEW, V_EQ, G.set.eq_on },
                                                                         { IC_SPEAKER, output_short(), A_OUTPUT, 0, 0 } };
    for (int i = 0; i < 3; i++) {
        int cw = w / 3, cx = x + cw * i + cw / 2;
        uint32_t c = e[i].on ? 0xFFB79CFFu : pressed(e[i].a, e[i].arg) ? 0xFFFFFFFFu : 0xFFC3BFD0u;
        ic(s, e[i].i, (float)cx, (float)(y + S(13)), 22, c, 1);
        text_center(s, 0, 11, cx, y + S(27), c, e[i].t, cw - S(8));
        hit_add(x + cw * i, y - S(2), cw, S(46), e[i].a, e[i].arg, HIT_CONTENT);
    }
}

static void mu_lyrics(surface_t *s, int x, int top, int w, int bot)
{
    double next;
    ly_load();
    int cur = droid_lyrics_line(G.as.pos + 0.15, &next), lh = text_h(1, 20) + S(2), gap = S(14);
    char ln[4][WRAP_LEN];
    if (!LY.n) {
        int k = pg.top, b = pg.bot, px = pg.x, pw = pg.w;
        pg.top = top, pg.bot = bot, pg.x = x, pg.w = w;
        empty(s, IC_MIC, "No lyrics", "Songs with lyrics inside show them here. Or put a file with the song's name and the ending .lrc next to it.");
        pg.top = k, pg.bot = b, pg.x = px, pg.w = pw;
        G.dr.smax = 0;
        return;
    }
    if (cur == -2) { /* without times: a page to scroll */
        pg_begin(s, x, w, top, bot);
        pg.y += S(6);
        for (int i = 0; i < LY.n; i++) {
            int n = wrap_lines(1, 18, LY.v[i].s, w, ln, 4), h = MAX(n, 1) * (text_h(1, 18) + S(3)) + S(4);
            if (pg_vis(h))
                for (int k = 0; k < n; k++)
                    text(s, 1, 18, x, pg.y + k * (text_h(1, 18) + S(3)), 0xE0FFFFFFu, ln[k], w);
            pg.y += h;
        }
        pg_end(s);
        return;
    }
    G.dr.smax = 0;
    gfx_clip(s, x - S(4), top, w + S(8), bot - top);
    int y0 = top + (bot - top) * 2 / 5;
    for (int dir = 1; dir >= -1; dir -= 2) /* the line sung stays in place: the ones after it, then the ones before */
        for (int i = MAX(cur, 0) + (dir < 0 ? -1 : 0), y = y0; i >= 0 && i < LY.n && y < bot && y > top - S(120); i += dir) {
            int n = MAX(wrap_lines(1, 20, LY.v[i].s[0] ? LY.v[i].s : "\xE2\x99\xAA", w, ln, 4), 1), h = n * lh + gap;
            if (dir < 0)
                y -= h;
            int edge = MIN(y - top, bot - y - h);
            uint32_t al = i == cur ? 255 : (uint32_t)CLAMP(115 * (edge + S(60)) / S(90), 20, 115);
            for (int k = 0; k < n; k++)
                text(s, 1, 20, x, y + k * lh, al << 24 | 0xFFFFFFu, ln[k], w);
            if (dir > 0)
                y += h;
        }
    gfx_unclip(s);
}

static void d_now(surface_t *s)
{
    char sub[330], n[40] = "";
    const char *t = now_title();
    int side = W > H, top = D_STATUS + S(56), bot = H - D_NAV, ly = G.dr.mu_lyrics;
    mu_ibtn(s, S(38), D_STATUS + S(28), 36, IC_KEYBOARD_ARROW_DOWN, 0xFFFFFFFFu, A_D_BACK, 0);
    text_center(s, 1, 15, W / 2, mid(D_STATUS, S(56), 1, 15), 0xFFFFFFFFu, ly ? "Lyrics" : G.as.album[0] && t[0] ? G.as.album : "Now playing", W - S(130));
    if (G.as.path[0] && !live_bt()) { /* a favourite */
        int fav = fav_has(G.as.path);
        mu_ibtn(s, W - S(38), D_STATUS + S(28), 36, 0, 0, A_D_MUHEART, 0);
        mu_heart(s, (float)(W - S(38)), (float)(D_STATUS + S(28)), (float)S(16), fav ? 0xFFFF6FAEu : 0xFFFFFFFFu, fav);
    }
    if (G.qn > 1 && cur_qi() >= 0 && t[0] && !live_bt())
        snprintf(n, sizeof n, "  \xC2\xB7  %d/%d", cur_qi() + 1, G.qn);
    snprintf(sub, sizeof sub, "%s%s", t[0] ? now_artist() : "Choose a song in Music", n);
    G.dr.smax = 0;
    int x = S(28), w = W - S(56), y;
    if (side) { /* on its side: the cover beside the buttons */
        int a = MIN(bot - top - S(8), W * 42 / 100);
        if (ly)
            mu_lyrics(s, S(28), top, W / 2 - S(48), bot);
        else
            mu_art(s, S(28), top, a, S(20));
        x = ly ? W / 2 : S(28) + a + S(28);
        w = W - x - S(28);
        y = MAX(top, (top + bot) / 2 - S(130));
    } else if (ly) {
        int c = S(56);
        mu_art(s, x, top + S(2), c, S(14));
        text(s, 1, 17, x + c + S(14), top + S(8), 0xFFFFFFFFu, t[0] ? t : "Nothing playing", w - c - S(60));
        text(s, 0, 13, x + c + S(14), top + S(33), 0xFFC3BFD0u, now_artist(), w - c - S(60));
        mu_ibtn(s, x + w - S(18), top + S(30), 36, IC_CLOSE, 0xFFFFFFFFu, A_D_MULYRICS, 0);
        y = bot - S(124);
        mu_lyrics(s, x, top + S(70), w, y - S(8));
        G.dr.supside = 0;
        mu_controls(s, x, y, w);
        return;
    } else {
        int ctl = S(64) + S(118) + S(56), lab = S(34), a = MIN(MIN(S(282), W - S(56)), bot - top - ctl - lab);
        a = MAX(a, S(80));
        y = bot - ctl;
        int ay = top + MAX(0, (y - top - a - lab) / 2);
        mu_art(s, (W - a) / 2, ay, a, S(24));
        static const int bar[2][4] = { { 7, 13, 9, 5 }, { 4, 4, 4, 4 } };
        const char *what = player_state()[0] ? "Now playing" : t[0] ? "Paused" : "";
        int tw = text_w(0, 12, what), lx = (W - tw - S(24)) / 2, lyy = ay + a + S(18);
        for (int i = 0; i < 4 && what[0]; i++) {
            int bh = S(bar[player_state()[0] ? 0 : 1][(i + (int)G.as.pos) % 4]);
            mu_box(s, lx + i * S(4), lyy - bh / 2, S(3), bh, (float)S(1), 0xFFB79CFFu, 0xFFB79CFFu, 0);
        }
        text(s, 0, 12, lx + S(24), lyy - text_h(0, 12) / 2, 0xFFC3BFD0u, what, 0);
    }
    text(s, 1, 20, x, y, 0xFFFFFFFFu, t[0] ? t : "Nothing playing", w - S(50));
    text(s, 0, 14, x, y + S(30), 0xFFC3BFD0u, sub, w - S(50));
    if (t[0] && !live_bt())
        mu_ibtn(s, x + w - S(18), y + S(24), 36, IC_MIC, ly ? 0xFFB79CFFu : 0xFFFFFFFFu, A_D_MULYRICS, 0);
    y = mu_controls(s, x, y + S(60), w);
    mu_extras(s, x, y + S(12), w);
}
