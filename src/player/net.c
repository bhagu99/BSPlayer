/* net.c - network status and Wi-Fi control (see net.h) */
#include "net.h"
#include "util.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define WPA_DIR "/run/wpa_supplicant"

net_state_t NET;

static int wpa_fd = -1;
static char wpa_bound_if[16];
static char wpa_local[108];
static int64_t scan_started;

/* ---------------- wpa_supplicant control socket ---------------- */

static void wpa_close(void)
{
    if (wpa_fd >= 0) {
        close(wpa_fd);
        unlink(wpa_local);
    }
    wpa_fd = -1;
    wpa_bound_if[0] = 0;
}

static int wpa_open(const char *ifname)
{
    if (wpa_fd >= 0 && !strcmp(wpa_bound_if, ifname))
        return 0;
    wpa_close();
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(wpa_local, sizeof wpa_local, "/tmp/tinymusic-wpa-%d", (int)getpid());
    unlink(wpa_local);
    str_copy(a.sun_path, sizeof a.sun_path, wpa_local);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) {
        close(fd);
        return -1;
    }
    struct sockaddr_un d = { .sun_family = AF_UNIX };
    snprintf(d.sun_path, sizeof d.sun_path, WPA_DIR "/%s", ifname);
    if (connect(fd, (struct sockaddr *)&d, sizeof d) < 0) {
        close(fd);
        unlink(wpa_local);
        return -1;
    }
    wpa_fd = fd;
    str_copy(wpa_bound_if, sizeof wpa_bound_if, ifname);
    return 0;
}

/* sends cmd, reply into buf (NUL-terminated); returns length or -1 */
static int wpa_cmd(const char *cmd, char *buf, size_t n)
{
    if (!NET.wifi_if[0] || wpa_open(NET.wifi_if) < 0)
        return -1;
    if (send(wpa_fd, cmd, strlen(cmd), 0) < 0) {
        wpa_close();
        return -1;
    }
    int64_t until = now_ms() + 2000;
    for (;;) {
        int left = (int)(until - now_ms());
        if (left <= 0)
            return -1;
        struct pollfd p = { wpa_fd, POLLIN, 0 };
        if (poll(&p, 1, left) <= 0)
            continue;
        ssize_t r = recv(wpa_fd, buf, n - 1, 0);
        if (r < 0) {
            wpa_close();
            return -1;
        }
        buf[r] = 0;
        if (buf[0] == '<') /* unsolicited event (we never ATTACH, but be safe) */
            continue;
        return (int)r;
    }
}

static int wpa_ok_cmd(const char *cmd)
{
    char b[64];
    return wpa_cmd(cmd, b, sizeof b) > 0 && !strncmp(b, "OK", 2) ? 0 : -1;
}

/* value of "key=value" lines */
static int kv(const char *text, const char *key, char *out, size_t n)
{
    size_t kl = strlen(key);
    for (const char *l = text; l && *l;) {
        if (!strncmp(l, key, kl) && l[kl] == '=') {
            const char *v = l + kl + 1, *e = strchr(v, '\n');
            size_t len = e ? (size_t)(e - v) : strlen(v);
            if (len >= n)
                len = n - 1;
            memcpy(out, v, len);
            out[len] = 0;
            return 1;
        }
        l = strchr(l, '\n');
        if (l)
            l++;
    }
    out[0] = 0;
    return 0;
}

/* wpa_supplicant prints SSIDs with \xNN / \" escapes */
static void unescape(const char *in, char *out, size_t n)
{
    size_t o = 0;
    while (*in && o + 1 < n) {
        if (in[0] == '\\' && in[1] == 'x' && in[2] && in[3]) {
            char h[3] = { in[2], in[3], 0 };
            out[o++] = (char)strtol(h, NULL, 16);
            in += 4;
        } else if (in[0] == '\\' && in[1]) {
            out[o++] = in[1];
            in += 2;
        } else {
            out[o++] = *in++;
        }
    }
    out[o] = 0;
}

static void hex_of(const char *s, char *out, size_t n)
{
    size_t o = 0;
    for (; *s && o + 3 < n; s++)
        o += (size_t)snprintf(out + o, n - o, "%02x", (unsigned char)*s);
    out[o] = 0;
}

