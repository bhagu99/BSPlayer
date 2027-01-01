/* phone.c - calls, text messages and contacts on a phone (see phone.h) */
#include "phone.h"
#include "util.h"

#include <alsa/asoundlib.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

ph_state_t PHN;
char phone_ussd_text[1024];

static char dir[512];
static int is_phone, fd = -1, save_ok;
static char inbuf[20000];
static size_t inlen;
static unsigned events;
static char note[300];
static int64_t retry_at;

static ph_msg_t *msgs;
static int nmsgs, cmsgs, msgs_dirty;
static ph_thread_t *threads;
static int nthreads, threads_ok, next_ref = 1;
static ph_log_t *clog_;
static int nlog, clog_cap, missed;
static ph_contact_t *contacts;
static int ncontacts, ccontacts;

static void changed(unsigned ev)
{
    events |= ev;
    PHN.gen++;
}

static void set_note(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void set_note(const char *f, ...)
{
    va_list a;
    va_start(a, f);
    vsnprintf(note, sizeof note, f, a);
    va_end(a);
    changed(PHEV_NOTE);
}

unsigned phone_take_events(void)
{
    unsigned e = events;
    events = 0;
    return e;
}

const char *phone_take_note(void)
{
    return note;
}

/* ---------------- files: one line per entry, fields separated by tabs ---------------- */

static void put_esc(FILE *f, const char *s)
{
    for (; *s; s++)
        if (*s == '\n')
            fputs("\\n", f);
        else if (*s == '\t')
            fputs("\\t", f);
        else if (*s == '\\')
            fputs("\\\\", f);
        else if (*s != '\r')
            fputc(*s, f);
}

static void unesc(char *s)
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

/* splits a line; the last field takes the rest. Returns how many there are. */
static int fields(char *l, char **f, int max)
{
    int n = 0;
    l[strcspn(l, "\r\n")] = 0;
    for (char *p = l; p && n < max;) {
        f[n++] = p;
        p = n < max ? strchr(p, '\t') : NULL;
        if (p)
            *p++ = 0;
    }
    return n;
}

static FILE *file_open(const char *name, const char *mode)
{
    char p[700];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, mode);
    if (f && mode[0] != 'r')
        fchmod(fileno(f), 0600); /* private */
    return f;
}

static int file_done(FILE *f, const char *name, const char *tmp)
{
    char a[700], b[700];
    int bad = fflush(f) != 0 || fsync(fileno(f)) != 0;
    bad |= fclose(f) != 0;
    if (!tmp)
        return bad ? -1 : 0;
    snprintf(a, sizeof a, "%s/%s", dir, tmp);
    snprintf(b, sizeof b, "%s/%s", dir, name);
    return bad || rename(a, b) < 0 ? -1 : 0;
}

/* ---------------- contacts ---------------- */

/* the digits that count when numbers are compared: the last ten */
static void key_of(const char *n, char k[12])
{
    char d[64];
    int c = 0;
    for (; *n && c < 63; n++)
        if (isdigit((unsigned char)*n))
            d[c++] = *n;
    d[c] = 0;
    snprintf(k, 12, "%s", c > 10 ? d + c - 10 : d);
}

int phone_same(const char *a, const char *b)
{
    char x[12], y[12];
    key_of(a, x);
    key_of(b, y);
    return x[0] ? !strcmp(x, y) : !y[0] && !strcasecmp(a, b); /* senders like AD-BSNL have no digits */
}

static int contact_cmp(const void *a, const void *b)
{
    const ph_contact_t *x = a, *y = b;
    int c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->num, y->num);
}

/* numbers to contacts: a small table, so that lists of thousands stay quick */
#define NHASH 8192
static int *chash;
static unsigned hash_of(const char *k)
{
    unsigned h = 5381;
    while (*k)
        h = h * 33 + (unsigned char)*k++;
    return h & (NHASH - 1);
}

static void contacts_index(void)
{
    if (ncontacts)
        qsort(contacts, (size_t)ncontacts, sizeof *contacts, contact_cmp);
    int k = 0;
    for (int i = 0; i < ncontacts; i++) { /* the same number twice under one name */
        if (k && !strcasecmp(contacts[k - 1].name, contacts[i].name) && phone_same(contacts[k - 1].num, contacts[i].num)) {
            contacts[k - 1].star |= contacts[i].star;
            free(contacts[i].name);
            free(contacts[i].num);
        } else
            contacts[k++] = contacts[i];
    }
    ncontacts = k;
    if (!chash)
        chash = xmalloc(NHASH * sizeof *chash);
    memset(chash, -1, NHASH * sizeof *chash);
    for (int i = 0; i < ncontacts && i < NHASH * 3 / 4; i++) {
        char key[12];
        key_of(contacts[i].num, key);
        if (!key[0])
            continue;
        unsigned h = hash_of(key);
        while (chash[h] >= 0)
            h = (h + 1) & (NHASH - 1);
        chash[h] = i;
    }
}

static void contact_push(const char *name, const char *num, int star)
{
    if (!*name || !*num)
        return;
    if (ncontacts == ccontacts) {
        ccontacts = ccontacts ? ccontacts * 2 : 256;
        contacts = xrealloc(contacts, sizeof *contacts * (size_t)ccontacts);
    }
    contacts[ncontacts++] = (ph_contact_t){ xstrdup(name), xstrdup(num), star };
}

