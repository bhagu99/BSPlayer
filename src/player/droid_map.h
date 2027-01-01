/* droid_map.h - search, the way and guidance on the map. A part of droid_ui.h,
 * which includes it once. What the buttons do is in droid_map_logic.h. */

#define MAP_BLUE 0xFF1A73E8u

static const char *far_text(char *b, size_t n, double m)
{
    if (m < 975)
        snprintf(b, n, "%d m", m < 300 ? MAX((int)(m / 10 + 0.5), 1) * 10 : (int)(m / 50 + 0.5) * 50);
    else
        snprintf(b, n, m < 99500 ? "%.1f km" : "%.0f km", m / 1000);
    return b;
}
static const char *long_text(char *b, size_t n, double secs)
{
    int m = MAX((int)ceil(secs / 60), 1);
    if (m < 60)
        snprintf(b, n, "%d min", m);
    else
        snprintf(b, n, "%d h %d min", m / 60, m % 60);
    return b;
}
static double spot_far(const spot_t *p) /* metres from here */
{
    double x = (p->lon - GPS.lon) * cos((p->lat + GPS.lat) * M_PI / 360);
    return hypot(x, p->lat - GPS.lat) * 111319.49;
}

static void thick(surface_t *s, float x0, float y0, float x1, float y1, float r, uint32_t c)
{
    float dx = x1 - x0, dy = y1 - y0, l = hypotf(dx, dy);
    draw_circle(s, x1, y1, r, c);
    if (l < 0.01f)
        return;
    if (l > 48) { /* draw_tri looks at every pixel of the box around it: a long slanted one takes ten times longer */
        int n = (int)(l / 32);
        for (int i = 0; i < n; i++)
            thick(s, x0 + dx * (float)i / (float)n, y0 + dy * (float)i / (float)n, x0 + dx * (float)(i + 1) / (float)n, y0 + dy * (float)(i + 1) / (float)n, r, c);
        return;
    }
    dx *= r / l, dy *= r / l;
    draw_tri(s, x0 - dy, y0 + dx, x0 + dy, y0 - dx, x1 + dy, y1 - dx, c);
    draw_tri(s, x0 - dy, y0 + dx, x1 + dy, y1 - dx, x1 - dy, y1 + dx, c);
    draw_tri(s, x0 - dy, y0 + dx, x0 + dy, y0 - dx, x1 - dy, y1 + dx, c); /* once more, cut the other way: no seam */
    draw_tri(s, x0 + dy, y0 - dx, x1 + dy, y1 - dx, x1 - dy, y1 + dx, c);
}

/* what to do at a turn, as an arrow u pixels to each side */
static void turn_arrow(surface_t *s, const turn_t *t, float cx, float cy, float u, uint32_t c)
{
    static const float deg[] = { 0, 0, -45, -90, -135, 45, 90, 135 };
    float r = u * 0.15f, x = cx, y = cy, a = 0;
    if (t->kind == TURN_ARRIVE) {
        ic(s, IC_LOCATION_ON, cx, cy, (int)(u * 200 / (float)S(100)), c, 1);
        return;
    }
    if (t->kind == TURN_BACK) {
        float ox = cx + u * 0.45f, oy = cy - u * 0.25f;
        draw_circle(s, ox, cy + u * 0.85f, r, c);
        thick(s, ox, cy + u * 0.85f, ox, oy, r, c);
        for (int i = 1; i <= 12; i++) {
            float b = (float)M_PI * (float)i / 12, nx = cx + u * 0.45f * cosf(b), ny = cy - u * 0.25f - u * 0.45f * sinf(b);
            thick(s, ox, oy, nx, ny, r, c);
            ox = nx, oy = ny;
        }
        x = ox, y = oy, a = (float)M_PI;
    } else if (t->kind == TURN_ROUND) {
        float q = u * 0.38f, ox = cx + q, oy = cy;
        for (int i = 1; i <= 20; i++) {
            float b = 2 * (float)M_PI * (float)i / 20, nx = cx + q * cosf(b), ny = cy + q * sinf(b);
            thick(s, ox, oy, nx, ny, r, c);
            ox = nx, oy = ny;
        }
        thick(s, cx, cy + q, cx, cy + u * 0.9f, r, c);
        y = cy - q;
    } else {
        a = deg[CLAMP(t->kind, 0, TURN_SHARP_RIGHT)] * (float)M_PI / 180;
        x -= sinf(a) * u * 0.35f;
        y += a ? u * 0.05f : u * 0.1f;
        draw_circle(s, x, cy + u * 0.85f, r, c);
        thick(s, x, cy + u * 0.85f, x, y, r, c);
    }
    float l = t->kind == TURN_ROUND ? u * 0.25f : u * 0.45f, h = u * 0.42f, dx = sinf(a), dy = -cosf(a);
    thick(s, x, y, x + dx * l, y + dy * l, r, c);
    x += dx * l, y += dy * l;
    draw_tri(s, x + dx * h, y + dy * h, x - dy * h, y + dx * h, x + dy * h, y - dx * h, c);
}

