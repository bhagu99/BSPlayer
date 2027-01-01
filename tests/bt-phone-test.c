/* The player's side of a phone's Bluetooth (src/player/bt_phone.c) against a made-up helper: bt-phone-test */
#include "../src/player/bt_phone.c"

bt_state_t BT;
ph_state_t PHN;
static char did[600];
static int nlog_;
static ph_log_t log1 = { .kind = LOG_OUT, .num = "12345" };
static ph_call_t ringing_;
#define DID(...) snprintf(did + strlen(did), sizeof did - strlen(did), __VA_ARGS__)
void phone_dial(const char *n) { DID("dial %s;", n); }
void phone_answer(void) { DID("answer;"); }
void phone_hangup(void) { DID("hangup;"); }
void phone_hangup_call(const ph_call_t *c) { DID("end %d;", c->idx); }
void phone_hold(void) { DID("hold;"); }
void phone_merge(void) { DID("merge;"); }
void phone_dtmf(char c) { DID("dtmf %c;", c); }
void phone_route(int r) { PHN.route = r; DID("route %d;", r); }
void phone_ring_stop(void) {}
const ph_call_t *phone_ringing(void) { return ringing_.num[0] ? &ringing_ : NULL; }
const ph_log_t *phone_log(int i) { return i == 0 && nlog_ ? &log1 : NULL; }
int phone_log_count(void) { return nlog_; }

static int lfd, c = -1, bad;
static char got[4000];
static void check(const char *name, int ok)
{
    printf("bluetooth of a phone: %s: %s\n", name, ok ? "ok" : "FAILED");
    if (!ok)
        printf("  got \"%s\" did \"%s\" message \"%s\"\n", got, did, message);
    bad += !ok;
}
static const char *said(void) /* what the player told the helper since the last time */
{
    ssize_t n = recv(c, got, sizeof got - 1, MSG_DONTWAIT);
    got[n > 0 ? n : 0] = 0;
    return got;
}
static unsigned tell(const char *s)
{
    did[0] = 0;
    if (send(c, s, strlen(s), 0) < 0)
        bad++;
    bt_dispatch();
    return bt_take_events();
}

