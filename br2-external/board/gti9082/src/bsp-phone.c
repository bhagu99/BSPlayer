/* bsp-phone: calls and text messages on the Galaxy Grand Duos.
 *
 * Talks to the modem through Samsung's own service (rild, started by Android's
 * init; its sockets are /dev/socket/rild for SIM 1 and rild1 for SIM 2) the way
 * Android's phone process does, and switches the sound of a call with the sound
 * card's ordinary controls. The player connects to our socket: one command or
 * event per line, fields separated by tabs, text with \n \t \\ escaped.
 *
 * events (S = SIM 0 or 1, state numbers as in phone.h):
 *   sim S RADIO SIMSTATE REG LEVEL DBM OPERATOR
 *   calls N, then N times: call S INDEX STATE INCOMING NUMBER
 *   sound MUTE ROUTE HEADSET        route: 0 earpiece, 1 headset, 3 Bluetooth, 4 speaker
 *   sms ID S TIME NUMBER TEXT       kept until the player answers: got ID
 *   sent REF OK TEXT                a message went out, or why it did not
 *   fail CAUSE                      why the last call ended (3GPP 24.008)
 *   ussd S TEXT                     answer to a code like *123#
 *   data S STATE KIND APN WHY      mobile data: 0 off, 1 waits (WHY: why), 2 connecting, 3 connected
 *   note TEXT
 * commands:
 *   dial S NUMBER | answer S | hangup S INDEX | reject S | swap S | merge S
 *   dtmf S C | mute 0/1 | route N | vol 0..5 | radio 0/1 | pin S PIN
 *   data ON ROAMING S | apn NAME USER PASSWORD   (an empty NAME = from Android's list)
 *   sms REF S NUMBER TEXT | got ID | ussd S CODE | near 0/1 (nothing to do here)
 *
 *   bsp-phone --selftest   checks the message coding without a modem */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sound/asound.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define AID_RADIO 1001
#define NSLOT 2
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

enum { R_SIM = 1, R_PIN = 2, R_CALLS = 9, R_DIAL = 10, R_HANGUP = 12, R_SWAP = 15, R_CONF = 16, R_UDUB = 17,
       R_CAUSE = 18, R_SIGNAL = 19, R_VREG = 20, R_OPER = 22, R_POWER = 23, R_DTMF = 24, R_SMS = 25, R_USSD = 29,
       R_IMSI = 11, R_DREG = 21, R_DATA = 27, R_SMSACK = 37, R_NODATA = 41, R_RAW = 59, R_DLIST = 57, R_ANSWER = 40, R_MUTE = 53, R_SCREEN = 61, R_SMSMEM = 102 };
enum { U_RADIO = 1000, U_CALLS = 1001, U_NET = 1002, U_SMS = 1003, U_USSD = 1006, U_SIGNAL = 1009, U_DLIST = 1010, U_RING = 1018,
       U_SIM = 1019 };
enum { ACTIVE, HOLDING, DIALING, ALERTING, INCOMING, WAITING };

static const char *opt_dir = "/dev/socket", *opt_sock = "/data/bsplayer/root/run/phone.sock",
                  *opt_spool = "/data/bsplayer/root/data/tinymusic/sms-spool.txt", *opt_ctl = "/dev/snd/controlC0",
                  *opt_settings = "/data/bsplayer/data/tinymusic/settings.conf"; /* the player's, seen from outside */

static void say(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *f, ...)
{
    va_list a;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    fprintf(stderr, "[%6ld.%03ld] ", (long)t.tv_sec, t.tv_nsec / 1000000);
    va_start(a, f);
    vfprintf(stderr, f, a);
    va_end(a);
    fputc('\n', stderr);
}

static int64_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* ---------------- text ---------------- */

static char *put_utf8(char *o, uint32_t c)
{
    if (c < 0x80)
        *o++ = (char)c;
    else if (c < 0x800) {
        *o++ = (char)(0xC0 | c >> 6);
        *o++ = (char)(0x80 | (c & 63));
    } else if (c < 0x10000) {
        *o++ = (char)(0xE0 | c >> 12);
        *o++ = (char)(0x80 | (c >> 6 & 63));
        *o++ = (char)(0x80 | (c & 63));
    } else {
        *o++ = (char)(0xF0 | c >> 18);
        *o++ = (char)(0x80 | (c >> 12 & 63));
        *o++ = (char)(0x80 | (c >> 6 & 63));
        *o++ = (char)(0x80 | (c & 63));
    }
    return o;
}

static uint32_t get_utf8(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t c = *s++;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (n)
        c &= 0x3F >> n;
    while (n-- && (*s & 0xC0) == 0x80)
        c = c << 6 | (*s++ & 0x3F);
    *p = (const char *)s;
    return c;
}