static void contacts_save(void)
{
    FILE *f = save_ok ? file_open("contacts.tsv.new", "w") : NULL;
    if (!f)
        return;
    for (int i = 0; i < ncontacts; i++) {
        fprintf(f, "%d\t%s\t", contacts[i].star, contacts[i].num);
        put_esc(f, contacts[i].name);
        fputc('\n', f);
    }
    if (file_done(f, "contacts.tsv", "contacts.tsv.new") < 0)
        LOG("phone: cannot save the contacts: %s", strerror(errno));
}

static int contact_of(const char *num)
{
    char key[12], k2[12];
    key_of(num, key);
    if (!key[0] || !chash)
        return -1;
    for (unsigned h = hash_of(key); chash[h] >= 0; h = (h + 1) & (NHASH - 1)) {
        key_of(contacts[chash[h]].num, k2);
        if (!strcmp(key, k2))
            return chash[h];
    }
    return -1;
}

const char *phone_name(const char *num)
{
    int i = contact_of(num);
    return i >= 0 ? contacts[i].name : *num ? num : "Unknown number";
}

const ph_contact_t *phone_contacts(int *n)
{
    *n = ncontacts;
    return contacts;
}

int phone_contact_add(const char *name, const char *num)
{
    if (!*name || !*num)
        return -1;
    contact_push(name, num, 0);
    contacts_index();
    contacts_save();
    changed(PHEV_STATE);
    return 0;
}

void phone_contact_star(int i)
{
    if (i < 0 || i >= ncontacts)
        return;
    contacts[i].star = !contacts[i].star;
    contacts_save();
    changed(PHEV_STATE);
}

void phone_contact_delete(int i)
{
    if (i < 0 || i >= ncontacts)
        return;
    free(contacts[i].name);
    free(contacts[i].num);
    memmove(contacts + i, contacts + i + 1, sizeof *contacts * (size_t)(ncontacts - i - 1));
    ncontacts--;
    contacts_index();
    contacts_save();
    changed(PHEV_STATE);
}

/* ---------------- messages ---------------- */

static void msg_write(FILE *f, const ph_msg_t *m)
{
    fprintf(f, "%lld\t%d\t%d\t%d\t%s\t", (long long)m->t, m->out, m->state == MSG_SENDING ? MSG_FAILED : m->state, m->slot,
            m->num);
    put_esc(f, m->text);
    fputc('\n', f);
}

static ph_msg_t *msg_push(int64_t t, int out, int state, int slot, const char *num, const char *text)
{
    if (nmsgs == cmsgs) {
        cmsgs = cmsgs ? cmsgs * 2 : 256;
        msgs = xrealloc(msgs, sizeof *msgs * (size_t)cmsgs);
    }
    int i = nmsgs++;
    while (i > 0 && msgs[i - 1].t > t) { /* nearly always already in order */
        msgs[i] = msgs[i - 1];
        i--;
    }
    msgs[i] = (ph_msg_t){ t, out, state, slot, 0, xstrdup(num), xstrdup(text) };
    threads_ok = 0;
    return &msgs[i];
}

static int msgs_save(void)
{
    FILE *f = save_ok ? file_open("messages.tsv.new", "w") : NULL;
    if (!f)
        return -1;
    for (int i = 0; i < nmsgs; i++)
        msg_write(f, &msgs[i]);
    msgs_dirty = 0;
    if (file_done(f, "messages.tsv", "messages.tsv.new") == 0)
        return 0;
    LOG("phone: cannot save the messages: %s", strerror(errno));
    return -1;
}

static int msg_append(const ph_msg_t *m)
{
    FILE *f = save_ok ? file_open("messages.tsv", "a") : NULL;
    if (!f)
        return -1;
    msg_write(f, m);
    return file_done(f, "messages.tsv", NULL);
}

const ph_msg_t *phone_msgs(int *n)
{
    *n = nmsgs;
    return msgs;
}

const ph_thread_t *phone_threads(int *n)
{
    if (!threads_ok) {
        threads = xrealloc(threads, sizeof *threads * (size_t)(nmsgs + 1));
        char (*key)[12] = xmalloc((size_t)(nmsgs + 1) * 12);
        nthreads = 0;
        for (int i = nmsgs - 1; i >= 0; i--) {
            char k[12];
            int t = 0;
            key_of(msgs[i].num, k);
            while (t < nthreads && (strcmp(key[t], k) || (!k[0] && strcasecmp(msgs[threads[t].last].num, msgs[i].num))))
                t++;
            if (t == nthreads) {
                threads[nthreads++] = (ph_thread_t){ i, 0, 0 };
                memcpy(key[t], k, sizeof k);
            }
            threads[t].count++;
            threads[t].unread += msgs[i].state == MSG_NEW;
        }
        free(key);
        threads_ok = 1;
    }
    *n = nthreads;
    return threads;
}

int phone_unread(void)
{
    int n, u = 0;
    const ph_thread_t *t = phone_threads(&n);
    for (int i = 0; i < n; i++)
        u += t[i].unread;
    return u;
}

