/* bsp-bt: Bluetooth on the Galaxy Grand Duos.
 *
 * Runs Android's own Bluetooth library (bluetooth.default.so, read from the
 * phone) without Android's Java part, for the player: pairing, music to
 * headphones and speakers (A2DP), their buttons and titles (AVRCP), calls on a
 * headset (hands-free). The player connects to the abstract socket "bspbt";
 * one event or command per line, fields separated by tabs. Sound comes over
 * "bspbt-pcm": 16 bit stereo at 44.1 kHz, no header.
 *
 * events:
 *   state ON VISIBLE SEARCHING NAME
 *   dev ADDR PAIRED CONNECTED CLASS RSSI NAME   CONNECTED: 1 music, 2 calls, 4 busy and neither yet; RSSI 0 = not seen now
 *   gone ADDR
 *   pair KIND ADDR CODE NAME      1 compare the code, 2 allow?, 3 type it there, 0 over
 *   key NAME                      play pause next prev stop, of headphones without a keyboard of their own
 *   hf WHAT TEXT                  answer, hangup, dial NUMBER as it is sent (";" at the end, ">N"), redial, chld N, dtmf C,
 *                                 volume N, key
 *   sco ON ADDR                   the headset has the sound of the call
 *   note TEXT
 * commands:
 *   power 0/1 | visible 0/1 | scan 0/1 | name TEXT | pair ADDR | connect ADDR | disconnect ADDR | forget ADDR
 *   answer 0/1 ADDR               to "pair" of this device
 *   track STATE POS LEN TITLE ARTIST ALBUM        STATE 0 stopped 1 plays 2 pause; milliseconds
 *   phone SERVICE ROAMING SIGNAL BATTERY NETWORK  SIGNAL and BATTERY 0..5
 *   calls N ACTIVE HELD SETUP NUMBER              SETUP as in Android: 2 dialing 3 rings there 4 incoming 5 waiting 6 none
 *   call INDEX INCOMING STATE NUMBER              after "calls", N times
 *   sco 0/1                       the sound of the call to the headset, or back */
#define BSP_MAIN
#include "android.h"

typedef struct { uint8_t a[6]; } addr_t;
typedef struct { int type, len; void *val; } prop_t;
typedef void (*fn_t)(void);

/* hardware/bluetooth.h as in CyanogenMod 12.1 */
typedef struct {
    size_t size;
    int (*init)(void *);
    int (*initq)(void *);
    int (*enable)(bool);
    int (*disable)(void);
    fn_t cleanup, ssrcleanup;
    int (*get_props)(void);
    int (*get_prop)(int);
    int (*set_prop)(const prop_t *);
    int (*dev_props)(addr_t *);
    int (*dev_prop)(addr_t *, int);
    int (*dev_set)(addr_t *, const prop_t *);
    fn_t dev_record;
    int (*dev_services)(addr_t *);
    int (*discover)(void);
    int (*discover_stop)(void);
    int (*bond)(const addr_t *, int);
    int (*unbond)(const addr_t *);
    int (*bond_cancel)(const addr_t *);
    int (*conn_state)(const addr_t *);
    int (*pin_reply)(const addr_t *, uint8_t, uint8_t, uint8_t *);
    int (*ssp_reply)(const addr_t *, int, uint8_t, uint32_t);
    const void *(*profile)(const char *);
    fn_t dut[3];
    int (*snoop)(uint8_t);
    int (*callouts)(void *);
    fn_t rest[5];
} bt_t;
typedef struct {
    size_t size;
    int (*init)(void *);
    int (*connect)(addr_t *);
    int (*disconnect)(addr_t *);
    fn_t cleanup;
    void (*allow)(int);
} av_t;
typedef struct {
    size_t size;
    int (*init)(void *, int);
    int (*features)(int);
    int (*connect)(addr_t *);
    int (*disconnect)(addr_t *);
    int (*audio_on)(addr_t *);
    int (*audio_off)(addr_t *);
    fn_t vr[2];
    int (*volume)(int, int, addr_t *);
    int (*status)(int, int, int, int);
    int (*cops)(const char *, addr_t *);
    int (*cind)(int, int, int, int, int, int, int, addr_t *);
    int (*text)(const char *, addr_t *);
    int (*at)(int, int, addr_t *);
    int (*clcc)(int, int, int, int, int, const char *, int, addr_t *);
    int (*state)(int, int, int, const char *, int);
    fn_t get_features, cleanup;
    int (*wbs)(addr_t *, int);
} hf_t;
typedef struct { uint32_t id; uint8_t text[255]; } attr_t;
typedef struct {
    size_t size;
    int (*init)(void *);
    int (*play_status)(int, uint32_t, uint32_t);
    fn_t app[5];
    int (*attrs)(uint8_t, attr_t *);
    fn_t app_set;
    int (*event)(int, int, void *);
    int (*volume)(uint8_t);
    fn_t rest[7];
} rc_t;

