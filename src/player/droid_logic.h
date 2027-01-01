/* droid_logic.h - the Android layout: the finger, the gestures, going back,
 * what the buttons do, and the phone's events. A part of main.c, which
 * includes it once. The screens themselves are in droid_ui.h. */

enum { DM_NONE, DM_PRESS, DM_SCROLL, DM_STRIP, DM_SLIDER, DM_SHADE, DM_SWIPED, DM_KEY, DM_PAN };

static int backs[8], nbacks; /* the views to go back to */

static void mouse_down(void);
static void mouse_up(void);
static void pointer_moved(int touch);
static void phone_screen(int on);
static int phone_input(const in_event_t *e);
static int phone_keys_tick(int timeout);

static void droid_anim_set(int kind)
{
    if (!no_display)
        G.dr.anim = kind;
    G.dirty |= DIRTY_FULL;
}

static void droid_unfocus(void)
{
    G.dr.field = FD_NONE;
    for (int k = 0; k < SEARCH_KINDS; k++)
        G.search_focus[k] = 0;
    G.osk_want = 0;
}

static void droid_type(int f)
{
    G.dr.field = f;
    if (f == FD_MAP && G.view == V_MAP && G.dr.map_sheet != MS_FOUND) {
        G.dr.map_sheet = MS_FOUND;
        *droid_scroll() = 0;
    }
    G.osk_want = 1;
    G.osk_page = 0;
    G.osk_shift = (f == FD_DRAFT && !G.dr.text[f][0]) || f == FD_NAME;
    G.dirty |= DIRTY_FULL;
}

static void droid_top(void) /* the open page from its beginning */
{
    *droid_scroll() = 0;
    G.dr.fling = 0;
}

/* the view becomes the newest of the recent apps */
static void droid_recent(int v)
{
    droid_t *d = &G.dr;
    if (v == V_HOME)
        return;
    int i = 0;
    while (i < d->nrecent && d->recent[i] != v)
        i++;
    if (i == d->nrecent) {
        if (d->nrecent < 4)
            d->nrecent++;
        else
            i--;
    }
    uint32_t *sh = d->recent[i] == v ? d->shot[i] : NULL;
    if (!sh) { /* the picture that falls out at the end is used again or freed */
        free(d->shot[i]);
        d->shot[i] = NULL;
    }
    for (; i > 0; i--) {
        d->recent[i] = d->recent[i - 1];
        d->shot[i] = d->shot[i - 1];
    }
    d->recent[0] = v;
    d->shot[0] = sh;
}

static void droid_seen(void) /* what the user looks at now is not new any more */
{
    if (G.view == V_PHONE && !G.dr.tab && !G.dr.sheet)
        phone_log_seen();
    if (G.view == V_MESSAGES && G.dr.thread[0] && !G.dr.lock)
        phone_thread_read(G.dr.thread);
}

static void droid_close_layers(void)
{
    droid_unfocus();
    G.dr.drawer = G.dr.shade = G.dr.recents = G.dr.lock = 0;
    G.dr.text[FD_APPS][0] = 0;
    G.dr.fling = 0;
}

static void droid_show(int v, int anim)
{
    if (view_hidden(v))
        return;
    droid_close_layers();
    set_view(v);
    G.osk_want = 0;
    droid_recent(v);
    droid_seen();
    droid_anim_set(anim);
}

static void droid_push(int v);
#include "droid_map_logic.h"
#include "droid_apps_logic.h"

/* from the launcher, the shade or a notification: the app from its first page */
static void droid_launch(int v)
{
    nbacks = 0;
    switch (v) {
    case V_SETTINGS: G.dr.set_page = SP_HOME; break;
    case V_NOW: G.dr.mu_lyrics = 0; break;
    case V_LIBRARY:
        G.dr.mu_page = MU_HOME;
        G.dr.mu_album[0] = G.dr.mu_artist[0] = G.dr.text[FD_SONGS][0] = 0;
        G.dr.strip[0].x = G.dr.strip[1].x = 0;
        break;
    case V_PHONE:
        G.dr.sheet = 0;
        if (phone_missed())
            G.dr.tab = 0;
        break;
    case V_MESSAGES:
        G.dr.thread[0] = 0;
        G.dr.newmsg = 0;
        break;
    case V_PHOTOS: photo_close(); break;
    }
    droid_show(v, DA_OPEN);
}

/* from inside an app: Back returns to it */
static void droid_push(int v)
{
    if (G.view != V_HOME && G.view != v) {
        if (nbacks == (int)ARRAY_LEN(backs))
            memmove(backs, backs + 1, sizeof backs - sizeof *backs), nbacks--;
        backs[nbacks++] = G.view;
    }
    droid_show(v, DA_OPEN);
}

static void droid_home(void)
{
    if (G.dialog) {
        dialog_cancel();
        droid_unfocus();
    }
    if (PHN.ncalls && !G.dr.call_small) {
        phone_ring_stop();
        if (phone_ringing())
            return; /* somebody waits for an answer: only the sound stops */
        G.dr.call_small = 1;
    }
    int layers = G.dr.lock || G.dr.drawer || G.dr.shade || G.dr.recents;
    int was = G.view;
    if (!layers && was == V_HOME)
        return;
    droid_close_layers();
    nbacks = 0;
    set_view(V_HOME);
    droid_anim_set(DA_CLOSE);
}

static void droid_back(void)
{
    droid_t *d = &G.dr;
    if (G.dialog) {
        if (G.dialog == DLG_RESUME)
            G.dialog = DLG_NONE;
        else
            dialog_cancel();
        droid_unfocus();
    } else if (PHN.ncalls && !d->call_small) {
        if (phone_ringing())
            phone_ring_stop();
        else if (d->call_keys)
            d->call_keys = 0;
        else
            d->call_small = 1;
    } else if (d->lock) {
        return;
    } else if (osk_visible()) {
        droid_unfocus();
    } else if (d->shade) {
        d->shade = 0;
        droid_anim_set(DA_SHADE_UP);
    } else if (d->recents) {
        d->recents = 0;
        droid_anim_set(DA_CLOSE);
    } else if (d->drawer) {
        d->drawer = 0;
        d->text[FD_APPS][0] = 0;
        droid_unfocus();
        droid_anim_set(DA_DOWN);
    } else if (G.view == V_MESSAGES && (d->newmsg || (d->thread[0] && !nbacks))) {
        d->newmsg = 0;
        d->thread[0] = 0;
        droid_unfocus();
        droid_anim_set(DA_CLOSE);
    } else if (G.view == V_PHONE && d->sheet && !nbacks) {
        d->sheet = 0;
        droid_anim_set(DA_CLOSE);
    } else if (G.view == V_SETTINGS && d->set_page) {
        d->set_page = SP_HOME;
        droid_anim_set(DA_CLOSE);
    } else if (G.view == V_NOW && d->mu_lyrics) {
        d->mu_lyrics = 0;
        droid_anim_set(DA_CLOSE);
    } else if (G.view == V_LIBRARY && (d->mu_album[0] || d->mu_page != MU_HOME)) {
        if (d->mu_album[0])
            d->mu_album[0] = 0;
        else
            d->mu_page = MU_HOME;
        droid_anim_set(DA_CLOSE);
    } else if (G.view == V_MAP && map_back()) {
        droid_anim_set(DA_NONE);
    } else if (G.view == V_PHOTOS && d->ph_path[0]) {
        photo_close();
        droid_anim_set(DA_CLOSE);
    } else if (G.view == V_FOLDERS && G.cwd) {
        folder_up();
        droid_top();
        droid_anim_set(DA_CLOSE);
    } else if (nbacks) {
        if (G.view == V_PHONE)
            d->sheet = 0;
        if (G.view == V_MESSAGES)
            d->thread[0] = 0;
        droid_show(backs[--nbacks], DA_CLOSE);
    } else {
        droid_home();
    }
    G.dirty |= DIRTY_FULL;
}

static void droid_recents(void)
{
    if (G.dr.lock || G.dialog || (PHN.ncalls && !G.dr.call_small))
        return;
    droid_unfocus();
    G.dr.shade = G.dr.drawer = 0;
    G.dr.recents = !G.dr.recents;
    droid_anim_set(G.dr.recents ? DA_OPEN : DA_CLOSE);
}

static void droid_sheet(const char *num)
{
    str_copy(G.dr.sheet_num, sizeof G.dr.sheet_num, num);
    G.dr.sheet = 1;
    droid_top();
    droid_push(V_PHONE);
}

static void droid_thread(const char *num, int type)
{
    char n[64];
    str_copy(n, sizeof n, num);
    if (strcmp(n, G.dr.thread))
        G.dr.text[FD_DRAFT][0] = 0;
    str_copy(G.dr.thread, sizeof G.dr.thread, n);
    G.dr.newmsg = 0;
    droid_push(V_MESSAGES);
    droid_top();
    if (type)
        droid_type(FD_DRAFT);
}

static void droid_screen_off(void)
{
    G.dialog = DLG_NONE;
    if (!G.phone)
        return;
    droid_close_layers();
    if (droid_on())
        G.dr.lock = 1;
    G.dirty |= DIRTY_FULL;
    phone_screen(0);
}

static void droid_airplane(void)
{
    if (!PHN.there)
        toast("The phone service is not ready");
    else
    {
        G.set.airplane = PHN.sim[0].radio != 0;
        phone_radio(!G.set.airplane);
        mark_settings();
    }
}

static void droid_opt(int o)
{
    switch (o) {
    case OPT_VIBRATE: G.set.vibrate = !G.set.vibrate; break;
    case OPT_SCREENOFF: {
        static const int t[] = { 15, 30, 60, 120, 300, 600, 0 };
        int k = 0;
        while (k < (int)ARRAY_LEN(t) && t[k] != G.set.screen_off)
            k++;
        G.set.screen_off = t[(k + 1) % (int)ARRAY_LEN(t)];
        break;
    }
    case OPT_LIGHT:
        G.set.light = !G.set.light;
        ui_invalidate_art();
        break;
    case OPT_AIRPLANE: droid_airplane(); return;
    case OPT_MUTE: toggle_mute(); return;
    case OPT_LOCK: droid_screen_off(); return;
    case OPT_WIFI: wifi_switch(G.wifi_off); return;
    case OPT_DATA: case OPT_ROAM:
        if (o == OPT_DATA)
            G.set.data_on = !G.set.data_on;
        else
            G.set.data_roam = !G.set.data_roam;
        phone_data(G.set.data_on, G.set.data_roam, G.set.apn);
        G.dirty |= DIRTY_FULL;
        break;
    case OPT_APN:
        str_copy(G.dr.text[FD_APN], sizeof G.dr.text[0], G.set.apn);
        open_dialog(DLG_APN, NULL);
        droid_type(FD_APN);
        return;
    case OPT_ANDROID: open_dialog(DLG_ANDROID, NULL); return;
    case OPT_UPDATE:
        if (G.sysup_state == SU_READY)
            open_dialog(DLG_REBOOT, NULL);
        else
            sysup_start(G.sysup_state == SU_NEW);
        return;
    }
    mark_settings();
}

