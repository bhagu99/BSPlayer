/* bt.c - Bluetooth control through BlueZ over D-Bus (see bt.h). */
#include "bt.h"
#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bt_state_t BT;

#ifndef TM_BLUETOOTH

int bt_init(const char *alias) { (void)alias; return -1; }
int bt_fd(void) { return -1; }
void bt_dispatch(void) {}
void bt_tick(void) {}
unsigned bt_take_events(void) { return 0; }
const char *bt_take_message(void) { return ""; }
void bt_set_powered(int on) { (void)on; }
void bt_set_visible(int on) { (void)on; }
void bt_scan(int on) { (void)on; }
void bt_activate(const char *addr) { (void)addr; }
void bt_connect(const char *addr) { (void)addr; }
void bt_remove(const char *addr) { (void)addr; }
int bt_forget_all(void) { return 0; }
void bt_player(const char *method) { (void)method; }
void bt_prompt_answer(int accept) { (void)accept; }
int bt_position_ms(void) { return 0; }
const bt_dev_t *bt_find(const char *addr) { (void)addr; return NULL; }
int bt_enabled(void) { return 0; }

#else /* TM_BLUETOOTH */

#include <dbus/dbus.h>

#define BLUEZ        "org.bluez"
#define AGENT_PATH   "/bsplayer/agent"
#define IF_PROPS     "org.freedesktop.DBus.Properties"
#define IF_OBJMGR    "org.freedesktop.DBus.ObjectManager"
#define IF_ADAPTER   "org.bluez.Adapter1"
#define IF_DEVICE    "org.bluez.Device1"
#define IF_PLAYER    "org.bluez.MediaPlayer1"
#define IF_TRANSPORT "org.bluez.MediaTransport1"
#define UUID_A2DP_SOURCE "0000110a-0000-1000-8000-00805f9b34fb"
#define UUID_A2DP_SINK   "0000110b-0000-1000-8000-00805f9b34fb"

typedef struct {
    char path[160];
    char dev[128];
    int local_sink; /* our endpoint is the A2DP sink: the remote streams to us */
    char state[12]; /* idle, pending, active */
} transport_t;

static DBusConnection *C;
static unsigned events;
static char message[200];
static char alias_name[64] = "BSPlayer";
static transport_t tr[8];
static int ntr;
static int64_t scan_until, stream_stop_at, allow_pair_until;
static int bluez_up, alias_set;
static int64_t agent_retry_at, receiver_check_at;
static DBusMessage *prompt_msg; /* agent request waiting for the user's answer */
static int64_t prompt_until;     /* the pairing dialog goes away after this */

static void set_alias(void);
static void prompt_clear(void);

static void msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof message, fmt, ap);
    va_end(ap);
    events |= BTEV_MESSAGE;
    LOG("bt: %s", message);
}

int bt_enabled(void) { return 1; }

unsigned bt_take_events(void)
{
    unsigned e = events;
    events = 0;
    return e;
}

const char *bt_take_message(void)
{
    return message;
}

/* ---------------- object tables ---------------- */

static void addr_from_path(const char *path, char *addr)
{
    const char *p = strstr(path, "/dev_");
    addr[0] = 0;
    if (!p || strlen(p + 5) < 17)
        return;
    memcpy(addr, p + 5, 17);
    addr[17] = 0;
    for (char *c = addr; *c; c++)
        if (*c == '_')
            *c = ':';
}

static bt_dev_t *dev_by_path(const char *path, int create)
{
    /* objects below a device (players, transports) map to that device */
    for (int i = 0; i < BT.ndev; i++) {
        size_t n = strlen(BT.dev[i].path);
        if (!strncmp(path, BT.dev[i].path, n) && (path[n] == 0 || path[n] == '/'))
            return &BT.dev[i];
    }
    if (!create || BT.ndev >= BT_MAX_DEV)
        return NULL;
    bt_dev_t *d = &BT.dev[BT.ndev++];
    memset(d, 0, sizeof *d);
    str_copy(d->path, sizeof d->path, path);
    addr_from_path(path, d->addr);
    return d;
}

const bt_dev_t *bt_find(const char *addr)
{
    for (int i = 0; i < BT.ndev; i++)
        if (!strcasecmp(BT.dev[i].addr, addr))
            return &BT.dev[i];
    return NULL;
}

static transport_t *tr_by_path(const char *path, int create)
{
    for (int i = 0; i < ntr; i++)
        if (!strcmp(tr[i].path, path))
            return &tr[i];
    if (!create || ntr >= (int)ARRAY_LEN(tr))
        return NULL;
    transport_t *t = &tr[ntr++];
    memset(t, 0, sizeof *t);
    str_copy(t->path, sizeof t->path, path);
    str_copy(t->state, sizeof t->state, "idle");
    return t;
}

static const char *dev_label(const bt_dev_t *d)
{
    return d && d->name[0] ? d->name : d && d->addr[0] ? d->addr : "device";
}