int phone_thread_read(const char *num)
{
    int any = 0;
    for (int i = 0; i < nmsgs; i++)
        if (msgs[i].state == MSG_NEW && phone_same(msgs[i].num, num)) {
            msgs[i].state = MSG_READ;
            any = 1;
        }
    if (any) {
        threads_ok = 0;
        msgs_dirty = 1;
        changed(PHEV_STATE);
    }
    return any;
}

void phone_thread_delete(const char *num)
{
    int k = 0;
    for (int i = 0; i < nmsgs; i++)
        if (phone_same(msgs[i].num, num)) {
            free(msgs[i].num);
            free(msgs[i].text);
        } else
            msgs[k++] = msgs[i];
    nmsgs = k;
    threads_ok = 0;
    msgs_save();
    changed(PHEV_STATE);
}

/* ---------------- call log ---------------- */

static void log_push(int64_t t, int kind, int slot, int secs, const char *num)
{
    if (nlog == clog_cap) {
        clog_cap = clog_cap ? clog_cap * 2 : 128;
        clog_ = xrealloc(clog_, sizeof *clog_ * (size_t)clog_cap);
    }
    int i = nlog++;
    while (i > 0 && clog_[i - 1].t > t) {
        clog_[i] = clog_[i - 1];
        i--;
    }
    clog_[i] = (ph_log_t){ .t = t, .kind = kind, .slot = slot, .secs = secs };
    str_copy(clog_[i].num, sizeof clog_[i].num, num);
}

static void log_write(FILE *f, const ph_log_t *l)
{
    fprintf(f, "%lld\t%d\t%d\t%d\t%s\n", (long long)l->t, l->kind, l->slot, l->secs, l->num);
}

int phone_log_count(void)
{
    return nlog;
}

const ph_log_t *phone_log(int i)
{
    return i >= 0 && i < nlog ? &clog_[nlog - 1 - i] : NULL;
}

int phone_missed(void)
{
    return missed;
}

void phone_log_seen(void)
{
    if (missed)
        changed(PHEV_STATE);
    missed = 0;
}

/* ---------------- loading ---------------- */

static void load_file(const char *name, int kind)
{
    FILE *f = file_open(name, "r");
    char *l = NULL, *p[6];
    size_t cap = 0;
    while (f && getline(&l, &cap, f) > 0) {
        int n = fields(l, p, kind == 2 ? 3 : kind == 1 ? 5 : 6);
        if (kind == 0 && n == 6) {
            unesc(p[5]);
            msg_push(atoll(p[0]), atoi(p[1]) != 0, CLAMP(atoi(p[2]), 0, MSG_FAILED), atoi(p[3]) == 1, p[4], p[5]);
        } else if (kind == 1 && n == 5) {
            log_push(atoll(p[0]), CLAMP(atoi(p[1]), 0, LOG_MISSED), atoi(p[2]) == 1, atoi(p[3]), p[4]);
        } else if (kind == 2 && n == 3) {
            unesc(p[2]);
            contact_push(p[2], p[1], atoi(p[0]) != 0);
        }
    }
    free(l);
    if (f)
        fclose(f);
}

/* what import-android.sh took over from Android: the same kinds of files, once */
static void import(void)
{
    static const char *const from[3] = { "import-messages.tsv", "import-calls.tsv", "import-contacts.tsv" };
    char p[700];
    for (int k = 0; k < 3; k++) {
        snprintf(p, sizeof p, "%s/%s", dir, from[k]);
        if (access(p, R_OK) < 0)
            continue;
        load_file(from[k], k);
        if (k == 0) { /* again: what is already there stays once */
            int o = 0;
            for (int i = 0; i < nmsgs; i++) {
                int twice = 0;
                for (int j = o - 1; j >= 0 && msgs[j].t == msgs[i].t && !twice; j--)
                    twice = msgs[j].out == msgs[i].out && !strcmp(msgs[j].num, msgs[i].num) && !strcmp(msgs[j].text, msgs[i].text);
                if (twice) {
                    free(msgs[i].num);
                    free(msgs[i].text);
                } else
                    msgs[o++] = msgs[i];
            }
            nmsgs = o;
            if (msgs_save() < 0)
                continue;
        } else if (k == 1) {
            FILE *f = file_open("calls.tsv.new", "w");
            int o = 0;
            for (int i = 0; i < nlog; i++)
                if (!o || clog_[o - 1].t != clog_[i].t || strcmp(clog_[o - 1].num, clog_[i].num))
                    clog_[o++] = clog_[i];
            nlog = o;
            for (int i = 0; f && i < nlog; i++)
                log_write(f, &clog_[i]);
            if (!f || file_done(f, "calls.tsv", "calls.tsv.new") < 0)
                continue;
        } else {
            contacts_index();
            contacts_save();
        }
        unlink(p);
        LOG("phone: %s taken over", from[k]);
    }
}

void phone_init(const char *data_dir, int there)
{
    str_copy(dir, sizeof dir, data_dir);
    is_phone = there;
    save_ok = access(dir, W_OK) == 0;
    PHN.sim[0].radio = PHN.sim[1].radio = -1;
    if (!there)
        return;
    load_file("messages.tsv", 0);
    load_file("calls.tsv", 1);
    load_file("contacts.tsv", 2);
    contacts_index();
    import();
    LOG("phone: %d messages, %d calls, %d contacts", nmsgs, nlog, ncontacts);
}