static void droid_tile(int t)
{
    switch (t) {
    case QT_NET: droid_launch(V_NETWORK); break;
    case QT_BT:
        if (G.bt_ok && BT.available)
            bt_switch();
        else
            droid_launch(V_BT);
        break;
    case QT_SOUND: toggle_mute(); break;
    case QT_AIR: droid_airplane(); break;
    case QT_LIGHT: droid_opt(OPT_LIGHT); break;
    case QT_EQ: eq_toggle(); break;
    case QT_LOCK: droid_screen_off(); break;
    case QT_SHUFFLE: toggle_shuffle(); break;
    }
}

static void droid_dialkey(int c)
{
    char *d = G.dr.dial;
    size_t l = strlen(d);
    if (c == 8) {
        if (l)
            d[l - 1] = 0;
    } else {
        if (l + 1 < sizeof G.dr.dial)
            d[l] = (char)c, d[l + 1] = 0;
        if (PHN.ncalls && !G.dr.call_small)
            phone_dtmf((char)c);
    }
}

static void droid_sim_pin(void)
{
    if (PHN.sim[PHN.use].sim == PHSIM_PIN) {
        G.dr.text[FD_PIN][0] = 0;
        open_dialog(DLG_PIN, NULL);
        droid_type(FD_PIN);
    } else if (G.view != V_SETTINGS || G.dr.set_page != SP_PHONE) {
        G.dr.set_page = SP_PHONE;
        droid_push(V_SETTINGS);
    }
}

static void droid_pick(int i)
{
    int n;
    const ph_contact_t *c = phone_contacts(&n);
    char num[64];
    if (i >= n || (i < 0 && G.view != V_MESSAGES))
        return;
    str_copy(num, sizeof num, i < 0 ? G.dr.text[FD_TO] : c[i].num);
    if (G.view == V_MESSAGES)
        droid_thread(num, 1);
    else
        droid_sheet(num);
}

/* a song of the Music app: the songs of its page become the queue. i = index into libv, -1 = from the first */
static void droid_music_play(int i)
{
    const int *v;
    int n = droid_music_list(&v), start = 0;
    if (!n)
        return;
    queue_clear();
    for (int k = 0; k < n; k++) {
        const track_t *t = G.libv[v[k]];
        if (v[k] == i)
            start = k;
        queue_push(t->path, t->title, t->artist, t->duration);
    }
    start_queue(i < 0 && G.set.shuffle ? rand() % n : start);
}

static void droid_music_page(int p)
{
    droid_unfocus();
    G.dr.mu_album[0] = 0;
    G.dr.mu_page = p;
    set_view(V_LIBRARY);
    droid_recent(V_LIBRARY);
}

/* the songs of album a, without opening it */
static void droid_music_album_play(int a, int shuffle)
{
    char keep[sizeof G.dr.mu_album];
    const char *nm = droid_music_album(a);
    if (!nm)
        return;
    str_copy(keep, sizeof keep, G.dr.mu_album);
    str_copy(G.dr.mu_album, sizeof G.dr.mu_album, nm);
    if (G.set.shuffle != shuffle)
        toggle_shuffle();
    droid_music_play(-1);
    str_copy(G.dr.mu_album, sizeof G.dr.mu_album, keep);
}

static void droid_row(int i)
{
    if (G.view == V_LIBRARY) {
        droid_unfocus();
        droid_music_play(i);
        return;
    }
    G.lists[G.view].sel = i;
    for (int k = 0; k < SEARCH_KINDS; k++)
        G.search_focus[k] = 0;
    int dir = G.view == V_FOLDERS && i >= 0 && i < G.fen && (G.fe[i].kind == FE_DIR || G.fe[i].kind == FE_VOLUME);
    activate();
    G.osk_want = G.dialog == DLG_WIFI_PASS;
    if (dir) {
        droid_top();
        droid_anim_set(DA_OPEN);
    }
}

static void droid_setrow(int kind)
{
    if (kind >= 1000) {
        select_output(kind - 1000);
        return;
    }
    for (int k = 0; k < set_count(); k++)
        if (set_kind(k) == kind) {
            G.lists[V_SETTINGS].sel = G.nouts + k;
            activate();
            return;
        }
}

/* a tap; the finger is up again */
static void droid_action(hit_t h)
{
    droid_t *d = &G.dr;
    int a = h.arg, n;
    G.dirty |= DIRTY_FULL;
    switch (h.action) {
    case A_NONE: return;
    case A_VIEW:
        if ((a == V_LIBRARY || a == V_QUEUE || a == V_PLAYLISTS) && (G.view == V_LIBRARY || G.view == V_QUEUE || G.view == V_PLAYLISTS)) {
            set_view(a); /* tabs of one app */
            droid_recent(a);
        } else
            droid_push(a);
        return;
    case A_D_BACK: droid_back(); return;
    case A_D_HOME: droid_home(); return;
    case A_D_DRAWER:
        d->drawer = 1;
        d->text[FD_APPS][0] = 0;
        droid_top();
        droid_anim_set(DA_UP);
        if (a)
            droid_type(FD_APPS);
        return;
    case A_D_APP: droid_launch(a); return;
    case A_D_TILE: droid_tile(a); return;
    case A_D_CLEAR:
        d->notif_from = time(NULL) + 1;
        phone_log_seen();
        return;
    case A_D_POWER:
        d->shade = 0;
        open_dialog(DLG_POWER, NULL);
        return;
    case A_D_UNLOCK:
        d->lock = 0;
        droid_seen();
        droid_anim_set(DA_UP);
        return;
    case A_D_RECENT:
        if (a >= 0 && a < d->nrecent) {
            nbacks = 0;
            droid_show(d->recent[a], DA_OPEN);
        }
        return;
    case A_D_RECENTS_CLEAR:
        for (int i = 0; i < d->nrecent; i++) {
            free(d->shot[i]);
            d->shot[i] = NULL;
        }
        d->nrecent = 0;
        droid_home();
        return;
    case A_D_SETPAGE:
        d->set_page = a;
        droid_top();
        droid_anim_set(DA_OPEN);
        return;
    case A_D_SETROW: droid_setrow(a); return;
    case A_D_OPT: droid_opt(a); return;
    case A_D_VOLUME: /* the icon under the bar */
        if (!PHN.ncalls)
            toggle_mute();
        d->vol_until = now_ms() + 1600;
        return;
    case A_D_FIELD: droid_type(a); return;
    case A_D_FIELD_CLEAR:
        d->text[a][0] = 0;
        droid_top();
        return;
    case A_D_TAB:
        d->tab = a;
        droid_unfocus();
        droid_seen();
        return;
    case A_D_ROW: droid_row(a); return;
    case A_D_GRID: {
        volume_t v;
        if (nth_volume(a, &v)) {
            folder_open(v.mnt, NULL);
            droid_push(V_FOLDERS);
            droid_top();
        }
        return;
    }
    case A_D_KEY: droid_dialkey(a); return;
    case A_D_DIAL:
        if (a) {
            phone_dial(d->sheet_num);
        } else if (d->dial[0]) {
            phone_dial(d->dial);
            d->dial[0] = 0;
        } else { /* nothing typed: the last number called, to see first */
            const ph_log_t *l;
            for (int i = 0; (l = phone_log(i)); i++)
                if (l->kind == LOG_OUT) {
                    str_copy(d->dial, sizeof d->dial, l->num);
                    break;
                }
        }
        return;
    case A_D_NUMBER: {
        const ph_log_t *l = a < 0 ? NULL : phone_log(a);
        phone_dial(l ? l->num : d->thread);
        return;
    }
    case A_D_LOG: {
        const ph_log_t *l = phone_log(a);
        if (l)
            droid_sheet(l->num);
        return;
    }
    case A_D_CONTACT: {
        const ph_contact_t *c = phone_contacts(&n);
        if (a < n)
            droid_sheet(c[a].num);
        return;
    }
    case A_D_SHEET: droid_sheet(d->thread); return;
    case A_D_STAR: phone_contact_star(a); return;
    case A_D_MESSAGE: droid_thread(d->sheet_num, 1); return;
    case A_D_ADDNUM:
        d->text[FD_NAME][0] = 0;
        open_dialog(DLG_CONTACT_ADD, d->sheet && G.view == V_PHONE ? d->sheet_num : d->dial);
        droid_type(FD_NAME);
        return;
    case A_D_THREAD: {
        const ph_thread_t *t = phone_threads(&n);
        const ph_msg_t *m = phone_msgs(&n);
        if (G.view != V_MESSAGES)
            nbacks = 0;
        droid_thread(m[t[a].last].num, 0);
        return;
    }
    case A_D_NEWMSG:
        d->newmsg = 1;
        d->text[FD_TO][0] = 0;
        droid_top();
        droid_anim_set(DA_OPEN);
        droid_type(FD_TO);
        return;
    case A_D_SEND:
        if (d->text[FD_DRAFT][0] && phone_send(d->thread, d->text[FD_DRAFT]) == 0) {
            d->text[FD_DRAFT][0] = 0;
            droid_top();
        }
        return;
    case A_D_RESEND: phone_resend(a); return;
    case A_D_PICK: droid_pick(a); return;
    case A_D_SIM:
        if (a == 9) {
            droid_sim_pin();
        } else {
            PHN.use = a;
            PHN.gen++;
        }
        return;
    case A_D_DIALOG:
        open_dialog(a, a == DLG_CONTACT_DELETE ? d->sheet_num : a == DLG_THREAD_DELETE ? d->thread : NULL);
        return;
    case A_D_SAVEQ: playlist_save_queue(); return;
    case A_D_MUSIC: droid_music_page(a); return;
    case A_D_MUSEARCH:
        droid_music_page(MU_SONGS);
        droid_top();
        droid_type(FD_SONGS);
        return;
    case A_D_MUALBUM: {
        const char *nm = droid_music_album(a);
        if (!nm)
            return;
        str_copy(d->mu_album, sizeof d->mu_album, nm);
        droid_unfocus();
        droid_top();
        droid_anim_set(DA_OPEN);
        return;
    }
    case A_D_MUPLAY: case A_D_MUSHUFFLE: droid_music_album_play(a, h.action == A_D_MUSHUFFLE); return;
    case A_D_MUARTIST: {
        const char *nm = droid_music_artist(a);
        str_copy(d->mu_artist, sizeof d->mu_artist, nm ? nm : "");
        droid_top();
        return;
    }
    case A_D_MUHEART: fav_toggle(G.as.path, G.as.title[0] ? G.as.title : path_basename(G.as.path), G.as.artist, (int)G.as.dur); return;
    case A_D_MULYRICS:
        d->mu_lyrics = !d->mu_lyrics;
        droid_top();
        return;
    case A_D_CAM: camera_button(a, G.mouse_x, G.mouse_y); return;
    case A_D_PHOTO:
        photo_open(a);
        d->ph_bars = 1;
        droid_anim_set(DA_OPEN);
        return;
    case A_D_PHOTOV: photo_tap(G.mouse_x, G.mouse_y); return;
    case A_D_PHBTN: open_dialog(DLG_PHOTO_DELETE, d->ph_path); return;
    case A_D_MAP:
        if (second_tap(G.mouse_x, G.mouse_y)) {
            surface_t *s = gfx_surface();
            if (s)
                map_zoom(1, G.mouse_x - s->w / 2, G.mouse_y - s->h / 2, ui_map_square());
        }
        return;
    case A_D_MAPBTN: map_button(a); return;
    case A_D_MAPROW: map_row(a); return;
    case A_D_MAPGO: map_go(a); return;
    case A_D_CALLBTN:
        switch (a) {
        case 0:
            d->call_keys = !d->call_keys;
            d->dial[0] = 0;
            break;
        case 1: phone_mute(!PHN.mute); break;
        case 2: { /* with a Bluetooth headset: headset, speaker, phone, round and round */
            int ear = PHN.headset ? PH_HEADSET : PH_EARPIECE;
            if (!BT.headset) {
                phone_route(PHN.route == PH_SPEAKER ? ear : PH_SPEAKER);
            } else if (PHN.route == PH_BLUETOOTH) {
                phone_route(PH_SPEAKER);
                bt_call_sound(0);
            } else if (PHN.route == PH_SPEAKER)
                phone_route(ear);
            else
                bt_call_sound(1); /* the route follows when the headset has it */
            break;
        }
        case 3: phone_hold(); break;
        case 4: phone_merge(); break;
        }
        return;
    case A_D_ANSWER:
        phone_ring_stop();
        phone_answer();
        return;
    case A_D_HANGUP:
        phone_ring_stop();
        phone_hangup();
        return;
    case A_D_CALLVIEW:
        droid_close_layers();
        d->call_small = 0;
        return;
    case A_DLG_YES: case A_DLG_NO: case A_DLG_CLOSE: /* the dialog's field goes with it */
        break;
    }
    int want = G.osk_want, dlg = G.dialog;
    mouse_down(); /* the actions all layouts share */
    mouse_up();
    G.osk_want = h.action == A_SEARCH_BOX || h.action == A_WIFI_SHOW ? 1 : want;
    if (h.action == A_SEARCH || (dlg && !G.dialog)) {
        if (!search_kind(G.view) || G.dialog != DLG_WIFI_PASS)
            G.osk_want = 0;
        G.dr.field = FD_NONE;
    }
}

