# Samsung Galaxy Grand Duos (GT-I9082): BSPlayer as the phone's system

For people who work on this board. **Status (2027-01-01): phases 1 and 2 (start, sound,
calls, messages, Android layout) confirmed by the owner. Since 1.16.0 BSPlayer is in the
start partition.** Tested on the phone: installing and updating with the Windows file, Wi-Fi (joined 10 s after it is
switched on), an update over the air from a test server, going back by itself after an update that does not run,
Android once and back. Not tried: *Remove* and *online* in the Windows file, an update from a real release, starting
with Home while charging (the files for it are the same as Android's). YouTube search, streams and decoding work on it, and so do mobile data,
the decoder chip, both cameras, the map and switching the screen's power off and on. **Open:** calls over
Bluetooth, a position from GPS and with it navigation, deep sleep without the cable, a real call and a real message. The
UbiSlate kit must not be used on this phone.

**Goal (2027-01-01):** BSPlayer is the system. Android's interface and apps are gone, and Bluetooth, calls,
SMS, mobile data, GPS and the cameras work from BSPlayer's own screens.

**How:** keep only the lowest layer of the Android on the phone (its `init`, modem service, media service and
driver libraries, read from `/system`) and never start the heavy part (`zygote`, `surfaceflinger`, and with
them every Android app). Firefox OS was built the same way.

## Phase 1: what runs

Measured on the phone over adb, with touches and keys sent into its own input drivers.

| Part | Result |
|---|---|
| Start | The player starts 6 s after the kernel. 26 MB of memory used, 2.5 % of the processor while music plays |
| Screen | Right picture and colours in `fb0`, backlight on |
| Touch | Taps open screens and start songs |
| Music | MP3, FLAC and others play, pause, go on and change track without an error in the log |
| Video | 1280x720 H.264 plays with the processor, 66 % load. Smoothness not judged |
| Keys | Home short, twice and held; Volume switches the screen on |
| Ways out | *Start Android* in Settings > System; both Volume keys held until the phone has started again |
| Not tried | Headphones (the switch is there), a finger on the screen, standby, hours of use |

**Keys, made for a phone without a working power button:** Home = Home screen; held = Shut down / Restart; twice
= screen off; Home, Volume or two taps on the glass = screen on (it goes off by itself after a minute, Settings > Display & touch); Volume = 10 % a press, held = goes on (the kernel does not repeat keys); both Volume keys for 8 s = restart, also when the player hangs. After
5 starts that each end within 30 s, or without its files, the phone goes back to the version before or to Android by itself
(`/data/bsplayer/log/gave-up.txt`).

## Check of 1.16.0 on the phone (1 January 2027)

Over adb, with touches and keys sent into the phone's own input drivers; sound switched off in the player.

| Part | Result |
|---|---|
| Start | Home screen after 9 s, all helpers run, the same programs after 25 s. SIM 1 registered after 11 to 60 s; no second card in the phone |
| YouTube | 8 of 8 videos one after the other, picture 5 to 9 s after the tap; a song that got `403` at 2 MB went on with a new address |
| Video | 480p: 812 of 812 pictures to the very end. 1080p: none of 937 missing in four starts of 10 s. 27 were before the controls were drawn once instead of with every picture, 2 to 6 before the own scaler (`yuvpx.c`: 22 % of a core instead of 52 %) and the priority of the thread that shows the pictures. The first video after a start lost 23 to 121: `bsp-codec` decodes 16 grey pictures 3 s after its start now, and right after a restart none was missing in four starts |
| Skipping, 1080p | Six skips: picture after 0.1 to 0.3 s together with the sound, none missing. Before: sound after 0.1 to 0.2 s, picture after 0.5 to 2.5 s, up to 123 missing after one skip |
| Without Android | After `sysinstall clean`: started from both partitions; the same programs run; SIM registered, Wi-Fi joined, decoder, both cameras with a photo each, Bluetooth on, search and off. 1.5 GB more free in `/data`. The rescue version was unpacked and started on the phone |
| Statistics | Memory 85 MB used; 86 MB after `/proc/meminfo` |
| Wi-Fi, mobile data | Wi-Fi off: data over EDGE after 15 s, names resolve at once. Wi-Fi back: used after 19 s. About 2 KB used |
| Bluetooth | On, stays on when the player starts again, off. Music with one speaker confirmed by the owner |
| Camera | Both sides; a photo after 2 s; self-timer and a held volume key together = one photo |
| Map | Full screen of new squares after 3 s, two fingers in and out, search, way, steps. GPS in a room: 11 satellites expected, 1 to 3 heard at 7 to 14 dB, no position |
| Storage page | Same figures as `df` and `/proc/meminfo` |
| Standby | Dark after a minute, our wake lock given back; Home wakes it, also after the player was killed in the dark |
| Ways out | Player stopped with `SIGSTOP`: both volume keys restart the phone |
| Airplane mode | Stays on when the player starts again; registered 11 s after it went off |

**Needs a person:** a call and a message, a headset in a call, a position under open sky, guidance on a road, sleep without
the cable.

**For tests with injected touches:** this kernel reports only axes that change and cannot be asked for the last ones
(`EVIOCGMTSLOTS` came with 3.5). A player that has just started does not know an x that stays the same, so move the made-up
finger by a pixel. One `sendevent` per event makes a tap of half a second, which is a long press. Before a player is
started by hand: `echo on > /sys/power/state`, as `start` does.

## Installation and updates

| Folder in `/data/bsplayer` | What it is |
|---|---|
| `root` | the version in use, BSPlayer's own `/` |
| `root.new` | an update; complete when it has the file `.ready`. Becomes `root` at the next start |
| `root.old` | the version before. `rollback` (a file) asks for it |
| `trash.N` | old versions, deleted once SuperSU's rules are loaded |
| `data` | settings, messages, saved networks: the same for all versions |
| `boot` | `android.img` (the phone's own start image), `recovery.img` (what was in p6 before), `bsplayer.img` |
| `log` | logs, `gave-up.txt` says why the phone went back |

- **`boot/bsp-start`** is in the start image. It picks the version, switches folders (only before anything is
  mounted in them; each step can be repeated after a power cut) and counts short runs: 5 that end within 30 s =
  the version before, and when there is none, Android. Both volume keys held at the start = Android.
- **SuperSU's SELinux rules come about a second after `bsp-start`.** Until then init can neither run nor delete files
  with the label `system_file`. So `bsp-start` only renames, and `start` waits until a program in `root` runs.
- **`usr/lib/tinymusic/start`** is in the version: mounts, log, Wi-Fi, player. Change things here, so that an update
  needs no new start image. When one is needed, raise `BOOT_VERSION` in `src/mkboot.c`.
- **`src/mkboot.c`** makes the start image on the phone from `android.img`. Nothing closed is ever published.
- **`usr/lib/tinymusic/sysinstall`** does every installation, from the PC and over the air. Order: Android into p6,
  compared; then BSPlayer into p5, compared. One of the two starts at every moment.
- **`usr/lib/tinymusic/sysupdate`** reads `GT-I9082-update.txt` of the newest GitHub release over HTTPS (curl with
  mbedTLS, Mozilla's certificates), then the package, and compares the SHA-256 in the list. Trust = HTTPS and the
  GitHub account; the list has no signature of its own. For tests: another address in `/data/tinymusic/update-url`.
- **Windows:** `windows/BSPlayer-GT-I9082.cmd`, packed by `dev/package.sh`.
- **Build:** `dev/get-sources.sh`, `dev/build-deps.sh`, `dev/build-player.sh REPOSITORY`, `dev/package.sh REPOSITORY`.
  The job `gti9082` in the workflow does the same.
- **Tests:** `tests/gti9082-install-test.py` runs all of it on made-up partitions, with power cuts and broken updates.

### Wi-Fi

`usr/lib/tinymusic/network`: `dhd.ko` from `/system`, firmware `bcmdhd_sta.bin` (the driver adds `_b2` itself), Android's
`wpa_supplicant` started with `runcon u:r:init:s0` (its own SELinux domain may not read our folder). It runs as user
`wifi` (1010), so the list of networks has its own folder `/data/wifi`, `root` and `data` must let other users pass, and the player's socket is given to that user.
"Joined" is `operstate`; `carrier` is always 1.

### YouTube

The same helper as on the other boards (`ythelper.py`), with Python 3.12 as one static program, its library as
`/usr/lib/python312.zip`, and yt-dlp compiled in advance (`dev/pyzip.py`): the phone is slow at compiling. QuickJS is
`/usr/bin/qjs`. Everything is built by `dev/build-deps.sh`.

### Loudness

The speaker's hardware volume is where Android sets it (`P1-SPK-VOL` +4 dB, above the range the driver names); it is left
there. `loud.c` adds 4 dB with a limiter, for the speaker only (`droid_speaker()` looks at the headphone switch).

### Found on the way

- Sound driver (Broadcom CAPH): every write has to be exactly one period, or it stops after the first full buffer
  without an error. Draining never ends and a pause is not taken up again.
  `pcm_whole_blocks()` in `audio.c` deals with these.
- **The speaker is heard at 48 kHz only.** At 44.1 and 32 kHz the driver runs as usual and it stays silent (measured
  with the phone's microphone). `only_48k()` in `audio.c` converts everything. A log without errors proves
  nothing about sound here: record it.
- `mediaserver` keeps the first playback channel; it is left out in phase 1.
- Output: `P1-SEL` 4 = speaker, 1 = headphones. `bsp-tool route` follows `/sys/class/switch/h2w`.
- Touch (`cyttsp4_mt`): announces `ABS_X`/`ABS_Y` with a range of 0..0; only the multi-touch axes are real.
- The gyroscope and the light sensor look like mice. Opening the sensors takes 0.7 to 0.9 s in all, so they
  are opened once and not by every rescan (`useless` in `input.c`); before that keys and touches came late.
- The screen's light is `backlight/panel`; `vc-display-bl` does nothing visible in the log. A screen that Android
  left asleep needs `on` in `/sys/power/state` before anything is drawn.

## Phase 2: calls and messages

```
rild, rild1  <--Android's modem protocol-->  bsp-phone  <--text lines, /run/phone.sock-->  player (phone.c)
(closed)                                     (src/bsp-phone.c, service bspphone)           screens: droid_ui.h
```

- **bsp-phone** is a service of its own, so a restart of the player ends no call and loses no message. It
  connects as user *and group* `radio`; with the user alone the socket is refused. Its log is
  `/data/bsplayer/log/phone.log` and holds no numbers or texts.
- **Incoming messages** are written to `sms-spool.txt` before the network is told that they arrived, and stay
  there until the player answers `got`.
- **Call sound** repeats what Android's closed library does, through the ALSA controls: voice profile, `VC-SEL`
  {microphone, output}, `VC-SWT`. Read from that library; **not yet heard in a real call**.
- **Ring tone:** second playback channel `hw:0,0,1`, so music and ring tone do not wait for each other.
  Measured with the phone's microphone.
- **Ear sensor:** `enable` of the input device `proximity_sensor`, on only during a call at the ear.
- **Android's contacts, call list and messages:** `tools/import-android.sh`, once, on the phone. Nothing leaves it.
- **Tests:** `bsp-phone --selftest`, `tests/bsp-phone-test.py` (a made-up modem), `tinymusic --phone-test DIR`,
  and the layout's own check in `--render-test` with `TINYMUSIC_BOARD=gti9082`. All are part of `tests/host-test.sh`.
- **Airplane mode:** `bsp-phone` reads it from the player's `settings.conf` at its start, before it switches a radio on.
- **Known gaps:** no picture messages (MMS); only the SIM in slot 1 was seen.

**The Android layout** (`src/player/droid_ui.h` draws, `droid_logic.h` acts) is the default here and can be chosen on
every board. Look: Android 17, Material 3 Expressive. Fonts and icons are Google's free ones (`assets/android`, OFL and
Apache 2.0). Most screens are drawn in 4 to 16 ms on this phone, quick settings in 90 ms the first time (the blur).

## Phases 3 to 5: helpers for Android's closed libraries

| Program | Library | Socket (abstract) |
|---|---|---|
| `bsp-codec` | `libmediandk.so`: H.264 decoder of the chip | `bspcodec`, player: `phdec.c` |
| `bsp-bt` | `bluetooth.default.so` | `bspbt`, player: `bt_phone.c` |
| `bsp-cam` | Android's `camera` module; starts `/system/bin/tvserver` itself, without it there is no picture | `bspcam`, player: `camera.c` |
| `bsp-gps` | Android's `gps` module, `glgps` | `bspgps`, player: `map.c` |

- They are built against Android's C library (`dev/bionic.sh`, `src/android.h`) and run outside of BSPlayer's folder.
  `start` keeps them running; only root may connect.
- **Mobile data** is made by `bsp-phone` and `/usr/lib/tinymusic/mobile`. Which card has data is chosen with the
  closed request 59, and the modem takes it only while the radio is off.
- **Screen:** `fb0` needs `FBIOPAN_DISPLAY` after every change. It takes 6.4 ms, so pictures of a video have it done
  by a thread of its own. What is over a picture is drawn once on a surface of its own and put over each
  picture on its way to the screen (`gfx_show_picture_over`).
- **Map:** OpenStreetMap's tiles, four at a time, fetched again after 60 days, 150 MB at most. `dev/build-deps.sh` builds FFmpeg with zlib:
  without it there is no PNG and the map stays empty.
- **IPv6 on Wi-Fi** stops working after a while: the router does not answer over it, also with all multicast let in, while
  a PC in the same network has no trouble. The reason is not known. `network` keeps it off unless there is no IPv4 address.
- **Search and the way** (`route.c`, screens in `droid_map.h`): Photon (`photon.komoot.io`) for names, 0.8 s after the
  last letter, and OSRM of FOSSGIS (`routing.openstreetmap.de`) for the way. Both are free services for everybody: asked
  only when the user wants something, a lost way at most every 15 s, names of the sources are shown. Nominatim is not
  used: it forbids searching while typing.
- The light of Menu and Back is `backlight/touchkey-led`. Screen sleep does not change it: the player does.

## Phase 6: standby

- The kernel (`CONFIG_CAPRI_DELAYED_PM_INIT`) does not save any power until `1` is written to
  `/sys/module/capri_pwr_mgr/parameters/pm_late_init`. Android does it after its start; here `start` does, 20 s later.
  Before that `/sys/power/state` is empty.
- `mem` in `/sys/power/state` switches screen and touch panel off (180 ms), `on` brings them back (20 ms). In between
  the kernel waits up to a second for whoever draws to stop: reading `wait_for_fb_sleep` is the answer. `standby.c`.
- Deep sleep comes when nobody holds a wake lock. `bsplayer` (the player) is released while the screen is dark, nothing
  plays, no call is on and no Bluetooth device is connected. `bspphone` is held for 5 s when a call or message comes.
- **A player that ends in the dark** has given its lock back: `start` waits for it (no `exec`) and takes the lock again at once.
  One that hangs: `bsp-tool rescue` holds `bsprescue` for 10 s from every press of a volume key, so that the 8 s with both keys can pass.
- **With the data cable connected the kernel holds `usb_accy` and `spa_charge`**, so deep sleep can only be tried
  without it. `player.log` then says at the next waking: `standby: ... it was off for 600 s, 590 s of that in deep sleep`.
- The modem is told when the screen is off (request 61) and then reports no signal changes.
- Two taps do not wake the phone from standby: the touch panel is off. Home and the volume keys do.

## What was tried without Android's interface

On the phone, 2027-01-01, with `zygote` and `surfaceflinger` stopped. AICP 10, Android 5.1.1, Linux
3.0.101Monster_r1. The test programs are in `probes/`.

| Part | Result |
|---|---|
| Memory | 578 MB free and 195 MB of cache, of 823 MB |
| Screen | A plain program drew on `fb0`: 480x800, 32 bits, blue in the lowest byte. Read back correctly; nobody looked at the panel |
| Modem | `rild` answered a plain program: SIM ready, registered on the network, signal 15, voice and data registered |
| Bluetooth | Switched on through `bluetooth.default.so`; music (A2DP) and hands-free profiles present; a search reported 2 devices |
| Cameras | Back: preview 28 pictures/s, photo 3264x2448. Front: preview 20 pictures/s, photo 1600x1200 |
| Video | `OMX.BRCM.vc4.decoder.avc` through `libmediandk.so`: 1080p 49, 720p 110, 480p 210 pictures/s. Decoding only, without showing them |
| GPS | The receiver never got the time: it came before the driver was ready, and the driver's own question for it was not answered. Now it is given after the start, at 0.3 and 3 s and on request, and its log shows the right time. Satellite data (`lto2.dat`, the file Android fetched as well) is renewed daily. Only one program may use the receiver. Without a place it took itself to be anywhere within 1,000 km, expected no satellite and heard none in 4 minutes; with one (`inject_location`, 20 to 50 km) it expects 11 at once and hears 1 to 3 in a room. When nothing comes of it in 4 minutes the place is taken back for 4 minutes. **No position yet**, to repeat outdoors |

**Not tried:** a call and its sound, sending or receiving an SMS, a mobile data connection, playing sound to
the speaker, pairing a Bluetooth device, Wi-Fi without Android, and a start without Android (the interface was
stopped after a normal start).

## What will work

| Part | Verdict | What it needs |
|---|---|---|
| Start, screen, touch, keys | expected | Own `init.rc` without `zygote` |
| Music, equalizer, playlists, retro games | expected | ALSA: card 0, 16-bit stereo, 8 to 48 kHz; speaker/headphone choice |
| Video to 1080p | expected | Decoder in the helper, pictures handed to the player |
| Bluetooth music | expected | Pairing screen, sound sent to A2DP |
| Cameras: photos | expected | Camera screen, gallery. Video recording later |
| SMS | expected | Messages screen, text encoding, storage |
| Calls | **likely, biggest risk** | Dialling is a plain request to `rild`; the sound path is set by closed code (`audio.primary.capri.so`, `VoiceSolution.ko`) |
| Mobile data | likely | `rild` opens the connection on `rmnet0`; APN settings, routes, DNS |
| Wi-Fi, YouTube Music, YouTube | works (480p, decoded at 2.6 times the speed needed) | `dhd.ko`, wpa_supplicant |
| GPS position | likely | First position outdoors |
| Map | needs its own screen | OpenStreetMap maps. Google Maps is an Android app and will not run |
| Second SIM | likely | `rild1`; the slot is empty on the test phone |
| Android apps (WhatsApp, Google Maps, Play Store) | **will not work** | They need the part that is removed |
| Android Auto, Dreamcast | **will not work** | USB host and a fast GPU driver are missing |

**Emergency calls:** do not rely on this system for them before calls have been proven over time. Never test
with 112 or another emergency number.

## Design

- **Start:** the boot partition's kernel with a RAM disk of our own: Android's `init`, `ueventd`,
  `servicemanager`, `rild`, `mediaserver`, `glgps`, `macloader`, then BSPlayer.
- **BSPlayer:** the normal player, built by Buildroot (Cortex-A9, NEON with **VFPv3**, 3.0 kernel headers), as
  an ext4 file (the kernel has no squashfs).
- **`bsp-phone`:** a new helper built against the phone's own C library, because its drivers only load there.
  It talks to `rild`, Bluetooth, GPS, cameras and the decoder, and to the player over a local socket, like
  `bsp-aa` does for Android Auto.
- **Screens to add to the player:** dialler and call, contacts, messages, camera and gallery, map, SIM and
  mobile data settings, status bar with battery and signal.
- **Closed files stay on the phone:** they are used from `/system` (read-only) and never copied into the
  repository or a release.

## Without Android

`sysinstall clean PACKAGE` (7 in the Windows menu) deletes Android for good. `/system` keeps `bin`, `lib`, `vendor`,
`etc`, `usr` (time zones), `fonts` and `xbin` (`su`): the programs and closed libraries BSPlayer uses. No running
program had a file open in, or a library from, what goes: `app`, `priv-app`, `framework`, `media`, `tts`.

`/data/bsplayer/no-android` marks such a phone. `bsp-start` then never starts Android. Order of the ways out: the
version before, `rescue.tar.gz` (the version that ran at the time), then it stays on with adb and tries again every
10 minutes. `boot/phone.img` (before: `android.img`) is still
needed: every start image is made from its kernel.

## Partitions

| Partition | Use |
|---|---|
| p5 `/boot` | BSPlayer's start image |
| p6 `/recovery` | Android's start image, the way back: `adb reboot recovery`, or *Start Android*. After `sysinstall clean`: BSPlayer's start image once more |
| p17 `/efs` | IMEI and radio data. **Never write, never format**; back it up before phase 1 |
| p19 `/system` | Android's drivers. Needed for good, read-only |
| p21 `/data` | BSPlayer in `/data/bsplayer`, Android's data, the user's music |

A modified image was started from recovery twice; the bootloader accepts it. If BSPlayer hangs: battery out and
in, connect a charger, hold Home for 3 seconds on the charging screen (changed on the test phone only, whose
power button is broken; not tried after a battery pull). Try both Volume keys for 8 seconds first.

## Phases

All are written; what is open is listed at the top. Each ends with a test on the phone. Android stays installed.

1. Start from recovery without Android's interface: screen, touch, keys, speaker and headphones, music, adb
2. **Calls and SMS**, early because calls are the biggest risk. One real call and one real SMS
3. Wi-Fi, mobile data, YouTube Music, YouTube, hardware video
4. Bluetooth: pairing, music, then hands-free
5. Cameras, gallery, GPS and map
6. Standby and battery life (BSPlayer went into the boot partition earlier, in 1.16.0)

## Smaller facts

- `fb0` reports 0x0 until a program opens it.
- Videos turned to the side lost 9 to 13 % of their pictures (480p, 24 and 25 a second): drawing, turning and
  copying one picture took 17 to 20 ms, next to about 23 ms decoding and 18 ms scaling and colours on two cores. Turned
  with NEON straight into `fb0` (`src/player/turn.h`) it is 4 ms. Measured in the hidden half of `fb0`
  (480x1600, only the first 800 lines are shown).
- `rild` accepts only user `radio` (1001); Bluetooth runs as 1002 with group 3008. CyanogenMod changed the
  Bluetooth interface: use the `bluetooth.h` of CyanogenMod 12.1, not Android's.
- The player's screens fit at 480x800. Home (102) goes to the home screen, Menu (139) shows the recent apps.
- Recovery's own kernel is another build; `dhd.ko` only loads into the boot partition's.
- The kernel starts with the `performance` governor; switch to `interactive`.
