/* droid_apps.h - Camera, Photos and Map of the Android layout (a phone). A part of droid_ui.h,
 * which includes it once. What their buttons do is in droid_logic.h. */

/* screens that are dark whatever the theme is */
static int dark_view(int v)
{
    return v == V_CAMERA || (v == V_PHOTOS && G.dr.ph_path[0]);
}

/* the middle of a box, a picture over the whole of it */
static void shrink(surface_t *s, const uint32_t *px, int pw, int ph, int cx, int cy, int w, int h)
{
    int x0 = cx - w / 2, y0 = cy - h / 2;
    if (!px || w < 1 || h < 1)
        return;
    int a = MAX(s->cx0, x0), b = MIN(s->cx1, x0 + w);
    int *tx = a < b ? xmalloc((size_t)(b - a) * sizeof *tx) : NULL;
    for (int x = a; x < b; x++)
        tx[x - a] = (int)((int64_t)(x - x0) * pw / w);
    for (int y = MAX(s->cy0, y0); tx && y < MIN(s->cy1, y0 + h); y++) {
        const uint32_t *r = px + (size_t)((int64_t)(y - y0) * ph / h) * (size_t)pw;
        uint32_t *o = s->px + (size_t)y * (size_t)s->stride;
        for (int x = a; x < b; x++)
            o[x] = r[tx[x - a]];
    }
    free(tx);
}

/* ---------------- camera ---------------- */

static void cam_box(int *y, int *h)
{
    *y = D_STATUS;
    *h = MIN(W * 4 / 3, H - D_NAV - S(72) - D_STATUS);
}

/* the camera's picture and what lies on it */
static void cam_picture(surface_t *s)
{
    int y, h;
    cam_box(&y, &h);
    if (cam_draw(s->px + (size_t)y * (size_t)s->stride, s->stride, W, h) < 0) {
        draw_rect(s, 0, y, W, h, 0xFF000000u);
        ic(s, IC_PHOTO_CAMERA, W / 2.0f, (float)(y + h / 2 - S(20)), 48, 0xFF6A6A70u, 0);
        text_wrap(s, 0, 15, W / 2, y + h / 2 + S(16), 0xFFB0B0B8u, CAM.state == CAM_FAILED ? CAM.err : "", W - S(60), 3, 1);
        if (CAM.state == CAM_FAILED)
            text_center(s, 1, 15, W / 2, y + h / 2 + S(60), P.prim, "Tap to try again", 0);
        return;
    }
    if (CAM.shooting)
        draw_rect(s, 0, y, W, h, 0x90000000u);
    if (G.dr.cam_at) {
        char b[8];
        snprintf(b, sizeof b, "%d", (int)MAX(1, (G.dr.cam_at - now_ms() + 999) / 1000));
        draw_circle(s, W / 2.0f, (float)(y + h / 2), (float)S(50), 0x80000000u);
        text_center(s, 1, 48, W / 2, y + h / 2 - text_h(1, 48) / 2, 0xFFFFFFFFu, b, 0);
    }
    if (G.dr.cam_ring) { /* where it was told to look */
        int r = S(34), t = S(2), x = G.dr.cam_rx - r, z = G.dr.cam_ry - r, c = S(14);
        for (int k = 0; k < 4; k++) {
            int rx = k & 1 ? x + 2 * r - c : x, ry = k & 2 ? z + 2 * r - t : z;
            draw_rect(s, rx, ry, c, t, 0xFFFFFFFFu);
            draw_rect(s, k & 1 ? x + 2 * r - t : x, k & 2 ? z + 2 * r - c : z, t, c, 0xFFFFFFFFu);
        }
    }
}

