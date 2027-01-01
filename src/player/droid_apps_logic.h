/* droid_apps_logic.h - what the buttons and the finger do in Camera, Photos and Map, and when the
 * camera and the satellite receiver run. A part of droid_logic.h, which includes it once. */

#define CAMERA_DIR "/media/phone/DCIM/Camera"

static void photos_refresh(void)
{
    static char mnt[MAX_VOLUMES][512];
    const char *r[MAX_VOLUMES];
    volume_t v;
    int n = 0;
    while (n < MAX_VOLUMES && nth_volume(n, &v)) {
        str_copy(mnt[n], sizeof mnt[n], v.mnt);
        r[n] = mnt[n];
        n++;
    }
    photos_look(r, n);
}

/* nothing lies over the view, and somebody can see it */
static int app_seen(int v)
{
    return droid_on() && G.view == v && !PH.dark && !G.dr.lock && !G.dr.drawer && !G.dr.recents && !G.vp.active && !G.game_full && !G.dc_full &&
           !(PHN.ncalls && !G.dr.call_small);
}

static void photo_open(int i)
{
    const photo_t *v;
    int n = photos_list(&v);
    droid_t *d = &G.dr;
    if (i < 0 || i >= n)
        return;
    d->ph_idx = i;
    str_copy(d->ph_path, sizeof d->ph_path, v[i].path);
    d->ph_zoom = 1;
    d->ph_x = d->ph_y = 0;
    d->ph_dx = 0;
    G.dirty |= DIRTY_FULL;
}
static void photo_close(void)
{
    G.dr.ph_path[0] = 0;
    photos_forget();
}
/* the list has changed: the open photo is somewhere else in it */
static void photo_find(void)
{
    const photo_t *v;
    int n = photos_list(&v), i = 0;
    if (!G.dr.ph_path[0])
        return;
    while (i < n && strcmp(v[i].path, G.dr.ph_path))
        i++;
    if (i == n && G.dialog == DLG_PHOTO_DELETE)
        G.dialog = DLG_NONE; /* it asked about the one that has gone */
    if (i < n)
        G.dr.ph_idx = i;
    else if (n)
        photo_open(MIN(G.dr.ph_idx, n - 1));
    else
        photo_close();
}

static void camera_shoot(void)
{
    G.dr.cam_at = 0;
    if (cam_shoot(CAMERA_DIR, cam_side()) < 0 && CAM.state == CAM_ON && !CAM.shooting)
        toast("No photo: %s", CAM.err);
    G.dirty |= DIRTY_FULL;
}

static void camera_button(int a, int x, int y)
{
    droid_t *d = &G.dr;
    switch (a) {
    case 0:
        if (d->cam_at)
            d->cam_at = 0; /* a second tap stops the clock */
        else if (d->cam_timer && CAM.state == CAM_ON)
            d->cam_at = now_ms() + (d->cam_timer == 2 ? 10000 : 3000);
        else
            camera_shoot();
        break;
    case 1:
        if (!CAM.shooting && CAM.state != CAM_STARTING) { /* one after the other: the driver needs its time */
            d->cam_at = 0;
            cam_open(!CAM.front);
        }
        break;
    case 2: cam_flash((CAM.flash + 1) % 3); break;
    case 3: d->cam_timer = (d->cam_timer + 1) % 3; break;
    case 4:
        photos_refresh();
        droid_push(V_PHOTOS);
        photo_close();
        if (CAM.last[0]) { /* the newest photo, large */
            const photo_t *v;
            int n = photos_list(&v);
            for (int i = 0; i < n && i < 50; i++)
                if (!strcmp(v[i].path, CAM.last)) {
                    photo_open(i);
                    d->ph_bars = 1;
                    break;
                }
        }
        break;
    case 5:
        if (CAM.state == CAM_FAILED)
            cam_open(CAM.front);
        else if (CAM.state == CAM_ON && !CAM.front) {
            cam_focus();
            d->cam_ring = 1;
            d->cam_rx = x;
            d->cam_ry = y;
            d->cam_ring_until = now_ms() + 900;
        }
        break;
    }
    G.dirty |= DIRTY_FULL;
}