/* id of a saved network with this SSID, -1 = none */
static int saved_id(const char *ssid)
{
    static char b[8192];
    if (wpa_cmd("LIST_NETWORKS", b, sizeof b) <= 0)
        return -1;
    char *l = strchr(b, '\n'); /* header line */
    while (l && *++l) {
        char *e = strchr(l, '\n');
        if (e)
            *e = 0;
        char *t1 = strchr(l, '\t');
        if (t1) {
            *t1 = 0;
            char *t2 = strchr(t1 + 1, '\t');
            if (t2)
                *t2 = 0;
            char name[64];
            unescape(t1 + 1, name, sizeof name);
            if (!strcmp(name, ssid))
                return atoi(l);
        }
        if (!e)
            break;
        l = e;
    }
    return -1;
}

/* ---------------- state ---------------- */

static void read_ifs(void)
{
    NET.nifs = 0;
    NET.wifi_if[0] = 0;
    DIR *d = opendir("/sys/class/net");
    if (!d)
        return;
    int sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct dirent *e;
    while ((e = readdir(d)) && NET.nifs < NET_MAX_IF) {
        const char *n = e->d_name;
        if (n[0] == '.' || !strcmp(n, "lo") || !strncmp(n, "p2p", 3) || strlen(n) >= 16)
            continue;
        net_if_t *f = &NET.ifs[NET.nifs++];
        memset(f, 0, sizeof *f);
        str_copy(f->name, sizeof f->name, n);
        char p[128], v[16];
        struct stat st;
        snprintf(p, sizeof p, "/sys/class/net/%s/wireless", n);
        f->wifi = stat(p, &st) == 0;
        if (!f->wifi) {
            snprintf(p, sizeof p, "/sys/class/net/%s/phy80211", n);
            f->wifi = stat(p, &st) == 0;
        }
        snprintf(p, sizeof p, "/sys/class/net/%s/carrier", n);
        f->carrier = read_small_file(p, v, sizeof v) > 0 && v[0] == '1';
        if (sock >= 0) {
            struct ifreq ifr;
            memset(&ifr, 0, sizeof ifr);
            str_copy(ifr.ifr_name, sizeof ifr.ifr_name, n);
            if (ioctl(sock, SIOCGIFADDR, &ifr) == 0) {
                struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
                inet_ntop(AF_INET, &sin->sin_addr, f->ip, sizeof f->ip);
                if (!strcmp(f->ip, "0.0.0.0"))
                    f->ip[0] = 0;
            }
        }
        if (f->wifi && !NET.wifi_if[0]) {
            snprintf(p, sizeof p, WPA_DIR "/%s", n);
            if (stat(p, &st) == 0)
                str_copy(NET.wifi_if, sizeof NET.wifi_if, n);
        }
    }
    closedir(d);
    if (sock >= 0)
        close(sock);
    /* Ethernet first, then Wi-Fi, by name */
    for (int i = 1; i < NET.nifs; i++)
        for (int j = i; j > 0; j--) {
            net_if_t *a = &NET.ifs[j - 1], *b = &NET.ifs[j];
            if (a->wifi > b->wifi || (a->wifi == b->wifi && strcmp(a->name, b->name) > 0)) {
                net_if_t t = *a;
                *a = *b;
                *b = t;
            }
        }
}

static int has_default_route(void)
{
    FILE *f = fopen("/proc/net/route", "r");
    if (!f)
        return 0;
    char line[256];
    int found = 0;
    while (fgets(line, sizeof line, f)) {
        char ifn[32];
        unsigned dest, gw, flags;
        if (sscanf(line, "%31s %x %x %x", ifn, &dest, &gw, &flags) == 4 && dest == 0 && (flags & 1))
            found = 1;
    }
    fclose(f);
    return found;
}

static int cmp_ap(const void *a, const void *b)
{
    const net_ap_t *x = a, *y = b;
    if (x->current != y->current)
        return y->current - x->current;
    if (x->saved != y->saved)
        return y->saved - x->saved;
    return y->signal - x->signal;
}