/* ---------------- D-Bus value helpers ---------------- */

static int var_basic(DBusMessageIter *var, int type, void *out)
{
    DBusMessageIter v;
    if (dbus_message_iter_get_arg_type(var) != DBUS_TYPE_VARIANT)
        return -1;
    dbus_message_iter_recurse(var, &v);
    if (dbus_message_iter_get_arg_type(&v) != type)
        return -1;
    dbus_message_iter_get_basic(&v, out);
    return 0;
}

static int var_bool(DBusMessageIter *var)
{
    dbus_bool_t b = FALSE;
    var_basic(var, DBUS_TYPE_BOOLEAN, &b);
    return b ? 1 : 0;
}

static void var_str(DBusMessageIter *var, char *out, size_t n)
{
    const char *s = NULL;
    if (var_basic(var, DBUS_TYPE_STRING, &s) < 0)
        var_basic(var, DBUS_TYPE_OBJECT_PATH, &s);
    if (s)
        str_copy(out, n, s);
}

typedef void (*prop_fn)(void *ctx, const char *key, DBusMessageIter *var);

/* iterates an a{sv} */
static void each_prop(DBusMessageIter *arr, prop_fn fn, void *ctx)
{
    if (dbus_message_iter_get_arg_type(arr) != DBUS_TYPE_ARRAY)
        return;
    DBusMessageIter it;
    dbus_message_iter_recurse(arr, &it);
    while (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter e;
        const char *key = NULL;
        dbus_message_iter_recurse(&it, &e);
        dbus_message_iter_get_basic(&e, &key);
        dbus_message_iter_next(&e);
        if (key)
            fn(ctx, key, &e);
        dbus_message_iter_next(&it);
    }
}

/* ---------------- property handlers ---------------- */

static void adapter_prop(void *ctx, const char *k, DBusMessageIter *v)
{
    (void)ctx;
    if (!strcmp(k, "Powered"))
        BT.powered = var_bool(v);
    else if (!strcmp(k, "Discoverable"))
        BT.discoverable = var_bool(v);
    else if (!strcmp(k, "Discovering"))
        BT.discovering = var_bool(v);
    else if (!strcmp(k, "Pairable"))
        BT.pairable = var_bool(v);
    events |= BTEV_DEVICES;
}

static void device_prop(void *ctx, const char *k, DBusMessageIter *v)
{
    bt_dev_t *d = ctx;
    int was_connected = d->connected, was_paired = d->paired;
    if (!strcmp(k, "Address"))
        var_str(v, d->addr, sizeof d->addr);
    else if (!strcmp(k, "Alias") || (!strcmp(k, "Name") && !d->name[0]))
        var_str(v, d->name, sizeof d->name);
    else if (!strcmp(k, "Icon"))
        var_str(v, d->icon, sizeof d->icon);
    else if (!strcmp(k, "Paired"))
        d->paired = var_bool(v);
    else if (!strcmp(k, "Trusted"))
        d->trusted = var_bool(v);
    else if (!strcmp(k, "Connected"))
        d->connected = var_bool(v);
    else if (!strcmp(k, "RSSI")) {
        dbus_int16_t r = 0;
        if (var_basic(v, DBUS_TYPE_INT16, &r) == 0) {
            d->rssi = r;
            d->has_rssi = 1;
        }
    } else if (!strcmp(k, "UUIDs")) {
        DBusMessageIter var, arr;
        dbus_message_iter_recurse(v, &var);
        if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&var, &arr);
            while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRING) {
                const char *u = NULL;
                dbus_message_iter_get_basic(&arr, &u);
                if (u && !strcasecmp(u, UUID_A2DP_SINK))
                    d->audio_sink = 1;
                if (u && !strcasecmp(u, UUID_A2DP_SOURCE))
                    d->audio_source = 1;
                dbus_message_iter_next(&arr);
            }
        }
    }
    if (d->audio_sink && d->connected != was_connected)
        events |= BTEV_SINK_CHANGED;
    if (d->paired && !was_paired && BT.prompt.kind != BT_PROMPT_NONE &&
        !strcasecmp(BT.prompt.addr, d->addr))
        prompt_clear(); /* pairing completed */
    if (d->paired && !was_paired && !d->trusted) {
        /* trust newly paired devices so they can reconnect on their own */
        DBusMessage *m = dbus_message_new_method_call(BLUEZ, d->path, IF_PROPS, "Set");
        const char *ifn = IF_DEVICE, *prop = "Trusted";
        dbus_bool_t t = TRUE;
        DBusMessageIter it, var;
        dbus_message_iter_init_append(m, &it);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &ifn);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop);
        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &t);
        dbus_message_iter_close_container(&it, &var);
        dbus_connection_send(C, m, NULL);
        dbus_message_unref(m);
    }
    events |= BTEV_DEVICES;
}