/* the part of a line that is on the screen; 0 = none */
static int map_cut(double *x0, double *y0, double *x1, double *y1)
{
    const double e = S(40), lo[2] = { -e, -e }, hi[2] = { W + e, H + e }, p[2] = { *x0, *y0 }, d[2] = { *x1 - *x0, *y1 - *y0 };
    if (MAX(*x0, *x1) < -e || MIN(*x0, *x1) > W + e || MAX(*y0, *y1) < -e || MIN(*y0, *y1) > H + e)
        return 0; /* most of a long way */
    double a = 0, b = 1;
    for (int i = 0; i < 2; i++) {
        if (fabs(d[i]) < 1e-9) {
            if (p[i] < lo[i] || p[i] > hi[i])
                return 0;
            continue;
        }
        double t = (lo[i] - p[i]) / d[i], u = (hi[i] - p[i]) / d[i];
        a = MAX(a, MIN(t, u));
        b = MIN(b, MAX(t, u));
    }
    if (a >= b)
        return 0;
    *x0 = p[0] + a * d[0], *y0 = p[1] + a * d[1];
    *x1 = p[0] + b * d[0], *y1 = p[1] + b * d[1];
    return 1;
}

static void map_pin_at(surface_t *s, const spot_t *p, int ts)
{
    double x, y;
    map_xy(p->lat, p->lon, ts, &x, &y);
    if (fabs(x) > W || fabs(y) > H)
        return;
    ic(s, IC_LOCATION_ON, (float)(W / 2.0 + x), (float)(H / 2.0 + y) - (float)S(16), 44, 0xFFFFFFFFu, 1);
    ic(s, IC_LOCATION_ON, (float)(W / 2.0 + x), (float)(H / 2.0 + y) - (float)S(16), 38, 0xFFD93025u, 1);
}

/* the way, where it begins and where it ends */
static void map_line(surface_t *s, int ts)
{
    int sh = G.dr.map_sheet, way = RT.n > 1 && (RT.go || sh == MS_ROUTE);
    if (way) {
        double mx, my, sz = map_origin(ts, &mx, &my), ox = RT.ox * sz - mx, oy = RT.oy * sz - my + H / 2.0;
        ox += (ox > sz / 2 ? -sz : ox < -sz / 2 ? sz : 0) + W / 2.0;
        for (int pass = 0; pass < 2; pass++) {
            float r = (float)S(pass ? 6 : 9) / 2;
            uint32_t on = pass ? MAP_BLUE : 0xFF0B4FB3u, off = pass ? 0xFFAEB6C1u : 0xFF80868Bu;
            double px = ox + RT.pt[0] * sz, py = oy + RT.pt[1] * sz;
            float pa = 0, done = RT.go ? RT.done : -1;
            for (int i = 1; i < RT.n; i++) {
                double x = ox + RT.pt[2 * i] * sz, y = oy + RT.pt[2 * i + 1] * sz;
                if (i < RT.n - 1 && fabs(x - px) + fabs(y - py) < 2)
                    continue;
                float a = RT.at[i], f = a > pa ? CLAMP((done - pa) / (a - pa), 0.0f, 1.0f) : 0;
                double hx = px + (x - px) * f, hy = py + (y - py) * f, x0 = px, y0 = py, x1 = hx, y1 = hy;
                if (f > 0 && map_cut(&x0, &y0, &x1, &y1))
                    thick(s, (float)x0, (float)y0, (float)x1, (float)y1, r, off);
                x0 = hx, y0 = hy, x1 = x, y1 = y;
                if (f < 1 && map_cut(&x0, &y0, &x1, &y1))
                    thick(s, (float)x0, (float)y0, (float)x1, (float)y1, r, on);
                px = x, py = y, pa = a;
            }
        }
        if (!RT.go) { /* where it begins */
            float x = (float)(ox + RT.pt[0] * sz), y = (float)(oy + RT.pt[1] * sz);
            if (x > -50 && y > -50 && x < W + 50 && y < H + 50) {
                draw_circle(s, x, y, (float)S(8), 0xFF202124u);
                draw_circle(s, x, y, (float)S(5), 0xFFFFFFFFu);
            }
        }
    }
    if (RT.go)
        map_pin_at(s, &RT.dest, ts);
    else if (sh == MS_PLACE || sh == MS_ROUTE)
        map_pin_at(s, &G.dr.map_to, ts);
}