static void d_camera(surface_t *s)
{
    int y, h, cy, r = S(30), down = pressed(A_D_CAM, 0);
    cam_box(&y, &h);
    draw_rect(s, 0, 0, W, H, 0xFF000000u);
    hit_add(0, y, W, h, A_D_CAM, 5, HIT_CONTENT);
    gfx_clip(s, 0, y, W, h);
    cam_picture(s);
    gfx_unclip(s);
    cy = (y + h + H - D_NAV) / 2;
    /* the newest photo */
    int sz = S(46), tx = S(38);
    const photo_t *v;
    int n = photos_list(&v);
    const char *last = CAM.last[0] && access(CAM.last, F_OK) == 0 ? CAM.last : n ? v[0].path : NULL;
    const uint32_t *px = last ? photos_small(last, sz) : NULL;
    if (px) {
        draw_image(s, px, sz, sz, tx - sz / 2, cy - sz / 2);
        round_off(s, tx - sz / 2, cy - sz / 2, sz, sz, sz / 2, 0xFF000000u);
    } else {
        draw_circle(s, (float)tx, (float)cy, (float)(sz / 2), 0xFF2A2A30u);
        ic(s, IC_IMAGE, (float)tx, (float)cy, 22, 0xFFFFFFFFu, 0);
    }
    hit_add(tx - S(28), cy - S(28), S(56), S(56), A_D_CAM, 4, HIT_CONTENT);
    static const uint32_t fl[3] = { IC_FLASH_OFF, IC_FLASH_AUTO, IC_FLASH_ON }, tm[3] = { IC_TIMER, IC_TIMER_3, IC_TIMER_10 };
    if (!CAM.front)
        ibtn(s, S(100), cy, 44, fl[CLAMP(CAM.flash, 0, 2)], 0, CAM.flash ? 0xFFFFD54Fu : 0xFFFFFFFFu, A_D_CAM, 2, HIT_CONTENT);
    ibtn(s, W - S(100), cy, 44, tm[CLAMP(G.dr.cam_timer, 0, 2)], 0, G.dr.cam_timer ? 0xFFFFD54Fu : 0xFFFFFFFFu, A_D_CAM, 3, HIT_CONTENT);
    ibtn(s, W - S(38), cy, 46, IC_CAMERASWITCH, 0xFF2A2A30u, 0xFFFFFFFFu, A_D_CAM, 1, HIT_CONTENT);
    uint32_t c = CAM.state == CAM_ON && !CAM.shooting ? 0xFFFFFFFFu : 0xFF77777Du;
    draw_circle(s, W / 2.0f, (float)cy, (float)r, c);
    draw_circle(s, W / 2.0f, (float)cy, (float)(r - S(3)), 0xFF000000u);
    draw_circle(s, W / 2.0f, (float)cy, (float)(r - S(down ? 9 : 6)), c);
    hit_add(W / 2 - S(36), cy - S(36), S(72), S(72), A_D_CAM, 0, HIT_CONTENT);
    G.dr.smax = 0;
}

/* a new picture: only this part of the screen. 0 = something lies on it, all has to be drawn */
int ui_render_camera(void)
{
    surface_t *s = gfx_surface();
    if (!s || !droid_on() || G.dr.shade || G.dr.drawer || G.dr.recents || G.dr.lock || G.dialog || (PHN.ncalls && !G.dr.call_small))
        return 1; /* it is not seen */
    if (G.dr.vol_until || (G.toast[0] && now_ms() < G.toast_until) || G.set.stats || G.dr.focus || G.dr.anim)
        return 0;
    int y, h;
    droid_scale(s);
    cam_box(&y, &h);
    gfx_clip(s, 0, y, W, h);
    cam_picture(s);
    gfx_unclip(s);
    gfx_present(0, y, W, h);
    return 1;
}

/* ---------------- photos ---------------- */

static void photo_day(char *o, size_t n, int64_t t)
{
    time_t a = (time_t)t, b = time(NULL);
    struct tm x, y;
    localtime_r(&a, &x);
    localtime_r(&b, &y);
    if (x.tm_year == y.tm_year && x.tm_yday == y.tm_yday)
        str_copy(o, n, "Today");
    else if (x.tm_year == y.tm_year && x.tm_yday == y.tm_yday - 1)
        str_copy(o, n, "Yesterday");
    else
        strftime(o, n, x.tm_year == y.tm_year ? "%A, %-d %B" : "%-d %B %Y", &x);
}

