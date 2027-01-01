/* bt_phone.c - Bluetooth of a phone, in place of bt.c's BlueZ (see bt.h).
 *
 * The phone's Bluetooth chip is driven by Android's own library inside the
 * helper bsp-bt (br2-external/board/gti9082/src/bsp-bt.c, which describes the
 * lines on the socket). This module keeps the list of devices, asks about
 * pairing, tells headphones what plays and a headset about calls, and does
 * what their buttons say. Sound goes straight from audio.c to the helper. */
#include "bt.h"

#ifndef TM_BLUETOOTH
#include "phone.h"
#include "util.h"

#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int there, fd = -1, want_on, want_scan;
static unsigned events;
static char message[200], alias_name[64];
static char want_addr[18];  /* connect it once it is known to be paired */
static char asked_addr[18]; /* the user asked for this connection: say so when it fails */
static char inbuf[8192];
static size_t inlen;
static int64_t retry_at, visible_until, prompt_until, now_at;
static int now_state = -1;
static double now_pos;
static char now_text[800], phone_line[160], calls_line[1000];

static void msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void msg(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vsnprintf(message, sizeof message, fmt, a);
    va_end(a);
    events |= BTEV_MESSAGE;
}

int bt_enabled(void) { return there; }
int bt_fd(void) { return fd; }
const char *bt_take_message(void) { return message; }

unsigned bt_take_events(void)
{
    unsigned e = events;
    events = 0;
    return e;
}

const bt_dev_t *bt_find(const char *addr)
{
    for (int i = 0; i < BT.ndev; i++)
        if (!strcasecmp(BT.dev[i].addr, addr))
            return &BT.dev[i];
    return NULL;
}

static const char *label(const bt_dev_t *d)
{
    return d->name[0] ? d->name : d->addr;
}

static void lost(void)
{
    if (fd >= 0)
        close(fd);
    fd = -1;
    inlen = 0;
    retry_at = now_ms() + 2000;
    memset(&BT, 0, sizeof BT);
    now_state = -1;
    phone_line[0] = calls_line[0] = 0;
    events |= BTEV_DEVICES | BTEV_SINK_CHANGED | BTEV_PROMPT;
}