/* UTF-16 code units to UTF-8; o holds 3 bytes a unit and the end */
static void from_utf16(const uint16_t *u, int n, char *o)
{
    for (int i = 0; i < n; i++) {
        uint32_t c = u[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (u[++i] - 0xDC00);
        if (c)
            o = put_utf8(o, c);
    }
    *o = 0;
}

static int to_utf16(const char *s, uint16_t *u, int max)
{
    int n = 0;
    while (*s && n + 1 < max) {
        uint32_t c = get_utf8(&s);
        if (c >= 0x10000) {
            u[n++] = (uint16_t)(0xD800 + ((c - 0x10000) >> 10));
            c = 0xDC00 + ((c - 0x10000) & 0x3FF);
        }
        u[n++] = (uint16_t)c;
    }
    return n;
}

static void escape(const char *s, char *o, size_t n)
{
    size_t k = 0;
    for (; *s && k + 3 < n; s++) {
        char c = *s == '\n' ? 'n' : *s == '\t' ? 't' : *s == '\\' ? '\\' : 0;
        if (c) {
            o[k++] = '\\';
            o[k++] = c;
        } else if (*s != '\r')
            o[k++] = *s;
    }
    o[k] = 0;
}

static void unescape(char *s)
{
    char *o = s;
    for (; *s; s++)
        if (*s == '\\' && s[1]) {
            s++;
            *o++ = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s;
        } else
            *o++ = *s;
    *o = 0;
}

/* ---------------- text messages: 3GPP 23.040, 23.038 ---------------- */

/* the GSM 7-bit alphabet; 0x1B = the next one comes from the extension table */
static const uint16_t gsm7[128] = {
    '@', 0xA3, '$', 0xA5, 0xE8, 0xE9, 0xF9, 0xEC, 0xF2, 0xC7, '\n', 0xD8, 0xF8, '\r', 0xC5, 0xE5,
    0x394, '_', 0x3A6, 0x393, 0x39B, 0x3A9, 0x3A0, 0x3A8, 0x3A3, 0x398, 0x39E, 0x1B, 0xC6, 0xE6, 0xDF, 0xC9,
    ' ', '!', '"', '#', 0xA4, '%', '&', '\'', '(', ')', '*', '+', ',', '-', '.', '/',
    '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', ':', ';', '<', '=', '>', '?',
    0xA1, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O',
    'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', 0xC4, 0xD6, 0xD1, 0xDC, 0xA7,
    0xBF, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o',
    'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z', 0xE4, 0xF6, 0xF1, 0xFC, 0xE0,
};
static const struct { uint8_t c; uint16_t u; } gsmx[] = {
    { 0x0A, '\f' }, { 0x14, '^' }, { 0x28, '{' }, { 0x29, '}' }, { 0x2F, '\\' },
    { 0x3C, '[' }, { 0x3D, '~' }, { 0x3E, ']' }, { 0x40, '|' }, { 0x65, 0x20AC },
};

/* septets of c: 1 or 2, 0 = not in the alphabet */
static int gsm_of(uint32_t c, uint8_t *o)
{
    for (int i = 0; i < 128; i++)
        if (gsm7[i] == c && i != 0x1B) {
            o[0] = (uint8_t)i;
            return 1;
        }
    for (size_t i = 0; i < sizeof gsmx / sizeof *gsmx; i++)
        if (gsmx[i].u == c) {
            o[0] = 0x1B;
            o[1] = gsmx[i].c;
            return 2;
        }
    return 0;
}

/* n septets that start fill bits into d */
static void gsm_text(const uint8_t *d, int len, int fill, int n, char *o)
{
    int esc = 0;
    for (int i = 0; i < n; i++) {
        int bit = fill + i * 7, b = bit / 8, sh = bit % 8;
        if (b >= len)
            break;
        int v = d[b] >> sh;
        if (sh > 1 && b + 1 < len)
            v |= d[b + 1] << (8 - sh);
        v &= 127;
        if (esc) {
            uint32_t u = gsm7[v];
            for (size_t k = 0; k < sizeof gsmx / sizeof *gsmx; k++)
                if (gsmx[k].c == v)
                    u = gsmx[k].u;
            o = put_utf8(o, u);
            esc = 0;
        } else if (v == 0x1B)
            esc = 1;
        else
            o = put_utf8(o, gsm7[v]);
    }
    *o = 0;
}

typedef struct {
    char from[64], text[1024];
    time_t sent;
    int ref, parts, part; /* of a long message; parts = 1 otherwise */
    int silent;           /* nothing to show */
} msg_t;

static int unhex(const char *h, uint8_t *o, int max)
{
    int n = 0;
    unsigned v;
    while (h[0] && h[1] && n < max && sscanf(h, "%2x", &v) == 1) {
        o[n++] = (uint8_t)v;
        h += 2;
    }
    return n;
}

/* an address field: length (digits) at d[0], kind at d[1], then the digits */
static int get_addr(const uint8_t *d, int len, char *o, size_t on)
{
    int digits = d[0], bytes = (digits + 1) / 2, k = 0;
    if (2 + bytes > len)
        return -1;
    if ((d[1] >> 4 & 7) == 5) { /* a name */
        char t[160];
        gsm_text(d + 2, bytes, 0, MIN(digits * 4 / 7, 40), t);
        snprintf(o, on, "%.60s", t);
        return 2 + bytes;
    }
    if ((d[1] >> 4 & 7) == 1)
        o[k++] = '+';
    for (int i = 0; i < digits && k + 1 < (int)on; i++) {
        int v = i & 1 ? d[2 + i / 2] >> 4 : d[2 + i / 2] & 15;
        if (v < 15)
            o[k++] = "0123456789*#abc"[v];
    }
    o[k] = 0;
    return 2 + bytes;
}

/* an incoming message as the modem gives it (with the service centre in front) */
static int sms_decode(const char *hex, msg_t *m)
{
    uint8_t d[400];
    int n = unhex(hex, d, sizeof d), p, k;
    memset(m, 0, sizeof *m);
    m->parts = 1;
    if (n < 2 || (p = 1 + d[0]) >= n)
        return -1;
    int first = d[p++];
    if ((first & 3) != 0 || p + 2 > n || (k = get_addr(d + p, n - p, m->from, sizeof m->from)) < 0)
        return -1; /* not a message for us */
    p += k;
    if (p + 10 > n)
        return -1;
    int dcs = d[p + 1];
    const uint8_t *ts = d + p + 2;
    int v[7];
    for (int i = 0; i < 7; i++)
        v[i] = (ts[i] & 15) * 10 + (ts[i] >> 4);
    struct tm tm = { .tm_year = 100 + v[0], .tm_mon = v[1] - 1, .tm_mday = v[2], .tm_hour = v[3], .tm_min = v[4], .tm_sec = v[5] };
    int quarter = (ts[6] & 7) * 10 + (ts[6] >> 4);
    m->sent = timegm(&tm) - (ts[6] & 8 ? -quarter : quarter) * 900;
    p += 9;
    int udl = d[p++], left = n - p, hdr = 0;
    const uint8_t *u = d + p;
    if (first & 0x40 && left > 0) { /* a header in front of the text */
        hdr = 1 + u[0];
        if (hdr > left)
            return -1;
        for (int i = 1; i + 1 < hdr; i += 2 + u[i + 1]) {
            if (i + 2 + u[i + 1] > hdr)
                break;
            if (u[i] == 0 && u[i + 1] == 3) {
                m->ref = u[i + 2];
                m->parts = u[i + 3];
                m->part = u[i + 4];
            } else if (u[i] == 8 && u[i + 1] == 4) {
                m->ref = 256 + (u[i + 2] << 8 | u[i + 3]);
                m->parts = u[i + 4];
                m->part = u[i + 5];
            }
        }
        if (m->parts < 1 || m->part < 1 || m->part > m->parts)
            m->parts = 1;
    }
    int code = dcs < 0x40 ? dcs >> 2 & 3 : dcs >= 0xF0 ? dcs >> 2 & 1 : dcs >= 0xE0 && dcs < 0xF0 ? 2 : 0;
    if (code == 2) {
        uint16_t w[80];
        int c = 0;
        for (int i = hdr; i + 1 < left && i + 1 < udl && c < 80; i += 2)
            w[c++] = (uint16_t)(u[i] << 8 | u[i + 1]);
        from_utf16(w, c, m->text);
    } else if (code == 1) { /* data: a picture message's notice and the like */
        snprintf(m->text, sizeof m->text, "(Picture message: cannot be shown yet)");
        m->parts = 1;
    } else {
        int skip = (hdr * 8 + 6) / 7;
        gsm_text(u, left, skip * 7, MIN(udl, 160) - skip, m->text);
    }
    if (!m->text[0] && dcs >= 0xC0 && dcs < 0xF0)
        m->silent = 1; /* voice mail waiting on / off */
    return 0;
}

/* one part as the modem takes it. Returns the hex length. */
static int sms_part(const char *num, const uint8_t *sept, const uint16_t *w, int n, int ref, int part, int parts, char *o)
{
    uint8_t d[200];
    int p = 0, digits = 0;
    d[p++] = parts > 1 ? 0x41 : 0x01; /* to be sent, without a time limit field; 0x40 = header */
    d[p++] = 0;
    int lp = p++;
    d[p++] = num[0] == '+' ? 0x91 : 0x81;
    for (const char *c = num; *c; c++) {
        const char *q = strchr("0123456789*#abc", *c);
        if (!q)
            continue;
        int v = (int)(q - "0123456789*#abc");
        if (digits & 1)
            d[p - 1] = (uint8_t)((d[p - 1] & 15) | v << 4);
        else
            d[p++] = (uint8_t)(0xF0 | v);
        if (++digits == 20)
            break;
    }
    d[lp] = (uint8_t)digits;
    d[p++] = 0;
    d[p++] = w ? 8 : 0;
    int hdr = parts > 1 ? 6 : 0, lenp = p++;
    uint8_t *u = d + p;
    memset(u, 0, 140);
    if (hdr) {
        uint8_t h[6] = { 5, 0, 3, (uint8_t)ref, (uint8_t)parts, (uint8_t)part };
        memcpy(u, h, 6);
    }
    if (w) {
        for (int i = 0; i < n; i++) {
            u[hdr + 2 * i] = (uint8_t)(w[i] >> 8);
            u[hdr + 2 * i + 1] = (uint8_t)w[i];
        }
        d[lenp] = (uint8_t)(hdr + 2 * n);
        p += hdr + 2 * n;
    } else {
        int skip = (hdr * 8 + 6) / 7;
        for (int i = 0; i < n; i++) {
            int bit = (skip + i) * 7;
            u[bit / 8] |= (uint8_t)(sept[i] << bit % 8);
            if (bit % 8 > 1)
                u[bit / 8 + 1] |= (uint8_t)(sept[i] >> (8 - bit % 8));
        }
        d[lenp] = (uint8_t)(skip + n);
        p += ((skip + n) * 7 + 7) / 8;
    }
    for (int i = 0; i < p; i++)
        sprintf(o + 2 * i, "%02X", d[i]);
    return 2 * p;
}

#define MAXPARTS 10
/* a text as 1 or more parts; 0 = too long or empty */
static int sms_encode(const char *num, const char *text, int ref, char out[MAXPARTS][420])
{
    static uint8_t s[8000];
    static uint16_t w[4000];
    int n = 0, wide = 0;
    for (const char *p = text; *p && n + 2 < (int)sizeof s;) {
        int k = gsm_of(get_utf8(&p), s + n);
        if (!k)
            wide = 1;
        n += k;
    }
    if (wide)
        n = to_utf16(text, w, 4000);
    int one = wide ? 70 : 160, many = wide ? 67 : 153, parts = 0, at[MAXPARTS + 1] = { 0 };
    if (n <= 0)
        return 0;
    if (n <= one)
        at[parts = 1] = n;
    else
        while (at[parts] < n) {
            if (parts == MAXPARTS)
                return 0;
            int e = at[parts] + many;
            if (e >= n)
                e = n;
            else if (wide ? w[e - 1] >= 0xD800 && w[e - 1] < 0xDC00 : s[e - 1] == 0x1B)
                e--; /* never between the two halves of a character */
            at[++parts] = e;
        }
    for (int i = 0; i < parts; i++)
        sms_part(num, s + at[i], wide ? w + at[i] : NULL, at[i + 1] - at[i], ref, i + 1, parts, out[i]);
    return parts;
}

static int selftest(void)
{
    int bad = 0;
    msg_t m;
#define OK(c) do { if (!(c)) { bad++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
    /* the well-known example: "How are you?" from +31641600986 */
    OK(sms_decode("07911326040000F0040B911346610089F60000208062917314080CC8F71D14969741F977FD07", &m) == 0);
    OK(!strcmp(m.text, "How are you?") && !strcmp(m.from, "+31641600986") && m.parts == 1);
    OK(m.sent == 1030390661); /* 2002-08-26 19:37:41 UTC */
    static const char *const t[] = {
        "Hello", "1234567", "12345678", "Price: 5\xE2\x82\xAC [ok] {a|b} ~^\\",
        "\xE0\xA4\xA8\xE0\xA4\xAE\xE0\xA4\xB8\xE0\xA5\x8D\xE0\xA4\xA4\xE0\xA5\x87 \xF0\x9F\x98\x80",
        "line one\nline two\ttab",
        "A long text that does not fit into one message. It goes on and on, so that the phone has to send it in several "
        "parts, and the other side has to put them together again. [brackets] count twice. The end is here. "
        "A long text that does not fit into one message. It goes on and on, so that the phone has to send it in several "
        "parts, and the other side has to put them together again. {brackets} count twice. The end is here.",
        "\xE0\xAA\x97\xE0\xAB\x81\xE0\xAA\x9C\xE0\xAA\xB0\xE0\xAA\xBE\xE0\xAA\xA4\xE0\xAB\x80 "
        "\xE0\xAA\x97\xE0\xAB\x81\xE0\xAA\x9C\xE0\xAA\xB0\xE0\xAA\xBE\xE0\xAA\xA4\xE0\xAB\x80 \xF0\x9F\x98\x80\xF0\x9F\x98\x80"
        "\xE0\xAA\x97\xE0\xAB\x81\xE0\xAA\x9C\xE0\xAA\xB0\xE0\xAA\xBE\xE0\xAA\xA4\xE0\xAB\x80 \xF0\x9F\x98\x80\xF0\x9F\x98\x80"
        "\xE0\xAA\x97\xE0\xAB\x81\xE0\xAA\x9C\xE0\xAA\xB0\xE0\xAA\xBE\xE0\xAA\xA4\xE0\xAB\x80 \xF0\x9F\x98\x80\xF0\x9F\x98\x80"
        "\xE0\xAA\x97\xE0\xAB\x81\xE0\xAA\x9C\xE0\xAA\xB0\xE0\xAA\xBE\xE0\xAA\xA4\xE0\xAB\x80 \xF0\x9F\x98\x80\xF0\x9F\x98\x80",
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) { /* out and in again: the sent form, turned into the received one */
        static char part[MAXPARTS][420];
        char all[4000] = "";
        int n = sms_encode("+919876543210", t[i], 77, part);
        OK(n > 0);
        for (int k = 0; k < n; k++) {
            char in[460];
            /* first byte: 01 -> 04 (41 -> 44); no reference byte; 7 bytes of time before the length */
            snprintf(in, sizeof in, "00%s%.16s%.4s62101021436522%s", part[k][0] == '4' ? "44" : "04", part[k] + 4,
                     part[k] + 20, part[k] + 24);
            OK(strlen(part[k]) <= 2 * 155 && sms_decode(in, &m) == 0);
            OK(m.parts == n && (n == 1 || (m.part == k + 1 && m.ref == 77)) && !strcmp(m.from, "+919876543210"));
            strcat(all, m.text);
        }
        OK(!strcmp(all, t[i]) || (printf("%d parts: %s\n", n, all), 0));
    }
    OK(sms_decode("00", &m) < 0 && sms_decode("", &m) < 0 && sms_decode("0791132604", &m) < 0);
    /* a name as the sender */
    OK(sms_decode("000409D0C2A956050000006210102143652205E8329BFD06", &m) == 0 && !strcmp(m.text, "hello"));
    printf("bsp-phone selftest: %s\n", bad ? "FAILED" : "passed");
    return bad != 0;
}

/* ---------------- the player ---------------- */

static int lfd = -1, cfd = -1;
static char cbuf[16384];
static size_t clen;

static void emit(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void emit(const char *f, ...)
{
    static char b[16384];
    if (cfd < 0)
        return;
    va_list a;
    va_start(a, f);
    int n = vsnprintf(b, sizeof b - 1, f, a);
    va_end(a);
    n = n < (int)sizeof b - 2 ? n : (int)sizeof b - 2;
    b[n++] = '\n';
    if (send(cfd, b, (size_t)n, MSG_NOSIGNAL) != n) {
        close(cfd);
        cfd = -1;
    }
}

/* ---------------- the sound of a call ---------------- */

static struct { int on, mute, route, headset, vol, p1; } A = { .vol = 5, .p1 = 4 };

static int ctl(const char *name, int get, const int *v, int n)
{
    int fd = open(opt_ctl, O_RDWR | O_CLOEXEC);
    struct snd_ctl_elem_value w;
    memset(&w, 0, sizeof w);
    if (fd < 0)
        return -1;
    w.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
    snprintf((char *)w.id.name, sizeof w.id.name, "%s", name);
    int r = ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &w);
    if (r == 0 && get)
        r = (int)w.value.integer.value[0];
    else if (r == 0) {
        for (int i = 0; i < n; i++)
            w.value.integer.value[i] = v[i];
        r = ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &w);
    }
    if (r < 0)
        say("phone: sound control %s: %s", name, strerror(errno));
    close(fd);
    return r;
}
#define SET(name, ...) ctl(name, 0, (const int[]){ __VA_ARGS__ }, (int)(sizeof(int[]){ __VA_ARGS__ } / sizeof(int)))