/* ---------------- the phone service ---------------- */

static void cmd(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void cmd(const char *f, ...)
{
    static char b[12000];
    if (fd < 0)
        return;
    va_list a;
    va_start(a, f);
    int n = vsnprintf(b, sizeof b - 1, f, a);
    va_end(a);
    if (n < 0 || n >= (int)sizeof b - 1)
        return;
    b[n++] = '\n';
    if (send(fd, b, (size_t)n, MSG_NOSIGNAL) != n)
        LOG("phone: cannot tell the phone service: %s", strerror(errno));
}

int phone_fd(void)
{
    return fd;
}

static void lost(void)
{
    if (fd >= 0) {
        close(fd);
        LOG("phone: the phone service is gone");
    }
    fd = -1;
    inlen = 0;
    PHN.there = 0;
    PHN.ncalls = 0;
    PHN.sim[0].radio = PHN.sim[1].radio = -1;
    changed(PHEV_CALLS | PHEV_STATE);
}

static struct {
    int set, on, roam, slot, radio_off;
    char apn[200];
} dw;

static void data_tell(void)
{
    char a[3][64] = { "", "", "" };
    if (!dw.set)
        return;
    sscanf(dw.apn, "%63s %63s %63s", a[0], a[1], a[2]);
    dw.slot = PHN.use;
    cmd("apn\t%s\t%s\t%s", a[0], a[1], a[2]);
    cmd("data\t%d\t%d\t%d", dw.on, dw.roam, dw.slot);
}

void phone_data(int on, int roaming, const char *apn)
{
    dw.set = 1;
    dw.on = on;
    dw.roam = roaming;
    str_copy(dw.apn, sizeof dw.apn, apn);
    for (char *p = dw.apn; *p; p++)
        if ((unsigned char)*p < ' ')
            *p = ' ';
    data_tell();
}

static int screen_on = 1;

static void try_connect(void)
{
    const char *p = getenv("TM_PHONE_SOCK");
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    str_copy(a.sun_path, sizeof a.sun_path, p ? p : "/run/phone.sock");
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a) < 0) {
        if (s >= 0)
            close(s);
        return;
    }
    fcntl(s, F_SETFL, O_NONBLOCK);
    fd = s;
    PHN.there = 1;
    LOG("phone: connected to the phone service");
    /* everything it has to know: it may be new, or still have what the player before said */
    cmd("radio\t%d", !dw.radio_off);
    cmd("screen\t%d", screen_on);
    data_tell();
    changed(PHEV_STATE);
}

/* calls from one list to the next: how long they lasted, and what was missed */
static ph_call_t fresh[8];
static int nfresh, want_calls;
static struct { int slot, idx, incoming, talked; int64_t began, t0; char num[64]; } trk[8];

static void calls_done(void)
{
    int64_t now = now_ms();
    for (int k = 0; k < nfresh; k++) {
        ph_call_t *c = &fresh[k];
        int t = -1, room = -1;
        for (int i = 0; i < 8; i++)
            if (trk[i].t0 && trk[i].slot == c->slot && trk[i].idx == c->idx)
                t = i;
            else if (!trk[i].t0)
                room = i;
        if (t < 0 && room >= 0) {
            t = room;
            memset(&trk[t], 0, sizeof trk[t]);
            trk[t].slot = c->slot;
            trk[t].idx = c->idx;
            trk[t].incoming = c->incoming;
            trk[t].t0 = (int64_t)time(NULL);
        }
        if (t < 0)
            continue;
        if (c->num[0])
            str_copy(trk[t].num, sizeof trk[t].num, c->num);
        if (c->state <= PH_HOLDING && !trk[t].talked) {
            trk[t].talked = 1;
            trk[t].began = now;
        }
        c->since = trk[t].talked ? trk[t].began : 0;
    }
    for (int i = 0; i < 8; i++) { /* ended */
        int there = 0;
        if (!trk[i].t0)
            continue;
        for (int k = 0; k < nfresh; k++)
            there |= fresh[k].slot == trk[i].slot && fresh[k].idx == trk[i].idx;
        if (there)
            continue;
        int kind = !trk[i].incoming ? LOG_OUT : trk[i].talked ? LOG_IN : LOG_MISSED;
        if (kind == LOG_MISSED && trk[i].talked == 0 && trk[i].began == -1)
            kind = LOG_IN; /* refused by the user */
        ph_log_t l = { trk[i].t0, kind, trk[i].slot, trk[i].talked ? (int)((now - trk[i].began) / 1000) : 0, "" };
        str_copy(l.num, sizeof l.num, trk[i].num);
        trk[i].t0 = 0;
        log_push(l.t, l.kind, l.slot, l.secs, l.num);
        missed += kind == LOG_MISSED;
        FILE *f = save_ok ? file_open("calls.tsv", "a") : NULL;
        if (f) {
            log_write(f, &l);
            file_done(f, "calls.tsv", NULL);
        }
    }
    memcpy(PHN.call, fresh, sizeof PHN.call);
    PHN.ncalls = nfresh;
    changed(PHEV_CALLS);
}