static void cmd(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void cmd(const char *fmt, ...)
{
    char b[1400];
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    if (fd < 0 || n <= 0 || n >= (int)sizeof b)
        return;
    /* the helper reads at once; when it does not, it hangs and is given up */
    if (send(fd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) != n) {
        LOG("bt: the Bluetooth service does not take commands");
        lost();
    }
}

static void prompt_clear(void)
{
    if (BT.prompt.kind == BT_PROMPT_NONE)
        return;
    memset(&BT.prompt, 0, sizeof BT.prompt);
    events |= BTEV_PROMPT;
}

static void drop_dev(const char *addr)
{
    bt_dev_t *d = (bt_dev_t *)bt_find(addr);
    if (!d)
        return;
    int sink = d->audio_sink && d->connected;
    *d = BT.dev[--BT.ndev];
    events |= BTEV_DEVICES | (sink ? BTEV_SINK_CHANGED : 0);
}

static void got_dev(char **f)
{
    bt_dev_t *d = (bt_dev_t *)bt_find(f[1]);
    if (!d) {
        if (strlen(f[1]) != 17)
            return;
        for (int i = 0; BT.ndev == BT_MAX_DEV && i < BT.ndev; i++) /* full: a stranger has to go */
            if (!BT.dev[i].paired && !BT.dev[i].connected && !BT.dev[i].busy)
                BT.dev[i] = BT.dev[--BT.ndev];
        if (BT.ndev == BT_MAX_DEV)
            return;
        d = &BT.dev[BT.ndev++];
        memset(d, 0, sizeof *d);
        str_copy(d->addr, sizeof d->addr, f[1]);
    }
    int conn = atoi(f[3]), cls = atoi(f[4]), major = (cls >> 8) & 31, minor = (cls >> 2) & 63;
    int was_sink = d->audio_sink && d->connected, was_busy = d->busy;
    d->paired = d->trusted = atoi(f[2]) != 0;
    d->connected = (conn & 3) != 0;
    d->busy = (conn & 4) != 0;
    d->rssi = atoi(f[5]);
    d->has_rssi = d->rssi != 0;
    if (f[6][0])
        str_copy(d->name, sizeof d->name, f[6]);
    /* a headset that is connected for calls only takes no music */
    d->audio_sink = (major == 4 && (!d->connected || (conn & 1))) || (conn & 1);
    str_copy(d->icon, sizeof d->icon,
             major == 4 ? (minor == 1 || minor == 2 ? "audio-headset" : minor == 6 ? "audio-headphones" : "audio-card")
             : major == 2 ? "phone"
             : major == 1 ? "computer"
             : major == 5 ? "input-keyboard"
                          : "");
    if ((d->audio_sink && d->connected) != was_sink)
        events |= BTEV_SINK_CHANGED;
    if (!strcasecmp(asked_addr, d->addr)) {
        if (d->connected)
            asked_addr[0] = 0;
        else if (was_busy && !d->busy) {
            asked_addr[0] = 0;
            if (d->paired)
                msg("Could not connect to %s", label(d));
        }
    }
    if (d->paired && !d->connected && !d->busy && !strcasecmp(want_addr, d->addr)) {
        want_addr[0] = 0;
        cmd("connect\t%s\n", d->addr);
    }
    events |= BTEV_DEVICES;
}

static void got_hf(const char *w, const char *t)
{
    const ph_call_t *ring = phone_ringing();
    if (!strcmp(w, "answer")) {
        phone_ring_stop();
        phone_answer();
    } else if (!strcmp(w, "hangup")) {
        phone_ring_stop();
        phone_hangup();
    } else if (!strcmp(w, "key")) {
        if (ring) {
            phone_ring_stop();
            phone_answer();
        } else if (PHN.ncalls)
            phone_hangup();
    } else if (!strcmp(w, "dial")) {
        if (t[0] && !PHN.ncalls)
            phone_dial(t);
    } else if (!strcmp(w, "redial")) {
        for (int i = 0; i < phone_log_count() && !PHN.ncalls; i++)
            if (phone_log(i)->kind == LOG_OUT) {
                phone_dial(phone_log(i)->num);
                break;
            }
    } else if (!strcmp(w, "chld")) {
        int k = atoi(t);
        if (k == 0 || k == 1)
            phone_hangup();
        else if (k == 2 && ring)
            phone_answer();
        else if (k == 2)
            phone_hold();
        else if (k == 3)
            phone_merge();
    } else if (!strcmp(w, "dtmf") && t[0])
        phone_dtmf(t[0]);
    else if (!strcmp(w, "volume"))
        phone_call_volume(CLAMP((atoi(t) + 2) / 3, 0, 5)); /* 0..15 */
}

static void got_key(const char *k)
{
    int plays = now_state == 1;
    BT.key = !strcmp(k, "next") ? KEY_NEXTSONG : !strcmp(k, "prev") ? KEY_PREVIOUSSONG : 0;
    /* headphones taken off say pause, whether something plays or not */
    if (!strcmp(k, "play") && !plays)
        BT.key = KEY_PLAYPAUSE, now_state = 1;
    else if ((!strcmp(k, "pause") || !strcmp(k, "stop")) && plays)
        BT.key = KEY_PLAYPAUSE, now_state = 2;
    if (BT.key)
        events |= BTEV_KEY;
}

static void line(char *l)
{
    char *f[8] = { "", "", "", "", "", "", "", "" };
    int n = 0;
    for (char *p = l; p && n < 8; n++) {
        f[n] = p;
        p = n < 7 ? strchr(p, '\t') : NULL;
        if (p)
            *p++ = 0;
    }
    if (!strcmp(f[0], "state")) {
        int on = atoi(f[1]) != 0;
        if (on != BT.powered)
            LOG("bt: Bluetooth is %s", on ? "on" : "off");
        BT.powered = on;
        BT.discoverable = BT.pairable = atoi(f[2]) != 0;
        BT.discovering = atoi(f[3]) != 0;
        if (on && want_scan) {
            want_scan = 0;
            cmd("scan\t1\n");
        }
        if (!on) {
            prompt_clear();
            BT.headset = BT.call_sound = 0;
            for (int i = 0; i < BT.ndev; i++)
                BT.dev[i].connected = BT.dev[i].busy = 0;
            events |= BTEV_SINK_CHANGED;
        }
        events |= BTEV_DEVICES;
    } else if (!strcmp(f[0], "dev")) {
        int c = atoi(f[3]);
        got_dev(f);
        BT.headset = BT.headset && strcasecmp(BT.stream_addr, f[1]) ? BT.headset : (c & 2) != 0;
        if (c & 2)
            str_copy(BT.stream_addr, sizeof BT.stream_addr, f[1]); /* the headset for calls */
    } else if (!strcmp(f[0], "gone"))
        drop_dev(f[1]);
    else if (!strcmp(f[0], "pair")) {
        int k = atoi(f[1]);
        if (k < 1 || k > 3) {
            prompt_clear();
            return;
        }
        BT.prompt.kind = k == 1 ? BT_PROMPT_CONFIRM : k == 2 ? BT_PROMPT_AUTHORIZE : BT_PROMPT_SHOW;
        str_copy(BT.prompt.addr, sizeof BT.prompt.addr, f[2]);
        str_copy(BT.prompt.code, sizeof BT.prompt.code, f[3]);
        str_copy(BT.prompt.name, sizeof BT.prompt.name, f[4][0] ? f[4] : f[2]);
        prompt_until = now_ms() + 45000;
        events |= BTEV_PROMPT;
    } else if (!strcmp(f[0], "key"))
        got_key(f[1]);
    else if (!strcmp(f[0], "hf"))
        got_hf(f[1], f[2]);
    else if (!strcmp(f[0], "sco")) {
        BT.call_sound = atoi(f[1]) != 0;
        if (BT.call_sound && PHN.ncalls)
            phone_route(PH_BLUETOOTH);
        else if (!BT.call_sound && PHN.route == PH_BLUETOOTH)
            phone_route(PHN.headset ? PH_HEADSET : PH_EARPIECE);
        events |= BTEV_DEVICES;
    } else if (!strcmp(f[0], "note") && f[1][0])
        msg("%s", f[1]);
}

static void try_connect(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path + 1, "bspbt", 5);
    retry_at = now_ms() + 2000;
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0)
        return;
    if (connect(s, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 6)) < 0) {
        close(s);
        return;
    }
    fd = s;
    BT.available = BT.agent_ok = BT.receiver_ok = 1;
    LOG("bt: the Bluetooth service is there");
    cmd("name\t%s\n", alias_name);
    cmd("power\t%d\n", want_on);
    events |= BTEV_DEVICES;
}