/* the large photo made to fit the screen once, not for every step of the finger */
static const uint32_t *photo_fit(const char *path, const uint32_t *px, int w, int h, int fw, int fh)
{
    static struct { char *path; uint32_t *px; int w, h; unsigned used; } c[3];
    static unsigned clock;
    int v = 0;
    for (int i = 0; i < 3; i++) {
        if (c[i].path && c[i].w == fw && c[i].h == fh && !strcmp(c[i].path, path)) {
            c[i].used = ++clock;
            return c[i].px;
        }
        if (c[i].used < c[v].used)
            v = i;
    }
    free(c[v].path);
    free(c[v].px);
    c[v].path = xstrdup(path);
    c[v].px = image_scale(px, w, h, fw, fh);
    c[v].w = fw;
    c[v].h = fh;
    c[v].used = ++clock;
    return c[v].px;
}

static void d_photo(surface_t *s)
{
    const photo_t *v;
    int n = photos_list(&v), i = CLAMP(G.dr.ph_idx, 0, MAX(n - 1, 0));
    draw_rect(s, 0, 0, W, H, 0xFF000000u);
    hit_add(0, 0, W, H, A_D_PHOTOV, 0, HIT_CONTENT);
    G.dr.smax = 0;
    if (!n)
        return;
    const char *nx = i + 1 < n ? v[i + 1].path : NULL, *pv = i ? v[i - 1].path : NULL;
    int w, h, bad, side = G.dr.ph_dx < 0 ? 1 : G.dr.ph_dx > 0 ? -1 : 0;
    const uint32_t *px = photos_large(v[i].path, nx, pv, 1000, &w, &h, &bad);
    G.dr.ph_w = px ? w : 0;
    G.dr.ph_h = px ? h : 0;
    if (px) {
        float f = MIN((float)W / (float)w, (float)H / (float)h) * G.dr.ph_zoom;
        int fw = MAX(1, (int)((float)w * f + 0.5f)), fh = MAX(1, (int)((float)h * f + 0.5f));
        if (G.dr.ph_zoom > 1.001f)
            shrink(s, px, w, h, W / 2 + (int)G.dr.ph_x, H / 2 + (int)G.dr.ph_y, fw, fh);
        else
            draw_image(s, photo_fit(v[i].path, px, w, h, fw, fh), fw, fh, (W - fw) / 2 + G.dr.ph_dx, (H - fh) / 2);
    } else
        text_center(s, 0, 15, W / 2 + G.dr.ph_dx, H / 2, 0xFFB0B0B8u, bad ? "This photo cannot be shown" : "Loading\xE2\x80\xA6", 0);
    if (side && i + side >= 0 && i + side < n) { /* the one beside it comes in */
        px = photos_large(v[i].path, nx, pv, 1000, &w, &h, &bad);
        const char *o = v[i + side].path;
        px = photos_have(o, 1000, &w, &h);
        if (px) {
            float f = MIN((float)W / (float)w, (float)H / (float)h);
            int fw = MAX(1, (int)((float)w * f + 0.5f)), fh = MAX(1, (int)((float)h * f + 0.5f));
            draw_image(s, photo_fit(o, px, w, h, fw, fh), fw, fh, (W - fw) / 2 + G.dr.ph_dx + side * (W + S(16)), (H - fh) / 2);
        }
    }
    if (!G.dr.ph_bars)
        return;
    char t[64], b[64];
    draw_rect(s, 0, 0, W, D_STATUS + S(56), 0x80000000u);
    ibtn(s, S(30), D_STATUS + S(28), 40, IC_ARROW_BACK, 0, 0xFFFFFFFFu, A_D_BACK, 0, HIT_CONTENT);
    photo_day(t, sizeof t, v[i].t);
    clock_text(b, sizeof b, (time_t)v[i].t, 0);
    text(s, 1, 17, S(60), D_STATUS + S(8), 0xFFFFFFFFu, t, W - S(80));
    text(s, 0, 13, S(60), D_STATUS + S(31), 0xFFC8C8D0u, b, W - S(80));
    int y = H - D_NAV - S(60);
    draw_rect(s, 0, y, W, H - y, 0x80000000u);
    snprintf(b, sizeof b, "%d of %d", i + 1, n);
    text(s, 0, 14, S(24), mid(y, S(60), 0, 14), 0xFFC8C8D0u, b, 0);
    ibtn(s, W - S(36), y + S(30), 44, IC_DELETE, 0, 0xFFFFFFFFu, A_D_PHBTN, 0, HIT_CONTENT);
}