static void emit_sound(void)
{
    emit("sound\t%d\t%d\t%d", A.mute, A.route, A.headset);
}

/* what Android's sound library does when a call starts: voice profile, echo
 * cancelling, microphone and speaker of the call, then the voice path on */
static void voice(int on, int route)
{
    static const int mic[5] = { 1, 2, 1, 9, 1 }; /* 1 = the phone's microphone, 2 = the headset's */
    if (on) {
        if (!A.on) {
            A.p1 = ctl("P1-SEL", 1, NULL, 0);
            SET("APP-SEL", 0);
            SET("VC-ENC", 1, 1);
        }
        SET("VC-SEL", A.headset == 2 && route == 1 ? 1 : mic[route], route);
        SET("P1-SEL", route, 15);
        if (!A.on)
            SET("VC-SWT", 1);
        SET("VC-VOL-LEVEL", A.vol, A.vol);
        SET("VC-MUT", A.mute);
    } else if (A.on) {
        SET("VC-MUT", 0);
        SET("VC-SWT", 0);
        SET("APP-RMV", 0);
        SET("P1-SEL", A.headset ? 1 : 4, 15);
        A.mute = 0;
    }
    if (on != A.on || route != A.route)
        say("phone: call sound %s, output %d", on ? "on" : "off", route);
    A.on = on;
    A.route = route;
    emit_sound();
}

static void headset_check(void)
{
    char b[16] = "";
    int f = open("/sys/class/switch/h2w/state", O_RDONLY | O_CLOEXEC);
    if (f >= 0) {
        if (read(f, b, sizeof b - 1) < 0)
            b[0] = 0;
        close(f);
    }
    int h = atoi(b);
    if (h == A.headset)
        return;
    A.headset = h;
    if (A.on && A.route != 3) /* a call on a Bluetooth headset stays there */
        voice(1, h ? 1 : 0);
    else
        emit_sound();
}

/* ---------------- the modem ---------------- */

typedef struct { int idx, state, mt; char num[64]; } call_t;
typedef struct {
    int fd;
    int64_t retry;
    uint8_t *in;
    size_t ilen, icap;
    int radio, sim, reg, level, dbm; /* sim: 0 none, 1 ready, 2 wants the PIN, 3 blocked, 4 starting */
    char oper[48];
    int want_on;
    call_t call[8];
    int ncalls;
    int64_t poll_at, calls_at;
} slot_t;
static slot_t M[NSLOT];
static int radio_wanted = 1;

/* airplane mode is kept in the player's settings, and the radio is switched on before the player runs */
static void airplane_read(void)
{
    char l[4400];
    FILE *f = fopen(opt_settings, "r");
    while (f && fgets(l, sizeof l, f))
        if (!strncmp(l, "airplane=", 9))
            radio_wanted = atoi(l + 9) == 0;
    if (f)
        fclose(f);
    if (!radio_wanted)
        say("phone: airplane mode, the radio stays off");
}

static struct { int serial, req, slot, ref, left; } pend[64];
static int next_serial = 1;

typedef struct { uint8_t b[4096]; size_t n; } out_t;
static void pi(out_t *o, int32_t v)
{
    if (o->n + 4 <= sizeof o->b) {
        memcpy(o->b + o->n, &v, 4);
        o->n += 4;
    }
}
static void ps(out_t *o, const char *s)
{
    static uint16_t w[1200];
    if (!s) {
        pi(o, -1);
        return;
    }
    int n = to_utf16(s, w, 1100);
    w[n] = 0;
    pi(o, n);
    size_t l = (size_t)(n + 1) * 2, pad = (l + 3) & ~(size_t)3;
    if (o->n + pad <= sizeof o->b) {
        memset(o->b + o->n, 0, pad);
        memcpy(o->b + o->n, w, l);
        o->n += pad;
    }
}

static void slot_close(int s, const char *why)
{
    slot_t *m = &M[s];
    if (m->fd >= 0) {
        say("phone: SIM %d: connection to the modem service lost (%s)", s + 1, why);
        close(m->fd);
    }
    m->fd = -1;
    m->ilen = 0;
    m->radio = -1;
    m->retry = ms() + 3000;
}

static void out_start(out_t *o, int req)
{
    o->n = 0;
    pi(o, req);
    pi(o, 0); /* serial */
}

static void out_send(int s, out_t *o, int ref)
{
    slot_t *m = &M[s];
    if (m->fd < 0)
        return;
    int req, serial = next_serial++;
    memcpy(&req, o->b, 4);
    memcpy(o->b + 4, &serial, 4);
    int k = serial % 64;
    pend[k].serial = serial;
    pend[k].req = req;
    pend[k].slot = s;
    pend[k].ref = ref;
    uint8_t h[4] = { (uint8_t)(o->n >> 24), (uint8_t)(o->n >> 16), (uint8_t)(o->n >> 8), (uint8_t)o->n };
    struct iovec v[2] = { { h, 4 }, { o->b, o->n } };
    struct msghdr g = { .msg_iov = v, .msg_iovlen = 2 };
    if (sendmsg(m->fd, &g, MSG_NOSIGNAL) != (ssize_t)(4 + o->n))
        slot_close(s, strerror(errno));
}