/* the lists that cover the map; 1 = one is open */
static int map_page(surface_t *s)
{
    droid_t *d = &G.dr;
    char a[200], b[64];
    if (d->map_sheet != MS_FOUND && d->map_sheet != MS_STEPS)
        return 0;
    draw_rect(s, 0, 0, W, H, C_BG);
    int y = D_STATUS + S(8), top = y + S(58);
    ibtn(s, S(28), y + S(25), 44, IC_ARROW_BACK, 0, P.text, A_D_MAPGO, MG_BACK, HIT_CONTENT);
    if (d->map_sheet == MS_FOUND) {
        field(s, S(54), y, W - S(66), S(50), FD_MAP, "Search here", IC_SEARCH, P.high);
        pg_begin(s, 0, W, top, d_bottom());
        pg.y += S(4);
        int old = strcmp(d->map_words, d->text[FD_MAP]) != 0;
        for (int i = 0; i < RT.nfound && d->text[FD_MAP][0]; i++) {
            const spot_t *p = &RT.found[i];
            if (GPS.have)
                snprintf(a, sizeof a, "%s%s%s", far_text(b, sizeof b, spot_far(p)), p->where[0] ? " \xC2\xB7 " : "", p->where);
            else
                str_copy(a, sizeof a, p->where);
            item(s, (it_t){ .icon = IC_LOCATION_ON, .ibg = P.scont, .ifg = P.onscont, .title = p->name, .sub = a, .action = A_D_MAPROW, .arg = RT.found_gen * 16 + i }, !i,
                 i == RT.nfound - 1);
        }
        const char *t = !d->text[FD_MAP][0] ? "The name of a place, a street or a town. You can also hold a finger on the map to choose a place there."
                        : RT.searching      ? "Searching\xE2\x80\xA6"
                        : old               ? "Enter searches."
                        : RT.search_failed  ? "No answer. Check the Internet connection."
                        : RT.asked && !RT.nfound ? "Nothing was found."
                                                 : "";
        if (t[0])
            para(s, t, P.dim);
        if (RT.nfound || !t[0] || !d->text[FD_MAP][0])
            para(s, "Search: Photon by komoot, with the data of \xC2\xA9 OpenStreetMap contributors. It gets your words and about where the map is.", P.outline);
        pg_end(s);
        return 1;
    }
    snprintf(a, sizeof a, "To %s", RT.dest.name);
    text(s, 1, 18, S(58), y + S(4), P.text, a, W - S(74));
    char l[32];
    snprintf(a, sizeof a, "%s \xC2\xB7 %s", long_text(b, sizeof b, RT.secs), far_text(l, sizeof l, RT.len));
    text(s, 0, 13, S(58), y + S(30), P.dim, a, W - S(74));
    pg_begin(s, 0, W, top, H - D_NAV);
    for (int i = 0; i < RT.nturn; i++) {
        const turn_t *t = &RT.turn[i];
        int h = S(62), now = RT.go && i == RT.next, past = RT.go && i < RT.next;
        if (pg_vis(h)) {
            card(s, S(12), pg.y, W - S(24), h, i ? S(5) : S(22), i == RT.nturn - 1 ? S(22) : S(5), now ? P.scont : P.cont);
            uint32_t c = past ? P.outline : now ? P.onscont : P.text;
            turn_arrow(s, t, (float)S(42), (float)(pg.y + h / 2), (float)S(15), past ? P.outline : now ? P.onscont : P.prim);
            far_text(b, sizeof b, t->at - (i ? RT.turn[i - 1].at : 0));
            int bw = text_w(0, 13, b);
            text(s, 0, 13, W - S(28) - bw, mid(pg.y, h, 0, 13), P.dim, b, 0);
            turn_words(t, a, sizeof a);
            const char *road = t->kind == TURN_ARRIVE ? RT.dest.name : t->road;
            text(s, 1, 15, S(72), road[0] ? pg.y + S(11) : mid(pg.y, h, 1, 15), c, a, W - S(112) - bw);
            text(s, 0, 13, S(72), pg.y + S(34), P.dim, road, W - S(112) - bw);
        }
        pg.y += h + S(2);
    }
    pg_end(s);
    return 1;
}