int bt_init(const char *alias)
{
    there = access("/sbin/bsp-bt", X_OK) == 0 || getenv("BSP_BT");
    if (!there)
        return -1;
    str_copy(alias_name, sizeof alias_name, alias && *alias ? alias : "BSPlayer");
    try_connect();
    return 0;
}

void bt_dispatch(void)
{
    while (fd >= 0) {
        ssize_t n = recv(fd, inbuf + inlen, sizeof inbuf - 1 - inlen, MSG_DONTWAIT);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && errno == EAGAIN)
            return;
        if (n <= 0) {
            LOG("bt: the Bluetooth service went away");
            lost();
            return;
        }
        inlen += (size_t)n;
        inbuf[inlen] = 0;
        char *s = inbuf, *e;
        while (fd >= 0 && (e = strchr(s, '\n'))) {
            *e = 0;
            line(s);
            s = e + 1;
        }
        if (fd < 0)
            return;
        inlen -= (size_t)(s - inbuf);
        memmove(inbuf, s, inlen);
        if (inlen == sizeof inbuf - 1)
            inlen = 0;
    }
}

void bt_tick(void)
{
    int64_t now = now_ms();
    if (there && fd < 0 && now >= retry_at)
        try_connect();
    if (visible_until && now > visible_until)
        bt_set_visible(0);
    if (BT.prompt.kind != BT_PROMPT_NONE && now >= prompt_until)
        bt_prompt_answer(0);
    bt_dispatch();
}

void bt_prompt_answer(int accept)
{
    if (BT.prompt.kind == BT_PROMPT_NONE)
        return;
    /* hiding a code that is being typed on the other side leaves it valid */
    if (BT.prompt.kind != BT_PROMPT_SHOW || !accept)
        cmd("answer\t%d\n", accept != 0);
    prompt_clear();
}

void bt_set_powered(int on)
{
    want_on = on != 0;
    if (!on)
        want_scan = 0, want_addr[0] = 0;
    cmd("power\t%d\n", want_on);
}

void bt_set_visible(int on)
{
    visible_until = on ? now_ms() + 180000 : 0;
    cmd("visible\t%d\n", on != 0);
}

void bt_scan(int on)
{
    want_scan = on && !BT.powered;
    if (want_scan)
        bt_set_powered(1);
    else
        cmd("scan\t%d\n", on != 0);
}

void bt_connect(const char *addr)
{
    const bt_dev_t *d = bt_find(addr);
    if (!d || !d->paired)
        str_copy(want_addr, sizeof want_addr, addr);
    else if (!d->connected && !d->busy)
        cmd("connect\t%s\n", d->addr);
}

