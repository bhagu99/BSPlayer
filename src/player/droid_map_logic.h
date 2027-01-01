/* droid_map_logic.h - what happens on the map: search, the way, guidance.
 * A part of droid_logic.h, which includes it once. */

static int map_buzzed = -1;

/* no way any more. A search that is given up is asked again when the list is open. */
static void map_clear(void)
{
    if (RT.searching)
        G.dr.map_words[0] = 0;
    route_clear();
}

static void map_look(double lat, double lon)
{
    G.dr.map_follow = 0;
    MAP.lat = lat;
    MAP.lon = lon;
    MAP.k = 1;
}

/* the whole way between what is above and below the map */
static void map_fit_way(void)
{
    surface_t *s = gfx_surface();
    if (!s || RT.n < 2)
        return;
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (int i = 0; i < RT.n; i++) {
        x0 = MIN(x0, RT.pt[2 * i]), x1 = MAX(x1, RT.pt[2 * i]);
        y0 = MIN(y0, RT.pt[2 * i + 1]), y1 = MAX(y1, RT.pt[2 * i + 1]);
    }
    int top = droid_dp(70), low = droid_dp(290), ts = ui_map_square();
    G.dr.map_follow = 0;
    map_fit(RT.ox + x0, RT.oy + y0, RT.ox + x1, RT.oy + y1, s->w - droid_dp(70), MAX(s->h - top - low, 50), ts);
    map_pan(0, (low - top) / 2.0, ts);
}

static void map_ask_way(void)
{
    droid_t *d = &G.dr;
    if (!d->map_from_set && !GPS.have) {
        toast("Your position is not known yet. Search for the place you start from, too, and touch Start here");
        return;
    }
    map_clear();
    d->map_sheet = MS_ROUTE;
    d->map_asked = now_ms();
    route_find(&d->map_to, d->map_from_set ? d->map_from.lat : GPS.lat, d->map_from_set ? d->map_from.lon : GPS.lon, d->map_way);
}

static void map_search_now(void)
{
    droid_t *d = &G.dr;
    const char *t = d->text[FD_MAP];
    while (*t == ' ')
        t++;
    str_copy(d->map_words, sizeof d->map_words, d->text[FD_MAP]);
    if (*t)
        route_search(t, MAP.lat, MAP.lon);
}

static void map_choose(const spot_t *p)
{
    G.dr.map_to = *p;
    G.dr.map_sheet = MS_PLACE;
    droid_unfocus();
}

static void map_row(int i)
{
    if (i / 16 != RT.found_gen) /* another list came while the finger was down */
        return;
    i %= 16;
    if (i < 0 || i >= RT.nfound)
        return;
    map_choose(&RT.found[i]);
    map_look(RT.found[i].lat, RT.found[i].lon);
    MAP.z = CLAMP(MAP.z, 15, 17);
}

/* a finger that rests on the map chooses the place under it */
static void map_hold(int x, int y)
{
    surface_t *s = gfx_surface();
    spot_t p = { .name = "Place on the map" };
    if (!s || RT.go)
        return;
    map_at(x - s->w / 2, y - s->h / 2, ui_map_square(), &p.lat, &p.lon);
    snprintf(p.where, sizeof p.where, "%.5f\xC2\xB0 %c  %.5f\xC2\xB0 %c", fabs(p.lat), p.lat < 0 ? 'S' : 'N', fabs(p.lon), p.lon < 0 ? 'W' : 'E');
    if (G.dr.map_sheet == MS_ROUTE)
        map_clear();
    map_choose(&p);
}

/* one step back; 0 = there is none */
static int map_back(void)
{
    droid_t *d = &G.dr;
    switch (d->map_sheet) {
    case MS_STEPS: d->map_sheet = RT.go ? MS_NONE : MS_ROUTE; break;
    case MS_ROUTE:
        map_clear();
        d->map_sheet = MS_PLACE;
        break;
    case MS_FOUND: case MS_PLACE: d->map_sheet = MS_NONE; break;
    default: return 0;
    }
    droid_unfocus();
    return 1;
}