/* the card at the bottom: how high it is */
static int map_card_h(void)
{
    return RT.go ? S(96) : G.dr.map_sheet == MS_PLACE ? S(146) : G.dr.map_sheet == MS_ROUTE ? S(196) : S(62);
}
static int map_ready(void) /* the way that is asked for is there */
{
    return RT.n > 1 && !RT.routing && !RT.route_failed && RT.way == G.dr.map_way;
}
/* 1 = drawn; 0 = the usual one with the position */
static int map_card(surface_t *s, int cy, int ch)
{
    droid_t *d = &G.dr;
    char a[200], b[64], l[48];
    int x = S(12), w = W - S(24), sh = d->map_sheet;
    if (!RT.go && sh != MS_PLACE && sh != MS_ROUTE)
        return 0;
    draw_rrect(s, x, cy, w, ch, S(24), P.cont);
    hit_add(x, cy, w, ch, A_NONE, 0, HIT_CONTENT);
    if (RT.go) {
        int bw = btn_w(RT.arrived ? "Done" : "End", 0);
        btn(s, x + w - bw - S(14), cy + S(26), bw, S(44), RT.arrived ? "Done" : "End", 0, RT.arrived ? B_FILLED : B_DANGER, A_D_MAPGO, MG_END, HIT_CONTENT);
        ibtn(s, x + w - bw - S(44), cy + S(48), 44, IC_SORT, 0, P.text, A_D_MAPGO, MG_STEPS, HIT_CONTENT);
        int room = w - bw - S(88);
        if (RT.arrived) {
            text(s, 1, 20, x + S(18), cy + S(20), P.text, "You are there", room);
            text(s, 0, 14, x + S(18), cy + S(52), P.dim, RT.dest.name, room);
            return 1;
        }
        float left, m = route_left(&left);
        text(s, 1, 22, x + S(18), cy + S(17), P.text, long_text(a, sizeof a, left), room);
        if (GPS.at && now_ms() - GPS.at < 30000) {
            clock_text(l, sizeof l, time(NULL) + (time_t)left, 1);
            snprintf(a, sizeof a, "%s \xC2\xB7 there at %s", far_text(b, sizeof b, m), l);
        } else
            snprintf(a, sizeof a, "%s \xC2\xB7 position is lost", far_text(b, sizeof b, m));
        text(s, 0, 14, x + S(18), cy + S(52), P.dim, a, room);
        return 1;
    }
    ibtn(s, x + w - S(28), cy + S(28), 40, IC_CLOSE, 0, P.dim, A_D_MAPGO, MG_CLOSE, HIT_CONTENT);
    if (sh == MS_PLACE) {
        text(s, 1, 18, x + S(18), cy + S(14), P.text, d->map_to.name, w - S(74));
        text(s, 0, 14, x + S(18), cy + S(40), P.dim, d->map_to.where, w - S(36));
        if (GPS.have) {
            snprintf(a, sizeof a, "%s from you", far_text(b, sizeof b, spot_far(&d->map_to)));
            text(s, 0, 14, x + S(18), cy + S(61), P.dim, a, w - S(36));
        }
        int bw = (w - S(40)) / 2, y = cy + ch - S(56);
        btn(s, x + S(14), y, bw, S(44), "Directions", IC_NAVIGATION, B_FILLED, A_D_MAPGO, MG_WAY, HIT_CONTENT);
        btn(s, x + S(26) + bw, y, bw, S(44), "Start here", 0, B_TONAL, A_D_MAPGO, MG_FROM, HIT_CONTENT);
        return 1;
    }
    static const char *const way[] = { "Car", "Bicycle", "On foot" };
    for (int i = 0, cx = x + S(14); i < ROUTE_WAYS; i++) {
        int bw = text_w(1, 14, way[i]) + S(30);
        btn(s, cx, cy + S(12), bw, S(36), way[i], 0, d->map_way == i ? B_FILLED : B_TONAL, A_D_MAPGO, MG_CAR + i, HIT_CONTENT);
        cx += bw + S(8);
    }
    snprintf(a, sizeof a, "%s \xE2\x86\x92 %s", d->map_from_set ? d->map_from.name : GPS.at && now_ms() - GPS.at < 300000 ? "From you" : "From your last known position", d->map_to.name);
    text(s, 0, 14, x + S(18), cy + S(60), P.dim, a, w - S(36));
    int y = cy + S(84), by = cy + ch - S(56);
    if (!map_ready()) {
        text(s, 1, 17, x + S(18), y + S(6), P.text, RT.route_failed == 2 ? "There is no way to this place" : RT.route_failed ? "No answer. Is there Internet?" : "Looking for the way\xE2\x80\xA6",
             w - S(36));
        if (RT.route_failed)
            btn(s, x + S(14), by, btn_w("Try again", 0), S(44), "Try again", 0, B_TONAL, A_D_MAPGO, MG_CAR + d->map_way, HIT_CONTENT);
        return 1;
    }
    int tw = text(s, 1, 24, x + S(18), y, P.prim, long_text(a, sizeof a, RT.secs), 0);
    snprintf(a, sizeof a, "%s", far_text(b, sizeof b, RT.len));
    if (RT.gap > 500) {
        char e[96];
        snprintf(e, sizeof e, "The last road ends %s before it", far_text(l, sizeof l, RT.gap));
        text(s, 0, 13, x + S(18), y + S(32), P.err, e, w - S(36));
    }
    text(s, 0, 17, x + S(30) + tw, y + S(6), P.text, a, 0);
    int bw = (w - S(40)) / 2;
    btn(s, x + S(14), by, bw, S(44), "Start", IC_NAVIGATION, B_FILLED, A_D_MAPGO, MG_GO, HIT_CONTENT);
    btn(s, x + S(26) + bw, by, bw, S(44), "Steps", IC_SORT, B_TONAL, A_D_MAPGO, MG_STEPS, HIT_CONTENT);
    return 1;
}