static void track_prop(void *ctx, const char *k, DBusMessageIter *v)
{
    (void)ctx;
    if (!strcmp(k, "Title"))
        var_str(v, BT.title, sizeof BT.title);
    else if (!strcmp(k, "Artist"))
        var_str(v, BT.artist, sizeof BT.artist);
    else if (!strcmp(k, "Album"))
        var_str(v, BT.album, sizeof BT.album);
    else if (!strcmp(k, "Duration")) {
        dbus_uint32_t ms = 0;
        if (var_basic(v, DBUS_TYPE_UINT32, &ms) == 0)
            BT.duration_ms = (int)ms;
    }
}

static void player_prop(void *ctx, const char *k, DBusMessageIter *v)
{
    const char *path = ctx;
    str_copy(BT.player_path, sizeof BT.player_path, path);
    if (!strcmp(k, "Status")) {
        var_str(v, BT.status, sizeof BT.status);
        BT.position_at = now_ms();
    } else if (!strcmp(k, "Position")) {
        dbus_uint32_t ms = 0;
        if (var_basic(v, DBUS_TYPE_UINT32, &ms) == 0) {
            BT.position_ms = (int)ms;
            BT.position_at = now_ms();
        }
    } else if (!strcmp(k, "Track")) {
        DBusMessageIter var;
        dbus_message_iter_recurse(v, &var);
        BT.title[0] = BT.artist[0] = BT.album[0] = 0;
        BT.duration_ms = 0;
        each_prop(&var, track_prop, NULL);
    }
    events |= BTEV_TRACK;
}

static void transport_prop(void *ctx, const char *k, DBusMessageIter *v)
{
    transport_t *t = ctx;
    if (!strcmp(k, "Device"))
        var_str(v, t->dev, sizeof t->dev);
    else if (!strcmp(k, "UUID")) {
        char u[64] = "";
        var_str(v, u, sizeof u);
        t->local_sink = !strcasecmp(u, UUID_A2DP_SINK);
    } else if (!strcmp(k, "State"))
        var_str(v, t->state, sizeof t->state);
}

/* a phone is streaming when one of our sink transports is pending/active */
static void update_stream(void)
{
    transport_t *on = NULL;
    for (int i = 0; i < ntr; i++)
        if (tr[i].local_sink && (!strcmp(tr[i].state, "active") || !strcmp(tr[i].state, "pending")))
            on = &tr[i];
    if (on) {
        stream_stop_at = 0;
        char addr[18];
        addr_from_path(on->dev[0] ? on->dev : on->path, addr);
        if (!BT.streaming || strcmp(addr, BT.stream_addr)) {
            BT.streaming = 1;
            str_copy(BT.stream_addr, sizeof BT.stream_addr, addr);
            const bt_dev_t *d = bt_find(addr);
            str_copy(BT.stream_name, sizeof BT.stream_name, dev_label(d));
            events |= BTEV_STREAM_START;
        }
    } else if (BT.streaming && !stream_stop_at) {
        /* phones drop the transport briefly between tracks: debounce */
        stream_stop_at = now_ms() + 2500;
    }
}

static void object_ifaces(const char *path, DBusMessageIter *ifaces)
{
    DBusMessageIter it;
    dbus_message_iter_recurse(ifaces, &it);
    while (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter e;
        const char *ifn = NULL;
        dbus_message_iter_recurse(&it, &e);
        dbus_message_iter_get_basic(&e, &ifn);
        dbus_message_iter_next(&e);
        if (!ifn) {
        } else if (!strcmp(ifn, IF_ADAPTER)) {
            if (!BT.adapter[0])
                str_copy(BT.adapter, sizeof BT.adapter, path);
            if (!strcmp(BT.adapter, path)) {
                BT.available = 1;
                each_prop(&e, adapter_prop, NULL);
                if (!alias_set) {
                    alias_set = 1;
                    set_alias();
                }
            }
        } else if (!strcmp(ifn, IF_DEVICE)) {
            bt_dev_t *d = dev_by_path(path, 1);
            if (d)
                each_prop(&e, device_prop, d);
        } else if (!strcmp(ifn, IF_PLAYER)) {
            each_prop(&e, player_prop, (void *)path);
        } else if (!strcmp(ifn, IF_TRANSPORT)) {
            transport_t *t = tr_by_path(path, 1);
            if (t) {
                each_prop(&e, transport_prop, t);
                update_stream();
            }
        }
        dbus_message_iter_next(&it);
    }
}