static void d_photos(surface_t *s)
{
    if (G.dr.ph_path[0]) {
        d_photo(s);
        return;
    }
    const photo_t *v;
    int n = photos_list(&v), top = d_bar(s, "Photos", 1);
    if (cam_there())
        ibtn(s, W - S(36), D_STATUS + S(28), 44, IC_PHOTO_CAMERA, 0, P.text, A_D_APP, V_CAMERA, HIT_CONTENT);
    pg_begin(s, 0, W, top, H - D_NAV);
    int cols = W > S(560) ? 6 : 3, g = S(3), cw = (W - g * (cols - 1)) / cols;
    char day[64] = "", d[64];
    for (int i = 0; i < n;) {
        photo_day(d, sizeof d, v[i].t);
        if (strcmp(d, day)) {
            str_copy(day, sizeof day, d);
            head(s, day);
            pg.y += S(4);
        }
        int k = 0;
        for (; k < cols && i < n; k++, i++) {
            if (k) {
                photo_day(d, sizeof d, v[i].t);
                if (strcmp(d, day))
                    break;
            }
            int x = k * (cw + g);
            if (!pg_vis(cw))
                continue;
            const uint32_t *px = photos_small(v[i].path, cw);
            if (px)
                draw_image(s, px, cw, cw, x, pg.y);
            else
                draw_rect(s, x, pg.y, cw, cw, P.cont);
            hit_pg(x, pg.y, cw, cw, A_D_PHOTO, i);
        }
        pg.y += cw + g;
    }
    if (!n)
        empty(s, IC_PHOTO_LIBRARY, photos_ready() ? "No photos yet" : "Looking for photos\xE2\x80\xA6",
              photos_ready() ? "Photos you take with the camera appear here, and pictures on the memory card." : "");
    pg_end(s);
}

/* ---------------- map ---------------- */

int ui_map_square(void) /* pixels of one square of the map: its words are made for 256 on a large screen */
{
    return W > 400 ? MIN(W, H) >= 700 ? 512 : 384 : 256;
}