static void read_scan(void)
{
    static char b[16384];
    if (wpa_cmd("SCAN_RESULTS", b, sizeof b) <= 0)
        return;
    NET.naps = 0;
    char *l = strchr(b, '\n'); /* header */
    while (l && *++l && NET.naps < NET_MAX_AP) {
        char *e = strchr(l, '\n');
        if (e)
            *e = 0;
        /* bssid \t freq \t signal \t flags \t ssid */
        char *f[5];
        int nf = 0;
        char *s = l;
        while (nf < 5) {
            f[nf++] = s;
            char *t = strchr(s, '\t');
            if (!t)
                break;
            *t = 0;
            s = t + 1;
        }
        if (nf == 5 && f[4][0]) {
            char ssid[64];
            unescape(f[4], ssid, sizeof ssid);
            int sig = atoi(f[2]);
            int k;
            for (k = 0; k < NET.naps; k++) /* one entry per network name */
                if (!strcmp(NET.aps[k].ssid, ssid))
                    break;
            if (k == NET.naps) {
                net_ap_t *a = &NET.aps[NET.naps++];
                memset(a, 0, sizeof *a);
                str_copy(a->ssid, sizeof a->ssid, ssid);
                a->signal = sig;
                a->secure = strstr(f[3], "WPA") || strstr(f[3], "WEP") || strstr(f[3], "RSN") || strstr(f[3], "SAE");
                a->sae_only = strstr(f[3], "SAE") && !strstr(f[3], "PSK");
            } else if (sig > NET.aps[k].signal) {
                NET.aps[k].signal = sig;
            }
        }
        if (!e)
            break;
        l = e;
    }
    /* saved networks */
    static char ln[8192];
    if (wpa_cmd("LIST_NETWORKS", ln, sizeof ln) > 0)
        for (int k = 0; k < NET.naps; k++) {
            char esc[200];
            /* cheap check: the name appears as a field of LIST_NETWORKS */
            snprintf(esc, sizeof esc, "\t%s\t", NET.aps[k].ssid);
            NET.aps[k].saved = strstr(ln, esc) != NULL;
        }
    for (int k = 0; k < NET.naps; k++)
        NET.aps[k].current = NET.ssid[0] && !strcmp(NET.aps[k].ssid, NET.ssid) && !strcmp(NET.wpa_state, "COMPLETED");
    qsort(NET.aps, (size_t)NET.naps, sizeof NET.aps[0], cmp_ap);
}

void net_tick(void)
{
    char before[512];
    snprintf(before, sizeof before, "%d|%s|%s|%d|%d|%s", NET.nifs, NET.wpa_state, NET.ssid, NET.naps, NET.online,
             NET.online_ip);
    for (int i = 0; i < NET.nifs; i++)
        snprintf(before + strlen(before), sizeof before - strlen(before), "|%s%d%s", NET.ifs[i].name,
                 NET.ifs[i].carrier, NET.ifs[i].ip);

    read_ifs();
    NET.online = 0;
    NET.online_ip[0] = 0;
    int route = has_default_route();
    for (int i = 0; i < NET.nifs; i++)
        if (NET.ifs[i].ip[0] && route && !NET.online) {
            NET.online = 1;
            str_copy(NET.online_ip, sizeof NET.online_ip, NET.ifs[i].ip);
        }

    static char st[2048];
    NET.wpa_ok = NET.wifi_if[0] && wpa_cmd("STATUS", st, sizeof st) > 0;
    if (NET.wpa_ok) {
        kv(st, "wpa_state", NET.wpa_state, sizeof NET.wpa_state);
        char raw[200];
        kv(st, "ssid", raw, sizeof raw);
        unescape(raw, NET.ssid, sizeof NET.ssid);
        if (!strcmp(NET.wpa_state, "COMPLETED") && NET.connecting[0] && !strcmp(NET.ssid, NET.connecting)) {
            NET.connecting[0] = 0;
            /* SELECT_NETWORK disabled the others: keep them for later */
            wpa_ok_cmd("ENABLE_NETWORK all");
            wpa_ok_cmd("SAVE_CONFIG");
        }
        if (NET.scanning && now_ms() - scan_started > 4000) {
            read_scan();
            NET.scanning = 0;
        } else if (!NET.scanning) {
            for (int k = 0; k < NET.naps; k++)
                NET.aps[k].current =
                    NET.ssid[0] && !strcmp(NET.aps[k].ssid, NET.ssid) && !strcmp(NET.wpa_state, "COMPLETED");
        }
    } else {
        wpa_close();
        NET.wpa_state[0] = NET.ssid[0] = 0;
        NET.naps = 0;
        NET.scanning = 0;
    }

    char after[512];
    snprintf(after, sizeof after, "%d|%s|%s|%d|%d|%s", NET.nifs, NET.wpa_state, NET.ssid, NET.naps, NET.online,
             NET.online_ip);
    for (int i = 0; i < NET.nifs; i++)
        snprintf(after + strlen(after), sizeof after - strlen(after), "|%s%d%s", NET.ifs[i].name, NET.ifs[i].carrier,
                 NET.ifs[i].ip);
    if (strcmp(before, after))
        NET.gen++;
}