/* 1 = the volume key took a photo */
static int camera_key(void)
{
    if (!app_seen(V_CAMERA) || G.dr.shade || CAM.state != CAM_ON)
        return 0;
    G.dr.idle = now_ms();
    camera_button(0, 0, 0);
    return 1;
}

/* a place on the photo stays on the screen */
static void photo_limit(void)
{
    droid_t *d = &G.dr;
    surface_t *s = gfx_surface();
    if (!s || !d->ph_w || !d->ph_h)
        return;
    float f = MIN((float)s->w / (float)d->ph_w, (float)s->h / (float)d->ph_h) * d->ph_zoom;
    float mx = MAX(0, ((float)d->ph_w * f - (float)s->w) / 2), my = MAX(0, ((float)d->ph_h * f - (float)s->h) / 2);
    d->ph_x = CLAMP(d->ph_x, -mx, mx);
    d->ph_y = CLAMP(d->ph_y, -my, my);
}

/* two taps at one place, quickly */
static int second_tap(int x, int y)
{
    droid_t *d = &G.dr;
    int64_t now = now_ms();
    int two = now - d->tap_at < 350 && abs(x - d->tap_x) < droid_dp(40) && abs(y - d->tap_y) < droid_dp(40);
    d->tap_at = two ? 0 : now;
    d->tap_x = x;
    d->tap_y = y;
    return two;
}

static void photo_tap(int x, int y)
{
    droid_t *d = &G.dr;
    surface_t *s = gfx_surface();
    d->ph_bars = !d->ph_bars;
    if (second_tap(x, y) && s && d->ph_w) {
        if (d->ph_zoom > 1) {
            d->ph_zoom = 1;
            d->ph_x = d->ph_y = 0;
        } else { /* at least as large as the screen, around the finger */
            float a = (float)s->w / (float)d->ph_w, b = (float)s->h / (float)d->ph_h, z = MAX(MAX(a, b) / MIN(a, b), 2.5f);
            d->ph_zoom = z;
            d->ph_x = -((float)x - (float)s->w / 2) * (z - 1);
            d->ph_y = -((float)y - (float)s->h / 2) * (z - 1);
            d->ph_bars = 0;
            photo_limit();
        }
    }
    G.dirty |= DIRTY_FULL;
}

static void map_button(int a)
{
    int ts = ui_map_square();
    if (a) {
        map_zoom(a == 1 ? 1 : -1, 0, 0, ts);
    } else {
        G.dr.map_follow = 1;
        if (GPS.have) {
            MAP.lat = GPS.lat;
            MAP.lon = GPS.lon;
            MAP.z = MAX(MAP.z, 16);
        } else if (gps_there())
            toast("Your position is not known yet. It is shown as soon as it is found");
    }
    G.dirty |= DIRTY_FULL;
}

/* the finger draws the map or a photo along. 1 = it is used */
static int apps_drag_begin(void)
{
    droid_t *d = &G.dr;
    if (d->press.action == A_D_MAP) {
        d->map_follow = 0;
        d->mode = DM_PAN;
    } else if (d->press.action == A_D_PHOTOV && (d->ph_zoom > 1 || abs(G.mouse_x - d->x0) > abs(G.mouse_y - d->y0)))
        d->mode = DM_PAN;
    else
        return 0;
    d->x0 = d->lx = G.mouse_x;
    d->y0 = d->pan_y = G.mouse_y;
    return 1;
}
/* two fingers on the map or a photo */
static void apps_pinch(int phase, int ax, int ay, int bx, int by)
{
    static int on; /* 1 = on the map, 2 = on a photo */
    static double was, lx, ly;
    droid_t *d = &G.dr;
    surface_t *s = gfx_surface();
    double dist = MAX(hypot(ax - bx, ay - by), 20), x = (ax + bx) / 2.0, y = (ay + by) / 2.0;
    if (!phase || !s) {
        if (on) {
            on = MAP.moving = 0;
            G.dirty |= DIRTY_FULL;
        }
        return;
    }
    x -= s->w / 2, y -= s->h / 2;
    if (phase == 1) {
        on = !d->down ? 0 : d->press.action == A_D_MAP && G.view == V_MAP ? 1 : d->press.action == A_D_PHOTOV && d->ph_path[0] ? 2 : 0;
        if (on) { /* not a tap, and one finger does not move it */
            d->mode = DM_SWIPED;
            d->moved = 1;
            d->pressed = d->ph_dx = 0;
            MAP.moving = G.view == V_MAP;
        }
    } else if (phase == 2 && on == 1 && G.view == V_MAP) {
        int ts = ui_map_square();
        if (d->map_follow) /* stays in the middle */
            map_scale(dist / was, 0, 0, ts);
        else {
            map_pan(lx - x, ly - y, ts);
            map_scale(dist / was, x, y, ts);
        }
        G.dirty |= DIRTY_FULL;
    } else if (phase == 2 && on == 2 && G.view == V_PHOTOS) {
        float z = CLAMP(d->ph_zoom * (float)(dist / was), 1.0f, 8.0f), f = z / d->ph_zoom;
        d->ph_x = (float)x - ((float)lx - d->ph_x) * f;
        d->ph_y = (float)y - ((float)ly - d->ph_y) * f;
        d->ph_zoom = z;
        d->ph_bars = 0;
        photo_limit();
        G.dirty |= DIRTY_FULL;
    }
    was = dist, lx = x, ly = y;
}

