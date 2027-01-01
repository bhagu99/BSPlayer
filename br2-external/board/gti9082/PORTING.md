# Samsung Galaxy Grand Duos (GT-I9082): BSPlayer as the phone's system

For people who work on this board. **Status (2027-01-01): phase 1 works, confirmed by the
owner. Phase 2 (calls, messages, Android layout) is installed; no real call or message has been made yet.**
No Wi-Fi, mobile data or Bluetooth in it yet. The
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
| Ways out | Restart, and both Volume keys for 8 s: Android starts. Shut down: see below |
| Not tried | Headphones (the switch is there), a finger on the screen, standby, hours of use |

**Keys, made for a phone without a working power button:** Home = Home screen; held = Shut down / Restart; twice
= screen off; Home, Volume or two taps on the glass = screen on (it goes off by itself after a minute, Settings > Display & touch); Volume = 10 % a press, held = goes on (the kernel does not repeat keys); both Volume keys for 8 s = restart, also when the player hangs. After
5 starts that each end within 30 s, or without its files, the phone goes back to Android by itself
(`/data/bsplayer/log/gave-up.txt`).

**Shut down with the charger connected starts BSPlayer again** instead of the charging screen: the bootloader
still has the mark for "start recovery" (`bootmode=2`). Only Restart clears it. Should end with phase 6.

### Build and install

1. `dev/build-deps.sh`, then `dev/build-player.sh REPOSITORY` in Linux: makes `bsplayer.tar` and, for the next
   step, `out/busybox` and `bsplayer/root/sbin/bsp-tool`. A quick build for tests; the release build will be
   Buildroot's.
2. `tools/mkboot.py BOOT.img OUT.img --busybox ... --tool ...` with the boot image read from the phone.
3. As root on the phone: unpack `bsplayer.tar` in `/data`, then
   `chcon u:object_r:system_file:s0` on `root/bin/busybox`, `root/sbin/bsp-tool`, `root/usr/bin/tinymusic` and
   `root/usr/lib/tinymusic/power`. Without it SELinux refuses the first start of the player.
4. Write OUT.img to **p6 only**, compare its checksum, `adb reboot recovery`.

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
- **Known gaps:** airplane mode is forgotten at a restart; no picture messages (MMS); only the SIM in slot 1 was seen.

**The Android layout** (`src/player/droid_ui.h` draws, `droid_logic.h` acts) is the default here and can be chosen on
every board. Look: Android 17, Material 3 Expressive. Fonts and icons are Google's free ones (`assets/android`, OFL and
Apache 2.0). Most screens are drawn in 4 to 16 ms on this phone, quick settings in 90 ms the first time (the blur).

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
| GPS | The chip sent 530 messages in 45 s but saw no satellite. **No position yet**; to repeat outdoors |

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
| Wi-Fi, YouTube Music, YouTube | likely | `dhd.ko`, wpa_supplicant |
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

## Partitions

| Partition | Use |
|---|---|
| p5 `/boot` | Android until the last phase, so the phone always has a way back |
| p6 `/recovery` | BSPlayer during development, started with `adb reboot recovery` |
| p17 `/efs` | IMEI and radio data. **Never write, never format**; back it up before phase 1 |
| p19 `/system` | Android's drivers. Needed for good, read-only |
| p21 `/data` | Settings of the services; later BSPlayer's file and the user's music |

A modified image was started from recovery twice; the bootloader accepts it. If BSPlayer hangs: battery out and
in, connect a charger, hold Home for 3 seconds on the charging screen (changed on the test phone only, whose
power button is broken; not tried after a battery pull). Try both Volume keys for 8 seconds first.

## Phases

Each ends with a test on the phone. Android stays installed until phase 6.

1. Start from recovery without Android's interface: screen, touch, keys, speaker and headphones, music, adb
2. **Calls and SMS**, early because calls are the biggest risk. One real call and one real SMS
3. Wi-Fi, mobile data, YouTube Music, YouTube, hardware video
4. Bluetooth: pairing, music, then hands-free
5. Cameras, gallery, GPS and map
6. Standby and battery life, then BSPlayer in the boot partition

## Smaller facts

- `fb0` reports 0x0 until a program opens it.
- `rild` accepts only user `radio` (1001); Bluetooth runs as 1002 with group 3008. CyanogenMod changed the
  Bluetooth interface: use the `bluetooth.h` of CyanogenMod 12.1, not Android's.
- The player's screens fit at 480x800. Home (102) goes to the home screen, Menu (139) shows the recent apps.
- Recovery's own kernel is another build; `dhd.ko` only loads into the boot partition's.
- `dhd.ko` takes `/system/etc/wifi/bcmdhd_sta.bin_b2` and `nvram_net.txt` from the same folder.
- The kernel starts with the `performance` governor; switch to `interactive`.
