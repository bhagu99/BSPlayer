/* phone.h - calls, text messages and contacts on a phone.
 *
 * The modem is the job of a program of its own (bsp-phone, see
 * br2-external/board/gti9082/src); this module keeps its state, the message
 * store, the call log and the contacts, and rings. Everything runs on the
 * user interface's thread, except the ring tone. */
#ifndef TM_PHONE_H
#define TM_PHONE_H

#include <stddef.h>
#include <stdint.h>

enum { PH_ACTIVE, PH_HOLDING, PH_DIALING, PH_ALERTING, PH_INCOMING, PH_WAITING };
enum { PH_EARPIECE = 0, PH_HEADSET = 1, PH_BLUETOOTH = 3, PH_SPEAKER = 4 };
enum { PHSIM_NONE, PHSIM_READY, PHSIM_PIN, PHSIM_PUK, PHSIM_STARTING };

typedef struct {
    int radio;   /* -1 = no modem, 0 = off, 1 = on */
    int sim;     /* PHSIM_ */
    int reg;     /* 1 home network, 2 searching, 3 refused, 5 roaming */
    int level, dbm;
    char oper[48];
} ph_sim_t;

typedef struct {
    int slot, idx, state, incoming;
    char num[64];
    int64_t since; /* talking since (now_ms), 0 = not yet */
} ph_call_t;

typedef struct {
    int there;     /* the phone service answers */
    ph_sim_t sim[2];
    ph_call_t call[8];
    int ncalls;
    int mute, route, headset;
    int data;          /* mobile data: 0 off, 1 waits, 2 connecting, 3 connected */
    char data_kind[8]; /* "3G", "H+", ... */
    char data_apn[64], data_why[96];
    int use;       /* the SIM for new calls and messages */
    unsigned gen;  /* changes when anything shown changed */
} ph_state_t;
extern ph_state_t PHN;

/* text messages, oldest first */
enum { MSG_READ, MSG_NEW, MSG_SENDING, MSG_SENT, MSG_FAILED };
typedef struct {
    int64_t t;     /* seconds */
    int out, state, slot, ref;
    char *num, *text;
} ph_msg_t;
/* a conversation: the messages with one number, newest first in the list */
typedef struct {
    int last;      /* index into the messages */
    int unread, count;
} ph_thread_t;
/* the call log, newest first when read with ph_log() */
enum { LOG_IN, LOG_OUT, LOG_MISSED };
typedef struct {
    int64_t t;
    int kind, slot, secs;
    char num[64];
} ph_log_t;
typedef struct {
    char *name, *num;
    int star;
} ph_contact_t;

enum { PHEV_CALLS = 1, PHEV_SMS = 2, PHEV_NOTE = 4, PHEV_STATE = 8, PHEV_USSD = 16 };

void phone_init(const char *data_dir, int there); /* there = this board is a phone */
int phone_fd(void);
void phone_dispatch(void);
void phone_tick(void); /* about once a second */
unsigned phone_take_events(void);
const char *phone_take_note(void);
extern char phone_ussd_text[1024];

void phone_dial(const char *num);
void phone_answer(void);
void phone_hangup(void);  /* the call in front; a call that rings is refused */
void phone_hangup_call(const ph_call_t *c); /* this one, also when it is on hold */
void phone_hold(void);
void phone_merge(void);
void phone_dtmf(char c);
void phone_mute(int on);
void phone_route(int r);
void phone_call_volume(int v); /* 0..5 */
void phone_radio(int on);
void phone_screen_state(int on); /* off: the modem reports only what matters */
/* mobile data, for the SIM in use; apn = "NAME USER PASSWORD", "" = from Android's list. Said again to a
 * phone service that is started later, like the radio's switch. */
void phone_data(int on, int roaming, const char *apn);
void phone_pin(const char *pin);
const ph_call_t *phone_front(void);   /* the call to show, NULL = none */
const ph_call_t *phone_ringing(void); /* somebody calls */

int phone_send(const char *num, const char *text); /* 0 or -1 */
int phone_resend(int msg);
const ph_msg_t *phone_msgs(int *n);
const ph_thread_t *phone_threads(int *n);
int phone_thread_read(const char *num); /* marks a conversation as read; 1 = something was new */
void phone_thread_delete(const char *num);
int phone_unread(void);
int phone_same(const char *a, const char *b); /* the same number, with or without the country code */

const ph_log_t *phone_log(int i); /* 0 = the newest; NULL past the end */
int phone_log_count(void);
int phone_missed(void);           /* missed calls not looked at yet */
void phone_log_seen(void);

const ph_contact_t *phone_contacts(int *n); /* by name */
const char *phone_name(const char *num);    /* the contact's name, or the number */
int phone_contact_add(const char *name, const char *num);
void phone_contact_star(int i);
void phone_contact_delete(int i);

/* the ring tone and short tones; vol 0..100 */
enum { TONE_RING, TONE_MESSAGE };
void phone_ring(int kind, int vol, int vibrate);
void phone_ring_stop(void);
void phone_buzz(int ms); /* the vibrator */

void phone_demo(void); /* made-up calls and messages, for the pictures of the tests */
int phone_selftest(const char *dir); /* the stores, without a modem */

#endif