/* does a finger that stays down mean something there? Elsewhere it stays a tap, however long it takes */
static int droid_holds(const hit_t *h)
{
    int v = G.view;
    return h->action == A_D_KEY || h->action == A_D_MAP || (h->action == A_D_THREAD && v == V_MESSAGES) ||
           (h->action == A_D_ROW && (v == V_QUEUE || v == V_PLAYLISTS || v == V_LIBRARY || v == V_FOLDERS || v == V_YTMUSIC || v == V_YOUTUBE));
}

/* a finger that stays down */
static void droid_hold(void)
{
    hit_t h = G.dr.press;
    int n, i = h.arg;
    G.dr.mode = DM_SWIPED; /* the tap is used up */
    G.dr.pressed = 0;
    G.dirty |= DIRTY_FULL;
    if (h.action == A_D_KEY) {
        size_t l = strlen(G.dr.dial);
        if (i == '0' && l && !(PHN.ncalls && !G.dr.call_small))
            G.dr.dial[l - 1] = '+';
        else if (i == 8)
            G.dr.dial[0] = 0;
        return;
    }
    if (h.action == A_D_THREAD && G.view == V_MESSAGES) {
        const ph_thread_t *t = phone_threads(&n);
        const ph_msg_t *m = phone_msgs(&n);
        open_dialog(DLG_THREAD_DELETE, m[t[i].last].num);
        return;
    }
    if (h.action == A_D_MAP) {
        map_hold(G.mouse_x, G.mouse_y);
        return;
    }
    if (h.action != A_D_ROW)
        return;
    G.lists[G.view].sel = i;
    if (G.view == V_QUEUE || G.view == V_PLAYLISTS)
        delete_selected();
    else if (G.view == V_LIBRARY || G.view == V_FOLDERS || G.view == V_YTMUSIC || G.view == V_YOUTUBE)
        add_selected();
}

/* ---------------- the finger ---------------- */

static int is_slider(int a)
{
    return a == A_SEEKBAR || a == A_VOLBAR || a == A_EQ_BAND || a == A_D_BRIGHT || a == A_D_RINGVOL || a == A_D_VOLUME;
}

static void droid_slide(void)
{
    hit_t *h = &G.dr.press;
    int v = (int)(hit_frac(h) * 100 + 0.5f);
    if (h->action == A_D_BRIGHT) {
        G.set.brightness = GFX_BRIGHT_MIN + v * (100 - GFX_BRIGHT_MIN) / 100;
        gfx_set_brightness(G.set.brightness);
        mark_settings();
    } else if (h->action == A_D_RINGVOL) {
        G.set.ring_vol = v;
        mark_settings();
    } else if (h->action == A_D_VOLUME) {
        v = CLAMP((G.dr.vol_y1 - G.mouse_y) * 100 / MAX(G.dr.vol_y1 - G.dr.vol_y0, 1), 0, 100);
        if (!PHN.ncalls)
            set_volume(v);
        else if (G.dr.call_vol != (v + 10) / 20)
            phone_call_volume(G.dr.call_vol = (v + 10) / 20);
        G.dr.vol_until = now_ms() + 1600;
    } else if (G.drag)
        pointer_moved(G.touch_mode);
    G.dirty |= DIRTY_FULL;
}

static void droid_slider_start(void)
{
    G.dr.mode = DM_SLIDER;
    if (G.dr.press.action != A_D_BRIGHT && G.dr.press.action != A_D_RINGVOL && G.dr.press.action != A_D_VOLUME) {
        int want = G.osk_want;
        mouse_down();
        G.osk_want = want;
    }
    droid_slide();
}

static int droid_call_up(void)
{
    return PHN.ncalls && !G.dr.call_small;
}

/* 1 = the Android layout takes this press */
static int droid_begin(void)
{
    droid_t *d = &G.dr;
    if (!droid_on() || G.vp.active)
        return 0;
    surface_t *s = gfx_surface();
    int64_t now = now_ms();
    d->down = 1;
    d->moved = 0;
    d->focus = 0;
    d->x0 = G.mouse_x;
    d->y0 = d->ly = G.mouse_y;
    d->t0 = d->lt = now;
    d->vy = 0;
    d->s0 = *droid_scroll();
    d->mode = DM_PRESS;
    d->pressed = 0;
    d->press.action = A_NONE;
    if (d->hfling && G.mouse_y >= d->strip[d->hk].y0 && G.mouse_y < d->strip[d->hk].y1) {
        d->hfling = 0;
        d->mode = DM_SWIPED;
        d->moved = 1;
        return 1;
    }
    d->hfling = 0;
    if (d->fling) { /* a moving page stops under the finger; that is not a tap */
        d->fling = 0;
        d->mode = DM_SCROLL;
        d->moved = 1;
        return 1;
    }
    const hit_t *h = ui_hit_test(G.mouse_x, G.mouse_y);
    if (!h)
        return 1;
    d->press = *h;
    if (h->action == A_OSK) { /* keys type when the finger comes down */
        d->mode = DM_KEY;
        mouse_down();
        return 1;
    }
    if (h->action == A_D_KEY) {
        droid_dialkey(h->arg);
        d->pressed = 1;
        G.dirty |= DIRTY_FULL;
        return 1;
    }
    int edge = s && (G.mouse_y < droid_dp(20) || G.mouse_y > s->h - droid_dp(20));
    if (h->action == A_D_VOLUME ? !h->arg : is_slider(h->action) && !d->smax && !edge) {
        droid_slider_start();
        return 1;
    }
    if (h->action) {
        d->pressed = 1;
        G.dirty |= DIRTY_FULL;
    }
    return 1;
}

static void droid_scroll_to(int v)
{
    v = CLAMP(v, 0, G.dr.smax);
    if (*droid_scroll() != v) {
        *droid_scroll() = v;
        G.dirty |= DIRTY_FULL;
    }
}

static void droid_move(void)
{
    droid_t *d = &G.dr;
    surface_t *s = gfx_surface();
    int dx = G.mouse_x - d->x0, dy = G.mouse_y - d->y0, far = droid_dp(10), h = s ? s->h : 800, w = s ? s->w : 480;
    int64_t now = now_ms();
    if (now > d->lt) {
        float v = (float)(G.mouse_y - d->ly) / (float)(now - d->lt);
        d->vy = d->vy * 0.4f + v * 0.6f;
        d->ly = G.mouse_y;
        d->lt = now;
    }
    if (d->mode == DM_SLIDER) {
        droid_slide();
        return;
    }
    if (d->mode == DM_STRIP) {
        if (now > d->hfling_t) {
            d->vx = d->vx * 0.4f + (float)(G.mouse_x - d->lx) / (float)(now - d->hfling_t) * 0.6f;
            d->lx = G.mouse_x;
            d->hfling_t = now;
        }
        d->strip[d->hk].x = CLAMP(d->hs0 - dx, 0, d->strip[d->hk].max);
        G.dirty |= DIRTY_FULL;
        return;
    }
    if (d->mode == DM_PAN) {
        apps_drag();
        return;
    }
    if (d->mode == DM_SCROLL) {
        droid_scroll_to(d->s0 + (d->supside ? dy : -dy));
        return;
    }
    if (d->mode == DM_SHADE) {
        droid_shade_drag(d->shade ? h + MIN(dy, 0) : G.mouse_y, 0);
        return;
    }
    if (d->mode != DM_PRESS || (abs(dx) < far && abs(dy) < far))
        return;
    /* the finger moves: what for? */
    d->moved = 1;
    d->mode = DM_SWIPED;
    if (d->pressed)
        G.dirty |= DIRTY_FULL;
    d->pressed = 0;
    int vert = abs(dy) > abs(dx), free_ = !G.dialog && !droid_call_up();
    if (d->press.action == A_D_VOLUME ? vert : is_slider(d->press.action) && !vert) {
        droid_slider_start();
        return;
    }
    if (!free_)
        return;
    if (!vert && (d->x0 < droid_dp(16) || d->x0 > w - droid_dp(16)) && !d->lock) { /* from the edge: back */
        droid_back();
        return;
    }
    if (d->y0 > droid_dp(28) && d->y0 < h - droid_dp(24) && apps_drag_begin())
        return;
    if (!vert) { /* rows that go off the side */
        for (int k = 0; k < 2 && !d->shade && !d->lock && !d->recents && !d->drawer; k++)
            if (d->y0 >= d->strip[k].y0 && d->y0 < d->strip[k].y1 && d->strip[k].max > 0) {
                d->mode = DM_STRIP;
                d->hk = k;
                d->hs0 = d->strip[k].x;
                d->x0 = d->lx = G.mouse_x;
                d->vx = 0;
                d->hfling_t = now;
            }
        return;
    }
    if (d->lock) {
        if (dy < 0) {
            d->lock = 0;
            droid_seen();
            droid_anim_set(DA_UP);
        }
        return;
    }
    if (d->y0 > h - droid_dp(24) && dy < 0) { /* from the lower edge: home, or the recent apps */
        d->mode = DM_NONE;
        return;
    }
    if (dy > 0 && !d->shade && !d->recents && !osk_visible() &&
        (d->y0 < droid_dp(34) || (G.view == V_HOME && !d->drawer))) {
        d->mode = DM_SHADE;
        droid_shade_drag(G.mouse_y, 1);
        return;
    }
    if (d->shade) {
        if (dy < 0) {
            d->mode = DM_SHADE;
            droid_shade_drag(h + dy, 1);
        }
        return;
    }
    if (G.view == V_HOME && !d->drawer && !d->recents) {
        if (dy < 0) {
            d->drawer = 1;
            d->text[FD_APPS][0] = 0;
            droid_top();
            droid_anim_set(DA_UP);
        }
        return;
    }
    if (d->drawer && dy > 0 && !*droid_scroll()) {
        d->drawer = 0;
        droid_unfocus();
        droid_anim_set(DA_DOWN);
        return;
    }
    if (d->smax > 0) {
        d->mode = DM_SCROLL;
        d->x0 = G.mouse_x; /* without a jump of the 10 dp it took to decide */
        d->y0 = G.mouse_y;
    }
}