static void object_removed(const char *path, DBusMessageIter *names)
{
    DBusMessageIter it;
    dbus_message_iter_recurse(names, &it);
    while (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
        const char *ifn = NULL;
        dbus_message_iter_get_basic(&it, &ifn);
        if (ifn && !strcmp(ifn, IF_DEVICE)) {
            for (int i = 0; i < BT.ndev; i++)
                if (!strcmp(BT.dev[i].path, path)) {
                    if (BT.dev[i].audio_sink && BT.dev[i].connected)
                        events |= BTEV_SINK_CHANGED;
                    BT.dev[i] = BT.dev[--BT.ndev];
                    events |= BTEV_DEVICES;
                    break;
                }
        } else if (ifn && !strcmp(ifn, IF_PLAYER) && !strcmp(BT.player_path, path)) {
            BT.player_path[0] = 0;
            events |= BTEV_TRACK;
        } else if (ifn && !strcmp(ifn, IF_TRANSPORT)) {
            for (int i = 0; i < ntr; i++)
                if (!strcmp(tr[i].path, path)) {
                    tr[i] = tr[--ntr];
                    break;
                }
            update_stream();
        } else if (ifn && !strcmp(ifn, IF_ADAPTER) && !strcmp(BT.adapter, path)) {
            BT.available = 0;
            BT.adapter[0] = 0;
            events |= BTEV_DEVICES;
        }
        dbus_message_iter_next(&it);
    }
}

/* ---------------- method calls ---------------- */

typedef void (*reply_fn)(DBusMessage *reply, const char *path);

typedef struct {
    reply_fn fn;
    char path[160];
} pending_t;

static void pending_done(DBusPendingCall *pc, void *data)
{
    pending_t *p = data;
    DBusMessage *r = dbus_pending_call_steal_reply(pc);
    if (p->fn)
        p->fn(r, p->path);
    if (r)
        dbus_message_unref(r);
}

/* sends `m` (consumed); fn(reply, path) runs later from bt_dispatch() */
static void call(DBusMessage *m, int timeout_ms, reply_fn fn, const char *path)
{
    if (!m)
        return;
    DBusPendingCall *pc = NULL;
    if (!fn) {
        dbus_message_set_no_reply(m, TRUE);
        dbus_connection_send(C, m, NULL);
    } else if (dbus_connection_send_with_reply(C, m, &pc, timeout_ms) && pc) {
        pending_t *p = xcalloc(1, sizeof *p);
        p->fn = fn;
        str_copy(p->path, sizeof p->path, path ? path : "");
        dbus_pending_call_set_notify(pc, pending_done, p, free);
        dbus_pending_call_unref(pc);
    }
    dbus_message_unref(m);
    dbus_connection_flush(C);
}

static const char *reply_error(DBusMessage *r)
{
    if (!r)
        return "no reply";
    if (dbus_message_get_type(r) != DBUS_MESSAGE_TYPE_ERROR)
        return NULL;
    const char *text = NULL;
    if (dbus_message_get_args(r, NULL, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID) && text)
        return text;
    const char *name = dbus_message_get_error_name(r);
    return name ? name : "error";
}

static void set_bool(const char *path, const char *ifn, const char *prop, int on)
{
    if (!C || !path[0])
        return;
    DBusMessage *m = dbus_message_new_method_call(BLUEZ, path, IF_PROPS, "Set");
    dbus_bool_t b = on ? TRUE : FALSE;
    DBusMessageIter it, var;
    dbus_message_iter_init_append(m, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &ifn);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop);
    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(&it, &var);
    call(m, 5000, NULL, NULL);
}

static void set_alias(void)
{
    if (!BT.adapter[0])
        return;
    DBusMessage *m = dbus_message_new_method_call(BLUEZ, BT.adapter, IF_PROPS, "Set");
    const char *ifn = IF_ADAPTER, *prop = "Alias", *val = alias_name;
    DBusMessageIter it, var;
    dbus_message_iter_init_append(m, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &ifn);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop);
    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&it, &var);
    call(m, 5000, NULL, NULL);
}

static bt_dev_t *dev_by_addr(const char *addr)
{
    return (bt_dev_t *)bt_find(addr);
}

static void connect_done(DBusMessage *r, const char *path)
{
    bt_dev_t *d = dev_by_path(path, 0);
    const char *e = reply_error(r);
    if (d)
        d->busy = 0;
    if (e)
        msg("Could not connect to %s (%s)", dev_label(d), e);
    else
        msg("Connected: %s", dev_label(d));
    events |= BTEV_DEVICES;
}

static void device_call(bt_dev_t *d, const char *method, int timeout, reply_fn fn)
{
    d->busy = fn != NULL;
    call(dbus_message_new_method_call(BLUEZ, d->path, IF_DEVICE, method), timeout, fn, d->path);
    events |= BTEV_DEVICES;
}

static void pair_done(DBusMessage *r, const char *path)
{
    bt_dev_t *d = dev_by_path(path, 0);
    const char *e = reply_error(r);
    if (e && strstr(e, "AlreadyExists"))
        e = NULL;
    if (e) {
        if (d)
            d->busy = 0;
        msg("Pairing with %s failed (%s)", dev_label(d), e);
        events |= BTEV_DEVICES;
        return;
    }
    if (d) {
        set_bool(d->path, IF_DEVICE, "Trusted", 1);
        device_call(d, "Connect", 30000, connect_done);
    }
}