static void rq(int s, int req, int n, ...) /* n integers as the arguments */
{
    out_t o;
    out_start(&o, req);
    va_list a;
    va_start(a, n);
    while (n--)
        pi(&o, va_arg(a, int));
    va_end(a);
    out_send(s, &o, 0);
}
static int screen_off;
#define rq1(s, req, v) rq(s, req, 2, 1, v) /* an array with one number */

static void rq_nodata(int s, int cid)
{
    out_t o;
    char t[12];
    snprintf(t, sizeof t, "%d", cid);
    out_start(&o, R_NODATA);
    pi(&o, 2);
    ps(&o, t);
    ps(&o, "0");
    out_send(s, &o, 0);
}

typedef struct { const uint8_t *b; size_t n, p; } in_t;
static int gi(in_t *i)
{
    int32_t v = 0;
    if (i->p + 4 <= i->n)
        memcpy(&v, i->b + i->p, 4);
    i->p += 4;
    return v;
}
static void gs(in_t *i, char *o, size_t on)
{
    int n = gi(i);
    o[0] = 0;
    if (n < 0 || n > 4000 || i->p + (size_t)(n + 1) * 2 > i->n)
        return;
    static char t[12100];
    static uint16_t w[4001];
    memcpy(w, i->b + i->p, (size_t)n * 2);
    from_utf16(w, n, t);
    i->p += ((size_t)(n + 1) * 2 + 3) & ~(size_t)3;
    snprintf(o, on, "%s", t);
}

/* ---------------- mobile data: what is known about the card ---------------- */

typedef struct { char name[64], user[64], pass[64], proto[12]; int auth; } apn_t;
static struct {
    int on, roam, slot;           /* what the player asked for */
    int state, tech, dreg;        /* as told to the player; radio technology and registration for data */
    int cid, nlist, at, good;     /* the connection; access points that fit, the one in use, the one that worked */
    int64_t retry, wifi_at, asked; /* when to try again; since when another network is (or is not) there */
    int fails, wifi, cyc;         /* cyc: the radio is switched off (1) and on (2) to choose the card for data */
    int64_t wait_at, cyc_at, dialed; /* dialed: the last call from here, it is in the list of calls a little later */
    int cyc_slot, cycles, look;   /* whose radio that is; how often for this card; ask for the card's state again */
    int known, imsi_tries;        /* the card has said where it is from (home stays empty without an entry for it) */
    int gen;                      /* number of the last request for a connection */
    char ifn[16], addr[64], dns[128], home[8], why[80], aid[40], net[8]; /* net: the network the phone is in */
    apn_t own, list[8];
} D = { .cid = -1, .good = -1 };
static const char *opt_apns = "/system/etc/apns-conf.xml", *opt_route = "/proc/net/route",
                  *opt_root = "/data/bsplayer/root", *opt_mobile = "/usr/lib/tinymusic/mobile",
                  *opt_net = "/sys/class/net";
enum { CYCLES = 3 };

static const char *kind_name(int t) /* enum RIL_RadioTechnology */
{
    return t == 1 ? "G" : t == 2 || t == 16 ? "E" : t == 3 ? "3G" : t >= 9 && t <= 11 ? "H" : t == 15 ? "H+" : t == 14 ? "4G" : "";
}

static void emit_data(void)
{
    emit("data\t%d\t%d\t%s\t%s\t%s", D.slot, D.state, kind_name(D.tech), D.at < D.nlist ? D.list[D.at].name : "", D.why);
}

static void data_state(int st, const char *why)
{
    if (st == D.state && !strcmp(why, D.why))
        return;
    D.state = st;
    snprintf(D.why, sizeof D.why, "%s", why);
    say("phone: mobile data: %s%s%s", st == 3 ? "connected" : st == 2 ? "connecting" : st ? "waiting" : "off", why[0] ? ", " : "", why);
    emit_data();
}

/* another card, or none: nothing is known about it */
static void card_new(void)
{
    D.home[0] = 0;
    D.known = D.imsi_tries = D.nlist = D.cycles = 0;
}

/* one attribute of a tag that ends at e */
static int attr(const char *t, const char *e, const char *name, char *o, size_t n)
{
    size_t l = strlen(name);
    o[0] = 0;
    for (const char *p = t; p + l + 2 < e; p++)
        if (!memcmp(p, name, l) && p[l] == '=' && p[l + 1] == '"' && isspace((unsigned char)p[-1])) {
            size_t k = 0;
            for (p += l + 2; p < e && *p != '"' && k + 1 < n; p++)
                o[k++] = *p;
            o[k] = 0;
            return 1;
        }
    return 0;
}

/* the access points for the internet of the card's network (home = country and network code) */
static int apn_find(const char *home, apn_t *o, int max)
{
    FILE *f = fopen(opt_apns, "r");
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    long z = ftell(f);
    rewind(f);
    char *b = z > 0 && z < 4 << 20 ? malloc((size_t)z + 1) : NULL;
    z = b ? (long)fread(b, 1, (size_t)z, f) : 0;
    fclose(f);
    int n = 0;
    if (b)
        b[z] = 0;
    for (const char *p = b; p && n < max && (p = strstr(p, "<apn")); p++) {
        const char *c = strstr(p, "-->"), *q = strstr(p, "<!--"), *e = strchr(p, '>');
        if (c && (!q || c < q)) { /* inside a comment */
            p = c;
            continue;
        }
        if (!isspace((unsigned char)p[4]) || !e)
            continue;
        char mcc[8], mnc[8], t[160], a[12];
        attr(p, e, "mcc", mcc, sizeof mcc);
        attr(p, e, "mnc", mnc, sizeof mnc);
        size_t l = strlen(mcc);
        if (l != 3 || strncmp(home, mcc, 3) || strcmp(home + 3, mnc))
            continue;
        if (attr(p, e, "type", t, sizeof t) && t[0] && !strstr(t, "default") && !strchr(t, '*'))
            continue;
        if (attr(p, e, "mvno_type", t, sizeof t) && t[0])
            continue;
        memset(&o[n], 0, sizeof o[n]);
        attr(p, e, "apn", o[n].name, sizeof o[n].name);
        attr(p, e, "user", o[n].user, sizeof o[n].user);
        attr(p, e, "password", o[n].pass, sizeof o[n].pass);
        o[n].auth = attr(p, e, "authtype", a, sizeof a) ? atoi(a) : o[n].user[0] ? 3 : 0;
        int same = 0;
        for (int k = 0; k < n; k++)
            same |= !strcmp(o[k].name, o[n].name) && !strcmp(o[k].user, o[n].user);
        n += o[n].name[0] && !same;
    }
    free(b);
    return n;
}

static void apn_list(void)
{
    D.at = 0;
    D.good = -1;
    if (D.own.name[0]) {
        D.list[0] = D.own;
        D.nlist = 1;
    } else
        D.nlist = D.home[0] ? apn_find(D.home, D.list, 8) : 0;
}

/* the card's own network from its number: the country has 3 digits, the network 2 or 3 */
static void home_network(const char *imsi)
{
    static apn_t t[1];
    D.home[0] = 0;
    if (strlen(imsi) < 6)
        return;
    D.known = 1;
    D.imsi_tries = 0;
    size_t k = strlen(D.net);
    if (k >= 5 && !strncmp(D.net, imsi, k) && apn_find(D.net, t, 1)) /* at home: that says how long it is */
        snprintf(D.home, sizeof D.home, "%s", D.net);
    for (int l = 6; l >= 5 && !D.home[0]; l--) {
        char h[8];
        snprintf(h, sizeof h, "%.*s", l, imsi);
        if (apn_find(h, t, 1))
            snprintf(D.home, sizeof D.home, "%s", h);
    }
    apn_list();
    say("phone: mobile data: %d access points for this card", D.nlist);
}

/* Wi-Fi keeps its address and its way for hours after the network went out of reach */
static int joined(const char *ifn)
{
    char p[128], b[16] = "";
    if (strncmp(ifn, "wlan", 4))
        return 1;
    snprintf(p, sizeof p, "%s/%s/operstate", opt_net, ifn);
    FILE *f = fopen(p, "r");
    if (!f)
        return 1;
    if (!fgets(b, sizeof b, f))
        b[0] = 0;
    fclose(f);
    return !strncmp(b, "up", 2);
}

/* another network has the way to the internet */
static int other_network(void)
{
    char l[256], i[32], to[16];
    FILE *f = fopen(opt_route, "r");
    int yes = 0;
    while (f && fgets(l, sizeof l, f))
        yes |= sscanf(l, "%31s %15s", i, to) == 2 && !strcmp(to, "00000000") && strncmp(i, "rmnet", 5) && joined(i);
    if (f)
        fclose(f);
    return yes;
}

