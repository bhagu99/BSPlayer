/* net.h - network status and Wi-Fi (wpa_supplicant control socket).
 *
 * The system scripts (/usr/lib/tinymusic/network) bring every interface up
 * and run DHCP; this module only reads the state and tells wpa_supplicant
 * which Wi-Fi network to join. Everything runs on the UI thread with short
 * timeouts (wpa_supplicant answers in milliseconds). */
#ifndef TM_NET_H
#define TM_NET_H

#include <stddef.h>

#define NET_MAX_IF 8
#define NET_MAX_AP 48

typedef struct {
    char name[16];
    char driver[24]; /* kernel driver of the adapter, "" = unknown */
    int wifi;
    int mobile;    /* the phone's modem */
    int carrier;   /* cable plugged in / Wi-Fi associated */
    char ip[16];   /* "" = no address */
} net_if_t;

typedef struct {
    char ssid[64];
    int signal;    /* dBm */
    int secure;    /* needs a password */
    int sae_only;  /* WPA3 only */
    int saved;     /* a saved network */
    int current;   /* connected now */
} net_ap_t;

typedef struct {
    net_if_t ifs[NET_MAX_IF];
    int nifs;
    char wifi_if[16];     /* the Wi-Fi interface wpa_supplicant runs on, "" = none */
    char chip[120];       /* the built-in (SDIO) Wi-Fi chip and its driver, "" = none found */
    int wpa_ok;           /* control socket answers */
    char wpa_state[32];   /* COMPLETED, SCANNING, ... */
    char ssid[64];        /* connected / connecting network */
    net_ap_t aps[NET_MAX_AP];
    int naps;
    int scanning;
    int online;           /* some interface has an address and a default route */
    int mobile;           /* online over the mobile network only: it may cost money */
    char online_ip[16];
    char connecting[64];  /* network asked for, until it is joined or fails */
    long long connect_since;
    unsigned gen;         /* changes when anything shown changed */
} net_state_t;
extern net_state_t NET;

/* refreshes the state; call about every 2 s (more often while connecting) */
void net_tick(void);
void net_scan(void);
/* look for the saved networks while none is joined: wpa_supplicant of the phone's
 * Android searches once and then waits for somebody to ask */
extern int net_wifi_off; /* the user switched it off: its service is not asked any more */
extern int net_keep_looking;
/* psk NULL or "" for open networks; returns 0 or -1 */
int net_connect(const char *ssid, const char *psk, int sae_only);
int net_forget(const char *ssid);
/* why the last net_connect() did not get through, from wpa_supplicant's log */
void net_fail_reason(char *out, size_t n);
/* the time is set (HTTPS works) */
int net_clock_ok(void);

#endif