static void disconnect_done(DBusMessage *r, const char *path)
{
    (void)r;
    bt_dev_t *d = dev_by_path(path, 0);
    if (d)
        d->busy = 0;
    events |= BTEV_DEVICES;
}

void bt_connect(const char *addr)
{
    bt_dev_t *d = dev_by_addr(addr);
    if (C && d && !d->busy && !d->connected && d->paired)
        device_call(d, "Connect", 30000, connect_done);
}

void bt_activate(const char *addr)
{
    bt_dev_t *d = dev_by_addr(addr);
    if (!C || !d || d->busy)
        return;
    if (d->connected) {
        device_call(d, "Disconnect", 10000, disconnect_done);
    } else if (!d->paired) {
        allow_pair_until = now_ms() + 60000; /* our agent may confirm this pairing */
        if (BT.discovering)
            call(dbus_message_new_method_call(BLUEZ, BT.adapter, IF_ADAPTER, "StopDiscovery"), 5000,
                 NULL, NULL);
        msg("Pairing with %s\xE2\x80\xA6", dev_label(d));
        device_call(d, "Pair", 60000, pair_done);
    } else {
        msg("Connecting to %s\xE2\x80\xA6", dev_label(d));
        device_call(d, "Connect", 30000, connect_done);
    }
}

void bt_remove(const char *addr)
{
    bt_dev_t *d = dev_by_addr(addr);
    if (!C || !d || !BT.adapter[0])
        return;
    DBusMessage *m = dbus_message_new_method_call(BLUEZ, BT.adapter, IF_ADAPTER, "RemoveDevice");
    const char *p = d->path;
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &p, DBUS_TYPE_INVALID);
    msg("Forgot %s", dev_label(d));
    call(m, 10000, NULL, NULL);
}

int bt_forget_all(void)
{
    if (!C || !BT.adapter[0])
        return 0;
    int n = 0;
    for (int i = 0; i < BT.ndev; i++) {
        bt_dev_t *d = &BT.dev[i];
        if (!d->paired && !d->trusted)
            continue;
        DBusMessage *m = dbus_message_new_method_call(BLUEZ, BT.adapter, IF_ADAPTER, "RemoveDevice");
        const char *p = d->path;
        dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &p, DBUS_TYPE_INVALID);
        call(m, 10000, NULL, NULL);
        n++;
    }
    if (n)
        msg("Forgot %d Bluetooth device%s \xE2\x80\x94 also remove " "BSPlayer from your phone's list", n,
            n == 1 ? "" : "s");
    else
        msg("No paired Bluetooth devices");
    return n;
}

void bt_set_powered(int on)
{
    set_bool(BT.adapter, IF_ADAPTER, "Powered", on);
}

void bt_set_visible(int on)
{
    if (on && !BT.powered)
        bt_set_powered(1);
    set_bool(BT.adapter, IF_ADAPTER, "Pairable", on);
    set_bool(BT.adapter, IF_ADAPTER, "Discoverable", on);
}

void bt_scan(int on)
{
    if (!C || !BT.adapter[0])
        return;
    if (on && !BT.powered)
        bt_set_powered(1);
    call(dbus_message_new_method_call(BLUEZ, BT.adapter, IF_ADAPTER, on ? "StartDiscovery" : "StopDiscovery"),
         5000, NULL, NULL);
    scan_until = on ? now_ms() + 25000 : 0;
}

void bt_player(const char *method)
{
    if (C && BT.player_path[0])
        call(dbus_message_new_method_call(BLUEZ, BT.player_path, IF_PLAYER, method), 5000, NULL, NULL);
}

int bt_position_ms(void)
{
    int p = BT.position_ms;
    if (!strcmp(BT.status, "playing") && BT.position_at)
        p += (int)(now_ms() - BT.position_at);
    if (BT.duration_ms > 0 && p > BT.duration_ms)
        p = BT.duration_ms;
    return p < 0 ? 0 : p;
}

/* ---------------- agent (pairing requests) ----------------
 * Capability "DisplayYesNo": phones show a 6-digit code and so does the
 * player; the user confirms on both. Requests are only considered while
 * BSPlayer is visible or for a pairing the user started from the menu. */

static int pairing_allowed(void)
{
    return BT.discoverable || BT.pairable || now_ms() < allow_pair_until;
}

static void prompt_clear(void)
{
    if (prompt_msg) {
        dbus_message_unref(prompt_msg);
        prompt_msg = NULL;
    }
    if (BT.prompt.kind != BT_PROMPT_NONE) {
        memset(&BT.prompt, 0, sizeof BT.prompt);
        events |= BTEV_PROMPT;
    }
}

/* the phone gave up or started over: say no to a request still waiting */
static void prompt_reject_pending(void)
{
    if (!prompt_msg)
        return;
    DBusMessage *r = dbus_message_new_error(prompt_msg, "org.bluez.Error.Canceled", "Superseded");
    dbus_connection_send(C, r, NULL);
    dbus_message_unref(r);
    dbus_connection_flush(C);
}