void net_scan(void)
{
    if (!NET.wifi_if[0])
        return;
    char b[64];
    if (wpa_cmd("SCAN", b, sizeof b) > 0) { /* FAIL-BUSY: a scan already runs */
        NET.scanning = 1;
        scan_started = now_ms();
        NET.gen++;
    }
}

int net_connect(const char *ssid, const char *psk, int sae_only)
{
    if (!NET.wifi_if[0] || !ssid || !*ssid)
        return -1;
    char b[256], cmd[512], hex[200];
    int id = saved_id(ssid);
    if (id < 0) {
        if (wpa_cmd("ADD_NETWORK", b, sizeof b) <= 0 || b[0] < '0' || b[0] > '9')
            return -1;
        id = atoi(b);
    }
    hex_of(ssid, hex, sizeof hex);
    snprintf(cmd, sizeof cmd, "SET_NETWORK %d ssid %s", id, hex);
    if (wpa_ok_cmd(cmd) < 0)
        return -1;
    snprintf(cmd, sizeof cmd, "SET_NETWORK %d scan_ssid 1", id); /* hidden networks */
    wpa_ok_cmd(cmd);
    if (psk && *psk) {
        if (sae_only) {
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d key_mgmt SAE", id);
            wpa_ok_cmd(cmd);
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d ieee80211w 2", id);
            wpa_ok_cmd(cmd);
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d sae_password \"%s\"", id, psk);
        } else {
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d key_mgmt WPA-PSK", id);
            wpa_ok_cmd(cmd);
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d psk \"%s\"", id, psk);
        }
        if (wpa_ok_cmd(cmd) < 0)
            return -1; /* e.g. a WPA password shorter than 8 characters */
    } else if (psk) { /* open network */
        snprintf(cmd, sizeof cmd, "SET_NETWORK %d key_mgmt NONE", id);
        wpa_ok_cmd(cmd);
    }
    snprintf(cmd, sizeof cmd, "SELECT_NETWORK %d", id);
    if (wpa_ok_cmd(cmd) < 0)
        return -1;
    wpa_ok_cmd("SAVE_CONFIG");
    str_copy(NET.connecting, sizeof NET.connecting, ssid);
    NET.connect_since = now_ms();
    NET.gen++;
    return 0;
}

int net_forget(const char *ssid)
{
    int id = saved_id(ssid);
    if (id < 0)
        return -1;
    char cmd[64];
    snprintf(cmd, sizeof cmd, "REMOVE_NETWORK %d", id);
    if (wpa_ok_cmd(cmd) < 0)
        return -1;
    wpa_ok_cmd("SAVE_CONFIG");
    if (!strcmp(NET.connecting, ssid))
        NET.connecting[0] = 0;
    for (int k = 0; k < NET.naps; k++)
        if (!strcmp(NET.aps[k].ssid, ssid))
            NET.aps[k].saved = NET.aps[k].current = 0;
    NET.gen++;
    return 0;
}

int net_clock_ok(void)
{
    return time(NULL) > 1735689600; /* 2025-01-01 */
}