static const bt_t *I;
static const av_t *AV;
static const hf_t *HF;
static const rc_t *RC;

enum { ND = 48 };
typedef struct {
    addr_t a;
    int used, bonded, conn, cod, rssi;
    int trying;         /* connections that are being made, bits as in conn */
    int64_t busy, want; /* want: pairing was asked for here, at this time; connect when it is done */
    char name[100];
} dev_t;
static dev_t D[ND];
static lock_t lk, out_lk;
static int on, visible, searching, want_on;
static int going_to, switching; /* what the library was told last, on or off; it has not answered yet */
static int64_t switch_at;       /* not told again before this time */
static char my_name[100] = "BSPlayer";
static int cfd = -1, wake[2];
static addr_t pair_a;
static int pair_kind, pair_variant;
static uint32_t pair_code;
static struct { int st; uint32_t pos, len; int64_t at; char t[3][200]; int want_play, want_track, want_pos; } T;
static struct { int n, got, active, held, setup; char num[64]; struct { int idx, in, st; char num[64]; } c[8]; } C = { .setup = 6 };
static struct { int svc, roam, sig, batt; char net[40]; } N = { 1, 0, 3, 3, "" };
static addr_t hf_a;
static int hf_on, sco;

static void hex(const addr_t *a, char *o)
{
    snprintf(o, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a->a[0], a->a[1], a->a[2], a->a[3], a->a[4], a->a[5]);
}

static int unhex(const char *s, addr_t *a)
{
    for (int i = 0; i < 6; i++, s += 3) {
        char *e;
        a->a[i] = (uint8_t)strtol(s, &e, 16);
        if (e != s + 2 || (i < 5 && *e != ':'))
            return -1;
    }
    return 0;
}

static void poke(void)
{
    char c = 1;
    write(wake[1], &c, 1);
}