static void map_go(int a)
{
    droid_t *d = &G.dr;
    switch (a) {
    case MG_BACK: map_back(); break;
    case MG_CLOSE:
        map_clear();
        d->map_sheet = MS_NONE;
        d->map_from_set = 0;
        d->text[FD_MAP][0] = 0;
        break;
    case MG_WAY: map_ask_way(); break;
    case MG_FROM:
        d->map_from = d->map_to;
        d->map_from_set = 1;
        if (!GPS.have)
            gps_hint(d->map_to.lat, d->map_to.lon);
        d->map_sheet = MS_NONE;
        d->text[FD_MAP][0] = 0;
        toast("The way begins there. Now choose where to go");
        break;
    case MG_CAR: case MG_CAR + 1: case MG_CAR + 2:
        d->map_way = a - MG_CAR;
        map_ask_way();
        break;
    case MG_GO:
        if (!GPS.at || now_ms() - GPS.at > 60000) {
            toast("Your position is not known yet. Guidance can start as soon as it is found");
            break;
        }
        RT.go = 1;
        RT.arrived = RT.lost = 0;
        map_buzzed = -1;
        d->map_sheet = MS_NONE;
        d->map_follow = 1;
        MAP.lat = GPS.lat, MAP.lon = GPS.lon;
        MAP.z = d->map_way == ROUTE_CAR ? 16 : 17;
        MAP.k = 1;
        d->idle = now_ms();
        if (d->map_from_set) { /* that one began elsewhere */
            d->map_from_set = 0;
            d->map_asked = now_ms();
            route_find(&d->map_to, GPS.lat, GPS.lon, d->map_way);
        } else
            route_follow(GPS.lat, GPS.lon, GPS.acc);
        if (RT.lost) { /* it began at an old position */
            d->map_asked = now_ms();
            route_find(&d->map_to, GPS.lat, GPS.lon, d->map_way);
        }
        break;
    case MG_STEPS:
        d->map_sheet = MS_STEPS;
        droid_top();
        break;
    case MG_END:
        map_clear();
        d->map_sheet = MS_NONE;
        d->text[FD_MAP][0] = 0;
        break;
    }
    G.dirty |= DIRTY_FULL;
}

/* a new position during guidance */
static void map_guide(void)
{
    if (!RT.go || RT.arrived || !GPS.at || RT.n < 2)
        return;
    route_follow(GPS.lat, GPS.lon, GPS.acc);
    int64_t now = now_ms();
    if (RT.arrived) {
        phone_buzz(600);
        if (G.view != V_MAP)
            toast("You are there: %s", RT.dest.name);
        return;
    }
    if (RT.lost > 3) { /* not more than every 15 seconds: the service is for everybody */
        if (!RT.routing && now - G.dr.map_asked > 15000) {
            G.dr.map_asked = now;
            route_find(&RT.dest, GPS.lat, GPS.lon, RT.way);
        }
        return;
    }
    if (RT.nturn && RT.next != map_buzzed) {
        const turn_t *t = &RT.turn[RT.next];
        float left = t->at - RT.done;
        if (left < (RT.way == ROUTE_FOOT ? 30 : MAX(80, GPS.speed * 12))) { /* about 12 seconds before it */
            char w[80];
            map_buzzed = RT.next;
            phone_buzz(250);
            if (G.view != V_MAP)
                toast("%s%s%s", turn_words(t, w, sizeof w), t->road[0] ? ": " : "", t->road);
        }
    }
}

static int map_guiding(void)
{
    return RT.go && !RT.arrived;
}

/* answers that have come */
static void map_answers(void)
{
    if (!route_take())
        return;
    if (RT.go && !RT.routing && !RT.route_failed) { /* a new way */
        map_buzzed = -1;
        map_guide();
    } else if (G.dr.map_sheet == MS_ROUTE && !RT.routing && !RT.route_failed)
        map_fit_way();
    if (G.view == V_MAP)
        G.dirty |= DIRTY_FULL;
}

/* searches while typing, when the fingers stop for a moment */
static int map_tick(int timeout)
{
    static char seen[200];
    static int64_t at;
    droid_t *d = &G.dr;
    if (d->field != FD_MAP || d->map_sheet != MS_FOUND)
        return timeout;
    const char *t = d->text[FD_MAP];
    int64_t now = now_ms();
    if (strncmp(seen, t, sizeof seen - 1)) {
        str_copy(seen, sizeof seen, t);
        at = now;
    }
    if (strlen(t) >= 3 && strncmp(d->map_words, t, sizeof d->map_words - 1)) {
        if (now - at >= 800) {
            map_search_now();
            G.dirty |= DIRTY_FULL;
        } else
            timeout = MIN(timeout, (int)(801 - (now - at)));
    }
    return timeout;
}