static const char *why_ended(int c)
{
    switch (c) {
    case 1: return "This number does not exist";
    case 17: return "The line is busy";
    case 18: case 19: return "No answer";
    case 21: return "The call was refused";
    case 27: return "The phone is switched off or out of reach";
    case 28: return "This is not a complete number";
    case 34: case 38: case 41: case 42: return "The network is busy, try again";
    case 50: case 57: case 68: case 69: case 79: return "The network does not allow this call. Is there enough balance?";
    case 240: return "Calls are barred on this SIM";
    default: return NULL; /* 16 = ended in the normal way */
    }
}

static void line(char *l)
{
    char *f[8];
    if (!strncmp(l, "sms\t", 4)) {
        if (fields(l, f, 6) < 6)
            return;
        unesc(f[5]);
        int64_t t = atoll(f[3]);
        ph_msg_t *m = msg_push(t, 0, MSG_NEW, atoi(f[2]) == 1, f[4], f[5]);
        if (msg_append(m) == 0)
            cmd("got\t%s", f[1]); /* now it is safe here */
        else
            LOG("phone: cannot save a message: %s", strerror(errno));
        LOG("phone: a message arrived");
        changed(PHEV_SMS);
        return;
    }
    int n = fields(l, f, 8);
    if (!strcmp(f[0], "sim") && n >= 7) {
        int s = atoi(f[1]) == 1;
        ph_sim_t *m = &PHN.sim[s];
        m->radio = atoi(f[2]);
        m->sim = atoi(f[3]);
        m->reg = atoi(f[4]);
        m->level = atoi(f[5]);
        m->dbm = atoi(f[6]);
        str_copy(m->oper, sizeof m->oper, n > 7 ? f[7] : "");
        if (PHN.sim[PHN.use].sim != PHSIM_READY && m->sim == PHSIM_READY)
            PHN.use = s;
        changed(PHEV_STATE);
    } else if (!strcmp(f[0], "data") && n >= 4) {
        if (atoi(f[1]) == PHN.use) {
            PHN.data = CLAMP(atoi(f[2]), 0, 3);
            str_copy(PHN.data_kind, sizeof PHN.data_kind, f[3]);
            str_copy(PHN.data_apn, sizeof PHN.data_apn, n > 4 ? f[4] : "");
            str_copy(PHN.data_why, sizeof PHN.data_why, n > 5 ? f[5] : "");
            changed(PHEV_STATE);
        }
    } else if (!strcmp(f[0], "calls") && n >= 2) {
        want_calls = CLAMP(atoi(f[1]), 0, 8);
        nfresh = 0;
        if (!want_calls)
            calls_done();
    } else if (!strcmp(f[0], "call") && n >= 5 && want_calls > 0) {
        ph_call_t *c = &fresh[nfresh++];
        memset(c, 0, sizeof *c);
        c->slot = atoi(f[1]) == 1;
        c->idx = atoi(f[2]);
        c->state = atoi(f[3]);
        c->incoming = atoi(f[4]);
        str_copy(c->num, sizeof c->num, n > 5 ? f[5] : "");
        if (nfresh == want_calls) {
            want_calls = 0;
            calls_done();
        }
    } else if (!strcmp(f[0], "sound") && n >= 4) {
        PHN.mute = atoi(f[1]);
        PHN.route = atoi(f[2]);
        PHN.headset = atoi(f[3]);
        changed(PHEV_STATE);
    } else if (!strcmp(f[0], "sent") && n >= 3) {
        int ref = atoi(f[1]), ok = atoi(f[2]);
        for (int i = nmsgs - 1; i >= 0; i--)
            if (msgs[i].ref == ref && msgs[i].state == MSG_SENDING) {
                msgs[i].state = ok ? MSG_SENT : MSG_FAILED;
                msgs_save();
                if (!ok)
                    set_note("%s", n > 3 && f[3][0] ? f[3] : "The message was not sent");
                changed(PHEV_STATE);
                break;
            }
    } else if (!strcmp(f[0], "fail") && n >= 2) {
        const char *w = why_ended(atoi(f[1]));
        if (w)
            set_note("%s", w);
    } else if (!strcmp(f[0], "ussd") && n >= 3) {
        unesc(f[2]);
        str_copy(phone_ussd_text, sizeof phone_ussd_text, f[2]);
        changed(PHEV_USSD);
    } else if (!strcmp(f[0], "note") && n >= 2)
        set_note("%s", f[1]);
}

void phone_dispatch(void)
{
    if (fd < 0)
        return;
    for (;;) {
        ssize_t r = recv(fd, inbuf + inlen, sizeof inbuf - 1 - inlen, 0);
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            return;
        if (r <= 0) {
            lost();
            return;
        }
        inlen += (size_t)r;
        inbuf[inlen] = 0;
        char *l = inbuf, *e;
        while ((e = strchr(l, '\n'))) {
            *e = 0;
            line(l);
            l = e + 1;
        }
        inlen -= (size_t)(l - inbuf);
        memmove(inbuf, l, inlen);
        if (inlen >= sizeof inbuf - 1)
            inlen = 0;
    }
}