static void prompt_set(int kind, const char *dpath, const char *code, DBusMessage *wait)
{
    prompt_reject_pending();
    prompt_clear();
    /* phones give up on a pairing after about 30 s: never show an old code */
    prompt_until = now_ms() + 45000;
    bt_dev_t *d = dpath ? dev_by_path(dpath, 0) : NULL;
    BT.prompt.kind = kind;
    if (d)
        str_copy(BT.prompt.addr, sizeof BT.prompt.addr, d->addr);
    else if (dpath)
        addr_from_path(dpath, BT.prompt.addr);
    str_copy(BT.prompt.name, sizeof BT.prompt.name, d && d->name[0] ? d->name : BT.prompt.addr);
    str_copy(BT.prompt.code, sizeof BT.prompt.code, code ? code : "");
    if (wait)
        prompt_msg = dbus_message_ref(wait);
    events |= BTEV_PROMPT;
    LOG("bt: pairing prompt %d for %s code '%s'", kind, BT.prompt.name, BT.prompt.code);
}

void bt_prompt_answer(int accept)
{
    if (prompt_msg) {
        DBusMessage *r = accept ? dbus_message_new_method_return(prompt_msg)
                                : dbus_message_new_error(prompt_msg, "org.bluez.Error.Rejected",
                                                         "Rejected on BSPlayer");
        dbus_connection_send(C, r, NULL);
        dbus_message_unref(r);
        dbus_connection_flush(C);
        if (accept)
            allow_pair_until = now_ms() + 30000; /* let the follow-up service requests through */
    }
    prompt_clear();
}

static DBusHandlerResult agent_msg(DBusConnection *c, DBusMessage *m, void *ud)
{
    (void)ud;
    if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_METHOD_CALL ||
        !dbus_message_has_interface(m, "org.bluez.Agent1"))
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    const char *mem = dbus_message_get_member(m);
    const char *dpath = NULL;
    DBusMessage *r = NULL;
    int allow = pairing_allowed();
    char code[16];

    if (!strcmp(mem, "RequestConfirmation")) {
        dbus_uint32_t pk = 0;
        dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &dpath, DBUS_TYPE_UINT32, &pk, DBUS_TYPE_INVALID);
        if (allow) {
            snprintf(code, sizeof code, "%06u", (unsigned)pk);
            prompt_set(BT_PROMPT_CONFIRM, dpath, code, m); /* answered by bt_prompt_answer() */
            return DBUS_HANDLER_RESULT_HANDLED;
        }
    } else if (!strcmp(mem, "RequestAuthorization")) {
        dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &dpath, DBUS_TYPE_INVALID);
        if (allow) {
            prompt_set(BT_PROMPT_AUTHORIZE, dpath, NULL, m);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
    } else if (!strcmp(mem, "RequestPinCode")) {
        /* legacy pairing: headsets use 0000; anything else gets a PIN to type */
        dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &dpath, DBUS_TYPE_INVALID);
        bt_dev_t *d = dpath ? dev_by_path(dpath, 0) : NULL;
        if (allow) {
            if (d && d->audio_sink && !strstr(d->icon, "phone") && !strstr(d->icon, "computer"))
                snprintf(code, sizeof code, "0000");
            else
                snprintf(code, sizeof code, "%04u", (unsigned)(now_ms() % 9000 + 1000));
            const char *pin = code;
            r = dbus_message_new_method_return(m);
            dbus_message_append_args(r, DBUS_TYPE_STRING, &pin, DBUS_TYPE_INVALID);
            if (strcmp(code, "0000"))
                prompt_set(BT_PROMPT_SHOW, dpath, code, NULL);
        }
    } else if (!strcmp(mem, "DisplayPinCode")) {
        const char *pin = NULL;
        dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &dpath, DBUS_TYPE_STRING, &pin, DBUS_TYPE_INVALID);
        if (allow) {
            prompt_set(BT_PROMPT_SHOW, dpath, pin, NULL);
            r = dbus_message_new_method_return(m);
        }
    } else if (!strcmp(mem, "DisplayPasskey")) {
        dbus_uint32_t pk = 0;
        dbus_uint16_t entered = 0;
        dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &dpath, DBUS_TYPE_UINT32, &pk, DBUS_TYPE_UINT16,
                              &entered, DBUS_TYPE_INVALID);
        snprintf(code, sizeof code, "%06u", (unsigned)pk);
        if (BT.prompt.kind != BT_PROMPT_SHOW || strcmp(BT.prompt.code, code))
            prompt_set(BT_PROMPT_SHOW, dpath, code, NULL);
        r = dbus_message_new_method_return(m);
    } else if (!strcmp(mem, "RequestPasskey")) {
        /* we cannot type a code shown on the other device */
    } else if (!strcmp(mem, "AuthorizeService")) {
        dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &dpath, DBUS_TYPE_INVALID);
        bt_dev_t *d = dpath ? dev_by_path(dpath, 0) : NULL;
        if (allow || (d && (d->paired || d->trusted)))
            r = dbus_message_new_method_return(m);
    } else if (!strcmp(mem, "Cancel")) {
        prompt_clear();
        r = dbus_message_new_method_return(m);
    } else { /* Release */
        BT.agent_ok = 0;
        r = dbus_message_new_method_return(m);
    }
    if (!r) {
        LOG("bt: rejected %s (BSPlayer not visible and no pairing started)", mem);
        /* a dialog from an earlier attempt must not stay up with its old code */
        if (strcmp(mem, "AuthorizeService")) {
            prompt_reject_pending();
            prompt_clear();
        }
        r = dbus_message_new_error(m, "org.bluez.Error.Rejected", "Make BSPlayer visible first");
        if (strcmp(mem, "AuthorizeService"))
            msg("Pairing refused: tap \xE2\x80\x9CMake visible to phones\xE2\x80\x9D on BSPlayer first");
    }
    dbus_connection_send(c, r, NULL);
    dbus_message_unref(r);
    dbus_connection_flush(c);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static const DBusObjectPathVTable agent_vtable = { .message_function = agent_msg };