static void droid_end(void)
{
    droid_t *d = &G.dr;
    surface_t *s = gfx_surface();
    int h = s ? s->h : 800, dy = G.mouse_y - d->y0;
    int64_t now = now_ms();
    if (now - d->lt > 80)
        d->vy = 0; /* the finger had stopped */
    int mode = d->mode;
    d->down = 0;
    d->mode = DM_NONE;
    if (d->pressed)
        G.dirty |= DIRTY_FULL;
    d->pressed = 0;
    switch (mode) {
    case DM_KEY: mouse_up(); break;
    case DM_SLIDER:
        mouse_up();
        if (d->press.action == A_D_RINGVOL)
            phone_ring(TONE_MESSAGE, G.set.ring_vol, 0); /* how loud that is */
        G.dirty |= DIRTY_FULL;
        break;
    case DM_STRIP:
        if (fabsf(d->vx) > 0.15f && now - d->hfling_t < 80) {
            d->hfling = CLAMP(-d->vx, -4.0f, 4.0f);
            d->hfling_t = now;
        }
        break;
    case DM_SCROLL:
        if (fabsf(d->vy) > 0.15f && d->smax > 0) {
            d->fling = CLAMP(d->vy * (d->supside ? 1.0f : -1.0f), -4.0f, 4.0f);
            d->fling_t = now;
        }
        break;
    case DM_PAN: apps_drag_end(now - d->t0); break;
    case DM_SHADE: {
        int from = d->shade ? h + MIN(dy, 0) : G.mouse_y;
        int open = d->vy > 0.25f ? 1 : d->vy < -0.25f ? 0 : d->shade ? from > h * 2 / 3 : from > h / 3;
        int to = open ? h : 0;
        int64_t t0 = now;
        for (float t = 0; t < 1;) { /* the rest of the way */
            t = MIN((float)(now_ms() - t0) / 140.0f, 1.0f);
            droid_shade_drag(from + (int)((float)(to - from) * (1 - (1 - t) * (1 - t))), 0);
            usleep(2000);
        }
        d->shade = open;
        G.dirty |= DIRTY_FULL;
        break;
    }
    case DM_NONE: /* a swipe from the lower edge */
        if (dy < -droid_dp(36)) {
            if (now - d->lt > 180)
                droid_recents();
            else
                droid_home();
        }
        break;
    case DM_PRESS:
        if (d->press.action == A_D_KEY)
            break; /* was typed when the finger came down */
        if (is_slider(d->press.action) && !(d->press.action == A_D_VOLUME && d->press.arg)) {
            droid_slider_start();
            mouse_up();
            break;
        }
        droid_action(d->press);
        break;
    }
}

/* the finger that rests, and pages that still move; returns how long to wait */
static int droid_tick(int timeout)
{
    droid_t *d = &G.dr;
    int64_t now = now_ms();
    if (d->down && d->mode == DM_PRESS && d->pressed && droid_holds(&d->press)) {
        int64_t left = d->t0 + 480 - now;
        if (left <= 0)
            droid_hold();
        else
            timeout = MIN(timeout, (int)left + 1);
    }
    if (d->fling) {
        int ms = (int)MIN(now - d->fling_t, 60);
        d->fling_t = now;
        int old = *droid_scroll();
        droid_scroll_to(old + (int)(d->fling * (float)ms));
        d->fling *= powf(0.9965f, (float)ms);
        if (fabsf(d->fling) < 0.06f || (*droid_scroll() == old && ms > 8))
            d->fling = 0;
        timeout = MIN(timeout, 12);
    }
    if (d->hfling) {
        int ms = (int)MIN(now - d->hfling_t, 60), *x = &d->strip[d->hk].x, old = *x;
        d->hfling_t = now;
        *x = CLAMP(old + (int)(d->hfling * (float)ms), 0, d->strip[d->hk].max);
        d->hfling *= powf(0.9955f, (float)ms);
        if (fabsf(d->hfling) < 0.06f || (*x == old && ms > 8))
            d->hfling = 0;
        G.dirty |= DIRTY_FULL;
        timeout = MIN(timeout, 12);
    }
    if (G.view == V_NOW && d->mu_lyrics && G.as.state == AS_PLAYING && !d->lock) { /* the next line, when it is sung */
        static int line;
        double next;
        audio_get_status(&G.as);
        int l = droid_lyrics_line(G.as.pos + 0.15, &next);
        if (l != line) {
            line = l;
            G.dirty |= DIRTY_FULL;
        }
        if (next > 0)
            timeout = MIN(timeout, (int)CLAMP((next - G.as.pos - 0.15) * 1000, 20, 500));
    }
    if (d->vol_until) {
        if (d->down && d->press.action == A_D_VOLUME) /* not away under the finger */
            d->vol_until = MAX(d->vol_until, now + 1600);
        if (now >= d->vol_until) {
            d->vol_until = 0;
            G.dirty |= DIRTY_FULL;
        } else
            timeout = MIN(timeout, (int)(d->vol_until - now) + 1);
    }
    return timeout;
}

/* ---------------- keys: a remote, a keyboard ----------------
 * the arrows move a frame from button to button, Enter taps it */

static void droid_focus_move(int dx, int dy)
{
    droid_t *d = &G.dr;
    int layer = G.dialog ? HIT_DIALOG : HIT_CONTENT, best = -1;
    int64_t bd = INT64_MAX;
    surface_t *s = gfx_surface();
    if (!s)
        return;
    const hit_t *c = d->focus ? ui_hit_test(d->fx, d->fy) : NULL;
    hit_t cur = c ? *c : (hit_t){ .x = s->w / 2, .y = dy < 0 ? s->h : 0 };
    int cx = cur.x + cur.w / 2, cy = cur.y + cur.h / 2;
    for (int i = 0; i < G.nhits; i++) {
        const hit_t *h = &G.hits[i];
        if (h->layer != layer || !h->action || h->w < 4 || h->h < 4 || (c && h->x == cur.x && h->y == cur.y && h->action == cur.action))
            continue;
        int hx = h->x + h->w / 2, hy = h->y + h->h / 2, ox = hx - cx, oy = hy - cy;
        if (ui_hit_test(hx, hy) != h && c)
            continue;
        if ((dx && ox * dx <= 0) || (dy && oy * dy <= 0) || (dx && abs(oy) > MAX(h->h, cur.h)))
            continue;
        int64_t q = dx ? (int64_t)ox * ox + 9LL * oy * oy : (int64_t)oy * oy + (int64_t)ox * ox / 4;
        if (q < bd)
            bd = q, best = i;
    }
    if (dy && d->smax > 0 && (best < 0 || abs(G.hits[best].y - cur.y) > s->h / 3))
        droid_scroll_to(*droid_scroll() + dy * (d->supside ? -1 : 1) * droid_dp(140));
    else if (best >= 0) {
        d->fx = G.hits[best].x + G.hits[best].w / 2;
        d->fy = G.hits[best].y + G.hits[best].h / 2;
        d->focus = 1;
    }
    G.dirty |= DIRTY_FULL;
}

static char *droid_field(size_t *n)
{
    if (!droid_on() || !G.dr.field)
        return NULL;
    *n = G.dr.field == FD_PIN ? 9 : sizeof G.dr.text[0];
    return G.dr.text[G.dr.field];
}

/* Enter on the keyboard */
static void droid_enter(void)
{
    switch (G.dr.field) {
    case FD_DRAFT: droid_action((hit_t){ .action = A_D_SEND }); break;
    case FD_NAME: case FD_PIN: case FD_APN:
        dialog_confirm();
        if (!G.dialog)
            droid_unfocus();
        break;
    case FD_TO: {
        size_t d = strspn(G.dr.text[FD_TO], "+0123456789 ");
        if (d >= 3 && !G.dr.text[FD_TO][d])
            droid_pick(-1);
        break;
    }
    case FD_MAP:
        map_search_now();
        droid_unfocus();
        break;
    default: droid_unfocus();
    }
}

/* 1 = the key was for the layout */
static int droid_key(int code, int rep)
{
    size_t n;
    if (!droid_on() || G.vp.active || G.dialog == DLG_WIFI_PASS || G.dialog == DLG_PADMAP)
        return 0;
    int sk = G.dialog ? -1 : search_kind(G.view);
    char *buf = droid_field(&n);
    if (buf && (code == KEY_ENTER || code == KEY_KPENTER)) {
        if (!rep)
            droid_enter();
        return 1;
    }
    if (buf && text_key(buf, n, code)) {
        G.dirty |= DIRTY_FULL;
        return 1;
    }
    if (sk >= 0 && G.search_focus[sk] && code != KEY_ESC && code != KEY_BACK && code != KEY_UP && code != KEY_DOWN)
        return 0;
    switch (code) {
    case KEY_UP: droid_focus_move(0, -1); return 1;
    case KEY_DOWN: droid_focus_move(0, 1); return 1;
    case KEY_LEFT: droid_focus_move(-1, 0); return 1;
    case KEY_RIGHT: droid_focus_move(1, 0); return 1;
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK: case KEY_SELECT:
        if (!rep && G.dr.focus) {
            const hit_t *h = ui_hit_test(G.dr.fx, G.dr.fy);
            if (h) {
                G.mouse_x = G.dr.fx;
                G.mouse_y = G.dr.fy;
                droid_action(*h);
            }
        }
        return 1;
    case KEY_ESC: case KEY_BACK: case KEY_BACKSPACE:
        if (!rep)
            droid_back();
        return 1;
    case KEY_HOMEPAGE: case KEY_HOME:
        if (!rep)
            droid_home();
        return 1;
    case KEY_MENU: case KEY_COMPOSE: case KEY_TAB:
        if (!rep)
            droid_recents();
        return 1;
    }
    return 0;
}

/* ---------------- the phone ---------------- */

static struct {
    int paused;      /* the music waits for the end of the call */
    int prox, pfd;   /* the sensor next to the earpiece is on; its device */
    int near_;       /* it switched the screen off */
    int64_t batt_at;
} DP = { .pfd = -1 };

/* Bluetooth's switch; a phone remembers it */
static void bt_switch(void)
{
    int on = !BT.powered;
    bt_set_powered(on);
    if (G.phone && G.set.bt_on != on) {
        G.set.bt_on = on;
        mark_settings();
    }
}

/* once a second: what plays for the headphones' display, calls for a headset */
static void bt_tell(void)
{
    if (!G.phone || !BT.powered)
        return;
    audio_get_status(&G.as);
    const char *t = G.as.title[0] ? G.as.title : path_basename(G.as.path);
    bt_now(&(bt_now_t){ .state = G.as.state == AS_PLAYING || G.as.state == AS_LOADING ? 1 : G.as.state == AS_PAUSED ? 2 : 0,
                        .pos = G.as.pos, .dur = G.as.dur, .title = t, .artist = G.as.artist, .album = G.as.album });
    bt_call_state(G.dr.batt);
}