static int mobile(const char *what) /* the script sets the address, the way and the name servers */
{
    char c[500];
    for (const char *p = D.ifn; *p; p++)
        if (!isalnum((unsigned char)*p))
            return -1;
    for (const char *p = D.addr; *p; p++)
        if (!isxdigit((unsigned char)*p) && !strchr(".:/", *p))
            return -1;
    for (const char *p = D.dns; *p; p++)
        if (!isxdigit((unsigned char)*p) && !strchr(".: ", *p))
            return -1;
    if (!D.ifn[0])
        return -1;
    snprintf(c, sizeof c, "%s %s %s %s %s", opt_mobile, what, D.ifn, what[0] == 'u' ? D.addr : "", what[0] == 'u' ? D.dns : "");
    pid_t p = fork();
    if (p == 0) {
        if (opt_root[0] && (chroot(opt_root) < 0 || chdir("/") < 0))
            _exit(127);
        execl("/bin/sh", "sh", "-c", c, (char *)NULL);
        _exit(127);
    }
    int st = -1;
    return p > 0 && waitpid(p, &st, 0) == p && WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

static void data_ended(void)
{
    if (D.cid >= 0)
        mobile("down");
    D.cid = -1;
}

static void emit_sim(int s)
{
    slot_t *m = &M[s];
    emit("sim\t%d\t%d\t%d\t%d\t%d\t%d\t%s", s, m->fd < 0 ? -1 : m->radio, m->sim, m->reg, m->level, m->dbm, m->oper);
}

static void emit_calls(void)
{
    int n = M[0].ncalls + M[1].ncalls;
    emit("calls\t%d", n);
    for (int s = 0; s < NSLOT; s++)
        for (int i = 0; i < M[s].ncalls; i++)
            emit("call\t%d\t%d\t%d\t%d\t%s", s, M[s].call[i].idx, M[s].call[i].state, M[s].call[i].mt, M[s].call[i].num);
}

static void ask_net(int s)
{
    rq(s, R_VREG, 0);
    rq(s, R_OPER, 0);
    rq(s, R_SIGNAL, 0);
    if (s == D.slot) {
        rq(s, R_DREG, 0);
        if (D.state == 3)
            rq(s, R_DLIST, 0);
    }
    M[s].poll_at = ms() + 30000;
}

static void radio_state(int s, int st) /* 0 off, 1 unavailable, 10 on */
{
    slot_t *m = &M[s];
    int on = st >= 2;
    say("phone: SIM %d: radio state %d", s + 1, st);
    m->radio = on;
    if (on) {
        rq(s, R_SIM, 0);
        rq1(s, R_SCREEN, !screen_off);
        rq1(s, R_SMSMEM, 1);
        rq(s, R_CALLS, 0);
        ask_net(s);
    } else {
        m->reg = m->level = 0;
        m->oper[0] = 0;
        if (st == 0 && radio_wanted && !(D.cyc && s == D.cyc_slot))
            rq1(s, R_POWER, 1);
    }
    emit_sim(s);
}

/* ---------------- messages that arrived: kept in a file until the player has them ---------------- */

typedef struct { int slot, id; long at; char hex[480]; msg_t m; } spool_t;
static spool_t *Q;
static int nq, qcap, next_id = 1;

static int spool_save(void)
{
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.new", opt_spool);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    fchmod(fileno(f), 0600);
    for (int i = 0; i < nq; i++)
        fprintf(f, "%d %ld %s\n", Q[i].slot, Q[i].at, Q[i].hex);
    int bad = fflush(f) != 0 || fsync(fileno(f)) != 0;
    bad |= fclose(f) != 0;
    return bad || rename(tmp, opt_spool) < 0 ? -1 : 0;
}

static void spool_add(int slot, long at, const char *hex)
{
    if (nq == qcap) {
        qcap = qcap ? qcap * 2 : 16;
        Q = realloc(Q, sizeof *Q * (size_t)qcap);
        if (!Q)
            abort();
    }
    spool_t *q = &Q[nq];
    memset(q, 0, sizeof *q);
    q->slot = slot;
    q->at = at;
    snprintf(q->hex, sizeof q->hex, "%s", hex);
    if (sms_decode(hex, &q->m) < 0 || q->m.silent) {
        say("phone: a message without text was left out");
        return;
    }
    nq++;
}

static void spool_load(void)
{
    FILE *f = fopen(opt_spool, "r");
    char hex[480];
    int s;
    long at;
    while (f && fscanf(f, "%d %ld %479s", &s, &at, hex) == 3)
        spool_add(s == 1, at, hex);
    if (f)
        fclose(f);
}

/* gives the player every message that is complete; parts that stay alone for
 * 15 minutes are shown as they are */
static void spool_flush(int again)
{
    static char text[16384], esc[16000];
    long now = (long)time(NULL);
    if (cfd < 0)
        return;
    for (int i = 0; i < nq; i++) {
        spool_t *q = &Q[i];
        if (again)
            q->id = 0;
    }
    for (int i = 0; i < nq; i++) {
        spool_t *q = &Q[i];
        if (q->id)
            continue;
        int part[256], have = 0;
        memset(part, -1, sizeof part);
        for (int k = i; k < nq; k++)
            if (k == i || (q->m.parts > 1 && !Q[k].id && Q[k].slot == q->slot && Q[k].m.parts == q->m.parts &&
                           Q[k].m.ref == q->m.ref && !strcmp(Q[k].m.from, q->m.from))) {
                int p = q->m.parts > 1 ? Q[k].m.part : 1;
                have += part[p] < 0;
                part[p] = k;
            }
        if (have < q->m.parts && now - q->at < 900 && now >= q->at)
            continue;
        int id = next_id++;
        text[0] = 0;
        for (int p = 1; p <= q->m.parts; p++) {
            if (part[p] >= 0) {
                Q[part[p]].id = id;
                strncat(text, Q[part[p]].m.text, sizeof text - strlen(text) - 8);
            } else
                strcat(text, " \xE2\x80\xA6 ");
        }
        escape(text, esc, sizeof esc);
        emit("sms\t%d\t%d\t%ld\t%s\t%s", id, q->slot, q->at, q->m.from, esc);
    }
}

static void spool_got(int id)
{
    int k = 0;
    for (int i = 0; i < nq; i++)
        if (Q[i].id != id)
            Q[k++] = Q[i];
    if (k != nq) {
        nq = k;
        spool_save();
    }
}

/* ---------------- answers ---------------- */

static void calls_changed(void)
{
    int live = 0, slot = 0;
    for (int s = 0; s < NSLOT; s++)
        for (int i = 0; i < M[s].ncalls; i++)
            if (M[s].call[i].state <= ALERTING) {
                live = 1;
                slot = s;
            }
    (void)slot;
    if (live && !A.on)
        voice(1, A.headset ? 1 : 0);
    else if (!live && A.on)
        voice(0, A.route);
    emit_calls();
}

static void got_calls(int s, in_t *i)
{
    slot_t *m = &M[s];
    int n = gi(i), had = m->ncalls;
    m->ncalls = 0;
    for (int k = 0; k < n && k < 8; k++) {
        call_t *c = &m->call[k];
        char name[128];
        c->state = gi(i);
        c->idx = gi(i);
        int toa = gi(i);
        gi(i); /* conference */
        c->mt = gi(i) != 0;
        gi(i); /* line */
        gi(i); /* voice */
        gi(i); /* only Samsung's Broadcom service has this one */
        gi(i); /* privacy */
        gs(i, c->num + 1, sizeof c->num - 1);
        int shown = gi(i);
        gs(i, name, sizeof name);
        gi(i);
        if (gi(i)) {
            gi(i);
            gi(i);
            int l = gi(i);
            i->p += l > 0 ? ((size_t)l + 3) & ~(size_t)3 : 0;
        }
        c->num[0] = '+';
        if (toa != 145 || c->num[1] == '+' || !c->num[1])
            memmove(c->num, c->num + 1, strlen(c->num));
        if (shown == 1 || shown == 2)
            c->num[0] = 0; /* the caller hides it */
        m->ncalls++;
    }
    if (had && !m->ncalls)
        rq(s, R_CAUSE, 0);
    /* the service reports changes; asking too costs nothing while a call is set up */
    m->calls_at = 0;
    for (int k = 0; k < m->ncalls; k++)
        if (m->call[k].state != ACTIVE && m->call[k].state != HOLDING)
            m->calls_at = ms() + 1500;
    calls_changed();
}

static void got_signal(int s, in_t *i)
{
    slot_t *m = &M[s];
    int v = gi(i); /* 0..31, 99 = unknown; 3G values come the same way */
    int level = v < 0 || v > 31 || v <= 2 ? 0 : v >= 12 ? 4 : v >= 8 ? 3 : v >= 5 ? 2 : 1;
    int dbm = v >= 0 && v <= 31 ? -113 + 2 * v : 0;
    if (level != m->level || dbm != m->dbm) {
        m->level = level;
        m->dbm = dbm;
        emit_sim(s);
    }
}

static const char *send_error(int e)
{
    switch (e) {
    case 1: return "The phone network is not available";
    case 2: return "The network did not take the message. Is there enough balance?";
    case 10: return "The network asks to try again";
    default: return "The message was not sent";
    }
}

static struct { int ref, left, ok; int64_t at; } smsq[16];

static int sms_on_the_way(int64_t now) /* not for ever: an answer may be lost with the modem service */
{
    int n = 0;
    for (int k = 0; k < 16; k++)
        n += smsq[k].left > 0 && now - smsq[k].at < 120000;
    return n;
}

/* ---------------- mobile data: the connection ---------------- */

typedef struct { int status, retry, cid, active; char type[16], ifn[32], addr[128], dns[128], gw[128]; } dcall_t;
static void data_call(in_t *i, int ver, dcall_t *d)
{
    char t[256];
    d->status = gi(i);
    d->retry = gi(i);
    d->cid = gi(i);
    d->active = gi(i);
    gs(i, d->type, sizeof d->type);
    gs(i, d->ifn, sizeof d->ifn);
    gs(i, d->addr, sizeof d->addr);
    gs(i, d->dns, sizeof d->dns);
    gs(i, d->gw, sizeof d->gw);
    if (ver >= 10)
        gs(i, t, sizeof t);
    if (ver >= 11)
        gi(i);
}

static void data_failed(const char *why, int cause)
{
    say("phone: mobile data: access point %d of %d: %s (%d)", D.at + 1, D.nlist, why, cause);
    data_ended();
    D.fails++;
    if (D.good < 0 && D.nlist > 1)
        D.at = (D.at + 1) % D.nlist;
    /* quickly through the list once, then slower and slower */
    D.retry = ms() + (D.fails < D.nlist ? 2000 : D.fails < 6 + D.nlist ? 15000 : 120000);
    data_state(1, why);
}

static void got_data(int s, int gen, int err, in_t *i)
{
    dcall_t d;
    memset(&d, 0, sizeof d);
    if (D.state != 2 || s != D.slot || gen != D.gen) { /* nobody waits for this one any more: it must not stay open */
        if (!err && gi(i) >= 6 && gi(i) > 0) {
            data_call(i, 6, &d);
            if (d.status == 0 && d.cid >= 0 && !(s == D.slot && d.cid == D.cid)) {
                say("phone: mobile data: a connection that came too late is closed");
                rq_nodata(s, d.cid);
            }
        }
        return;
    }
    if (err == 9) { /* not registered for data yet: no fault of the access point */
        say("phone: mobile data: the modem is not ready for it yet");
        data_ended();
        D.dreg = 0;
        D.retry = ms() + 3000;
        data_state(1, "Waiting for the network");
        rq(s, R_DREG, 0);
        return;
    }
    if (err) {
        data_failed("The network did not answer", err);
        return;
    }
    int ver = gi(i), n = gi(i);
    if (ver < 6 || n < 1) {
        data_failed("The modem answered in another language", ver);
        return;
    }
    data_call(i, ver, &d);
    if (d.status != 0 || !d.ifn[0] || !d.addr[0]) {
        data_failed(d.status == 33 || d.status == 27 ? "The access point name is not right" : d.status == 29 ? "The network refused the user name"
                    : d.status == 32 || d.status == 8 ? "This SIM card has no internet" : "The network refused", d.status);
        return;
    }
    D.cid = d.cid;
    snprintf(D.ifn, sizeof D.ifn, "%.15s", d.ifn);
    snprintf(D.addr, sizeof D.addr, "%.*s", (int)strcspn(d.addr, " "), d.addr);
    snprintf(D.dns, sizeof D.dns, "%s", d.dns);
    if (mobile("up") < 0) {
        rq_nodata(s, D.cid);
        data_failed("The address could not be set", 0);
        return;
    }
    D.good = D.at;
    D.fails = 0;
    data_state(3, "");
}

static void data_list(int s, in_t *i) /* the connections the modem has: is ours still there? */
{
    if (D.state != 3 || s != D.slot)
        return;
    int ver = gi(i), n = gi(i), there = 0;
    for (int k = 0; ver >= 6 && k < n && k < 16; k++) {
        dcall_t d;
        data_call(i, ver, &d);
        there |= d.cid == D.cid && d.active != 0;
    }
    if (ver >= 6 && !there) {
        data_ended();
        D.retry = ms() + 3000;
        data_state(1, "The network ended the connection");
    }
}

static void awake(void);

/* once a second */
static void data_tick(int64_t now)
{
    slot_t *m = &M[D.slot];
    int wifi = other_network();
    if (D.look && now - D.cyc_at > 30000) { /* see R_SIM */
        D.look = 0;
        rq(D.cyc_slot, R_SIM, 0);
    }
    if (wifi != D.wifi) {
        D.wifi = wifi;
        D.wifi_at = now;
    }
    /* off a little after Wi-Fi came, on a little after it went */
    int steady = now - D.wifi_at > 6000, use = steady ? !wifi : D.state >= 2;
    if (D.cyc) {
        awake(); /* asleep in the middle of it, no call would come until somebody presses a key */
        /* The modem serves two cards and has data for one of them. Broadcom's own request says for
         * which ("BRCM", 0, '0' + card; Android sends the same), and is only obeyed with the radio off. */
        if (D.cyc == 1 && (M[D.cyc_slot].radio == 0 || now - D.cyc_at > 6000)) {
            out_t o;
            uint8_t w[8] = { 'B', 'R', 'C', 'M', 0, (uint8_t)('0' + D.cyc_slot), 0, 0 };
            /* the modem obeys once and keeps it: no second time, unless the radio did not go off */
            D.cycles += M[D.cyc_slot].radio == 0 ? CYCLES : 1;
            out_start(&o, R_RAW);
            pi(&o, 6);
            for (int k = 0; k < 2; k++) {
                int32_t v;
                memcpy(&v, w + 4 * k, 4);
                pi(&o, v);
            }
            out_send(D.cyc_slot, &o, 0);
            D.cyc = 2;
        } else if (D.cyc == 2 && now - D.cyc_at > 3000) {
            D.cyc = 0;
            if (radio_wanted)
                rq1(D.cyc_slot, R_POWER, 1);
            D.retry = now + 5000;
        }
        return;
    }
    const char *why = !D.on ? "" : m->fd < 0 || m->radio != 1 ? "The phone radio is off" : m->sim != 1 ? "No SIM card"
                      : m->reg == 5 && !D.roam ? "Off abroad and in other networks (roaming)"
                      : m->reg != 1 && m->reg != 5 ? "No network" : !use ? "Wi-Fi is used" : NULL;
    if (why) {
        if (D.cid >= 0 || D.state == 2) {
            if (D.cid >= 0 && m->fd >= 0)
                rq_nodata(D.slot, D.cid);
            data_ended();
        }
        D.fails = D.imsi_tries = 0;
        D.retry = 0;
        D.wait_at = 0;
        data_state(D.on ? 1 : 0, why);
        return;
    }
    if (D.state == 2 && now - D.asked > 90000)
        data_failed("The network did not answer", 0);
    if (D.state >= 2 || now < D.retry)
        return;
    if (!D.own.name[0] && !D.known) { /* which network is the card from? (the number stays here) */
        out_t o;
        out_start(&o, R_IMSI);
        pi(&o, 1);
        ps(&o, D.aid);
        out_send(D.slot, &o, 0);
        int silent = ++D.imsi_tries > 6;
        D.retry = now + (silent ? 60000 : 5000);
        data_state(1, silent ? "The SIM card does not answer: type the access point" : "Waiting for the network");
        return;
    }
    if (!D.nlist)
        apn_list();
    if (!D.nlist) {
        data_state(1, "No access point known: type its name");
        D.retry = now + 60000;
        return;
    }
    if (D.dreg != 1 && D.dreg != 5) { /* registered for calls, but not for data */
        data_state(1, "Waiting for the network");
        rq(D.slot, R_DREG, 0);
        D.retry = now + 3000;
        if (!D.wait_at)
            D.wait_at = now;
        if (now - D.wait_at > 8000 && D.cycles < CYCLES && (!D.cyc_at || now - D.cyc_at > 600000) && !M[0].ncalls &&
            !M[1].ncalls && !sms_on_the_way(now) && (!D.dialed || now - D.dialed > 15000)) {
            awake();
            D.cyc = 1;
            D.cyc_at = now;
            D.cyc_slot = D.slot;
            say("phone: mobile data: no data for SIM %d yet, its radio is switched off and on for that", D.slot + 1);
            rq1(D.slot, R_POWER, 0);
        }
        return;
    }
    D.wait_at = 0;
    const apn_t *a = &D.list[D.at];
    char t[12], au[12];
    snprintf(t, sizeof t, "%d", 1); /* a GSM or UMTS network */
    snprintf(au, sizeof au, "%d", a->auth);
    out_t o;
    out_start(&o, R_DATA);
    pi(&o, 7);
    ps(&o, t);
    ps(&o, "0"); /* the ordinary internet */
    ps(&o, a->name);
    ps(&o, a->user);
    ps(&o, a->pass);
    ps(&o, au);
    ps(&o, "IP");
    D.asked = now;
    data_state(2, "");
    out_send(D.slot, &o, ++D.gen);
}

static void answer(int s, int req, int ref, int err, in_t *i)
{
    slot_t *m = &M[s];
    char b[256];
    if (err && req != R_OPER && req != R_SIGNAL && req != R_CAUSE)
        say("phone: SIM %d: request %d: error %d", s + 1, req, err);
    switch (req) {
    case R_SIM:
        if (!err) {
            int card = gi(i);
            gi(i);
            int gsm = gi(i);
            gi(i);
            gi(i);
            int n = gi(i), st = 0;
            char id[40] = "";
            for (int k = 0; k < n && k < 8; k++) {
                gi(i); /* kind */
                int a = gi(i);
                gi(i);
                int mine = k == (gsm >= 0 && gsm < n ? gsm : 0);
                gs(i, b, sizeof b);
                if (mine)
                    snprintf(id, sizeof id, "%.39s", b);
                gs(i, b, sizeof b);
                gi(i);
                gi(i);
                gi(i);
                if (mine)
                    st = a;
            }
            int sim = card != 1 ? 0 : st == 5 ? 1 : st == 2 ? 2 : st == 3 ? 3 : 4;
            /* The card is not ready while its radio is switched off and on for data. The player would take the
             * other card then: it is not told, and the card is asked again a little later. */
            if (m->sim == 1 && (sim == 0 || sim == 4) && D.cyc_at && s == D.cyc_slot && ms() - D.cyc_at < 30000) {
                D.look = 1;
                break;
            }
            if (s == D.slot) {
                if (!sim || (id[0] && D.aid[0] && strcmp(id, D.aid)))
                    card_new();
                snprintf(D.aid, sizeof D.aid, "%s", id);
            }
            m->sim = sim;
            say("phone: SIM %d: card %d, state %d", s + 1, card, st);
            emit_sim(s);
        }
        break;
    case R_PIN:
        emit("note\t%s", err ? "Wrong PIN" : "SIM unlocked");
        rq(s, R_SIM, 0);
        break;
    case R_CALLS:
        if (!err)
            got_calls(s, i);
        break;
    case R_DIAL: case R_HANGUP: case R_SWAP: case R_CONF: case R_UDUB: case R_ANSWER:
        if (err && req == R_DIAL)
            emit("note\tThe call could not be started");
        else if (err)
            emit("note\tThe network refused it");
        rq(s, R_CALLS, 0);
        break;
    case R_CAUSE:
        if (!err && gi(i) > 0)
            emit("fail\t%d", gi(i));
        break;
    case R_SIGNAL:
        if (!err)
            got_signal(s, i);
        break;
    case R_VREG:
        if (!err && gi(i) > 0) {
            gs(i, b, sizeof b);
            int r = atoi(b) % 10; /* 1 home, 2 searching, 3 denied, 5 roaming; +10 = emergency calls only */
            if (r != m->reg) {
                m->reg = r;
                say("phone: SIM %d: registration %d", s + 1, r);
                emit_sim(s);
            }
        }
        break;
    case R_OPER: {
        char l[48] = "", sh[48] = "";
        int n = err ? 0 : gi(i);
        if (n >= 2) {
            gs(i, l, sizeof l);
            gs(i, sh, sizeof sh);
            if (n > 2 && s == D.slot)
                gs(i, D.net, sizeof D.net);
        }
        if (strcmp(m->oper, l[0] ? l : sh)) {
            snprintf(m->oper, sizeof m->oper, "%s", l[0] ? l : sh);
            for (char *p = m->oper; *p; p++)
                if (*p == '\t' || *p == '\n')
                    *p = ' ';
            emit_sim(s);
        }
        break;
    }
    case R_POWER:
        if (err)
            emit("note\tThe phone radio did not switch");
        break;
    case R_SMS:
        for (int k = 0; k < 16; k++)
            if (smsq[k].left && smsq[k].ref == ref) {
                smsq[k].ok &= !err;
                if (--smsq[k].left == 0 || err) {
                    smsq[k].left = 0;
                    emit("sent\t%d\t%d\t%s", ref, smsq[k].ok, smsq[k].ok ? "" : send_error(err));
                }
                break;
            }
        break;
    case R_IMSI:
        if (!err && s == D.slot) {
            gs(i, b, sizeof b);
            home_network(b);
            memset(b, 0, sizeof b);
        }
        break;
    case R_DREG:
        if (!err && s == D.slot) {
            int n = gi(i);
            gs(i, b, sizeof b);
            D.dreg = atoi(b) % 10;
            gs(i, b, sizeof b);
            gs(i, b, sizeof b);
            if (n > 3)
                gs(i, b, sizeof b);
            int t = n > 3 ? atoi(b) : 0;
            if (t != D.tech) {
                D.tech = t;
                emit_data();
            }
        }
        break;
    case R_DATA:
        got_data(s, ref, err, i);
        break;
    case R_DLIST:
        if (!err)
            data_list(s, i);
        break;
    case R_USSD:
        if (err)
            emit("ussd\t%d\tThe network did not answer this code", s);
        break;
    }
}

/* the phone may be asleep but for this: it stays awake until the player has had its turn */
static void awake(void)
{
    int fd = open("/sys/power/wake_lock", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (write(fd, "bspphone 5000000000", 19) < 0) {}
        close(fd);
    }
}

static void news(int s, int what, in_t *i)
{
    static char t[4096], e[5000];
    if (what == U_CALLS || what == U_RING || what == U_SMS || what == U_USSD)
        awake();
    switch (what) {
    case U_RADIO: radio_state(s, gi(i)); break;
    case U_CALLS: case U_RING: rq(s, R_CALLS, 0); break;
    case U_NET: ask_net(s); break;
    case U_DLIST: data_list(s, i); break;
    case U_SIGNAL: got_signal(s, i); break;
    case U_SIM: rq(s, R_SIM, 0); break;
    case U_SMS:
        gs(i, t, sizeof t);
        spool_add(s, (long)time(NULL), t);
        /* told to the network only when it is safe on the disk: otherwise it sends it again */
        if (spool_save() == 0)
            rq(s, R_SMSACK, 3, 2, 1, 0);
        else {
            say("phone: cannot keep messages: %s", strerror(errno));
            rq(s, R_SMSACK, 3, 2, 0, 0xD3); /* memory full */
        }
        spool_flush(0);
        break;
    case U_USSD:
        if (gi(i) >= 2) {
            gs(i, t, sizeof t);
            gs(i, t, sizeof t);
            escape(t, e, sizeof e);
            emit("ussd\t%d\t%s", s, e);
        }
        break;
    }
}

static void slot_read(int s)
{
    slot_t *m = &M[s];
    if (m->ilen + 8192 > m->icap) {
        m->icap = m->ilen + 65536;
        m->in = realloc(m->in, m->icap);
        if (!m->in)
            abort();
    }
    ssize_t r = recv(m->fd, m->in + m->ilen, 8192, MSG_DONTWAIT);
    if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) {
        slot_close(s, r ? strerror(errno) : "closed");
        emit_sim(s);
        return;
    }
    m->ilen += r > 0 ? (size_t)r : 0;
    size_t p = 0;
    while (m->fd >= 0 && m->ilen - p >= 4) {
        size_t l = (size_t)m->in[p] << 24 | (size_t)m->in[p + 1] << 16 | (size_t)m->in[p + 2] << 8 | m->in[p + 3];
        if (l > 1 << 20) {
            slot_close(s, "bad length");
            return;
        }
        if (m->ilen - p < 4 + l)
            break;
        in_t i = { m->in + p + 4, l, 0 };
        int kind = gi(&i), a = gi(&i);
        if (kind == 1)
            news(s, a, &i);
        else {
            int err = gi(&i), k = a & 63;
            if (a > 0 && pend[k].serial == a && pend[k].slot == s) {
                pend[k].serial = 0;
                answer(s, pend[k].req, pend[k].ref, err, &i);
            }
        }
        p += 4 + l;
    }
    if (m->fd < 0)
        return;
    memmove(m->in, m->in + p, m->ilen - p);
    m->ilen -= p;
}