static void apps_drag(void)
{
    droid_t *d = &G.dr;
    int dx = G.mouse_x - d->lx, dy = G.mouse_y - d->pan_y;
    d->lx = G.mouse_x;
    d->pan_y = G.mouse_y;
    if (!dx && !dy)
        return;
    if (d->press.action == A_D_MAP)
        map_pan(-dx, -dy, ui_map_square());
    else if (d->ph_zoom > 1) {
        d->ph_x += (float)dx;
        d->ph_y += (float)dy;
        photo_limit();
    } else {
        const photo_t *v;
        int n = photos_list(&v);
        d->ph_dx = G.mouse_x - d->x0;
        if ((d->ph_dx > 0 && !d->ph_idx) || (d->ph_dx < 0 && d->ph_idx >= n - 1))
            d->ph_dx /= 4; /* there is no other one */
    }
    G.dirty |= DIRTY_FULL;
}
static void apps_drag_end(int64_t ms)
{
    droid_t *d = &G.dr;
    surface_t *s = gfx_surface();
    if (d->press.action != A_D_PHOTOV || d->ph_zoom > 1 || !s)
        return;
    const photo_t *v;
    int n = photos_list(&v), dx = d->ph_dx, go = abs(dx) > s->w / 3 || (abs(dx) > droid_dp(30) && ms < 250) ? (dx < 0 ? 1 : -1) : 0;
    if (d->ph_idx + go < 0 || d->ph_idx + go >= n)
        go = 0;
    int to = go ? -go * (s->w + droid_dp(16)) : 0;
    int64_t t0 = now_ms();
    for (float t = 0; t < 1 && gfx_ready() && !no_display;) { /* the rest of the way */
        t = MIN((float)(now_ms() - t0) / 160.0f, 1.0f);
        d->ph_dx = dx + (int)((float)(to - dx) * (1 - (1 - t) * (1 - t)));
        if (d->ph_dx)
            ui_render(1);
    }
    d->ph_dx = 0;
    if (go)
        photo_open(d->ph_idx + go);
    G.dirty |= DIRTY_FULL;
}

static void photo_delete(const char *path) /* the one that was asked about, not one that took its place */
{
    if (!path[0] || strcmp(path, G.dr.ph_path))
        return;
    if (photos_delete(G.dr.ph_path) < 0)
        toast("The photo could not be deleted: %s", strerror(errno));
    else
        photo_find();
    G.dirty |= DIRTY_FULL;
}