static void d_map(surface_t *s)
{
    int ts = ui_map_square();
    if (map_page(s)) { /* a list covers the map: no squares are fetched for it */
        map_leave();
        return;
    }
    map_draw(s->px, s->stride, W, H, ts, G.set.light ? 0xFFE8E6E0u : 0xFFD8D6D0u);
    hit_add(0, 0, W, H, A_D_MAP, 0, HIT_CONTENT);
    G.dr.smax = 0;
    int64_t now = now_ms();
    int fresh = GPS.have && GPS.at && now - GPS.at < 30000;
    map_line(s, ts);
    if (GPS.have) { /* here */
        double x, y;
        map_xy(GPS.lat, GPS.lon, ts, &x, &y);
        float cx = (float)(W / 2.0 + x), cy = (float)(H / 2.0 + y), r = (float)(MAX(GPS.acc, 0) * map_metre(ts));
        if (cx > -2000 && cx < 3000 && cy > -2000 && cy < 3000) {
            if (r > (float)S(12) && r < 2000)
                draw_circle(s, cx, cy, r, 0x301A73E8u);
            if (fresh && GPS.speed > 1.2f && GPS.bearing >= 0) { /* the way it goes */
                float a = GPS.bearing * (float)M_PI / 180, k = (float)S(22), q = (float)S(9);
                draw_tri(s, cx + sinf(a) * k, cy - cosf(a) * k, cx + cosf(a) * q, cy + sinf(a) * q, cx - cosf(a) * q, cy - sinf(a) * q, 0xFF1A73E8u);
            }
            draw_circle(s, cx, cy, (float)S(11), 0xFFFFFFFFu);
            draw_circle(s, cx, cy, (float)S(8), fresh ? 0xFF1A73E8u : 0xFF80868Bu);
        }
    }
    draw_rect(s, 0, 0, W, D_STATUS, (P.low & 0xFFFFFF) | 0xD0000000u);
    /* where that is, or how far the receiver is */
    char a[96], b[96] = "";
    if (fresh) {
        snprintf(a, sizeof a, "%.5f\xC2\xB0 %c  %.5f\xC2\xB0 %c", fabs(GPS.lat), GPS.lat < 0 ? 'S' : 'N', fabs(GPS.lon), GPS.lon < 0 ? 'W' : 'E');
        int k = GPS.acc >= 0 ? snprintf(b, sizeof b, "\xC2\xB1%d m", (int)(GPS.acc + 0.5f)) : 0;
        if (GPS.speed >= 1)
            k += snprintf(b + k, sizeof b - (size_t)k, "%s%d km/h", k ? " \xC2\xB7 " : "", (int)(GPS.speed * 3.6f + 0.5f));
        if (GPS.alt != -1)
            snprintf(b + k, sizeof b - (size_t)k, "%s%d m high", k ? " \xC2\xB7 " : "", (int)floor(GPS.alt + 0.5));
    } else if (!gps_there()) {
        str_copy(a, sizeof a, "This device has no satellite receiver");
    } else {
        str_copy(a, sizeof a, GPS.fails > 1 ? "The satellite receiver does not answer" : "Looking for your position\xE2\x80\xA6");
        if (GPS.seen && GPS.above >= GPS.seen)
            snprintf(b, sizeof b, GPS.best < 25 ? "%d of %d satellites, weak. Try outdoors." : "%d of %d satellites, up to %d dB", GPS.seen, GPS.above, GPS.best);
        else if (GPS.seen)
            snprintf(b, sizeof b, "%d satellite%s, strongest %d dB. Best under open sky.", GPS.seen, GPS.seen == 1 ? "" : "s", GPS.best);
        else if (GPS.above)
            snprintf(b, sizeof b, "0 of %d satellites heard. Try outdoors.", GPS.above);
        else
            str_copy(b, sizeof b, "Try outdoors. It can take a few minutes.");
    }
    int ch = map_card_h(), cy = H - D_NAV - ch - S(8);
    if (!map_card(s, cy, ch)) {
        draw_rrect(s, S(12), cy, W - S(24), ch, S(20), P.cont);
        hit_add(S(12), cy, W - S(24), ch, A_NONE, 0, HIT_CONTENT);
        ic(s, fresh ? IC_LOCATION_ON : IC_SATELLITE_ALT, (float)S(40), (float)(cy + ch / 2), 24, P.prim, 1);
        text(s, 1, 15, S(66), b[0] ? cy + S(11) : mid(cy, ch, 1, 15), P.text, a, W - S(90));
        text(s, 0, 13, S(66), cy + S(34), P.dim, b, W - S(90));
    }
    int ty = map_top(s);
    int bx = W - S(38), by = cy - S(36);
    ibtn(s, bx, by, 52, IC_MY_LOCATION, G.dr.map_follow ? P.prim : P.high, G.dr.map_follow ? P.onprim : P.text, A_D_MAPBTN, 0, HIT_CONTENT);
    ibtn(s, bx, by - S(60), 44, IC_REMOVE, P.high, P.text, A_D_MAPBTN, 2, HIT_CONTENT);
    ibtn(s, bx, by - S(110), 44, IC_ADD, P.high, P.text, A_D_MAPBTN, 1, HIT_CONTENT);
    /* a length on the ground, and whose map it is */
    static const int len[] = { 2000000, 1000000, 500000, 200000, 100000, 50000, 20000, 10000, 5000, 2000, 1000, 500, 200, 100, 50, 20, 10, 5 };
    double m = map_metre(ts);
    int k = 0;
    while (k < (int)ARRAY_LEN(len) - 1 && len[k] * m > S(90))
        k++;
    int lw = (int)(len[k] * m), lx = S(16), ly = cy - S(10);
    snprintf(b, sizeof b, len[k] >= 1000 ? "%d km" : "%d m", len[k] >= 1000 ? len[k] / 1000 : len[k]);
    const char *cr = "\xC2\xA9 OpenStreetMap contributors";
    draw_rrect(s, S(10), ly - S(40), MAX(text_w(0, 11, cr), lw) + S(12), S(44), S(6), 0xC0FFFFFFu);
    text(s, 1, 11, lx, ly - S(37), 0xFF202124u, b, 0);
    draw_rect(s, lx, ly - S(21), lw, S(2), 0xFF202124u);
    text(s, 0, 11, lx, ly - S(16), 0xFF3C4043u, cr, 0);
    if (MAP.failed)
        pic_badge(s, W / 2 + text_w(1, 11, "No Internet: the map is not complete") / 2 + S(12), ty + S(34), "No Internet: the map is not complete", 0xC0000000u);
}