void phone_tick(void)
{
    if (!is_phone)
        return;
    if (fd < 0 && now_ms() >= retry_at) {
        retry_at = now_ms() + 2000;
        try_connect();
    }
    if (msgs_dirty)
        msgs_save();
    if (dw.set && fd >= 0 && dw.slot != PHN.use)
        data_tell();
}

/* ---------------- calls ---------------- */

static void clean_number(const char *in, char *o, size_t n)
{
    size_t k = 0;
    for (; *in && k + 1 < n; in++)
        if (isdigit((unsigned char)*in) || *in == '*' || *in == '#' || *in == ',' || *in == ';' || (*in == '+' && !k))
            o[k++] = *in;
    o[k] = 0;
}

void phone_dial(const char *num)
{
    char n[64];
    clean_number(num, n, sizeof n);
    if (!n[0])
        return;
    if (fd < 0) {
        set_note("The phone service is not running");
        return;
    }
    size_t l = strlen(n);
    if ((n[0] == '*' || n[0] == '#') && n[l - 1] == '#') { /* a code for the network: *123# */
        cmd("ussd\t%d\t%s", PHN.use, n);
        set_note("Code sent to the network\xE2\x80\xA6");
        return;
    }
    LOG("phone: dialing");
    cmd("dial\t%d\t%s", PHN.use, n);
}

const ph_call_t *phone_ringing(void)
{
    for (int i = 0; i < PHN.ncalls; i++)
        if (PHN.call[i].state == PH_INCOMING || PHN.call[i].state == PH_WAITING)
            return &PHN.call[i];
    return NULL;
}

const ph_call_t *phone_front(void)
{
    const ph_call_t *r = phone_ringing();
    for (int i = 0; i < PHN.ncalls && !r; i++)
        if (PHN.call[i].state != PH_HOLDING)
            r = &PHN.call[i];
    return r ? r : PHN.ncalls ? &PHN.call[0] : NULL;
}

void phone_answer(void)
{
    const ph_call_t *c = phone_ringing();
    phone_ring_stop();
    if (c)
        cmd("%s\t%d", c->state == PH_WAITING ? "swap" : "answer", c->slot);
}

void phone_hangup(void)
{
    const ph_call_t *c = phone_front();
    phone_ring_stop();
    if (!c)
        return;
    if (c->state == PH_INCOMING || c->state == PH_WAITING) {
        for (int i = 0; i < 8; i++)
            if (trk[i].t0 && trk[i].slot == c->slot && trk[i].idx == c->idx)
                trk[i].began = -1;
        cmd("reject\t%d", c->slot);
    } else
        cmd("hangup\t%d\t%d", c->slot, c->idx);
}

void phone_hangup_call(const ph_call_t *c)
{
    cmd("hangup\t%d\t%d", c->slot, c->idx);
}

void phone_hold(void)
{
    const ph_call_t *c = phone_front();
    if (c)
        cmd("swap\t%d", c->slot);
}

void phone_merge(void)
{
    const ph_call_t *c = phone_front();
    if (c)
        cmd("merge\t%d", c->slot);
}

void phone_dtmf(char d)
{
    const ph_call_t *c = phone_front();
    if (c)
        cmd("dtmf\t%d\t%c", c->slot, d);
}

void phone_mute(int on)
{
    cmd("mute\t%d", on);
}

void phone_route(int r)
{
    cmd("route\t%d", r);
}

void phone_call_volume(int v)
{
    cmd("vol\t%d", v);
}

void phone_radio(int on)
{
    dw.radio_off = !on;
    cmd("radio\t%d", on);
}

void phone_screen_state(int on)
{
    screen_on = on;
    cmd("screen\t%d", on);
}

void phone_pin(const char *pin)
{
    cmd("pin\t%d\t%s", PHN.use, pin);
}

static void send_msg(ph_msg_t *m)
{
    static char e[9000];
    size_t k = 0;
    for (const char *s = m->text; *s && k + 3 < sizeof e; s++) {
        char c = *s == '\n' ? 'n' : *s == '\t' ? 't' : *s == '\\' ? '\\' : 0;
        if (c) {
            e[k++] = '\\';
            e[k++] = c;
        } else
            e[k++] = *s;
    }
    e[k] = 0;
    cmd("sms\t%d\t%d\t%s\t%s", m->ref, m->slot, m->num, e);
}

int phone_send(const char *num, const char *text)
{
    char n[64];
    clean_number(num, n, sizeof n);
    if (!n[0] || !*text) {
        set_note("This is not a phone number");
        return -1;
    }
    ph_msg_t *m = msg_push((int64_t)time(NULL), 1, fd >= 0 ? MSG_SENDING : MSG_FAILED, PHN.use, n, text);
    m->ref = next_ref++;
    msg_append(m); /* as "not sent" until the network took it */
    if (fd >= 0)
        send_msg(m);
    else
        set_note("The phone service is not running");
    changed(PHEV_STATE);
    return 0;
}

int phone_resend(int i)
{
    if (i < 0 || i >= nmsgs || msgs[i].state != MSG_FAILED || fd < 0)
        return -1;
    msgs[i].state = MSG_SENDING;
    msgs[i].ref = next_ref++;
    send_msg(&msgs[i]);
    changed(PHEV_STATE);
    return 0;
}