static void emit(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void emit(const char *f, ...)
{
    char b[900];
    va_list a;
    va_start(a, f);
    int n = vsnprintf(b, sizeof b - 1, f, a);
    va_end(a);
    if (n < 0)
        return;
    n = MIN(n, (int)sizeof b - 2);
    for (int i = 0; i < n; i++)
        if (b[i] == '\n' || b[i] == '\r')
            b[i] = ' ';
    b[n++] = '\n';
    LOCK(out_lk);
    if (cfd >= 0 && send(cfd, b, (size_t)n, 0x4000) != n)
        shutdown(cfd, 2); /* the main loop closes it */
    UNLOCK(out_lk);
}

static void emit_state(void)
{
    emit("state\t%d\t%d\t%d\t%s", on, visible, searching, my_name);
}

static void emit_dev(const dev_t *d)
{
    char h[18];
    hex(&d->a, h);
    emit("dev\t%s\t%d\t%d\t%d\t%d\t%s", h, d->bonded, d->conn ? d->conn : d->busy ? 4 : 0, d->cod, d->rssi, d->name);
}

static dev_t *dev(const addr_t *a, int make) /* lk held */
{
    dev_t *fr = NULL;
    for (int i = 0; i < ND; i++) {
        if (D[i].used && !memcmp(&D[i].a, a, 6))
            return &D[i];
        if (!D[i].used && !fr)
            fr = &D[i];
    }
    if (!make)
        return NULL;
    for (int i = 0; i < ND && !fr; i++) /* full: one that is only seen */
        if (!D[i].bonded && !D[i].conn)
            fr = &D[i];
    if (!fr)
        return NULL;
    memset(fr, 0, sizeof *fr);
    fr->a = *a;
    fr->used = 1;
    return fr;
}

static void dev_take(dev_t *d, int n, const prop_t *p)
{
    for (int i = 0; i < n; i++) {
        if ((p[i].type == 1 || p[i].type == 10) && p[i].len > 0 && (p[i].type == 10 || !d->name[0])) {
            int l = MIN(p[i].len, (int)sizeof d->name - 1);
            memcpy(d->name, p[i].val, (size_t)l);
            d->name[l] = 0;
            for (char *c = d->name; *c; c++)
                if ((uint8_t)*c < ' ')
                    *c = ' ';
        } else if (p[i].type == 4 && p[i].len >= 4)
            memcpy(&d->cod, p[i].val, 4);
        else if (p[i].type == 11 && p[i].len >= 1)
            d->rssi = *(int8_t *)p[i].val;
    }
}

/* ---------------- the library calls these from its own threads ---------------- */

static void nop(void) {}

static void cb_state(int s)
{
    say("bluetooth: %s", s == 1 ? "on" : "off");
    LOCK(lk);
    on = s == 1;
    /* done: another wish can follow at once. Failed, or off by itself: again after a while */
    switching = 0;
    switch_at = on == going_to ? 0 : ms() + 30000;
    if (!on) {
        for (int i = 0; i < ND; i++)
            D[i].conn = D[i].trying = 0, D[i].busy = D[i].want = 0;
        visible = searching = hf_on = sco = 0;
    }
    UNLOCK(lk);
    emit_state();
    poke();
}

static void cb_props(int st, int n, prop_t *p)
{
    for (int i = 0; i < n && st == 0; i++)
        if (p[i].type == 8) { /* the paired ones */
            const addr_t *a = p[i].val;
            int k = p[i].len / 6;
            if (k > 64) /* asked without any paired, it gives its whole list of 100 as it lies in memory */
                continue;
            say("bluetooth: %d paired devices", k);
            for (int j = 0; j < k; j++) {
                addr_t b = a[j];
                LOCK(lk);
                dev_t *d = dev(&b, 1);
                if (d)
                    d->bonded = 1;
                UNLOCK(lk);
                I->dev_props(&b);
            }
        } else if (p[i].type == 7 && p[i].len >= 4) {
            int m;
            memcpy(&m, p[i].val, 4);
            visible = m == 2;
            emit_state();
        }
}

static void cb_dev(int st, addr_t *a, int n, prop_t *p)
{
    LOCK(lk);
    dev_t *d = st == 0 ? dev(a, 1) : NULL;
    dev_t c;
    if (d) {
        dev_take(d, n, p);
        c = *d;
    }
    UNLOCK(lk);
    if (d && (c.bonded || c.rssi || c.conn))
        emit_dev(&c);
}

static void cb_found(int n, prop_t *p)
{
    for (int i = 0; i < n; i++)
        if (p[i].type == 2 && p[i].len >= 6)
            cb_dev(0, p[i].val, n, p);
}

static void cb_search(int s)
{
    searching = s == 1;
    emit_state();
}

static int audio_class(int cod) /* headphones, speakers, hands-free sets */
{
    return ((cod >> 8) & 31) == 4;
}

static void ask(int kind, const addr_t *a, int variant, uint32_t code, const char *name)
{
    char h[18], t[12] = "";
    hex(a, h);
    LOCK(lk);
    pair_a = *a;
    pair_kind = kind;
    pair_variant = variant;
    pair_code = code;
    UNLOCK(lk);
    if (kind != 2)
        snprintf(t, sizeof t, variant < 0 ? "%04u" : "%06u", code);
    emit("pair\t%d\t%s\t%s\t%s", kind, h, t, name[0] ? name : h);
}

/* the user chose this device a moment ago. Every other one that wants to pair needs a yes:
 * its class and its name are only what it says itself */
static int asked_here(const addr_t *a)
{
    LOCK(lk);
    dev_t *d = dev(a, 1);
    int yes = d && d->want && ms() - d->want < 60000;
    UNLOCK(lk);
    return yes;
}

static void cb_pin(addr_t *a, uint8_t *name, uint32_t cod, uint8_t secure)
{
    (void)secure;
    int mine = asked_here(a);
    say("bluetooth: an old device asks for a PIN");
    if (mine && audio_class((int)cod)) { /* headphones without keys: always 0000 */
        uint8_t pin[16] = { '0', '0', '0', '0' };
        I->pin_reply(a, 1, 4, pin);
    } else
        ask(2, a, -1, 0, (char *)name);
}

static void cb_ssp(addr_t *a, uint8_t *name, uint32_t cod, int variant, uint32_t code)
{
    int mine = asked_here(a);
    say("bluetooth: pairing asks, kind %d", variant);
    if (mine && (variant == 2 || (variant == 0 && audio_class((int)cod)))) /* asked for here, and it has no screen */
        I->ssp_reply(a, variant, 1, 0);
    else if (variant == 3)
        ask(3, a, variant, code, (char *)name);
    else if (variant == 0)
        ask(1, a, variant, code, (char *)name);
    else if (variant == 2)
        ask(2, a, variant, 0, (char *)name);
    else
        I->ssp_reply(a, variant, 0, 0);
}

static void cb_bond(int st, addr_t *a, int s)
{
    say("bluetooth: pairing state %d, status %d", s, st);
    LOCK(lk);
    dev_t *d = dev(a, 1);
    dev_t c;
    int over = pair_kind && !memcmp(&pair_a, a, 6) && s != 1, fail = 0;
    if (over)
        pair_kind = 0;
    if (d) {
        fail = s == 0 && d->want;
        d->bonded = s == 2;
        if (s == 2 && d->want) /* the main loop connects it now: still busy */
            d->busy = ms();
        else if (s != 1)
            d->busy = 0;
        if (s == 0)
            d->want = 0;
        c = *d;
    }
    UNLOCK(lk);
    if (over)
        emit("pair\t0\t\t\t");
    if (d)
        emit_dev(&c);
    if (fail)
        emit("note\tPairing did not work%s", st == 9 || st == 11 ? ": the other side refused it" : st == 10 ? ": it does not answer" : "");
    poke();
}

static void cb_acl(int st, addr_t *a, int s)
{
    (void)st;
    LOCK(lk);
    dev_t *d = dev(a, 0);
    dev_t c;
    if (d && s == 1) { /* busy stays: pairing and connecting say by themselves how they end */
        d->conn = 0;
        c = *d;
    }
    UNLOCK(lk);
    if (d && s == 1)
        emit_dev(&c);
}

static void linked(addr_t *a, int bit, int up, int busy)
{
    LOCK(lk);
    dev_t *d = dev(a, 1);
    dev_t c;
    if (d) {
        d->conn = up ? d->conn | bit : d->conn & ~bit;
        d->trying = busy ? d->trying | bit : d->trying & ~bit;
        d->busy = d->trying || d->want ? ms() : 0; /* music has failed, but calls may still come */
        if (up)
            d->bonded = 1;
        c = *d;
    }
    UNLOCK(lk);
    if (d)
        emit_dev(&c);
    poke();
}

static void cb_av(int s, addr_t *a) /* 0 gone, 1 connecting, 2 connected, 3 going */
{
    say("bluetooth: music connection %d", s);
    linked(a, 1, s == 2, s == 1);
}

static void cb_av_audio(int s, addr_t *a)
{
    (void)a;
    say("bluetooth: music %s", s == 2 ? "plays" : "stopped");
}

static void cb_av_priority(addr_t *a) /* it wants to connect: paired devices may */
{
    LOCK(lk);
    dev_t *d = dev(a, 0);
    int yes = d && d->bonded;
    UNLOCK(lk);
    if (AV->allow)
        AV->allow(yes);
}

static void cb_hf(int s, addr_t *a) /* 0 gone, 1 connecting, 2 connected, 3 ready, 4 going */
{
    say("bluetooth: hands-free connection %d", s);
    LOCK(lk);
    hf_on = s == 3;
    if (hf_on)
        hf_a = *a;
    UNLOCK(lk);
    linked(a, 2, s == 3, s == 1 || s == 2);
}

static void cb_hf_audio(int s, addr_t *a)
{
    char h[18];
    hex(a, h);
    if (s == 1 || s == 3)
        return;
    say("bluetooth: call sound on the headset %s", s == 2 ? "on" : "off");
    sco = s == 2;
    emit("sco\t%d\t%s", sco, h);
}

static void cb_hf_answer(addr_t *a) { (void)a; emit("hf\tanswer\t"); }
static void cb_hf_hangup(addr_t *a) { (void)a; emit("hf\thangup\t"); }
static void cb_hf_volume(int t, int v, addr_t *a) { (void)a; if (t == 0) emit("hf\tvolume\t%d", v); }
static void cb_hf_dtmf(char c, addr_t *a) { (void)a; emit("hf\tdtmf\t%c", c); }
static void cb_hf_key(addr_t *a) { (void)a; emit("hf\tkey\t"); }
static void cb_hf_dial(char *n, addr_t *a)
{
    if (n && n[0])
        emit("hf\tdial\t%s", n);
    else
        emit("hf\tredial\t");
    HF->at(1, 0, a);
}
static void cb_hf_chld(int k, addr_t *a)
{
    emit("hf\tchld\t%d", k);
    HF->at(1, 0, a);
}
static void cb_hf_cnum(addr_t *a) { HF->at(1, 0, a); }
static void cb_hf_cind(addr_t *a)
{
    HF->cind(N.svc, C.active, C.held, C.setup, N.sig, N.roam, N.batt, a);
}
static void cb_hf_cops(addr_t *a) { HF->cops(N.net, a); }
static void cb_hf_clcc(addr_t *a)
{
    for (int i = 0; i < C.n && i < 8; i++)
        HF->clcc(C.c[i].idx, C.c[i].in, C.c[i].st, 0, 0, C.c[i].num, C.c[i].num[0] == '+' ? 0x91 : 0x81, a);
    HF->clcc(0, 0, 0, 0, 0, NULL, 0, a);
}
static void cb_hf_at(char *t, addr_t *a) { (void)t; HF->at(0, 0, a); }

static uint32_t pos_now(void)
{
    return T.st == 1 ? T.pos + (uint32_t)(ms() - T.at) : T.pos;
}
static void cb_rc_status(void) { RC->play_status(T.st, T.len, pos_now()); }
static void cb_rc_attrs(uint8_t n, int *ids)
{
    static attr_t v[7];
    memset(v, 0, sizeof v);
    n = (uint8_t)MIN(n, 7);
    for (int i = 0; i < n; i++) {
        v[i].id = (uint32_t)ids[i];
        if (ids[i] >= 1 && ids[i] <= 3)
            snprintf((char *)v[i].text, 250, "%s", T.t[ids[i] - 1]);
        else if (ids[i] == 7)
            snprintf((char *)v[i].text, 20, "%u", T.len);
    }
    RC->attrs(n, v);
}
typedef union { int status; uint8_t track[8]; uint32_t pos; uint8_t room[32]; } event_t;
static void rc_event(int id, int type)
{
    event_t e;
    memset(&e, 0, sizeof e);
    if (id == 1)
        e.status = T.st;
    else if (id == 2)
        memset(e.track, T.st ? 0 : 0xFF, 8);
    else if (id == 5)
        e.pos = pos_now();
    RC->event(id, type, &e);
}
static void cb_rc_register(int id, uint32_t param)
{
    (void)param;
    if (id == 1)
        T.want_play = 1;
    else if (id == 2)
        T.want_track = 1;
    else if (id == 5)
        T.want_pos = 1;
    else
        return;
    rc_event(id, 0);
}
static void cb_rc_key(int id, int st)
{
    const char *k = id == 0x44 ? "play" : id == 0x46 ? "pause" : id == 0x45 ? "stop" : id == 0x4B ? "next" : id == 0x4C ? "prev" : NULL;
    if (k && st)
        emit("key\t%s", k);
}

/* an alarm for the library; one at a time, as it asks for them */
static struct { int64_t at; void (*cb)(void *); void *d; } AL;
static lock_t al_lk;
static bool alarm_set(uint64_t delay, bool should_wake, void (*cb)(void *), void *d)
{
    (void)should_wake;
    LOCK(al_lk);
    AL.at = ms() + (int64_t)delay;
    AL.cb = cb;
    AL.d = d;
    UNLOCK(al_lk);
    poke();
    return true;
}
static int wl(const char *n) { (void)n; return 0; }

/* ---------------- the sound ---------------- */

typedef struct ao {
    fn_t rate[2];
    size_t (*bufsize)(const struct ao *);
    fn_t c1[3];
    int (*standby)(struct ao *);
    fn_t c2[7];
    uint32_t (*latency)(const struct ao *);
    fn_t volume;
    ssize_t_ (*write)(struct ao *, const void *, size_t);
} ao_t;
typedef struct ad {
    hw_device_t h;
    fn_t a[11];
    int (*open_out)(struct ad *, int, uint32_t, int, void *, ao_t **, const char *);
    void (*close_out)(struct ad *, ao_t *);
} ad_t;
_Static_assert(offsetof(ao_t, write) == 16 * sizeof(fn_t), "audio_stream_out");

static ao_t *sound_open(void)
{
    static ad_t *dv;
    static ao_t *o;
    if (o)
        return o;
    const hw_module_t *m = NULL;
    int r = hw_module("audio", "a2dp", &m);
    if (r == 0 && !dv)
        r = m->methods->open(m, "audio_hw_if", (void **)&dv);
    if (r || !dv) {
        say("bluetooth: no sound library (%d)", r);
        return NULL;
    }
    uint32_t cfg[40];
    memset(cfg, 0, sizeof cfg);
    cfg[0] = 44100;
    cfg[1] = 3; /* stereo */
    cfg[2] = 1; /* 16 bits */
    r = dv->open_out(dv, 1, 0x80, 0, cfg, &o, "");
    say("bluetooth: sound output %d, %u Hz, blocks of %d bytes, %u ms", r, cfg[0], o ? (int)o->bufsize(o) : 0, o ? o->latency(o) : 0);
    return r == 0 ? o : NULL;
}

static void *sound_main(void *arg)
{
    int l = (int)(intptr_t)arg, fd = -1, still = 1, bad = 0;
    int64_t idle = 0;
    static uint8_t b[65536];
    size_t n = 0, block = 2048;
    setpriority(0, (int)syscall(224), -16);
    for (;;) {
        pollfd_t p[2] = { { l, P_IN, 0 }, { fd, P_IN, 0 } };
        int r = poll(p, fd >= 0 ? 2 : 1, still ? -1 : 500);
        if (!still && r == 0 && ms() - idle > 2500) { /* quiet: the headphones may sleep */
            ao_t *o = sound_open();
            if (o)
                o->standby(o);
            still = 1;
        }
        if (r <= 0)
            continue;
        if (p[0].rev) {
            int f = root_accept(l);
            if (f >= 0) {
                if (fd >= 0)
                    close(fd);
                fd = f;
                n = 0;
            }
            continue;
        }
        if (fd < 0)
            continue;
        ssize_t_ k = recv(fd, b + n, block - n, 0);
        if (k <= 0) {
            close(fd);
            fd = -1;
            n = 0;
            idle = ms();
            continue;
        }
        n += (size_t)k;
        idle = ms();
        ao_t *o = sound_open();
        if (!o) {
            n = 0;
            usleep(20000);
            continue;
        }
        size_t z = o->bufsize(o);
        if (z >= 512 && z <= sizeof b)
            block = z;
        if (n < block)
            continue;
        still = 0;
        ssize_t_ w = o->write(o, b, n);
        if (w < 0) { /* no headphones: as fast as they would take it */
            if (!(bad++ % 100))
                say("bluetooth: the headphones take no sound (%d)", (int)w);
            usleep((unsigned)(n * 1000000ull / (44100 * 4)));
        } else
            bad = 0;
        n = 0;
    }
    return NULL;
}

/* ---------------- commands ---------------- */

static void set_visible(int v)
{
    int m = v ? 2 : 1, t = 180;
    prop_t p = { 9, 4, &t };
    if (v)
        I->set_prop(&p);
    p = (prop_t){ 7, 4, &m };
    I->set_prop(&p);
}

static void connect_to(addr_t *a, int again)
{
    LOCK(lk);
    dev_t *d = dev(a, 1);
    int pair = d && !d->bonded && !again, go = 0;
    dev_t c;
    if (d) {
        if (!pair)
            go = (d->conn & 1 ? 0 : 1) | (HF && !(d->conn & 2) ? 2 : 0);
        d->trying = go;
        d->want = pair ? ms() : 0;
        d->busy = pair || go ? ms() : 0;
        c = *d;
    }
    UNLOCK(lk);
    if (!d)
        return;
    emit_dev(&c);
    if (searching)
        I->discover_stop();
    if (pair) {
        int r = I->bond(a, 1);
        if (!r)
            return;
        say("bluetooth: pairing does not start: %d", r);
        LOCK(lk);
        if ((d = dev(a, 0))) {
            d->want = d->busy = 0;
            c = *d;
        }
        UNLOCK(lk);
        emit_dev(&c);
        emit("note\tPairing did not work");
        return;
    }
    /* refused at once: nothing is called back for it */
    if ((go & 1) && AV->connect(a))
        linked(a, 1, 0, 0);
    if ((go & 2) && HF->connect(a))
        linked(a, 2, 0, 0);
}

/* The library switches in its own time and forgets a wish that comes meanwhile: the main loop compares */
static void power_check(void)
{
    LOCK(lk);
    int go = want_on != on && ms() >= switch_at, w = want_on;
    if (go) {
        going_to = w;
        switching = 1;
        switch_at = ms() + 30000; /* until it says that it is done */
    }
    UNLOCK(lk);
    if (!go)
        return;
    int r = w ? I->enable(false) : I->disable();
    say("bluetooth: switching %s: %d", w ? "on" : "off", r);
    if (r) { /* no answer will come */
        LOCK(lk);
        switching = 0;
        UNLOCK(lk);
    }
}

static void command(char *l)
{
    char *f[8] = { "", "", "", "", "", "", "", "" };
    int n = 0;
    for (char *p = l; p && n < 8; n++) {
        f[n] = p;
        p = n < 7 ? strchr(p, '\t') : NULL;
        if (p)
            *p++ = 0;
    }
    const char *c = f[0];
    addr_t a;
    int has = n > 1 && strlen(f[1]) == 17 && unhex(f[1], &a) == 0;
    if (!strcmp(c, "power")) {
        LOCK(lk);
        want_on = atoi(f[1]) != 0;
        if (!switching) /* the user does not wait for the next try */
            switch_at = 0;
        UNLOCK(lk);
    } else if (!strcmp(c, "name")) {
        if (f[1][0] && strlen(f[1]) < 90) {
            snprintf(my_name, sizeof my_name, "%s", f[1]);
            prop_t p = { 1, (int)strlen(my_name), my_name };
            if (on)
                I->set_prop(&p);
        }
    } else if (!strcmp(c, "track")) {
        static const int lim = sizeof T.t[0];
        int st = atoi(f[1]), chg = st != T.st, newt = strcmp(T.t[0], f[4]) || strcmp(T.t[1], f[5]);
        LOCK(lk);
        T.st = st;
        T.pos = (uint32_t)atoi(f[2]);
        T.len = (uint32_t)atoi(f[3]);
        T.at = ms();
        for (int i = 0; i < 3; i++)
            snprintf(T.t[i], (size_t)lim, "%s", f[4 + i]);
        UNLOCK(lk);
        if (!RC || !on)
            return;
        if (chg && T.want_play) {
            T.want_play = 0;
            rc_event(1, 1);
        }
        if (newt && T.want_track) {
            T.want_track = 0;
            rc_event(2, 1);
        }
    } else if (!strcmp(c, "phone")) {
        N.svc = atoi(f[1]), N.roam = atoi(f[2]), N.sig = atoi(f[3]), N.batt = atoi(f[4]);
        snprintf(N.net, sizeof N.net, "%s", f[5]);
        if (HF && on && hf_on)
            HF->status(N.svc, N.roam, N.sig, N.batt);
    } else if (!strcmp(c, "calls")) {
        int had = C.n;
        C.n = MIN(atoi(f[1]), 8);
        C.got = 0;
        C.active = atoi(f[2]), C.held = atoi(f[3]), C.setup = atoi(f[4]);
        snprintf(C.num, sizeof C.num, "%s", f[5]);
        if (HF && on && (had || C.n)) /* a new player says that there is none, too */
            HF->state(C.active, C.held, C.setup, C.num, C.num[0] == '+' ? 0x91 : 0x81);
    } else if (!strcmp(c, "call") && C.got < 8) {
        int k = C.got++;
        C.c[k].idx = atoi(f[1]), C.c[k].in = atoi(f[2]), C.c[k].st = atoi(f[3]);
        snprintf(C.c[k].num, sizeof C.c[k].num, "%s", f[4]);
    } else if (!on)
        return;
    else if (!strcmp(c, "visible"))
        set_visible(atoi(f[1]));
    else if (!strcmp(c, "scan")) {
        if (!atoi(f[1])) {
            I->discover_stop();
            return;
        }
        LOCK(lk);
        for (int i = 0; i < ND; i++) { /* only what is here now */
            D[i].rssi = 0;
            if (D[i].used && !D[i].bonded && !D[i].conn && !D[i].busy) {
                char h[18];
                hex(&D[i].a, h);
                D[i].used = 0;
                emit("gone\t%s", h);
            }
        }
        UNLOCK(lk);
        I->discover();
    } else if (has && (!strcmp(c, "connect") || !strcmp(c, "pair")))
        connect_to(&a, 0);
    else if (has && !strcmp(c, "disconnect")) {
        AV->disconnect(&a);
        if (HF)
            HF->disconnect(&a);
    } else if (has && !strcmp(c, "forget")) {
        AV->disconnect(&a);
        if (HF)
            HF->disconnect(&a);
        I->unbond(&a);
        LOCK(lk);
        dev_t *d = dev(&a, 0);
        if (d)
            d->used = 0;
        UNLOCK(lk);
        emit("gone\t%s", f[1]);
    } else if (!strcmp(c, "answer")) {
        int yes = atoi(f[1]) != 0;
        uint8_t pin[16] = { '0', '0', '0', '0' };
        /* a yes is for the device that was on the screen: another one may ask by now */
        int known = strlen(f[2]) == 17 && unhex(f[2], &a) == 0;
        LOCK(lk);
        int k = known && !memcmp(&pair_a, &a, 6) ? pair_kind : 0, variant = pair_variant;
        if (k)
            pair_kind = 0;
        UNLOCK(lk);
        if (!k)
            return;
        if (variant < 0)
            I->pin_reply(&a, (uint8_t)yes, 4, pin);
        else if (k != 3)
            I->ssp_reply(&a, variant, (uint8_t)yes, 0);
        else if (!yes)
            I->bond_cancel(&a);
        emit("pair\t0\t\t\t");
    } else if (!strcmp(c, "sco") && HF && hf_on) {
        addr_t h = hf_a;
        if (atoi(f[1]))
            HF->audio_on(&h);
        else
            HF->audio_off(&h);
    }
}

static void player_new(int fd)
{
    LOCK(out_lk);
    if (cfd >= 0)
        close(cfd);
    cfd = fd;
    UNLOCK(out_lk);
    emit_state();
    for (int i = 0; i < ND; i++) {
        LOCK(lk);
        dev_t c = D[i];
        UNLOCK(lk);
        if (c.used && (c.bonded || c.conn || c.rssi))
            emit_dev(&c);
    }
    if (sco)
        emit("sco\t1\t");
    if (on && visible) /* only the player before knew until when, and the library never ends it */
        set_visible(0);
}

static int start(void)
{
    /* as Android's own Bluetooth program: user "bluetooth" with its groups */
    static const unsigned g[] = { 1002, 3001, 3002, 3003, 3005, 3008, 1004, 1015 };
    if (setgroups(8, g) || setgid(1002) || setuid(1002)) {
        say("bluetooth: cannot become the user for it");
        return -1;
    }
    const hw_module_t *m = NULL;
    struct { hw_device_t h; const bt_t *(*get)(void); } *dv = NULL;
    int r = hw_module("bluetooth", NULL, &m);
    if (r == 0)
        r = m->methods->open(m, "bluetooth", (void **)&dv);
    if (r || !dv) {
        say("bluetooth: no driver library (%d)", r);
        return -1;
    }
    I = dv->get();
    if (!I || I->size != sizeof *I) {
        say("bluetooth: another version of the library: %d, expected %d", I ? (int)I->size : 0, (int)sizeof *I);
        return -1;
    }
    static struct { size_t size; void *f[17]; } cb;
    static struct { size_t size; void *f[3]; } oc;
    for (int i = 0; i < 17; i++)
        cb.f[i] = (void *)nop;
    cb.size = sizeof cb;
    void *const first[9] = { cb_state, cb_props, cb_dev, cb_found, cb_search, cb_pin, cb_ssp, cb_bond, cb_acl };
    memcpy(cb.f, first, sizeof first);
    oc.size = sizeof oc;
    oc.f[0] = alarm_set, oc.f[1] = wl, oc.f[2] = wl;
    r = I->init(&cb);
    int r2 = I->callouts(&oc);
    say("bluetooth: library ready: %d %d", r, r2);
    if (r)
        return -1;
    static struct { size_t size; void *f[5]; } ac = { sizeof ac, { cb_av, cb_av_audio, nop, cb_av_priority, nop } };
    static struct { size_t size; void *f[17]; } hc = { sizeof hc, { cb_hf, cb_hf_audio, nop, cb_hf_answer, cb_hf_hangup, cb_hf_volume,
        cb_hf_dial, cb_hf_dtmf, nop, nop, cb_hf_chld, cb_hf_cnum, cb_hf_cind, cb_hf_cops, cb_hf_clcc, cb_hf_at, cb_hf_key } };
    static struct { size_t size; void *f[18]; } rc;
    rc.size = sizeof rc;
    for (int i = 0; i < 18; i++)
        rc.f[i] = (void *)nop;
    rc.f[1] = cb_rc_status, rc.f[8] = cb_rc_attrs, rc.f[9] = cb_rc_register, rc.f[11] = cb_rc_key;
    AV = I->profile("a2dp");
    HF = I->profile("handsfree");
    RC = I->profile("avrcp");
    say("bluetooth: parts: music %d of %d, calls %d of %d, buttons %d of %d", AV ? (int)AV->size : 0, (int)sizeof *AV, HF ? (int)HF->size : 0,
        (int)sizeof *HF, RC ? (int)RC->size : 0, (int)sizeof *RC);
    if (!AV || AV->size < sizeof *AV - sizeof(fn_t))
        return -1;
    if (HF && HF->size != sizeof *HF)
        HF = NULL;
    if (RC && RC->size != sizeof *RC)
        RC = NULL;
    say("bluetooth: parts started: %d %d %d", AV->init(&ac), HF ? HF->init(&hc, 1) : -1, RC ? RC->init(&rc) : -1);
    return 0;
}

int main(int c, char **v)
{
    (void)v;
    signal(13, (void *)1);
    if (c == 1) { /* started by init: a log next to the others. No names or addresses in it */
        rename("/data/bsplayer/log/bt.log", "/data/bsplayer/log/bt.old.log");
        int f = open("/data/bsplayer/log/bt.log", 01 | 0100 | 01000, 0644);
        if (f >= 0) {
            dup2(f, 1);
            dup2(f, 2);
        }
    }
    int l = abstract_listen("bspbt"), lp = abstract_listen("bspbt-pcm");
    if (l < 0 || lp < 0 || pipe(wake) < 0 || start() < 0) {
        usleep(20000000); /* init starts it again: not all the time */
        return 1;
    }
    unsigned long th;
    pthread_create(&th, NULL, sound_main, (void *)(intptr_t)lp);
    static char b[8192];
    size_t n = 0;
    for (;;) {
        int64_t now = ms(), t = 1000;
        void (*cb)(void *) = NULL;
        void *cd = NULL;
        LOCK(al_lk);
        if (AL.cb && now >= AL.at) {
            cb = AL.cb, cd = AL.d;
            AL.cb = NULL;
        } else if (AL.cb)
            t = MIN(t, AL.at - now);
        UNLOCK(al_lk);
        if (cb) {
            cb(cd);
            continue;
        }
        /* paired a moment ago: now connect. And nothing stays busy for ever */
        for (int i = 0; i < ND; i++) {
            LOCK(lk);
            int go = D[i].used && D[i].want && D[i].bonded, late = D[i].used && D[i].busy && now - D[i].busy > 30000;
            if (go)
                D[i].want = 0;
            if (late)
                D[i].busy = D[i].trying = 0;
            dev_t d = D[i];
            UNLOCK(lk);
            if (go) {
                usleep(300000);
                connect_to(&d.a, 1);
            } else if (late)
                emit_dev(&d);
        }
        power_check();
        static int was_on;
        if (on && !was_on) {
            prop_t p = { 1, (int)strlen(my_name), my_name };
            I->set_prop(&p);
            set_visible(0);
            I->get_props();
        }
        was_on = on;
        pollfd_t p[3] = { { l, P_IN, 0 }, { wake[0], P_IN, 0 }, { cfd, P_IN, 0 } };
        if (poll(p, cfd >= 0 ? 3 : 2, (int)t) <= 0)
            continue;
        if (p[1].rev) {
            char x[64];
            read(wake[0], x, sizeof x);
        }
        if (p[0].rev) {
            int f = root_accept(l);
            if (f >= 0) {
                player_new(f);
                n = 0;
            }
            continue;
        }
        if (cfd < 0 || !p[2].rev)
            continue;
        ssize_t_ k = recv(cfd, b + n, sizeof b - 1 - n, 0);
        if (k <= 0) {
            LOCK(out_lk);
            close(cfd);
            cfd = -1;
            UNLOCK(out_lk);
            n = 0;
            continue;
        }
        n += (size_t)k;
        b[n] = 0;
        char *s = b, *e;
        while ((e = strchr(s, '\n'))) {
            *e = 0;
            command(s);
            s = e + 1;
        }
        n -= (size_t)(s - b);
        memmove(b, s, n);
        if (n == sizeof b - 1)
            n = 0;
    }
}