/* above the map: the search, or what comes next. Returns where it ends. */
static int map_top(surface_t *s)
{
    int y = D_STATUS + S(8), x = S(12), w = W - S(24);
    char a[200], b[32];
    if (!RT.go) {
        if (G.dr.map_sheet == MS_ROUTE)
            return D_STATUS;
        field(s, x, y, w, S(50), FD_MAP, "Search here", IC_SEARCH, P.cont);
        return y + S(50);
    }
    if (RT.arrived || !RT.nturn)
        return D_STATUS;
    const turn_t *t = &RT.turn[CLAMP(RT.next, 0, RT.nturn - 1)];
    int h = S(92);
    uint32_t bg = 0xFF0B6E4Fu, fg = 0xFFFFFFFFu;
    draw_rrect(s, x, y, w, h, S(24), bg);
    hit_add(x, y, w, h, A_D_MAPGO, MG_STEPS, HIT_CONTENT);
    if (RT.lost > 3) {
        text(s, 1, 18, x + S(22), y + S(22), fg, "You left the way", w - S(44));
        text(s, 0, 14, x + S(22), y + S(50), fg, RT.route_failed && !RT.routing ? "No Internet for a new one" : "Looking for a new one\xE2\x80\xA6", w - S(44));
        return y + h;
    }
    turn_arrow(s, t, (float)(x + S(46)), (float)(y + h / 2), (float)S(28), fg);
    int tx = x + S(92), room = w - S(106), tw = text(s, 1, 26, tx, y + S(12), fg, far_text(b, sizeof b, MAX(t->at - RT.done, 0)), 0);
    turn_words(t, a, sizeof a);
    text(s, 1, 15, tx + tw + S(10), y + S(22), fg, a, room - tw - S(10));
    text(s, 0, 16, tx, y + S(54), 0xFFE6F4EAu, t->kind == TURN_ARRIVE ? RT.dest.name : t->road[0] ? t->road : "", room);
    return y + h;
}