static void droid_read_battery(void)
{
    static const char *const dir[] = { "/sys/class/power_supply/battery", "/sys/class/power_supply/axp20-battery" };
    char p[120], t[32];
    G.dr.batt = -1;
    for (size_t i = 0; i < ARRAY_LEN(dir); i++) {
        snprintf(p, sizeof p, "%s/capacity", dir[i]);
        if (read_small_file(p, t, sizeof t) <= 0)
            continue;
        G.dr.batt = CLAMP(atoi(t), 0, 100);
        snprintf(p, sizeof p, "%s/status", dir[i]);
        G.dr.charging = read_small_file(p, t, sizeof t) > 0 && (!strncmp(t, "Charging", 8) || !strncmp(t, "Full", 4));
        return;
    }
}

/* The loudspeaker gets 4 dB more than the recording has (loud.h); headphones never do. */
static void droid_speaker(void)
{
    char t[16] = "";
    int plugged = read_small_file("/sys/class/switch/h2w/state", t, sizeof t) > 0 && atoi(t) != 0;
    int out = !strcmp(G.set.output, "analog") || (str_starts_with(G.set.output, "bt:") && !find_output(G.set.output));
    audio_set_speaker_boost(G.phone && !plugged && out ? 1.585f : 1.0f);
}

/* near the ear the screen goes off: the sensor is switched on only for a call */
static void droid_prox(int on)
{
    static char dir[64];
    if (on == DP.prox)
        return;
    DP.prox = on;
    for (int i = 0; i < 16 && !dir[0]; i++) {
        char p[80], name[64] = "";
        snprintf(p, sizeof p, "/sys/class/input/event%d/device/name", i);
        if (read_small_file(p, name, sizeof name) > 0 && !strncmp(name, "proximity_sensor", 16))
            snprintf(dir, sizeof dir, "event%d", i);
    }
    if (!dir[0])
        return;
    char p[120];
    snprintf(p, sizeof p, "/sys/class/input/%s/device/enable", dir);
    int fd = open(p, O_WRONLY | O_CLOEXEC);
    if (fd < 0 || write(fd, on ? "1" : "0", 1) < 0)
        LOG("main: proximity sensor: %s", strerror(errno));
    if (fd >= 0)
        close(fd);
    snprintf(p, sizeof p, "/dev/input/%s", dir);
    if (on)
        DP.pfd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    else if (DP.pfd >= 0) {
        close(DP.pfd);
        DP.pfd = -1;
    }
    if (!on && DP.near_) {
        DP.near_ = 0;
        phone_screen(1);
    }
}

static void droid_prox_read(void)
{
    struct input_absinfo a;
    if (DP.pfd < 0 || ioctl(DP.pfd, EVIOCGABS(ABS_DISTANCE), &a) < 0)
        return;
    int near_ = a.value == 0;
    if (near_ == DP.near_)
        return;
    DP.near_ = near_;
    phone_screen(!near_);
    G.dirty |= DIRTY_FULL;
}

static void droid_calls_changed(void)
{
    static int had, rang;
    int n = PHN.ncalls, ring = phone_ringing() != NULL;
    if (n && !had) {
        G.dr.call_small = 0;
        G.dr.call_keys = 0;
        droid_unfocus();
        G.dr.shade = 0;
        G.dialog = DLG_NONE;
        if (G.vp.active)
            video_exit();
        if (G.game_full)
            game_close();
        if (G.as.state == AS_PLAYING || G.as.state == AS_LOADING) {
            DP.paused = 1;
            toggle_play();
        }
    }
    if (ring && !rang) {
        phone_screen(1);
        G.dr.call_small = 0;
        if (n == 1)
            phone_ring(TONE_RING, G.set.ring_vol, G.set.vibrate);
    }
    if (!ring && rang)
        phone_ring_stop();
    if (!n && had) {
        G.dr.call_small = G.dr.call_keys = 0;
        G.dr.dial[0] = 0;
        phone_screen(1);
        G.dr.idle = now_ms();
        if (DP.paused) {
            audio_get_status(&G.as);
            if (G.as.state == AS_PAUSED)
                toggle_play();
        }
        DP.paused = 0;
    }
    had = n;
    rang = ring;
    G.dirty |= DIRTY_FULL;
}

static void droid_phone_events(void)
{
    unsigned ev = phone_take_events();
    if (!ev)
        return;
    if (ev & (PHEV_CALLS | PHEV_SMS | PHEV_NOTE))
        standby_stay(12000); /* the tone, and a look at it */
    G.dirty |= DIRTY_FULL;
    if (ev & PHEV_CALLS) {
        bt_call_state(G.dr.batt); /* the headset rings at once */
        droid_calls_changed();
    }
    if (ev & PHEV_SMS) {
        int n;
        const ph_msg_t *m = phone_msgs(&n);
        if (n && m[n - 1].state == MSG_NEW && !m[n - 1].out) {
            int open = !PH.dark && !G.dr.lock && G.view == V_MESSAGES && phone_same(G.dr.thread, m[n - 1].num);
            if (open) {
                phone_thread_read(G.dr.thread);
            } else {
                char t[90];
                str_copy(t, sizeof t, m[n - 1].text);
                for (char *p = t; *p; p++)
                    if (*p == '\n')
                        *p = ' ';
                if (!PH.dark && !G.dr.lock)
                    toast("%s: %s", phone_name(m[n - 1].num), t);
            }
            if (!PHN.ncalls)
                phone_ring(TONE_MESSAGE, G.set.ring_vol, G.set.vibrate);
            if (PH.dark && !DP.near_) { /* the lock screen shows it */
                phone_screen(1);
                G.dr.idle = now_ms();
            }
        }
    }
    if (ev & PHEV_NOTE) {
        const char *t = phone_take_note();
        if (t && t[0])
            toast("%s", t);
    }
    if (ev & PHEV_USSD)
        open_dialog(DLG_USSD, phone_ussd_text);
}

/* every time the main loop goes round; returns how long it may wait */
/* every 5 s; the battery's own protection would switch the phone off in the middle of everything */
static void droid_battery_low(void)
{
    static int told = 100, empty;
    int b = G.dr.batt, at = b <= 5 ? 5 : b <= 15 ? 15 : 100;
    if (b < 0 || G.dr.charging) {
        told = 100;
        empty = 0;
        return;
    }
    if (at < told && !PH.dark) {
        toast("Battery at %d %% \xE2\x80\x94 connect the charger", b);
        told = at;
    }
    empty = b <= 1 ? empty + 1 : 0;
    if (empty >= 12 && !phone_front() && !powering) { /* after a call, when it fell into one */
        LOG("main: battery empty, switching off");
        standby_wake(); /* not asleep in the middle of it */
        power_action(0);
    }
}

static int droid_periodic(int timeout)
{
    static int last_min = -1;
    int64_t now = now_ms();
    static int64_t jack_at;
    if (now >= jack_at) {
        jack_at = now + 1000;
        droid_speaker();
    }
    if (now >= DP.batt_at) {
        int b = G.dr.batt, c = G.dr.charging;
        DP.batt_at = now + 5000;
        droid_read_battery();
        if (G.phone && G.appliance)
            droid_battery_low();
        if (droid_on() && (b != G.dr.batt || c != G.dr.charging))
            G.dirty |= DIRTY_FULL;
    }
    int m = (int)(time(NULL) / 60);
    if (m != last_min) { /* the clock in the status bar */
        last_min = m;
        if (droid_on())
            G.dirty |= DIRTY_FULL;
    }
    timeout = storage_tick(timeout);
    if (!G.phone)
        return droid_tick(timeout);
    timeout = apps_tick(timeout);
    phone_tick();
    droid_phone_events();
    const ph_call_t *c = phone_front();
    if (c && !PH.dark) { /* its seconds */
        G.dirty |= DIRTY_BAR;
        timeout = MIN(timeout, 500);
    }
    droid_prox(c && !phone_ringing() && PHN.route == PH_EARPIECE);
    if (DP.prox) {
        droid_prox_read();
        timeout = MIN(timeout, 250);
    }
    if (map_guiding() && app_seen(V_MAP) && GPS.at && now - GPS.at < 600000) /* guidance is looked at without touching */
        G.dr.idle = now;
    if (G.set.screen_off && !PH.dark && !c && !G.vp.active && !G.game_full && !G.dc_full && !G.dr.down) {
        int secs = app_seen(V_MAP) ? MAX(G.set.screen_off, GPS.have ? 300 : 600) : G.set.screen_off; /* the receiver needs its time */
        int64_t left = G.dr.idle + (int64_t)secs * 1000 - now;
        if (left <= 0)
            droid_screen_off();
        else
            timeout = MIN(timeout, (int)MIN(left + 1, 60000));
    }
    /* Menu and Back are lit while the screen is, but not beside a video or a game */
    static int lit = -1;
    int keys = !PH.dark && !((G.vp.active && now >= G.vp.controls_until) || G.game_full || G.dc_full);
    if (keys != lit)
        gfx_keylight(lit = keys);
    if (!PH.dark || DP.near_ || c || powering)
        standby_tick(0, 1);
    else {
        int busy = G.as.state == AS_PLAYING || G.as.state == AS_LOADING || G.sysup_state == SU_RUNNING || CAM.shooting || lib_busy();
        for (int i = 0; i < BT.ndev && !busy; i++)
            busy = BT.dev[i].connected;
        timeout = MIN(timeout, standby_tick(1, busy));
    }
    return droid_tick(timeout);
}

/* the new dialogs; 1 = it was one of them */
static int droid_confirm(int d)
{
    switch (d) {
    case DLG_THREAD_DELETE:
        phone_thread_delete(G.dialog_arg);
        G.dr.thread[0] = 0;
        return 1;
    case DLG_CONTACT_ADD: {
        const char *n = G.dr.text[FD_NAME];
        while (*n == ' ')
            n++;
        if (!*n) {
            G.dialog = d; /* stays open */
            toast("Type a name");
            return 1;
        }
        toast(phone_contact_add(n, G.dialog_arg) == 0 ? "Contact saved" : "The contact could not be saved");
        return 1;
    }
    case DLG_CONTACT_DELETE: {
        int n;
        const ph_contact_t *c = phone_contacts(&n);
        const char *nm = phone_name(G.dialog_arg);
        for (int i = 0; i < n; i++)
            if (phone_same(c[i].num, G.dialog_arg) && !strcmp(c[i].name, nm)) {
                phone_contact_delete(i);
                break;
            }
        G.dr.sheet = 0;
        return 1;
    }
    case DLG_PHOTO_DELETE: photo_delete(G.dialog_arg); return 1;
    case DLG_PIN:
        if (strlen(G.dr.text[FD_PIN]) < 4) {
            G.dialog = d;
            toast("The PIN has 4 to 8 digits");
            return 1;
        }
        phone_pin(G.dr.text[FD_PIN]);
        memset(G.dr.text[FD_PIN], 0, sizeof G.dr.text[FD_PIN]);
        return 1;
    case DLG_APN: {
        char *t = G.dr.text[FD_APN];
        str_copy(G.set.apn, sizeof G.set.apn, t + strspn(t, " "));
        phone_data(G.set.data_on, G.set.data_roam, G.set.apn);
        mark_settings();
        return 1;
    }
    case DLG_USSD: return 1;
    case DLG_ANDROID: power_action(2); return 1;
    }
    return 0;
}