/* ---------------- the ring tone ----------------
 * A soft marimba tune made here, played on the sound chip's second channel: it
 * mixes with whatever the player has open. 48 kHz and whole blocks, as the
 * chip wants it. */

static pthread_t ring_th;
static int ring_on;
static volatile int ring_stop_;
static int ring_kind, ring_vol, ring_vib;

static void buzz(int ms_)
{
    int v = open("/sys/class/timed_output/vibrator/enable", O_WRONLY | O_CLOEXEC);
    char b[16];
    int n = snprintf(b, sizeof b, "%d", ms_);
    if (v >= 0) {
        if (write(v, b, (size_t)n) < 0) {
        }
        close(v);
    }
}

void phone_buzz(int ms_)
{
    buzz(ms_);
}

typedef struct { float at; int note; } tune_t;
static const tune_t ring_tune[] = { { 0, 76 }, { 0.18f, 79 }, { 0.36f, 83 }, { 0.54f, 88 }, { 0.90f, 83 }, { 1.08f, 79 },
                                    { 1.44f, 74 }, { 1.62f, 78 }, { 1.80f, 81 }, { 1.98f, 86 }, { 2.34f, 81 }, { 2.52f, 78 } };
static const tune_t msg_tune[] = { { 0, 83 }, { 0.12f, 88 } };

/* the whole tune as samples; *n = how many */
static int16_t *tune_make(int kind, int vol, size_t *n)
{
    const tune_t *t = kind == TONE_RING ? ring_tune : msg_tune;
    size_t c = kind == TONE_RING ? ARRAY_LEN(ring_tune) : ARRAY_LEN(msg_tune);
    float len = kind == TONE_RING ? 4.0f : 0.9f;
    *n = (size_t)(len * 48000);
    float *f = xcalloc(*n, sizeof *f);
    for (size_t k = 0; k < c; k++) {
        double hz = 440.0 * pow(2, (t[k].note - 69) / 12.0), w = 2 * M_PI * hz / 48000;
        size_t s0 = (size_t)(t[k].at * 48000);
        for (size_t i = 0; s0 + i < *n && i < 48000; i++) {
            double x = (double)i / 48000, env = exp(-x * 7) * MIN(x / 0.004, 1.0);
            f[s0 + i] += (float)(env * (sin(w * (double)i) + 0.35 * exp(-x * 12) * sin(w * 4 * (double)i)));
        }
    }
    int16_t *o = xmalloc(*n * 2 * sizeof *o);
    double g = 11000.0 * vol * vol / 10000;
    for (size_t i = 0; i < *n; i++)
        o[2 * i] = o[2 * i + 1] = (int16_t)CLAMP(f[i] * g, -32000.0, 32000.0);
    free(f);
    return o;
}