/* something has come from the camera, the photos or the map */
static void apps_events(void)
{
    int c = cam_take(), p = photos_take(), m = map_take(), g = gps_take();
    map_answers();
    static int64_t guided; /* satellites are reported as well: only a new position counts */
    if (g && GPS.at != guided) {
        guided = GPS.at;
        map_guide();
    }
    if (c & CAM_SAVED) {
        if (CAM.err[0])
            toast("%s", CAM.err);
        else
            photos_refresh();
    }
    if (c & CAM_CHANGED)
        G.dirty |= DIRTY_FULL;
    if (c & CAM_PICTURE)
        G.dirty |= DIRTY_VIDEO;
    if (p) {
        photo_find();
        if (G.view == V_PHOTOS || G.view == V_CAMERA)
            G.dirty |= DIRTY_FULL;
    }
    if (g && GPS.at && G.dr.map_follow && G.view == V_MAP && !G.dr.down) {
        static int first;
        MAP.lat = GPS.lat;
        MAP.lon = GPS.lon;
        if (!first) {
            first = 1;
            MAP.z = MAX(MAP.z, 16);
        }
    }
    if ((g || m) && G.view == V_MAP)
        G.dirty |= DIRTY_FULL;
}

/* what is on each disk */
static void storage_count(void)
{
    static volume_t v[MAX_VOLUMES];
    const char *m[MAX_VOLUMES];
    int n = 0;
    while (n < MAX_VOLUMES && nth_volume(n, &v[n])) {
        m[n] = v[n].mnt;
        n++;
    }
    storage_scan(m, n, G.data_dir);
}

/* its page, on every board */
static int storage_tick(int timeout)
{
    int64_t now = now_ms();
    static int64_t st_at, st_scan;
    static int st_was;
    int st = app_seen(V_DEVICES) || (app_seen(V_SETTINGS) && G.dr.set_page == SP_STORAGE);
    if (st && (!st_was || storage_changed))
        st_at = 0;
    if (st && !st_was)
        st_scan = 0;
    st_was = st;
    if (st && now >= st_at) { /* the memory changes all the time */
        st_at = now + (storage_busy() ? 500 : 3000);
        if ((now >= st_scan || storage_changed) && !storage_busy()) {
            st_scan = now + 60000;
            storage_changed = 0;
            storage_count();
        }
        G.dirty |= DIRTY_FULL;
    }
    if (st)
        timeout = MIN(timeout, (int)MAX(st_at - now, 1));
    return timeout;
}

static int apps_tick(int timeout)
{
    droid_t *d = &G.dr;
    int64_t now = now_ms();
    static int was = -1;
    static int64_t gps_until;
    if (was != G.view) {
        if (G.view == V_PHOTOS || G.view == V_CAMERA)
            photos_refresh();
        if (was == V_PHOTOS)
            photo_close();
        if (was == V_MAP)
            map_save();
        was = G.view;
    }
    /* the camera runs only while it is looked at */
    if (app_seen(V_CAMERA)) {
        if (CAM.state == CAM_OFF) {
            cam_open(CAM.front);
            G.dirty |= DIRTY_FULL;
        }
    } else if (CAM.state != CAM_OFF && !CAM.shooting) {
        cam_close();
        d->cam_at = d->cam_ring = 0;
    }
    if (CAM.state != CAM_OFF) {
        if (cam_tick())
            G.dirty |= DIRTY_FULL;
        if (d->cam_at && now >= d->cam_at)
            camera_shoot();
        if (d->cam_at) {
            G.dirty |= DIRTY_VIDEO;
            timeout = MIN(timeout, 200);
        }
        if (d->cam_ring && now > d->cam_ring_until) {
            d->cam_ring = 0;
            G.dirty |= DIRTY_VIDEO;
        } else if (d->cam_ring)
            timeout = MIN(timeout, 100);
    }
    if (!app_seen(V_MAP)) {
        MAP.moving = 0; /* the screen may have gone dark under two fingers */
        map_leave();    /* nothing is fetched for a map that nobody sees, also during guidance */
    }
    /* the receiver goes on for a moment: to start it again takes time */
    timeout = map_tick(timeout);
    if (app_seen(V_MAP) || (map_guiding() && !PH.dark)) {
        gps_until = now + 20000;
        gps_on(1);
        if (gps_tick())
            timeout = MIN(timeout, 100);
        static int fresh;
        int f = GPS.at && now - GPS.at < 30000;
        if (f != fresh) {
            fresh = f;
            G.dirty |= DIRTY_FULL;
        }
    } else if (GPS.on && (PH.dark || now > gps_until)) /* dark: at once, the phone may sleep before the moment is over */
        gps_on(0);
    return timeout;
}