/* the finger and the keys, for the tests */
static void dt_swipe(int x0, int y0, int x1, int y1, int ms)
{
    G.mouse_x = x0, G.mouse_y = y0;
    droid_begin();
    for (int i = 1; i <= 8; i++) {
        usleep((useconds_t)ms * 1000 / 8);
        G.mouse_x = x0 + (x1 - x0) * i / 8, G.mouse_y = y0 + (y1 - y0) * i / 8;
        if (G.dr.down)
            droid_move();
    }
    if (G.dr.down)
        droid_end();
    for (int i = 0; i < 400 && G.dr.fling; i++)
        droid_tick(10), usleep(5000);
    ui_render(1);
}

static int dt_tap(int action, int arg, int hold)
{
    for (int i = G.nhits - 1; i >= 0; i--) {
        hit_t h = G.hits[i];
        if (h.action != action || (arg != -99 && h.arg != arg) || h.h < 8)
            continue;
        G.mouse_x = h.x + h.w / 2, G.mouse_y = h.y + h.h / 2;
        droid_begin();
        if (hold)
            usleep(500000), droid_tick(10);
        droid_end();
        ui_render(1);
        return 1;
    }
    return 0;
}

static int droid_selftest(void)
{
    int bad = 0, w = gfx_surface()->w, h = gfx_surface()->h;
#define CK(what, c) do { int ok_ = (c); printf("android layout: %s: %s\n", what, ok_ ? "ok" : "FAILED"); bad += !ok_; } while (0)
    G.view = V_HOME;
    nbacks = 0;
    ui_render(1);
    dt_swipe(w / 2, h * 3 / 4, w / 2, h / 4, 80);
    CK("swipe up = all apps", G.dr.drawer && G.view == V_HOME);
    CK("app opens", dt_tap(A_D_APP, V_SETTINGS, 0) && G.view == V_SETTINGS && !G.dr.drawer);
    dt_swipe(w / 2, h * 3 / 4, w / 2, h / 3, 150);
    CK("page scrolls", *droid_scroll() > 0 && G.view == V_SETTINGS);
    CK("a finger that stays long is still a tap", dt_tap(A_D_SETPAGE, SP_SYSTEM, 1) && G.dr.set_page == SP_SYSTEM);
    CK("settings page", G.dr.set_page == SP_SYSTEM);
    int st = G.set.stats;
    dt_tap(A_D_SETROW, SET_STATS, 0);
    CK("switch", G.set.stats == !st);
    G.set.stats = st;
    droid_back();
    CK("back in settings", G.view == V_SETTINGS && !G.dr.set_page);
    droid_back();
    CK("back to home", G.view == V_HOME);
    dt_swipe(w / 2, 4, w / 2, h / 2, 100);
    CK("swipe down = quick settings", G.dr.shade);
    int li = G.set.light;
    dt_tap(A_D_TILE, QT_LIGHT, 0);
    CK("tile", G.set.light == !li && G.dr.shade);
    G.set.light = li;
    ui_render(1);
    G.set.brightness = 90;
    dt_tap(A_D_BRIGHT, 0, 0);
    CK("brightness slider", G.set.brightness > 50 && G.set.brightness < 70);
    G.set.brightness = 100;
    dt_swipe(w / 2, h * 3 / 4, w / 2, h / 3, 80);
    CK("quick settings close", !G.dr.shade);
    int vol = G.set.volume;
    G.set.volume = 30;
    G.dr.vol_until = now_ms() + 60000;
    ui_render(1);
    dt_swipe(w - droid_dp(42), (G.dr.vol_y0 + G.dr.vol_y1) / 2, w - droid_dp(42), G.dr.vol_y0 - droid_dp(30), 60);
    CK("volume panel, dragged up", G.set.volume == 100 && !G.set.muted);
    ui_render(1);
    dt_tap(A_D_VOLUME, 1, 0);
    CK("volume panel, icon = mute", G.set.muted);
    dt_tap(A_D_VOLUME, 1, 0);
    CK("volume panel, icon again", !G.set.muted && G.set.volume == 100);
    G.set.volume = vol;
    G.dr.vol_until = 0;
    ui_render(1);
    droid_launch(V_LIBRARY);
    ui_render(1);
    int q = G.qn;
    if (G.dr.strip[1].max > 0) {
        int y = (G.dr.strip[1].y0 + G.dr.strip[1].y1) / 2;
        dt_swipe(w * 3 / 4, y, w / 4, y, 60);
        CK("music: albums move sideways", G.dr.strip[1].x > 0 && G.view == V_LIBRARY);
        G.dr.strip[1].x = 0, G.dr.hfling = 0;
        ui_render(1);
    }
    const int *mv;
    CK("music: an album opens", dt_tap(A_D_MUALBUM, -99, 0) && G.dr.mu_album[0]);
    int mn = droid_music_list(&mv);
    *droid_scroll() = G.dr.smax; /* the last song comes out from behind the small player */
    ui_render(1);
    CK("music: a song of it plays the album", mn > 0 && dt_tap(A_D_ROW, mv[mn - 1], 0) && G.qn == mn && !strcmp(G.q[G.qn - 1].path, G.libv[mv[mn - 1]]->path) &&
                                                  cur_qi() == mn - 1);
    droid_back();
    CK("music: back to the first page", !G.dr.mu_album[0] && G.view == V_LIBRARY);
    ui_render(1);
    CK("music: songs", dt_tap(A_D_MUSIC, MU_SONGS, 0) && G.dr.mu_page == MU_SONGS);
    str_copy(G.dr.text[FD_SONGS], sizeof G.dr.text[0], "no such song");
    CK("music: search finds nothing", droid_music_list(&mv) == 0);
    str_copy(G.dr.text[FD_SONGS], sizeof G.dr.text[0], track_title(G.libv[0]));
    CK("music: search finds a song", droid_music_list(&mv) >= 1);
    G.dr.text[FD_SONGS][0] = 0;
    ui_render(1);
    q = G.qn;
    CK("hold a song = queue", dt_tap(A_D_ROW, 0, 1) && G.qn == q + 1);
    CK("tabs", dt_tap(A_VIEW, V_QUEUE, 0) && G.view == V_QUEUE && !nbacks);
    for (int k = 0; k < 200 && (G.as.state == AS_LOADING || !G.as.path[0]); k++)
        usleep(10000), handle_audio();
    int pn = G.pln;
    char song[1024];
    str_copy(song, sizeof song, G.as.path);
    ui_render(1);
    CK("music: the small player opens the large one", dt_tap(A_VIEW, V_NOW, 0) && G.view == V_NOW && nbacks == 1);
    CK("music: heart", dt_tap(A_D_MUHEART, 0, 0) && fav_has(song) && G.pln == pn + 1 && dt_tap(A_D_MUHEART, 0, 0) && !fav_has(song));
    char *fp = fav_file();
    unlink(fp);
    free(fp);
    droid_lyrics_demo("[ar:Somebody]\n[00:01.00]one\n[00:03.50][00:10.00]two\n[00:05]three\n");
    double nx;
    CK("music: lyrics follow the song", droid_lyrics_line(0, &nx) == -1 && nx == 1 && droid_lyrics_line(4, &nx) == 1 && nx == 5 && droid_lyrics_line(11, &nx) == 3 && nx < 0);
    droid_lyrics_demo("just words\nand more");
    CK("music: lyrics without times", droid_lyrics_line(4, &nx) == -2);
    droid_lyrics_demo(NULL);
    CK("music: lyrics page", dt_tap(A_D_MULYRICS, 0, 0) && G.dr.mu_lyrics && (droid_back(), !G.dr.mu_lyrics) && G.view == V_NOW);
    droid_back();
    CK("music: back from the player", G.view == V_QUEUE);
    ui_render(1);
    dt_tap(A_VIEW, V_EQ, 0);
    CK("equalizer, and back", G.view == V_EQ && nbacks == 1 && (droid_back(), G.view == V_QUEUE));
    ui_render(1);
    dt_swipe(w / 2, h - 3, w / 2, h / 2, 60);
    CK("swipe from the lower edge = home", G.view == V_HOME);
    droid_recents();
    ui_render(1);
    CK("recent apps", G.dr.recents && dt_tap(A_D_RECENT, 1, 0) && !G.dr.recents && G.view == V_EQ);
    dt_swipe(4, h / 2, w / 2, h / 2, 60);
    CK("swipe from the side = back", G.view != V_EQ);
    G.dr.lock = 1;
    ui_render(1);
    droid_back();
    CK("locked: back does nothing", G.dr.lock);
    dt_swipe(w / 2, h * 3 / 4, w / 2, h / 3, 80);
    CK("swipe up = open", !G.dr.lock);
    if (G.phone) {
        int n;
        droid_launch(V_MESSAGES);
        ui_render(1);
        CK("conversation", dt_tap(A_D_THREAD, 0, 0) && G.dr.thread[0]);
        dt_tap(A_D_FIELD, FD_DRAFT, 0);
        CK("keyboard", osk_visible() && dt_tap(A_OSK, 1 * 32 + 0, 0) && !strcmp(G.dr.text[FD_DRAFT], "Q"));
        CK("after one capital small letters", dt_tap(A_OSK, 1 * 32 + 0, 0) && !strcmp(G.dr.text[FD_DRAFT], "Qq"));
        droid_back();
        CK("back closes the keyboard first", !osk_visible() && G.dr.thread[0]);
        droid_back();
        CK("then the conversation", !G.dr.thread[0] && G.view == V_MESSAGES);
        droid_launch(V_PHONE);
        G.dr.tab = 1;
        ui_render(1);
        dt_tap(A_D_KEY, '9', 0);
        dt_tap(A_D_KEY, '0', 1);
        CK("keypad, 0 held = +", !strcmp(G.dr.dial, "9+"));
        dt_tap(A_D_KEY, 8, 0);
        CK("keypad, delete", !strcmp(G.dr.dial, "9"));
        dt_tap(A_D_ADDNUM, -99, 0);
        str_copy(G.dr.dial, sizeof G.dr.dial, "5551234");
        ui_render(1);
        phone_contacts(&n);
        int n0 = n;
        CK("new contact asks for the name", dt_tap(A_D_ADDNUM, -99, 0) && G.dialog == DLG_CONTACT_ADD && osk_visible());
        dt_tap(A_OSK, 1 * 32 + 1, 0);
        CK("contact saved", dt_tap(A_DLG_YES, 0, 0) && (phone_contacts(&n), n == n0 + 1) && !strcmp(phone_name("5551234"), "W") && !G.dialog &&
                                !osk_visible());
        const photo_t *pv;
        int pn = photos_list(&pv);
        if (pn > 3) {
            char del[600];
            droid_launch(V_PHOTOS);
            droid_top();
            ui_render(1);
            CK("a photo opens", dt_tap(A_D_PHOTO, 1, 0) && G.dr.ph_path[0] && G.dr.ph_idx == 1);
            for (int i = 0; i < 400 && !G.dr.ph_w; i++)
                ui_render(1), usleep(10000);
            dt_swipe(w * 3 / 4, h / 2, w / 4, h / 2, 100);
            CK("swipe = the next one", G.dr.ph_idx == 2 && !G.dr.ph_dx);
            dt_swipe(w / 4, h / 2, w * 3 / 4, h / 2, 100);
            CK("and back", G.dr.ph_idx == 1);
            for (int i = 0; i < 400 && !G.dr.ph_w; i++)
                ui_render(1), usleep(10000);
            dt_tap(A_D_PHOTOV, 0, 0);
            dt_tap(A_D_PHOTOV, 0, 0);
            CK("two taps make it larger", G.dr.ph_zoom > 1);
            dt_swipe(w / 2, h / 2, w / 2 + 60, h / 2, 100);
            CK("the finger moves it", G.dr.ph_x > 20 && G.dr.ph_idx == 1);
            G.dr.tap_at = 0;
            dt_tap(A_D_PHOTOV, 0, 0);
            dt_tap(A_D_PHOTOV, 0, 0);
            G.dr.ph_bars = 1;
            ui_render(1);
            str_copy(del, sizeof del, G.dr.ph_path);
            dt_tap(A_D_PHBTN, 0, 0);
            photo_open(2); /* as when the list has changed meanwhile */
            CK("another photo is not deleted", G.dialog == DLG_PHOTO_DELETE && dt_tap(A_DLG_YES, 0, 0) && access(G.dr.ph_path, F_OK) == 0 && access(del, F_OK) == 0 &&
                                                   photos_list(&pv) == pn);
            dt_tap(A_D_PHBTN, 0, 0);
            str_copy(G.dr.ph_path, sizeof G.dr.ph_path, "/gone.jpg");
            photo_find();
            CK("the question goes with its photo", !G.dialog && G.dr.ph_path[0] && strcmp(G.dr.ph_path, "/gone.jpg"));
            photo_open(1);
            G.dr.ph_bars = 1;
            ui_render(1);
            CK("a photo is deleted", dt_tap(A_D_PHBTN, 0, 0) && G.dialog == DLG_PHOTO_DELETE && dt_tap(A_DLG_YES, 0, 0) && access(del, F_OK) < 0 &&
                                     photos_list(&pv) == pn - 1 && G.dr.ph_path[0] && strcmp(del, G.dr.ph_path));
            droid_back();
            CK("back to all photos", G.view == V_PHOTOS && !G.dr.ph_path[0]);
        }
        droid_launch(V_MAP);
        MAP.z = 10;
        ui_render(1);
        double lo = MAP.lon;
        dt_swipe(w / 2, h / 3, w / 2 - 100, h / 3, 100);
        CK("the map moves", MAP.lon > lo && G.view == V_MAP);
        CK("the map's buttons", dt_tap(A_D_MAPBTN, 1, 0) && MAP.z == 11 && dt_tap(A_D_MAPBTN, 2, 0) && MAP.z == 10);
        gps_t gk = GPS;
        apps_tick(1000);
        GPS.on = 1;
        G.view = V_HOME;
        apps_tick(1000);
        int stays = GPS.on;
        PH.dark = 1;
        apps_tick(1000);
        PH.dark = 0;
        CK("the receiver stays on for a moment, but not in the dark", stays && !GPS.on);
        GPS = gk;
        G.view = V_MAP;
        RT.offline = 1;
        GPS = (gps_t){ .have = 0 };
        CK("the map's search", dt_tap(A_D_FIELD, FD_MAP, 0) && G.dr.map_sheet == MS_FOUND && osk_visible() && dt_tap(A_OSK, 1 * 32 + 0, 0) && G.dr.text[FD_MAP][0]);
        G.dr.field = FD_MAP;
        droid_enter();
        CK("is sent with Enter", RT.searching && !osk_visible() && G.dr.map_sheet == MS_FOUND);
        route_demo();
        ui_render(1);
        CK("a place is chosen", dt_tap(A_D_MAPROW, 1, 0) && G.dr.map_sheet == MS_PLACE && fabs(MAP.lat - 20.0071) < 1e-6);
        CK("no way without a position", dt_tap(A_D_MAPGO, MG_WAY, 0) && G.dr.map_sheet == MS_PLACE);
        CK("but from another place", dt_tap(A_D_MAPGO, MG_FROM, 0) && G.dr.map_from_set && G.dr.map_sheet == MS_NONE);
        G.mouse_x = w / 2, G.mouse_y = h / 2;
        G.dr.press = (hit_t){ .action = A_D_MAP };
        droid_hold();
        ui_render(1);
        CK("a finger that rests chooses a place", G.dr.map_sheet == MS_PLACE && fabs(G.dr.map_to.lat - MAP.lat) < 1e-6 && fabs(G.dr.map_to.lon - MAP.lon) < 1e-6);
        CK("the way is asked for", dt_tap(A_D_MAPGO, MG_WAY, 0) && G.dr.map_sheet == MS_ROUTE && RT.routing);
        route_demo();
        map_fit_way();
        ui_render(1);
        {
            double fx, fy;
            int in = 1;
            map_xy(20.00055, 77.99887, ui_map_square(), &fx, &fy);
            in &= fabs(fx) < w / 2 && fabs(fy) < h / 2;
            map_xy(20.01664, 78.00986, ui_map_square(), &fx, &fy);
            in &= fabs(fx) < w / 2 && fabs(fy) < h / 2;
            CK("all of it is on the screen", in);
        }
        CK("its steps, and back", dt_tap(A_D_MAPGO, MG_STEPS, 0) && G.dr.map_sheet == MS_STEPS && (droid_back(), G.dr.map_sheet == MS_ROUTE && RT.n > 1));
        ui_render(1);
        CK("no guidance without a position", dt_tap(A_D_MAPGO, MG_GO, 0) && !RT.go);
        GPS = (gps_t){ .have = 1, .lat = 20.00116, .lon = 78.000, .alt = -1, .acc = 8, .speed = 9, .bearing = 90, .at = now_ms() };
        G.dr.map_from_set = 0;
        CK("guidance", dt_tap(A_D_MAPGO, MG_GO, 0) && map_guiding() && G.dr.map_follow && RT.next == 1);
        GPS.lon = 78.0041;
        map_guide();
        CK("the next turn is announced", map_buzzed == 1 && G.view == V_MAP);
        GPS.lat = 20.02;
        for (int i = 0; i < 4; i++)
            map_guide();
        CK("another road: a new way", RT.lost == 4 && !RT.routing);
        G.dr.map_asked = now_ms() - 20000;
        map_guide();
        CK("after 15 seconds", RT.routing);
        ui_render(1);
        CK("the end of it", dt_tap(A_D_MAPGO, MG_END, 0) && !RT.go && !RT.n && G.dr.map_sheet == MS_NONE);
        GPS = (gps_t){ .have = 0 };
        cam_demo(1);
        droid_launch(V_CAMERA);
        ui_render(1);
        CAM.flash = 0;
        CK("the camera's buttons", dt_tap(A_D_CAM, 2, 0) && CAM.flash == 1 && dt_tap(A_D_CAM, 3, 0) && G.dr.cam_timer == 1 && dt_tap(A_D_CAM, 0, 0) && G.dr.cam_at);
        CK("a second tap stops its clock", dt_tap(A_D_CAM, 0, 0) && !G.dr.cam_at);
        CAM.state = CAM_STARTING;
        CK("no other camera while one starts", dt_tap(A_D_CAM, 1, 0) && CAM.state == CAM_STARTING && !CAM.front);
        CAM.state = CAM_ON;
        in_event_t vk = { .type = IE_KEY, .code = KEY_VOLUMEUP, .value = 1 };
        phone_input(&vk);
        PH.vol_at = PH.vol ? 1 : 0; /* as if it were held for long */
        phone_keys_tick(5000);
        CK("the volume key held is one photo", G.dr.cam_at && !PH.vol);
        vk.value = 0;
        phone_input(&vk);
        CK("and its end is none", G.dr.cam_at);
        CAM.flash = G.dr.cam_timer = 0;
        G.dr.cam_at = 0;
        cam_demo(0);
        cam_close();
        droid_home();
        int vw = G.set.volume;
        vk.value = 1;
        phone_input(&vk);
        int held = PH.vol;
        phone_screen(0);
        CK("a volume key held ends with the screen", held && !PH.vol);
        phone_screen(1);
        set_volume(vw);
        G.dr.vol_until = 0;
        PHN.ncalls = 1;
        PHN.call[0] = (ph_call_t){ 0, 1, PH_INCOMING, 1, "5551234", 0 };
        int was = G.as.state == AS_PLAYING;
        droid_calls_changed();
        phone_ring_stop();
        handle_audio();
        audio_get_status(&G.as);
        ui_render(1);
        CK("call: shown, music waits", droid_call_up() && (!was || DP.paused));
        droid_home();
        CK("call rings: Home only silences", !G.dr.call_small);
        PHN.call[0].state = PH_ACTIVE;
        PHN.call[0].since = now_ms();
        droid_calls_changed();
        ui_render(1);
        droid_home();
        ui_render(1);
        CK("during a call Home works", G.dr.call_small && G.view == V_HOME);
        CK("tap on the time = back to the call", dt_tap(A_D_CALLVIEW, 0, 0) && !G.dr.call_small);
        PHN.ncalls = 0;
        droid_calls_changed();
        CK("call ended", !DP.paused && !droid_call_up());
    }
#undef CK
    droid_close_layers();
    G.view = V_HOME;
    nbacks = 0;
    return bad;
}