static void default_agent_done(DBusMessage *r, const char *path)
{
    (void)path;
    const char *e = reply_error(r);
    if (e)
        LOG("bt: RequestDefaultAgent failed: %s", e);
}

static void agent_registered(DBusMessage *r, const char *path)
{
    (void)path;
    const char *e = reply_error(r);
    if (e && !strstr(e, "AlreadyExists") && !strstr(e, "already")) {
        LOG("bt: RegisterAgent failed (%s), retrying", e);
        BT.agent_ok = 0;
        agent_retry_at = now_ms() + 2000;
    } else {
        LOG("bt: pairing agent registered");
        BT.agent_ok = 1;
        const char *p = AGENT_PATH;
        DBusMessage *m =
            dbus_message_new_method_call(BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent");
        dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &p, DBUS_TYPE_INVALID);
        call(m, 5000, default_agent_done, NULL);
    }
    events |= BTEV_DEVICES;
}

static void register_agent(void)
{
    const char *p = AGENT_PATH, *cap = "DisplayYesNo";
    DBusMessage *m = dbus_message_new_method_call(BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent");
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &p, DBUS_TYPE_STRING, &cap, DBUS_TYPE_INVALID);
    agent_retry_at = now_ms() + 5000; /* in case no reply ever comes */
    call(m, 5000, agent_registered, NULL);
}

/* ---------------- bluetoothd presence ---------------- */

static void bluez_gone(void)
{
    int was_streaming = BT.streaming;
    prompt_clear();
    memset(&BT, 0, sizeof BT);
    ntr = 0;
    bluez_up = 0;
    alias_set = 0;
    events |= BTEV_DEVICES | BTEV_SINK_CHANGED | (was_streaming ? BTEV_STREAM_STOP : 0);
}

static void bluez_appeared(void)
{
    DBusMessage *m;
    bluez_up = 1;
    BT.agent_ok = 0;
    register_agent(); /* retried from bt_tick() until BlueZ accepts it */

    /* load every existing object (adapter, paired devices, players, transports) */
    DBusError err;
    dbus_error_init(&err);
    m = dbus_message_new_method_call(BLUEZ, "/", IF_OBJMGR, "GetManagedObjects");
    DBusMessage *r = dbus_connection_send_with_reply_and_block(C, m, 3000, &err);
    dbus_message_unref(m);
    if (!r) {
        LOG("bt: GetManagedObjects failed: %s", err.message ? err.message : "?");
        dbus_error_free(&err);
        return;
    }
    DBusMessageIter it, arr;
    dbus_message_iter_init(r, &it);
    if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&it, &arr);
        while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter e;
            const char *opath = NULL;
            dbus_message_iter_recurse(&arr, &e);
            dbus_message_iter_get_basic(&e, &opath);
            dbus_message_iter_next(&e);
            if (opath)
                object_ifaces(opath, &e);
            dbus_message_iter_next(&arr);
        }
    }
    dbus_message_unref(r);
    if (BT.adapter[0] && !alias_set) {
        alias_set = 1;
        set_alias();
    }
    LOG("bt: BlueZ ready (adapter %s, %d known devices)", BT.adapter[0] ? BT.adapter : "none", BT.ndev);
    events |= BTEV_DEVICES | BTEV_SINK_CHANGED;
}

/* ---------------- signals ---------------- */