static void slot_open(int s)
{
    slot_t *m = &M[s];
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s/rild%s", opt_dir, s ? "1" : "");
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    /* the socket is for the group "radio", and the service answers only to the user "radio" */
    int root = geteuid() == 0, r = root && (setegid(AID_RADIO) < 0 || seteuid(AID_RADIO) < 0) ? -1 : 0;
    if (r == 0)
        r = connect(fd, (struct sockaddr *)&a, sizeof a);
    int e = errno;
    if (root && (seteuid(0) < 0 || setegid(0) < 0))
        abort();
    if (r < 0) {
        static int told[NSLOT];
        if (!told[s]++)
            say("phone: %s: %s", a.sun_path, strerror(e));
        close(fd);
        m->retry = ms() + 3000;
        return;
    }
    m->fd = fd;
    m->radio = -1;
    m->ncalls = 0;
    if (s == D.slot)
        D.cycles = 0;
    say("phone: SIM %d: connected to the modem service", s + 1);
}

/* ---------------- commands ---------------- */

static int number_ok(const char *n)
{
    int d = 0;
    for (const char *p = n; *p; p++) {
        if (!strchr("0123456789*#+,;", *p))
            return 0;
        d += isdigit((unsigned char)*p) != 0;
    }
    return d > 0 && strlen(n) < 60;
}