int main(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path + 1, "bspbt", 5);
    lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(lfd, (void *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 6)) || listen(lfd, 2))
        return perror("socket"), 1;
    setenv("BSP_BT", "1", 1);
    bt_set_powered(1); /* before the service is there: said when it comes */
    check("starts", bt_init("Player") == 0 && bt_fd() >= 0);
    c = accept(lfd, NULL, NULL);
    check("name and switch, never off in between", !strcmp(said(), "name\tPlayer\npower\t1\n"));
    bt_connect("00:11:22:33:44:55"); /* not known yet */
    check("waits for the device", !*said());
    tell("state\t1\t0\t0\tPlayer\ndev\t00:11:22:33:44:55\t1\t0\t2360324\t0\tHead");
    check("half a line waits", BT.powered && !BT.ndev);
    unsigned e = tell("phones\n");
    check("a device, connected by itself", (e & BTEV_DEVICES) && BT.ndev == 1 && !strcmp(BT.dev[0].name, "Headphones") && BT.dev[0].audio_sink &&
                                               !strcmp(said(), "connect\t00:11:22:33:44:55\n"));
    e = tell("dev\t00:11:22:33:44:55\t1\t3\t2360324\t0\tHeadphones\n");
    check("music and calls", (e & BTEV_SINK_CHANGED) && BT.dev[0].connected && BT.headset);
    e = tell("dev\t00:11:22:33:44:55\t1\t2\t2360324\t0\tHeadphones\n");
    check("calls only: no output", (e & BTEV_SINK_CHANGED) && !BT.dev[0].audio_sink && BT.headset);

    tell("dev\tAA:AA:AA:AA:AA:AA\t0\t0\t2360340\t-50\tSpeaker\n");
    bt_activate("AA:AA:AA:AA:AA:AA");
    check("pairs", !strcmp(said(), "pair\tAA:AA:AA:AA:AA:AA\n"));
    e = tell("pair\t1\tAA:AA:AA:AA:AA:AA\t123456\tSpeaker\n");
    check("asks", (e & BTEV_PROMPT) && BT.prompt.kind == BT_PROMPT_CONFIRM && !strcmp(BT.prompt.code, "123456"));
    bt_prompt_answer(1);
    check("answers", !strcmp(said(), "answer\t1\tAA:AA:AA:AA:AA:AA\n") && !BT.prompt.kind);
    tell("dev\tAA:AA:AA:AA:AA:AA\t1\t4\t2360340\t-50\tSpeaker\n");
    e = tell("dev\tAA:AA:AA:AA:AA:AA\t1\t0\t2360340\t-50\tSpeaker\n");
    check("says that it failed", (e & BTEV_MESSAGE) && !strcmp(bt_take_message(), "Could not connect to Speaker"));
    bt_remove("AA:AA:AA:AA:AA:AA");
    tell("gone\tAA:AA:AA:AA:AA:AA\n");
    check("forgets", !strcmp(said(), "forget\tAA:AA:AA:AA:AA:AA\n") && BT.ndev == 1);

    tell("dev\tBB:BB:BB:BB:BB:BB\t0\t0\t5898764\t-50\tHandy\n");
    bt_activate("BB:BB:BB:BB:BB:BB");
    check("another phone is no headset", !*said() && strstr(bt_take_message(), "Handy is a phone"));
    tell("gone\tBB:BB:BB:BB:BB:BB\n");

    bt_now(&(bt_now_t){ 1, 10, 200, "A\tsong", "Singer", "Album" });
    check("title", !strcmp(said(), "track\t1\t10000\t200000\tA song\tSinger\tAlbum\n"));
    bt_now(&(bt_now_t){ 1, 10.2, 200, "A\tsong", "Singer", "Album" });
    check("not again", !*said());
    bt_now(&(bt_now_t){ 1, 90, 200, "A\tsong", "Singer", "Album" });
    check("moved", !strncmp(said(), "track\t1\t90000", 13));
    e = tell("key\tplay\n");
    check("play while it plays", !(e & BTEV_KEY));
    e = tell("key\tpause\n");
    check("pause", (e & BTEV_KEY) && BT.nkeys == 1 && BT.keys[0] == KEY_PLAYPAUSE);
    BT.nkeys = 0;
    e = tell("key\tnext\nkey\tnext\nkey\tpause\n");
    check("next twice, all of it stays", (e & BTEV_KEY) && BT.nkeys == 2 && BT.keys[0] == KEY_NEXTSONG && BT.keys[1] == KEY_NEXTSONG);
    BT.nkeys = 0;
    tell("key\tplay\nkey\tpause\n");
    check("play and pause at once", BT.nkeys == 0);

    PHN.sim[0] = (ph_sim_t){ .radio = 1, .reg = 1, .level = 3, .oper = "Net" };
    bt_call_state(80);
    check("network", !strcmp(said(), "phone\t1\t0\t3\t4\tNet\n"));
    PHN.ncalls = 1;
    PHN.call[0] = ringing_ = (ph_call_t){ .state = PH_INCOMING, .incoming = 1, .num = "+49123" };
    bt_call_state(80);
    check("rings", !strcmp(said(), "calls\t1\t0\t0\t4\t+49123\ncall\t1\t1\t4\t+49123\n"));
    tell("hf\tkey\t\n");
    check("its button answers", !strcmp(did, "answer;"));
    PHN.call[0].state = PH_ACTIVE, ringing_.num[0] = 0;
    bt_call_state(80);
    check("talks", !strcmp(said(), "calls\t1\t1\t0\t6\t\ncall\t1\t1\t0\t+49123\n"));
    tell("sco\t1\t00:11:22:33:44:55\n");
    check("sound of the call there", !strcmp(did, "route 3;") && BT.call_sound);
    tell("hf\tdtmf\t5\nhf\tvolume\t15\nhf\tkey\t\n");
    check("its keys in a call; its loudness is its own", !strcmp(did, "dtmf 5;hangup;"));
    did[0] = 0;
    PHN.route = PH_EARPIECE;
    bt_call_sound(1);
    check("back to the headset, which has the sound still", !strcmp(did, "route 3;") && !strcmp(said(), "sco\t1\n"));

    /* a second call */
    PHN.ncalls = 2;
    PHN.call[0] = (ph_call_t){ .state = PH_ACTIVE, .idx = 1, .num = "1" };
    PHN.call[1] = (ph_call_t){ .state = PH_HOLDING, .idx = 2, .num = "2" };
    tell("hf\tchld\t0\n");
    check("ends the one on hold", !strcmp(did, "end 2;"));
    tell("hf\tchld\t1\n");
    check("ends this one", !strcmp(did, "end 1;"));
    bt_call_state(80);
    check("waits until it is gone", !strcmp(did, "end 1;"));
    PHN.ncalls = 1, PHN.call[0] = PHN.call[1];
    did[0] = 0;
    bt_call_state(80), bt_call_state(80);
    check("then takes the other one, once", !strcmp(did, "hold;"));
    PHN.ncalls = 2;
    PHN.call[0] = (ph_call_t){ .state = PH_ACTIVE, .idx = 1, .num = "1" };
    PHN.call[1] = ringing_ = (ph_call_t){ .state = PH_WAITING, .idx = 2, .incoming = 1, .num = "2" };
    tell("hf\tchld\t0\n");
    check("refuses the one that waits", !strcmp(did, "hangup;"));
    tell("hf\tchld\t1\n");
    PHN.ncalls = 1, PHN.call[0] = PHN.call[1];
    bt_call_state(80);
    check("ends this one and answers", !strcmp(did, "end 1;answer;"));
    PHN.call[0].state = PH_ACTIVE, PHN.route = PH_EARPIECE, did[0] = 0;
    bt_call_state(80), bt_call_state(80);
    check("the headset has the sound of that one too", !strcmp(did, "route 3;"));
    ringing_.num[0] = 0;
    said();
    PHN.ncalls = 0;
    tell("sco\t0\t\n");
    check("sound back", !strcmp(did, "route 0;"));
    bt_call_state(80);
    check("call over", !strcmp(said(), "calls\t0\t0\t0\t6\t\n"));
    nlog_ = 1;
    tell("hf\tredial\t\n");
    check("dials again", !strcmp(did, "dial 12345;"));
    tell("hf\tdial\t>1;\nhf\tdial\t5551234;\nhf\tdial\t;\n");
    check("dials from its keys", !strcmp(did, "dial 12345;dial 5551234;"));

    tell("dev\tCC:CC:CC:CC:CC:CC\t1\t3\t2360324\t0\tCar\n");
    PHN.route = PH_BLUETOOTH, did[0] = 0;
    tell("state\t0\t0\t0\tPlayer\n");
    check("off: the call goes on at the phone", !strcmp(did, "route 0;") && !BT.headset);
    tell("state\t1\t0\t0\tPlayer\n");
    bt_connect("DD:DD:DD:DD:DD:DD");
    tell("dev\tDD:DD:DD:DD:DD:DD\t1\t1\t2360340\t0\tBox\n");
    tell("dev\tDD:DD:DD:DD:DD:DD\t1\t0\t2360340\t0\tBox\n");
    check("was connected already: not again", !*said());
    PHN.route = PH_BLUETOOTH, did[0] = 0;

    close(c);
    bt_dispatch();
    check("service gone", !strcmp(did, "route 0;") && bt_fd() < 0 && !BT.available && !BT.ndev && !BT.headset);
    retry_at = 0;
    bt_tick();
    c = accept(lfd, NULL, NULL);
    check("service back", bt_fd() >= 0 && !strcmp(said(), "name\tPlayer\npower\t1\n"));
    tell("state\t1\t0\t0\tPlayer\n");
    PHN.there = 1;
    bt_call_state(80);
    check("does not say yet that there is no call", !strstr(said(), "calls"));
    there_at -= 4000;
    bt_call_state(80);
    check("no call, said once", !strcmp(said(), "calls\t0\t0\t0\t6\t\n") && (bt_call_state(80), !*said()));
    return bad != 0;
}