static void *ring_main(void *arg)
{
    (void)arg;
    size_t n, at = 0;
    int16_t *w = tune_make(ring_kind, ring_vol, &n);
    snd_pcm_t *p = NULL;
    const char *dev = getenv("TM_RING_DEV");
    snd_pcm_uframes_t period = 2048;
    int e = ring_vol > 0 ? snd_pcm_open(&p, dev ? dev : "hw:0,0,1", SND_PCM_STREAM_PLAYBACK, 0) : -ENODEV;
    if (e == 0) {
        snd_pcm_hw_params_t *hw;
        unsigned rate = 48000;
        snd_pcm_uframes_t buf = 8192;
        snd_pcm_hw_params_alloca(&hw);
        snd_pcm_hw_params_any(p, hw);
        if ((e = snd_pcm_hw_params_set_access(p, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
            (e = snd_pcm_hw_params_set_format(p, hw, SND_PCM_FORMAT_S16_LE)) < 0 ||
            (e = snd_pcm_hw_params_set_channels(p, hw, 2)) < 0 ||
            (e = snd_pcm_hw_params_set_rate_near(p, hw, &rate, NULL)) < 0 ||
            (e = snd_pcm_hw_params_set_period_size_near(p, hw, &period, NULL)) < 0 ||
            (e = snd_pcm_hw_params_set_buffer_size_near(p, hw, &buf)) < 0 || (e = snd_pcm_hw_params(p, hw)) < 0) {
            snd_pcm_close(p);
            p = NULL;
        }
    }
    if (ring_vol > 0 && !p)
        LOG("phone: no sound for the ring tone: %s", snd_strerror(e));
    int16_t *blk = xcalloc(period * 2, sizeof *blk);
    int64_t t0 = now_ms(), vib = 0;
    size_t total = ring_kind == TONE_RING ? SIZE_MAX : n + 9000;
    while (!ring_stop_ && at < total) {
        int64_t now = now_ms();
        if (ring_vib && now >= vib) {
            buzz(ring_kind == TONE_RING ? 900 : 180);
            vib = ring_kind == TONE_RING ? now + 2000 : INT64_MAX;
        }
        if (!p) {
            if (ring_kind != TONE_RING)
                break;
            usleep(50000);
            continue;
        }
        for (size_t i = 0; i < period; i++) {
            size_t k = ring_kind == TONE_RING ? (at + i) % n : at + i;
            blk[2 * i] = k < n ? w[2 * k] : 0;
            blk[2 * i + 1] = k < n ? w[2 * k + 1] : 0;
        }
        at += period;
        snd_pcm_sframes_t r = snd_pcm_writei(p, blk, period);
        if (r < 0 && snd_pcm_recover(p, (int)r, 1) < 0)
            break;
        if (now - t0 > 120000)
            break;
    }
    if (p) {
        snd_pcm_drop(p);
        snd_pcm_close(p);
    }
    if (ring_kind == TONE_RING)
        buzz(0);
    free(blk);
    free(w);
    return NULL;
}

void phone_ring_stop(void)
{
    if (!ring_on)
        return;
    ring_stop_ = 1;
    pthread_join(ring_th, NULL);
    ring_on = 0;
}

void phone_ring(int kind, int vol, int vibrate)
{
    phone_ring_stop();
    ring_kind = kind;
    ring_vol = vol;
    ring_vib = vibrate;
    ring_stop_ = 0;
    ring_on = pthread_create(&ring_th, NULL, ring_main, NULL) == 0;
}

/* ---------------- test ---------------- */

void phone_demo(void)
{
    int64_t now = time(NULL);
    log_push(now - 90000, LOG_IN, 0, 312, "9876500003");
    log_push(now - 88000, LOG_OUT, 0, 45, "02225550123");
    log_push(now - 5400, LOG_OUT, 0, 184, "9876500001");
    log_push(now - 3000, LOG_IN, 0, 62, "+919876500002");
    log_push(now - 900, LOG_MISSED, 0, 0, "9876500003");
    msg_push(now - 200000, 0, MSG_READ, 0, "AD-BSNLIN", "Your data pack is active. Balance: dial *123#");
    msg_push(now - 90000, 1, MSG_SENT, 0, "+919876500002", "Thanks, see you on Sunday");
    msg_push(now - 4000, 0, MSG_READ, 0, "9876500001", "Hi! Are you coming to the station today?");
    msg_push(now - 3900, 1, MSG_SENT, 0, "9876500001", "Yes, I take the 6:15 train");
    msg_push(now - 3880, 1, MSG_SENT, 0, "9876500001", "Platform 4");
    msg_push(now - 600, 0, MSG_NEW, 0, "+919876500001", "Great. I will bring the tickets, wait for me at the main gate near the clock.");
    msg_push(now - 300, 0, MSG_NEW, 0, "9876500003", "Call me when you are free");
    changed(PHEV_SMS);
}

int phone_selftest(const char *d)
{
    int bad = 0, n;
#define OK(c) do { if (!(c)) { bad++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
    phone_init(d, 1);
    OK(save_ok && phone_same("+919876543210", "09876543210") && phone_same("98765 43210", "+91 98765-43210"));
    OK(!phone_same("9876543210", "9876543211") && phone_same("AD-BSNL", "ad-bsnl") && !phone_same("AD-BSNL", "9876543210"));
    phone_contact_add("Zoe", "1111111111");
    phone_contact_add("amit\tx", "+912222222222");
    phone_contact_add("Zoe", "01111111111");
    OK(phone_contacts(&n)[0].name[0] == 'a' && n == 2);
    OK(!strcmp(phone_name("2222222222"), "amit\tx") && !strcmp(phone_name("3333333333"), "3333333333"));
    msg_append(msg_push(1000, 0, MSG_NEW, 0, "+912222222222", "one\ntwo\\n\tthree"));
    msg_append(msg_push(2000, 1, MSG_SENT, 0, "2222222222", "answer"));
    msg_append(msg_push(3000, 0, MSG_NEW, 1, "AD-BSNL", "offer"));
    OK(phone_threads(&n)[0].last == 2 && n == 2 && phone_threads(&n)[1].count == 2 && phone_unread() == 2);
    OK(phone_thread_read("02222222222") && phone_unread() == 1);
    msgs_save();
    char l[200];
    snprintf(l, sizeof l, "calls\t1");
    line(l);
    snprintf(l, sizeof l, "call\t0\t1\t4\t1\t+912222222222");
    line(l);
    OK(phone_ringing() && PHN.ncalls == 1);
    snprintf(l, sizeof l, "calls\t0");
    line(l);
    OK(!phone_front() && phone_missed() == 1 && phone_log(0)->kind == LOG_MISSED);
    /* everything again from the files */
    nmsgs = nlog = ncontacts = threads_ok = 0;
    load_file("messages.tsv", 0);
    load_file("calls.tsv", 1);
    load_file("contacts.tsv", 2);
    contacts_index();
    OK(nmsgs == 3 && !strcmp(msgs[0].text, "one\ntwo\\n\tthree") && msgs[0].state == MSG_READ && msgs[2].slot == 1);
    OK(nlog == 1 && ncontacts == 2 && !strcmp(phone_name("2222222222"), "amit\tx"));
    phone_thread_delete("2222222222");
    OK(nmsgs == 1 && !strcmp(msgs[0].text, "offer"));
    printf("phone selftest: %s\n", bad ? "FAILED" : "passed");
    return bad != 0;
#undef OK
}