static void command(char *l)
{
    char *f[6] = { "", "", "", "", "", "" };
    int n = 0;
    for (char *p = l; p && n < 6; n++) {
        f[n] = p;
        p = n < 5 ? strchr(p, '\t') : NULL;
        if (p)
            *p++ = 0;
    }
    const char *c = f[0];
    int s = atoi(f[1]) == 1;
    out_t o;
    if (!strcmp(c, "dial")) {
        if (!number_ok(f[2]) || M[s].fd < 0) {
            emit("note\t%s", M[s].fd < 0 ? "The modem service does not answer" : "This is not a phone number");
            return;
        }
        out_start(&o, R_DIAL);
        ps(&o, f[2]);
        pi(&o, 0); /* show our number as the network does by default */
        pi(&o, 0); /* only Samsung's Broadcom service wants this one */
        pi(&o, 0);
        D.dialed = ms();
        out_send(s, &o, 0);
        rq(s, R_CALLS, 0);
    } else if (!strcmp(c, "answer"))
        rq(s, R_ANSWER, 0);
    else if (!strcmp(c, "hangup"))
        rq1(s, R_HANGUP, atoi(f[2]));
    else if (!strcmp(c, "reject"))
        rq(s, R_UDUB, 0);
    else if (!strcmp(c, "swap"))
        rq(s, R_SWAP, 0);
    else if (!strcmp(c, "merge"))
        rq(s, R_CONF, 0);
    else if (!strcmp(c, "dtmf")) {
        char d[2] = { f[2][0], 0 };
        if (d[0] && strchr("0123456789*#", d[0])) {
            out_start(&o, R_DTMF);
            ps(&o, d);
            out_send(s, &o, 0);
        }
    } else if (!strcmp(c, "mute")) {
        A.mute = atoi(f[1]) != 0;
        if (A.on)
            SET("VC-MUT", A.mute);
        for (int k = 0; k < NSLOT; k++)
            if (M[k].ncalls)
                rq1(k, R_MUTE, A.mute);
        emit_sound();
    } else if (!strcmp(c, "route")) {
        int r = atoi(f[1]);
        if (A.on && (r == 0 || r == 1 || r == 3 || r == 4))
            voice(1, r);
    } else if (!strcmp(c, "vol")) {
        A.vol = atoi(f[1]) < 0 ? 0 : atoi(f[1]) > 5 ? 5 : atoi(f[1]);
        if (A.on)
            SET("VC-VOL-LEVEL", A.vol, A.vol);
    } else if (!strcmp(c, "screen")) {
        screen_off = atoi(f[1]) == 0; /* then the modem wakes the phone only for calls and messages */
        for (int k = 0; k < NSLOT; k++) {
            rq1(k, R_SCREEN, !screen_off);
            if (!screen_off)
                rq(k, R_SIGNAL, 0);
        }
    } else if (!strcmp(c, "radio")) {
        radio_wanted = atoi(f[1]) != 0;
        for (int k = 0; k < NSLOT; k++) /* the player says it at every start: a radio that is on is left alone */
            if (!radio_wanted || (M[k].radio != 1 && !(D.cyc && k == D.cyc_slot)))
                rq1(k, R_POWER, radio_wanted);
    } else if (!strcmp(c, "data")) {
        int k = atoi(f[3]) == 1;
        if (k != D.slot) {
            if (D.cid >= 0)
                rq_nodata(D.slot, D.cid);
            data_ended();
            if (D.cyc && radio_wanted) /* the card before must not stay without a radio */
                rq1(D.cyc_slot, R_POWER, 1);
            card_new();
            D.aid[0] = 0;
            D.cyc = D.look = D.state = D.dreg = D.tech = 0;
            D.cyc_at = D.wait_at = 0;
            D.slot = k;
            rq(k, R_SIM, 0);
        }
        D.on = atoi(f[1]) != 0;
        D.roam = atoi(f[2]) != 0;
        D.retry = 0;
        rq(k, R_DREG, 0);
        emit_data();
    } else if (!strcmp(c, "apn")) {
        apn_t a;
        memset(&a, 0, sizeof a);
        snprintf(a.name, sizeof a.name, "%s", f[1]);
        snprintf(a.user, sizeof a.user, "%s", f[2]);
        snprintf(a.pass, sizeof a.pass, "%s", f[3]);
        a.auth = a.user[0] ? 3 : 0;
        if (memcmp(&a, &D.own, sizeof a)) {
            D.own = a;
            if (D.cid >= 0)
                rq_nodata(D.slot, D.cid);
            data_ended();
            D.state = D.state ? 1 : 0;
            D.fails = 0;
            D.retry = 0;
            apn_list();
        }
    } else if (!strcmp(c, "pin")) {
        out_start(&o, R_PIN);
        pi(&o, 2);
        ps(&o, f[2]);
        ps(&o, NULL);
        out_send(s, &o, 0);
    } else if (!strcmp(c, "sms")) {
        static char part[MAXPARTS][420];
        int ref = atoi(f[1]), np;
        static int mref;
        s = atoi(f[2]) == 1;
        unescape(f[4]);
        if (!number_ok(f[3]) || M[s].fd < 0 || (np = sms_encode(f[3], f[4], mref = (mref + 1) & 255, part)) == 0) {
            emit("sent\t%d\t0\t%s", ref, M[s].fd < 0 ? "The modem service does not answer"
                                       : number_ok(f[3]) ? "The message is empty or too long" : "This is not a phone number");
            return;
        }
        int k = 0;
        while (k < 15 && smsq[k].left)
            k++;
        smsq[k].ref = ref;
        smsq[k].left = np;
        smsq[k].ok = 1;
        smsq[k].at = ms();
        for (int p = 0; p < np; p++) {
            out_start(&o, R_SMS);
            pi(&o, 2);
            ps(&o, NULL); /* the service centre stored on the SIM */
            ps(&o, part[p]);
            out_send(s, &o, ref);
        }
    } else if (!strcmp(c, "got"))
        spool_got(atoi(f[1]));
    else if (!strcmp(c, "ussd")) {
        out_start(&o, R_USSD);
        ps(&o, f[2]);
        out_send(s, &o, 0);
    }
}