static DBusHandlerResult filter(DBusConnection *c, DBusMessage *m, void *ud)
{
    (void)c;
    (void)ud;
    const char *path = dbus_message_get_path(m);
    DBusMessageIter it;
    if (dbus_message_is_signal(m, IF_PROPS, "PropertiesChanged") && path) {
        const char *ifn = NULL;
        if (!dbus_message_iter_init(m, &it))
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        dbus_message_iter_get_basic(&it, &ifn);
        dbus_message_iter_next(&it);
        if (!ifn) {
        } else if (!strcmp(ifn, IF_ADAPTER) && !strcmp(path, BT.adapter)) {
            each_prop(&it, adapter_prop, NULL);
        } else if (!strcmp(ifn, IF_DEVICE)) {
            bt_dev_t *d = dev_by_path(path, 0);
            if (d)
                each_prop(&it, device_prop, d);
        } else if (!strcmp(ifn, IF_PLAYER)) {
            each_prop(&it, player_prop, (void *)path);
        } else if (!strcmp(ifn, IF_TRANSPORT)) {
            transport_t *t = tr_by_path(path, 1);
            if (t) {
                each_prop(&it, transport_prop, t);
                update_stream();
            }
        }
    } else if (dbus_message_is_signal(m, IF_OBJMGR, "InterfacesAdded")) {
        const char *opath = NULL;
        if (dbus_message_iter_init(m, &it)) {
            dbus_message_iter_get_basic(&it, &opath);
            dbus_message_iter_next(&it);
            if (opath)
                object_ifaces(opath, &it);
        }
    } else if (dbus_message_is_signal(m, IF_OBJMGR, "InterfacesRemoved")) {
        const char *opath = NULL;
        if (dbus_message_iter_init(m, &it)) {
            dbus_message_iter_get_basic(&it, &opath);
            dbus_message_iter_next(&it);
            if (opath)
                object_removed(opath, &it);
        }
    } else if (dbus_message_is_signal(m, "org.freedesktop.DBus", "NameOwnerChanged")) {
        const char *name = NULL, *old = NULL, *nw = NULL;
        if (dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &old,
                                  DBUS_TYPE_STRING, &nw, DBUS_TYPE_INVALID) &&
            name && !strcmp(name, BLUEZ)) {
            if (nw && nw[0])
                bluez_appeared();
            else
                bluez_gone();
        }
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

/* ---------------- public ---------------- */

int bt_init(const char *alias)
{
    if (alias && *alias)
        str_copy(alias_name, sizeof alias_name, alias);
    DBusError err;
    dbus_error_init(&err);
    C = dbus_bus_get_private(DBUS_BUS_SYSTEM, &err);
    if (!C) {
        LOG("bt: no system D-Bus (%s): Bluetooth disabled", err.message ? err.message : "?");
        dbus_error_free(&err);
        return -1;
    }
    dbus_connection_set_exit_on_disconnect(C, FALSE);
    dbus_bus_add_match(C, "type='signal',sender='org.bluez',interface='" IF_PROPS "'", NULL);
    dbus_bus_add_match(C, "type='signal',sender='org.bluez',interface='" IF_OBJMGR "'", NULL);
    dbus_bus_add_match(C,
                       "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',"
                       "arg0='org.bluez'",
                       NULL);
    dbus_connection_add_filter(C, filter, NULL, NULL);
    dbus_connection_register_object_path(C, AGENT_PATH, &agent_vtable, NULL);
    dbus_connection_flush(C);
    if (dbus_bus_name_has_owner(C, BLUEZ, NULL))
        bluez_appeared();
    else
        LOG("bt: waiting for bluetoothd");
    int fd = -1;
    dbus_connection_get_unix_fd(C, &fd);
    return fd;
}

int bt_fd(void)
{
    int fd = -1;
    if (C)
        dbus_connection_get_unix_fd(C, &fd);
    return fd;
}

void bt_dispatch(void)
{
    if (!C)
        return;
    dbus_connection_read_write(C, 0);
    while (dbus_connection_dispatch(C) == DBUS_DISPATCH_DATA_REMAINS) {
    }
}

void bt_tick(void)
{
    if (!C)
        return;
    int64_t now = now_ms();
    if (scan_until && now > scan_until) {
        bt_scan(0);
        events |= BTEV_DEVICES;
    }
    if (bluez_up && !BT.agent_ok && agent_retry_at && now >= agent_retry_at)
        register_agent();
    if (now >= receiver_check_at) { /* is bluez-alsa running? (shown in the menu) */
        receiver_check_at = now + 3000;
        int ok = dbus_bus_name_has_owner(C, "org.bluealsa", NULL) ? 1 : 0;
        if (ok != BT.receiver_ok) {
            BT.receiver_ok = ok;
            events |= BTEV_DEVICES;
        }
    }
    if (BT.prompt.kind != BT_PROMPT_NONE && now >= prompt_until) {
        LOG("bt: pairing prompt for %s timed out", BT.prompt.name);
        prompt_reject_pending();
        prompt_clear();
    }
    if (stream_stop_at && now >= stream_stop_at) {
        stream_stop_at = 0;
        BT.streaming = 0;
        events |= BTEV_STREAM_STOP;
    }
    bt_dispatch();
}

#endif /* TM_BLUETOOTH */