/* pictures of every screen, for the tests */
static int droid_shots(const char *prefix)
{
    static const char *const songs[2] = { "9876500001", "+919876500002" };
    char p[1024];
    int rc = 0;
    G.set.layout = LAYOUT_ANDROID;
    G.dr.batt = 82;
    G.dr.charging = 0;
    ui_invalidate_art();
    if (G.phone) { /* made-up people and messages */
        phone_contact_add("Asha Patel", songs[0]);
        phone_contact_add("Ravi Kumar", songs[1]);
        phone_contact_add("Meera Shah", "9876500003");
        phone_contact_add("Home", "02225550123");
        phone_contact_add("Doctor", "9876500005");
        phone_contact_star(1);
        phone_demo();
        PHN.there = 1;
        PHN.sim[0] = (ph_sim_t){ 1, PHSIM_READY, 1, 3, -85, "BSNL Mobile" };
        PHN.sim[1] = (ph_sim_t){ 1, PHSIM_NONE, 0, 0, 0, "" };
    }
    static const struct {
        int view, page, over; /* over: 1 drawer, 2 shade, 3 lock, 4 recents, 5 volume, 6 keyboard, 7 power, 8 thread, 9 new, 10 number page */
        const char *name;
    } k[] = { { V_HOME, 0, 0, "home" },         { V_HOME, 0, 1, "drawer" },         { V_LIBRARY, 0, 0, "music" },
              { V_LIBRARY, MU_SONGS, 0, "music-songs" }, { V_LIBRARY, MU_SONGS, 6, "music-search" }, { V_LIBRARY, MU_ALBUMS, 0, "music-albums" }, { V_LIBRARY, 3, 0, "music-album" }, { V_NOW, 1, 0, "music-lyrics" },
              { V_NOW, 0, 0, "player" },        { V_QUEUE, 0, 0, "queue" },         { V_PLAYLISTS, 0, 0, "playlists" },
              { V_EQ, 0, 0, "equalizer" },      { V_VIDEOS, 0, 0, "videos" },       { V_GAMES, 0, 0, "games" },
              { V_FOLDERS, 0, 0, "files" },     { V_DEVICES, 0, 0, "storage" },     { V_THEMES, 0, 0, "style" },
              { V_BT, 0, 0, "bluetooth" },      { V_NETWORK, 0, 0, "internet" },    { V_YOUTUBE, 0, 6, "youtube-keyboard" },
              { V_YTMUSIC, 0, 0, "ytmusic" },   { V_SETTINGS, SP_HOME, 0, "settings" }, { V_SETTINGS, SP_SOUND, 5, "settings-sound" },
              { V_SETTINGS, SP_DISPLAY, 0, "settings-display" }, { V_SETTINGS, SP_BATTERY, 0, "settings-battery" },
              { V_SETTINGS, SP_SYSTEM, 0, "settings-system" }, { V_SETTINGS, SP_VIDEO, 0, "settings-videos" },
              { V_SETTINGS, SP_PHONE, 0, "settings-sim" }, { V_SETTINGS, SP_ABOUT, 0, "settings-about" }, { V_SETTINGS, SP_UPDATE, 0, "settings-update" },
              { V_PHONE, 0, 0, "phone-recents" }, { V_PHONE, 1, 0, "phone-keypad" }, { V_PHONE, 2, 0, "phone-contacts" },
              { V_PHONE, 0, 10, "phone-number" }, { V_MESSAGES, 0, 0, "messages" }, { V_MESSAGES, 0, 8, "messages-chat" },
              { V_MESSAGES, 0, 6, "messages-keyboard" }, { V_MESSAGES, 0, 9, "messages-new" }, { V_LIBRARY, 0, 2, "shade" },
              { V_LIBRARY, 0, 3, "lock" },      { V_SETTINGS, 0, 4, "recent-apps" }, { V_LIBRARY, 0, 7, "power" } };
#define SHOT(nm) do { int64_t t0_ = now_ms(); ui_render(1); t0_ = now_ms() - t0_; ui_render(1); int64_t t1_ = now_ms(); ui_render(1); t1_ = now_ms() - t1_; snprintf(p, sizeof p, "%s-android-%s.ppm", prefix, nm); rc |= gfx_save_ppm(p) < 0; printf("wrote %s (drawn in %d ms, first %d ms)\n", p, (int)t1_, (int)t0_); } while (0)
    if (G.libn > 0)
        fav_toggle(G.libv[0]->path, track_title(G.libv[0]), "", 0);
    G.toast[0] = 0;
    for (size_t i = 0; i < ARRAY_LEN(k); i++) {
        if (view_hidden(k[i].view))
            continue;
        droid_close_layers();
        G.dr.newmsg = G.dr.sheet = 0;
        G.dr.thread[0] = G.dr.dial[0] = 0;
        G.dr.vol_until = 0;
        G.dr.set_page = G.view = V_HOME;
        G.view = k[i].view;
        droid_recent(G.view);
        if (G.view == V_SETTINGS)
            G.dr.set_page = k[i].page;
        G.dr.mu_page = G.view == V_LIBRARY && k[i].page < 3 ? k[i].page : MU_HOME;
        const char *al = droid_music_album(0);
        str_copy(G.dr.mu_album, sizeof G.dr.mu_album, G.view == V_LIBRARY && k[i].page == 3 && al ? al : "");
        G.dr.mu_lyrics = G.view == V_NOW && k[i].page;
        if (G.dr.mu_lyrics)
            droid_lyrics_demo("[00:00]The lights go down along the shore\n[00:02]A quiet song is at the door\n[00:04]And every wave that comes to stay\n"
                              "[00:06]Will carry one more night away\n[10:00]So hold the line and let it play\n[10:05]We have until the break of day\n[10:09]\n[10:12]The lights come up, the tide is low");
        if (G.view == V_PHONE) {
            G.dr.tab = k[i].page;
            if (k[i].page == 1)
                str_copy(G.dr.dial, sizeof G.dr.dial, "98765");
        }
        switch (k[i].over) {
        case 1: G.dr.drawer = 1; break;
        case 2: G.dr.shade = 1; break;
        case 3: G.dr.lock = 1; break;
        case 4: G.dr.recents = 1; break;
        case 5: G.dr.vol_until = now_ms() + 60000; break;
        case 6:
            if (G.view == V_MESSAGES) {
                str_copy(G.dr.thread, sizeof G.dr.thread, songs[0]);
                str_copy(G.dr.text[FD_DRAFT], sizeof G.dr.text[0], "On my way, see you at the station in ten minutes");
                droid_type(FD_DRAFT);
            } else if (G.view == V_LIBRARY)
                droid_type(FD_SONGS);
            else
                G.search_focus[YT_VIDEO] = G.osk_want = 1;
            break;
        case 7: G.dialog = DLG_POWER; break;
        case 8: str_copy(G.dr.thread, sizeof G.dr.thread, songs[0]); break;
        case 9: G.dr.newmsg = 1; break;
        case 10:
            G.dr.sheet = 1;
            str_copy(G.dr.sheet_num, sizeof G.dr.sheet_num, songs[0]);
            break;
        }
        if (k[i].view == V_DEVICES) {
            storage_count();
            for (int w_ = 0; w_ < 200 && storage_busy(); w_++)
                usleep(10000);
        }
        SHOT(k[i].name);
        G.dialog = DLG_NONE;
    }
    droid_close_layers();
    G.dr.vol_until = 0;
    G.view = V_HOME;
    if (G.phone) {
        MAP.offline = 1;
        cam_demo(1);
        G.view = V_CAMERA;
        SHOT("camera");
        cam_demo(0);
        cam_close();
        CAM.state = CAM_FAILED;
        str_copy(CAM.err, sizeof CAM.err, "the camera program does not answer");
        SHOT("camera-error");
        cam_close();
        const photo_t *pv;
        int pn = 0, wait = 0;
        photos_refresh();
        for (; wait < 300 && !(pn = (photos_take(), photos_list(&pv))); wait++)
            usleep(10000);
        G.view = V_PHOTOS;
        for (wait = 0; wait < 150; wait++) { /* until the pictures are loaded */
            ui_render(1);
            usleep(10000);
            if (photos_take())
                wait = MAX(wait - 20, 0);
        }
        SHOT("photos");
        photo_open(MIN(9, pn - 1));
        G.dr.ph_bars = 1;
        for (wait = 0; wait < 400 && !G.dr.ph_w; wait++)
            ui_render(1), usleep(10000);
        SHOT("photo");
        photo_close();
        G.view = V_MAP;
        MAP.lat = 20.0005;
        MAP.lon = 78.0005;
        MAP.z = 16;
        ui_render(1); /* says how large a square is */
        uint32_t *sq = xmalloc(256 * 256 * 4);
        for (int i = 0; i < 256 * 256; i++) { /* made-up streets and a park */
            int x = i % 256, y = i / 256;
            sq[i] = (x > 60 && x < 74) || (y > 150 && y < 164) ? 0xFFFFFFFFu : (x > 170 && x < 176) || (y > 40 && y < 46) ? 0xFFF7F3E8u : x > 80 && x < 165 && y > 50 && y < 146 ? 0xFFC8E6B8u : 0xFFEDEAE2u;
        }
        for (int y = -3; y <= 3; y++)
            for (int x = -3; x <= 3; x++)
                map_put_tile(16, 46967 + x, 29050 + y, sq);
        free(sq);
        GPS = (gps_t){ .have = 1, .lat = 20.0007, .lon = 78.0003, .alt = 312, .speed = 4, .bearing = 40, .acc = 24, .at = now_ms() };
        G.dr.map_follow = 1;
        SHOT("map");
        GPS = (gps_t){ .seen = 5, .best = 31 };
        G.dr.map_follow = 0;
        SHOT("map-looking");
        RT.offline = 1;
        GPS = (gps_t){ .have = 1, .lat = 20.00055, .lon = 77.99887, .alt = -1, .acc = 8, .at = now_ms() };
        route_demo();
        str_copy(G.dr.text[FD_MAP], sizeof G.dr.text[0], "gateway");
        str_copy(G.dr.map_words, sizeof G.dr.map_words, "gateway");
        G.dr.map_sheet = MS_FOUND;
        SHOT("map-search");
        G.dr.map_to = RT.found[1];
        G.dr.map_sheet = MS_PLACE;
        MAP.lat = 20.003, MAP.lon = 78.006;
        SHOT("map-place");
        G.dr.map_sheet = MS_ROUTE;
        map_fit_way();
        SHOT("map-route");
        G.dr.map_sheet = MS_STEPS;
        SHOT("map-steps");
        G.dr.map_sheet = MS_NONE;
        GPS = (gps_t){ .have = 1, .lat = 20.00117, .lon = 78.0021, .alt = -1, .acc = 8, .speed = 9, .bearing = 90, .at = now_ms() };
        RT.go = 1;
        route_follow(GPS.lat, GPS.lon, GPS.acc);
        MAP.lat = GPS.lat, MAP.lon = GPS.lon;
        MAP.z = 16, MAP.k = 1;
        G.dr.map_follow = 1;
        SHOT("map-guide");
        RT.arrived = 1;
        SHOT("map-there");
        route_clear();
        G.dr.map_follow = 0;
        G.dr.text[FD_MAP][0] = 0;
        G.view = V_HOME;
        PHN.ncalls = 1;
        PHN.call[0] = (ph_call_t){ 0, 1, PH_INCOMING, 1, "9876500001", 0 };
        SHOT("call-incoming");
        PHN.call[0].state = PH_ACTIVE;
        PHN.call[0].since = now_ms() - 83000;
        SHOT("call");
        G.dr.call_keys = 1;
        SHOT("call-keypad");
        G.dr.call_keys = 0;
        PHN.ncalls = 0;
    }
    G.set.light = 1;
    G.view = V_SETTINGS;
    G.dr.set_page = SP_HOME;
    SHOT("light-settings");
    G.view = V_HOME;
    SHOT("light-home");
    G.sysup = 1;
    G.view = V_SETTINGS;
    G.dr.set_page = SP_UPDATE;
    for (int i = 0; i < 5; i++) {
        static const struct { const char *line, *name; } u[] = { { "new 1.17.0 18350080", "update-new" }, { "run Downloading 42 %", "update-run" }, { "run Writing BSPlayer to the start partition", "update-write" },
                                                                 { "ok 1.17.0", "update-ready" }, { "err The download stopped (28). Try again: it goes on where it stopped", "update-error" } };
        G.set.light = i & 1;
        sysup_line(u[i].line);
        SHOT(u[i].name);
    }
    G.sysup_state = SU_IDLE;
    G.sysup = access(SYSUP_TOOL, X_OK) == 0;
    G.view = V_HOME;
    /* the volume panel where it is hard to draw: nothing, little, middle, full */
    for (int i = 0; i < 8; i++) {
        static const struct { int vol; const char *name; } v[] = { { 0, "volume-0" }, { 5, "volume-5" }, { 50, "volume-50" }, { 100, "volume-100" } };
        G.set.light = i >= 4;
        G.set.volume = v[i % 4].vol;
        G.dr.vol_until = now_ms() + 60000;
        char nm[32];
        snprintf(nm, sizeof nm, "%s%s", i >= 4 ? "light-" : "", v[i % 4].name);
        SHOT(nm);
    }
    G.dr.vol_until = 0;
    G.view = V_LIBRARY;
    SHOT("light-music");
#undef SHOT
    G.set.light = 0;
    char *ff = fav_file();
    unlink(ff);
    free(ff);
    fav_path[0] = 0;
    playlists_reload();
    rc |= droid_selftest() > 0;
    G.view = V_HOME;
    G.set.layout = LAYOUT_STD;
    ui_invalidate_art();
    return rc;
}