static void player_read(void)
{
    ssize_t r = recv(cfd, cbuf + clen, sizeof cbuf - 1 - clen, MSG_DONTWAIT);
    if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR) || clen >= sizeof cbuf - 1) {
        close(cfd);
        cfd = -1;
        return;
    }
    clen += r > 0 ? (size_t)r : 0;
    cbuf[clen] = 0;
    char *l = cbuf, *e;
    while ((e = strchr(l, '\n'))) {
        *e = 0;
        command(l);
        l = e + 1;
    }
    clen -= (size_t)(l - cbuf);
    memmove(cbuf, l, clen);
}

static int listen_here(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", opt_sock);
    unlink(a.sun_path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || chmod(a.sun_path, 0600) < 0 || listen(fd, 2) < 0) {
        if (fd >= 0)
            close(fd);
        return -1;
    }
    return fd;
}

int main(int c, char **v)
{
    for (int i = 1; i < c; i++) {
        if (!strcmp(v[i], "--selftest"))
            return selftest();
        if (i + 1 < c && !strcmp(v[i], "--dir"))
            opt_dir = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--sock"))
            opt_sock = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--spool"))
            opt_spool = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--ctl"))
            opt_ctl = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--apns"))
            opt_apns = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--route"))
            opt_route = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--root"))
            opt_root = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--mobile"))
            opt_mobile = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--net"))
            opt_net = v[++i];
        else if (i + 1 < c && !strcmp(v[i], "--settings"))
            opt_settings = v[++i];
    }
    /* started by init: what it says goes to the disk, next to the player's log (never numbers or texts) */
    if (c == 1 && !isatty(2)) {
        rename("/data/bsplayer/log/phone.log", "/data/bsplayer/log/phone.old.log");
        if (!freopen("/data/bsplayer/log/phone.log", "w", stderr))
            return 1;
    }
    setvbuf(stderr, NULL, _IOLBF, 0);
    for (int s = 0; s < NSLOT; s++) {
        M[s].fd = M[s].radio = -1;
    }
    airplane_read();
    headset_check();
    spool_load();
    int64_t slow = 0;
    struct stat st;
    for (;;) {
        int64_t now = ms();
        for (int s = 0; s < NSLOT; s++) {
            if (M[s].fd < 0 && now >= M[s].retry) {
                slot_open(s);
                emit_sim(s);
            }
            if (M[s].fd >= 0 && M[s].radio == 1 && now >= M[s].poll_at)
                ask_net(s);
            if (M[s].fd >= 0 && M[s].calls_at && now >= M[s].calls_at) {
                M[s].calls_at = now + 1500;
                rq(s, R_CALLS, 0);
            }
        }
        if (now >= slow) {
            slow = now + 1000;
            headset_check();
            spool_flush(0);
            data_tick(now);
            /* the player's folder for it is made new at every start of the player */
            if (lfd < 0 || stat(opt_sock, &st) < 0) {
                if (lfd >= 0)
                    close(lfd);
                lfd = listen_here();
            }
        }
        struct pollfd p[4] = { { lfd, POLLIN, 0 }, { cfd, POLLIN, 0 }, { M[0].fd, POLLIN, 0 }, { M[1].fd, POLLIN, 0 } };
        if (poll(p, 4, 1000) <= 0)
            continue;
        if (p[0].revents) {
            int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
            if (fd >= 0) {
                if (cfd >= 0)
                    close(cfd);
                cfd = fd;
                clen = 0;
                struct timeval tv = { 1, 0 };
                setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
                emit_sim(0);
                emit_sim(1);
                emit_sound();
                emit_calls();
                emit_data();
                spool_flush(1);
            }
            continue; /* p[1] may be the old one */
        }
        if (p[1].revents && cfd >= 0)
            player_read();
        for (int s = 0; s < NSLOT; s++)
            if (p[2 + s].revents && M[s].fd >= 0)
                slot_read(s);
    }
}