void bt_activate(const char *addr)
{
    bt_dev_t *d = (bt_dev_t *)bt_find(addr);
    if (!d || d->busy || !BT.powered)
        return;
    if (d->connected) {
        cmd("disconnect\t%s\n", d->addr);
        return;
    }
    if (!strcmp(d->icon, "phone")) { /* it pairs, and then has nothing that could be connected */
        msg("%s is a phone. Choose a headset, a speaker or a car", label(d));
        return;
    }
    msg(d->paired ? "Connecting to %s\xE2\x80\xA6" : "Pairing with %s\xE2\x80\xA6", label(d));
    str_copy(asked_addr, sizeof asked_addr, d->addr);
    cmd("%s\t%s\n", d->paired ? "connect" : "pair", d->addr);
}

void bt_remove(const char *addr)
{
    const bt_dev_t *d = bt_find(addr);
    if (!d)
        return;
    msg("Forgot %s", label(d));
    cmd("forget\t%s\n", addr);
}

int bt_forget_all(void)
{
    char a[BT_MAX_DEV][18];
    int n = 0;
    for (int i = 0; i < BT.ndev; i++)
        if (BT.dev[i].paired)
            memcpy(a[n++], BT.dev[i].addr, 18);
    for (int i = 0; i < n; i++)
        cmd("forget\t%s\n", a[i]);
    if (n)
        msg("Forgot %d Bluetooth device%s", n, n == 1 ? "" : "s");
    else
        msg("No paired Bluetooth devices");
    return n;
}

void bt_player(const char *method) { (void)method; } /* music of another phone is not taken here */
int bt_position_ms(void) { return 0; }

/* a field of a line: no tabs, no new lines */
static void clean(char *o, size_t n, const char *s)
{
    str_copy(o, n, s ? s : "");
    for (; *o; o++)
        if (*o == '\t' || *o == '\n' || *o == '\r')
            *o = ' ';
}

void bt_now(const bt_now_t *n)
{
    char t[3][240], all[800];
    if (fd < 0 || !BT.powered)
        return;
    clean(t[0], sizeof t[0], n->title);
    clean(t[1], sizeof t[1], n->artist);
    clean(t[2], sizeof t[2], n->album);
    snprintf(all, sizeof all, "%d\t%s\t%s\t%s", (int)(n->dur * 1000), t[0], t[1], t[2]);
    int64_t now = now_ms();
    double expect = now_pos + (now_state == 1 ? (double)(now - now_at) / 1000.0 : 0);
    if (n->state == now_state && !strcmp(all, now_text) && n->pos > expect - 2 && n->pos < expect + 2)
        return;
    now_state = n->state;
    now_pos = n->pos;
    now_at = now;
    str_copy(now_text, sizeof now_text, all);
    cmd("track\t%d\t%d\t%s\n", n->state, (int)(n->pos * 1000), all);
}

void bt_call_state(int batt)
{
    char b[1000], net[48], num[64] = "";
    if (fd < 0 || !BT.powered)
        return;
    const ph_sim_t *s = &PHN.sim[PHN.use & 1];
    int svc = s->reg == 1 || s->reg == 5;
    clean(net, sizeof net, s->oper);
    snprintf(b, sizeof b, "phone\t%d\t%d\t%d\t%d\t%s\n", svc, s->reg == 5, svc ? CLAMP(s->level, 0, 5) : 0,
             batt < 0 ? 5 : CLAMP((batt + 10) / 20, 0, 5), net);
    if (strcmp(b, phone_line)) {
        str_copy(phone_line, sizeof phone_line, b);
        cmd("%s", b);
    }
    int act = 0, held = 0, setup = 6, n = PHN.ncalls;
    size_t z = 0;
    for (int i = 0; i < n; i++) {
        const ph_call_t *c = &PHN.call[i];
        if (c->state == PH_ACTIVE)
            act++;
        else if (c->state == PH_HOLDING)
            held++;
        else {
            setup = c->state; /* the numbers are Android's */
            clean(num, sizeof num, c->num);
        }
    }
    z = (size_t)snprintf(b, sizeof b, "calls\t%d\t%d\t%d\t%d\t%s\n", n, act, held, setup, num);
    for (int i = 0; i < n && z < sizeof b - 100; i++) {
        char k[64];
        clean(k, sizeof k, PHN.call[i].num);
        z += (size_t)snprintf(b + z, sizeof b - z, "call\t%d\t%d\t%d\t%s\n", i + 1, PHN.call[i].incoming, PHN.call[i].state, k);
    }
    if (!calls_line[0] && !n) /* nothing to tell at the start */
        return;
    if (strcmp(b, calls_line)) {
        str_copy(calls_line, sizeof calls_line, b);
        cmd("%s", b);
    }
}

void bt_call_sound(int on)
{
    cmd("sco\t%d\n", on != 0);
}
#endif
