# BSPlayer for Raspberry Pi 3 Model B, Orange Pi 5 Plus and RK3328 TV boxes

BSPlayer (called TinyMusicOS up to version 1.3.1) is a dedicated music player operating system. Flash it, plug in a USB drive with music,
connect speakers and a screen, power on, and the board boots straight into a fullscreen music player.
There is no desktop and no login. With a network cable or Wi-Fi it also plays **YouTube** and **YouTube Music**.
Plug in an Android phone with a USB cable and it shows **Android Auto**: Google Maps live navigation
with voice guidance, and the phone's other car apps, on the player's screen (new in 1.8.0).
**Retro Games** (new in 1.9.0) plays Game Boy and Game Boy Color games: download the free
Homebrew Hub library once (over 1,300 games, demos and tools) and it plays offline from then on.
It also comes with **Cab Rush** (new in 1.10.0), an arcade taxi game built into the player: pick up
fares, race them across the city against the clock, and beat your best score. On the Orange Pi 5
Plus it runs your own **Dreamcast** games too, in Flycast (new in 1.11.0).
It opens on a **Home** dashboard with a tile for every menu.

| Board | Image | Status |
|---|---|---|
| Raspberry Pi 3 Model B | `BSPlayer-<version>-RPi3B.img.gz` | tested on hardware by the user |
| Orange Pi 5 Plus (RK3588) | `BSPlayer-<version>-OrangePi5Plus.img.gz` | since v1.3.0; in use by the user, no test report yet |
| H96 Max+ and other RK3328 TV boxes | `BSPlayer-<version>-H96MaxPlus-RK3328.img.gz` | since v1.12.0; confirmed from the box's own reports: starts from the card, built-in Wi-Fi (5 GHz), YouTube, hardware video decoding. Bluetooth: the chip answers, pairing not yet confirmed |
| Datawind UbiSlate 7DC Star tablet (MediaTek MT8312C) | none in the releases yet; built on request, `BSPlayer-<version>-UbiSlate7DCStar.zip` | **experimental, untested on hardware** (1.15.0: start, screen, touch, keys). See its section below |

The current version is **1.15.0** (see [CHANGELOG.md](CHANGELOG.md) for every release, and
*Downloads* below for the files of a release).

**New since 1.14.0, all on the RK3328 TV box:**

* **Built-in Wi-Fi works** on boxes with a Broadcom BCM4334 module (AP6334, HS2734C): the image
  carries the settings files of the common modules and tries them in turn until a join gets
  through (1.14.1 - 1.14.3). Confirmed on an H96 Max+ with an HS2734C on a 5 GHz network.
* **Hardware video decoding** (1.14.4): H.264, HEVC, VP9, VP8 and MPEG-2 are decoded by the
  RK3328's own decoders, and the decoder's pictures go to the display without a copy.
  Confirmed on the box with 720p and 1080p YouTube videos.
* **The statistics panel says whether hardware decoding is in use** for the video that plays,
  in one coloured line, with the player's live video log under it (1.14.4) and the dropped
  pictures counted by cause: decoder late, data late, display (1.14.5).
* **Connect to a computer** (1.14.7, not yet tried on a box): a Settings row turns the USB 2
  socket into a USB device. A PC on an A-to-A cable then sees the box as a network adapter and
  a serial port; `http://192.168.77.1` shows the box's logs and writes a diagnostics report,
  with no card to carry. See the TV box section.
* **Start-up and shut-down animation** (1.14.6, confirmed on the box): the BSPlayer logo moves while the player
  starts, and before the box powers off or restarts.
* **Fewer dropped pictures** (1.14.6): a picture that is a little late is shown instead of
  thrown away, and the sound clock that times the pictures no longer stands still and jumps.
* **Built-in Bluetooth** of the same Broadcom modules (1.14.1 - 1.14.6): the pins that switch
  the chip on differ between boards, so a tool tries them at start. On the HS2734C box the chip
  comes up 8 s after power-on and a phone pairs (1.14.5); its music was broken because the
  chip's serial port was too slow; since 1.14.6 a phone's music is clear (confirmed on the box).
  Playing from the box to a Bluetooth speaker is not reliable yet: the radio link is weak.
* **Game controller buttons** can be mapped in *Settings* (1.14.1), and *Settings* -> **About
  BSPlayer** shows the release that is running (1.14.0).
* **Install to the internal memory** shows its progress and no longer waits on a search of the
  internal memory when Wi-Fi already works (1.14.5).

Kernels: Raspberry Pi's 6.18 kernel (rpi-6.18.y) on the Pi, mainline Linux 7.3 on the Orange Pi
and the TV boxes.

```
Raspberry Pi firmware ─► Linux kernel (32-bit, custom config) ─► BusyBox init (rcS)
Orange Pi: U-Boot ─────► mainline Linux 7.3 (64-bit)      ─┘
   ─► ALSA ─► FFmpeg decoders (MP3/FLAC/OGG/Opus/WAV/AAC) ─► BSPlayer (C, DRM/KMS)
```

![Home](docs/screenshots/home.png)

### Screenshots

Made by the compiled player itself (`--render-test`, at 1280x720, with test tracks and stand-ins
for the phone, the network and YouTube). CI makes the full set, every view and every theme at
1080p and 720p, and publishes it as the `ui-screenshots` build artifact.

| | |
|---|---|
| ![Now Playing](docs/screenshots/now-playing.png) Now Playing | ![Library](docs/screenshots/library.png) Library |
| ![Videos](docs/screenshots/videos.png) Videos | ![Statistics over a video](docs/screenshots/video-statistics.png) Statistics panel over a video (made on a PC, which has no hardware decoder: on the TV box the coloured line is green) |
| ![YouTube](docs/screenshots/youtube.png) YouTube | ![Android Auto](docs/screenshots/android-auto.png) Android Auto |
| ![Retro Games](docs/screenshots/retro-games.png) Retro Games | ![Cab Rush](docs/screenshots/cab-rush.png) Cab Rush |
| ![Network](docs/screenshots/network.png) Network | ![Bluetooth](docs/screenshots/bluetooth.png) Bluetooth |
| ![Equalizer](docs/screenshots/equalizer.png) Equalizer | ![Themes](docs/screenshots/themes.png) Themes |
| ![Settings](docs/screenshots/settings.png) Settings | ![TV box settings](docs/screenshots/box-settings.png) Settings on the TV box (backup, install, restore) |

The older images directly in `docs/` and in `docs/themes/` are layout previews drawn with a
Python mock-up of `ui.c`.

### Downloads: the files of a release

Every release on the [releases page](https://github.com/bhagu99/BSPlayer/releases) has the same
files for each board (`<board>` is `RPi3B`, `OrangePi5Plus` or `H96MaxPlus-RK3328`):

| File | What it is |
|---|---|
| `BSPlayer-<version>-<board>.img.gz` | The image to flash (Raspberry Pi Imager and balenaEtcher take it as it is) |
| `BSPlayer-<version>-<board>.img` | The same image, not compressed |
| `*.img.gz.sha256`, `*.img.sha256`, `SHA256SUMS-<version>-<board>` | Checksums |
| `size-report-<version>-<board>.txt` | Measured sizes of the image, the system, the kernel and the player |
| `BSPlayer-<version>-Source.zip` | The complete source tree of that release |

Sizes in 1.14.4, compressed / written to the card: Raspberry Pi 3B 48 MB / 112 MB, Orange Pi 5
Plus 60 MB / 152 MB, RK3328 TV box 50 MB / 140 MB. A 1 GB card is enough.

Every build in GitHub Actions also keeps its files as build artifacts for a while: the image
files above per board, and `ui-screenshots` (the screenshots of every view and theme).

---

## 1. Quick start (users)

1. Download `BSPlayer-<version>-RPi3B.img.gz` (e.g. `BSPlayer-1.14.5-RPi3B.img.gz`) from the
   latest GitHub release (or the Actions artifact). Older releases are named `TinyMusicOS-...`.
2. Check it: `sha256sum -c BSPlayer-1.14.5-RPi3B.img.gz.sha256`
3. Flash it to a microSD card (≥ 1 GB):
   * **Raspberry Pi Imager**: *Choose OS → Use custom* → select the `.img.gz` → *Write*.
     Skip the "OS customisation" step; it does not apply.
   * **balenaEtcher**: *Flash from file* → `.img.gz` → select card → *Flash*.
   * **Linux / macOS**:
     ```sh
     gunzip -c BSPlayer-1.14.5-RPi3B.img.gz | sudo dd of=/dev/sdX bs=4M conv=fsync status=progress
     ```
4. Put the card in the Pi. Connect the HDMI display, speakers (3.5 mm jack or HDMI), a USB
   keyboard and/or mouse, and a USB drive with music. Power on.

On the first boot the free space on the card becomes a FAT32 partition called **MUSIC**.
Put the card in any PC and you can copy music onto it as well.

### Orange Pi 5 Plus
1. Download `BSPlayer-<version>-OrangePi5Plus.img.gz` and flash it to a microSD card exactly as above.
2. Put the card in the **microSD slot**, connect a screen to **either HDMI output** (HDMI 1 or
   HDMI 2; not the HDMI *input*), speakers to the 3.5 mm jack or HDMI, and power the board
   through its **USB-C power port** (5 V / 4 A, or a USB-PD charger).
3. The player looks and works exactly like on the Raspberry Pi. In *Settings* the outputs are
   *3.5 mm headphone jack*, *HDMI* and *HDMI 2* (one per HDMI port).

Differences from the Raspberry Pi:
* **Bluetooth:** the board has no on-board Bluetooth. Plug in a USB Bluetooth dongle: dongles
  with a Realtek chip (most cheap "Bluetooth 5.x USB adapters"; their firmware is included) or
  a CSR8510 chip (needs no firmware). The Bluetooth menu then works as described below. A Wi-Fi/
  Bluetooth card in the M.2 E-key slot is not supported.
* **Boot order:** the RK3588 tries the SPI flash, then the eMMC, then the SD card. A board with
  an empty SPI flash and no eMMC module boots this card directly. **An old Orange Pi boot loader
  in the SPI flash does not start BSPlayer (black screen):** erase it once, e.g. from Orange Pi's
  own OS with `sudo dd if=/dev/zero of=/dev/mtdblock0 bs=1M count=16`. If an OS on an eMMC
  module starts instead, remove the module (or erase it) while using BSPlayer.
* **Boot settings** are in `extlinux/extlinux.conf` on the boot partition (instead of
  `config.txt` / `cmdline.txt`), e.g. to force a display mode.
* **Serial console:** the 3-pin debug UART header, **1,500,000 baud** (`ttyS2`).
* Touch screens: USB touch screens and HDMI touch monitors work; DSI and SPI screens are
  Raspberry Pi only.

### H96 Max+ (RK3328 TV box)
The image is for the **RK3328** H96 Max+ (4 GB RAM, 32 or 64 GB) and works on most other
Android TV boxes with an RK3328 or RK3318 chip, for example ones whose board is labelled
`RK3318_V1.x` or `RK3328_V2.x`. H96 Max+ boxes with other chips (RK3528, RK3566, Amlogic,
Allwinner) need a different image. Android's *Settings → About* shows the chip.

**Tested so far**, on an H96 Max+ RK3328 (board `RK3328_8D4_V1.1`, Wi-Fi/Bluetooth module
HS2734C, 4 GB RAM) with Android installed, from the box's own diagnostics reports: the card
starts BSPlayer (1.12.1 boot loader), HDMI picture at 1080p, the built-in Wi-Fi joins a 5 GHz
network (1.14.3), YouTube plays, and videos are decoded in hardware (1.14.4). The Bluetooth
chip answers (1.14.4); pairing is not confirmed. Not yet confirmed on a box: the AV jack and
the optical output, Wi-Fi on 2.4 GHz, backup / install / restore of the internal memory. The
device tree comes from Armbian's community build for these boxes; the boot loader is the
Multitool's (below).

1. Download `BSPlayer-<version>-H96MaxPlus-RK3328.img.gz` and flash it to a microSD card
   exactly as above.
2. Put the card in the box's microSD slot, connect the screen to HDMI, and power on. **Android
   stays installed:** Android's own boot loader checks the card first and starts BSPlayer from
   it (since 1.12.1 the card carries its boot loader in the layout Android's loader reads, as
   the Multitool does). Take the card out and the box starts Android again. BSPlayer does
   not touch the internal memory (eMMC) unless you choose *Install* in Settings (below).

   If the box still shows only its Android logo, its loader does not check the card. Then use
   Armbian's free **Multitool** for these boxes (Armbian forum thread "CSC Armbian for
   RK3318/RK3328 TV box boards"): boot it from a second card, **Backup flash** (keep the
   file: it is the only way back to Android), then **Erase flash**; the box then starts from
   whichever card is in it. To return to Android, restore the backup with the Multitool. A box
   that will not start the Multitool either needs the "maskrom" method from the same thread
   (briefly shorting the eMMC clock pad at power-on).
3. The player looks and works as on the other boards. Use a USB keyboard and/or mouse (a
   2.4 GHz "air mouse" with a USB receiver works too); the box's infrared remote is not supported.

Differences from the other boards:
* **Sound outputs** in *Settings*: *HDMI*, *3.5 mm headphone jack* (the box's AV jack: its
  sound channels), *SPDIF* (the optical output), plus USB DACs and Bluetooth devices.
* **Network:** the box's Ethernet port (100 Mbit), a USB Wi-Fi stick (see *Network*), or the
  box's own Wi-Fi chip if it is one of: Broadcom BCM4334 (AP6334, HS2734C), BCM4330, BCM43342
  ("SP6330"), BCM43362, BCM43430, BCM43455, or Realtek RTL8703BS/8723BS/8723CS/8723DS/8821CS/
  8822BS/8822CS (since 1.13.1). Confirmed on a box: the BCM4334 in an HS2734C module, on a
  5 GHz network (1.14.3); the others are not confirmed. A Broadcom chip needs a settings file
  that fits the module it sits in, and boxes differ: the image has the files of the common
  BCM4334 modules, also looks for Android's own file in the internal memory, and tries them in
  turn until a join gets through; the one that worked is kept (`boxwifi`; *Network* shows
  which file is in use). Boxes have many different chips: when there is no Wi-Fi, *Network*
  shows a line "Built-in Wi-Fi chip:" with the chip's name and whether a driver took it.
  SSV6051P, ESP8089 and RTL8189ES/FS have no Linux kernel driver: use a USB Wi-Fi stick or the
  cable with those.
* **Bluetooth:** the Broadcom modules' own (BCM4334, BCM4330; since 1.14.1), otherwise a USB
  Bluetooth dongle as on the Orange Pi. Which processor pins switch the module's Bluetooth
  half on is not documented and differs between boards, so a tool (`boxbt`) tries the known
  settings at start and keeps the one the chip answers with. On the HS2734C box the chip
  comes up as an adapter 8 s after power-on and a phone pairs (1.14.5). Music from the phone
  came out as clicks: the chip's serial port ran at 115200 baud, too slow for music. 1.14.6
  runs it at 1,500,000 baud, and the phone's music is clear (confirmed on the box). The other
  direction, the box playing to a Bluetooth speaker, stalls: the speaker is seen at a very weak
  signal (-76 dBm); the cause is not found yet, and 1.14.8's report measures the link.
* **Videos:** since 1.14.4 H.264, HEVC, VP9, VP8 and MPEG-2 are decoded by the RK3328's
  hardware decoders (the kernel's `rkvdec` and `hantro` drivers, through FFmpeg's V4L2
  "request" decoders from LibreELEC), and the decoder's pictures are shown by the display
  chip's video layer without a copy. A video the hardware does not take is decoded by the
  processor from its first picture on, as before. Confirmed on a box with 720p and 1080p
  H.264 from YouTube; about 4 % of the pictures were dropped there, most of them at the
  display (1.14.5 counts them by cause). 1.14.6 removes three causes in the player; the
  result on the box is not yet confirmed. *Settings* -> *Videos: hardware decoding* turns it off.
* **Connect to a computer** (1.14.7, not yet tried on a box): *Settings* -> **Connect to a
  computer (USB 2 socket)**, then join the box's USB 2 socket and a PC with an A-to-A cable.
  The PC gets a new network adapter and a serial port. Open `http://192.168.77.1` on the PC:
  it lists the box's logs, and `/report` writes and shows a new diagnostics report. While the
  row is on, sticks and controllers do not work in that socket (the other socket is not
  changed); select the row again to switch back. If the PC sees nothing, try the box's other
  socket.
* **Statistics:** *Settings* -> **Show system statistics** puts a small panel in the corner
  of every screen, also over a video: processor load in total and per core, its speed and
  temperature, memory, and for a video its size, decoder, whether the video layer or the
  processor draws it, and pictures shown and dropped. One coloured line answers "is hardware
  decoding in use for this video": green *WORKING*, yellow while it is being tried or when it
  is off in the settings, red *NOT in use* with the reason in the lines below. Under it are
  the player's newest log lines about the video, as they happen, and the dropped pictures by
  cause: the decoder was late, the data came late (network, drive), or two pictures were due
  at once at the display. (The panel is on all boards.)
* **Dreamcast** games are not available: the box's Mali-450 GPU cannot run Flycast. Game Boy,
  Game Boy Color and Cab Rush work.
* **Boot settings** are in `extlinux/extlinux.conf` on the boot partition, as on the Orange Pi.
* **Serial console:** UART pads on the box's board (if any), **1,500,000 baud** (`ttyS2`).

#### Installing BSPlayer in the box (no card needed afterwards)
On this box *Settings* has three more rows, near the bottom. They work while BSPlayer runs
from the microSD card, and each asks before it starts. **Not yet confirmed on a box** (a first
try with 1.14.4 was stopped while the install was still searching the internal memory, see
step 2).

1. **Back up the box's system (Android).** Plug in a USB drive first (FAT32, exFAT or NTFS).
   The whole internal memory is copied, compressed, to the folder `BSPlayer-backup/emmc-001`
   on the USB drive or card with the most free space. It takes up to an hour, and needs
   between a few GB and the full size of the internal memory, depending on how full Android
   was. The player keeps working meanwhile; do not unplug the drive. Keep the backup: it is
   the only way back to Android.
2. **Install BSPlayer to the internal memory.** This **erases Android** and everything else
   in the internal memory, then copies BSPlayer from the card (under a minute) together with
   your settings. The message on the screen shows each step and the percentage of the system
   copy. On a box whose Wi-Fi has not joined a network yet, the install first searches the
   internal memory for Android's Wi-Fi settings files, because they are gone afterwards: it
   shows how far the search is, and goes on after 15 minutes at most (on the tested box the
   search reads about 4 MB a second). Shut down, take the card out and switch on: the box starts BSPlayer by
   itself. The rest of the internal memory becomes the MUSIC partition on the first start;
   music still comes from USB drives, as nothing can be copied onto that partition yet.
3. **Restore the box's system from the backup.** Start the box from the BSPlayer card again
   (a card in the slot always starts instead of the internal memory), plug in the drive with
   the backup, and choose this row: the newest backup is written back, and the box is as it was.

To update BSPlayer in the box, start from a card with the new version and install again.

What the install does, for the cautious: the box's own boot loader (Rockchip miniloader) is
kept, since it is the one known to start this box and it always looks at the card first, so a
BSPlayer card keeps working even if the installed system should not start. U-Boot, the kernel
and the system are copied from the card, and Android's partition table (GPT) is replaced. The
backup's parts are plain gzip files: joined in order (`copy /b emmc.img.gz.001+emmc.img.gz.002
emmc.img.gz`) they are one image the Multitool can restore too.

### Datawind UbiSlate 7DC Star (experimental)

A 7 inch Android 4.4 tablet: MediaTek MT8312C (MT6572 family), two Cortex-A7 cores, 512 MB RAM,
800x480. **Untested on hardware**, and not part of the releases yet. BSPlayer starts from the
recovery partition with the tablet's own kernel; Android stays installed. Installing, the blink
codes and going back: [INSTALL.md](br2-external/board/ubislate7dcstar/INSTALL.md).

| Feature | Status |
|---|---|
| Start from the recovery partition | written, untested on hardware |
| Screen, touch, volume and power keys, backlight | written, untested on hardware; screen and touch simulated on a PC |
| Music from the internal storage or an SD card (list, covers, tags) | written, untested on hardware |
| Diagnostics report (by itself after each start) | written, untested on hardware |
| Sound (speaker, headphones) | not yet: phase 2. The tablet has no ALSA |
| Wi-Fi, YouTube | not yet: phases 3 and 5 |
| Bluetooth | not yet: phase 4. The kernel has no Bluetooth |
| Video | software decoding only, not measured: phase 5 |
| Retro Games (Game Boy, Cab Rush) | included, untested on hardware, silent until phase 2 |
| Android Auto, Dreamcast | not on this board |

### Supported storage and formats
* File systems: FAT32, exFAT, NTFS, ext4 (HFS+ as a module). All are mounted **read-only**, so
  unplugging a drive at any moment cannot damage it.
* Audio: MP3, FLAC (up to 24-bit/192 kHz, resampled to 44.1/48 kHz), Ogg Vorbis, Opus, WAV,
  AAC/ALAC in `.m4a`, plus `.m3u`/`.m3u8` playlists.
* Album art: embedded pictures, or `cover.jpg` / `folder.jpg` / `front.png` … in the album folder.
* Video (new in 1.5.0): MP4, MKV, MOV, WEBM, AVI, TS, MPG, 3GP with H.264, HEVC, VP8, VP9,
  MPEG-4 or MPEG-2 pictures and AAC, MP3, AC-3, E-AC-3, DTS, Opus or Vorbis sound. Subtitles from
  `.srt` files next to the video (`Movie.srt`, `Movie.en.srt`, …) or text subtitles inside the file.
  On the Raspberry Pi 3B, H.264 up to 1080p30 is decoded by the GPU; other formats are decoded
  in software and play smoothly up to about 720p (480p for VP9). The picture is shown and scaled
  by the display hardware (a video plane), not copied by the processor. BSPlayer warns before
  playing a video that is too demanding.

### Keyboard

| Key | Action | Key | Action |
|---|---|---|---|
| Space | Play / pause | S | Shuffle on/off |
| → / ← | Next / previous track | R | Repeat: all → one → off |
| ↑ / ↓ | Volume up / down | | |
| Shift + → / ← (or `.` `,`) | Seek ±10 s | Enter | Play / open selection |
| Shift + ↑ / ↓, PgUp/PgDn, Home/End | Move in lists | Backspace | Folder up |
| 1 – 9, 0, Tab | Switch view (1 = Home, 2 = Now Playing, 3 = Library, 4 = Videos, 5 = Retro Games, 6 = YouTube, 7 = YouTube Music, 8 = Android Auto, 9 = Folders, 0 = Settings) | A | Add selection to the queue |
| X | Stop | Del | Remove from queue / delete playlist |
| Esc | Back to Home | | |
| M | Mute | P (Queue view) | Save queue as a playlist |
| O | Cycle audio output | C (Queue view) | Clear the queue |
| F5 | Rescan library | +/− , media keys | Volume, play, next, … |
| E | Equalizer on/off | T / Shift+T | Next / previous theme |

The arrow-key behaviour follows the specification (↑/↓ = volume). *Settings → Arrow keys* can
switch ↑/↓ to plain list navigation. The mouse works everywhere: click to select, double-click
to play, drag the progress or volume bar, use the wheel to scroll (or change volume over the
bottom bar), and right-click to go up a folder. Touch screens behave like a mouse.

In the **Equalizer** view, ←/→ select a band, ↑/↓ change its gain by 1 dB, Enter (or E
anywhere) turns the equalizer on/off, P steps through the presets and 0 resets to flat.
Shift+←/→ still seeks. With the mouse, drag a slider, click a preset, or use the wheel on
the selected band.

### Videos
Open **Videos** (key 3): a grid of thumbnails of every video on the connected drives. The chips
on top filter by folder (F cycles them) or show **Continue watching**. The arrow keys move
through the grid and Enter plays. Starting a video pauses the music; it stays paused, at the
same position, when the video ends.

| Key (while a video plays) | Action | Key | Action |
|---|---|---|---|
| Space | Play / pause | ← / → | Back 10 s / forward 30 s |
| ↑ / ↓, +/− | Volume | N / P | Next / previous video in the folder |
| A | Next audio track | S | Next subtitles (or off) |
| F | Fit / fill / stretch the picture | O or Tab | Options (audio track, subtitles, picture, audio delay) |
| Enter | Show / hide the controls | Esc, Backspace, X | Back to the Videos grid |

Touch and mouse: tap the picture to show or hide the controls, double-tap the left or right
third to seek 10 s back or 30 s forward, drag the progress bar to seek. A video you stop
before the end continues from there next time (BSPlayer asks first; see *Settings → Videos:
resume*). At the end, the next video in the same folder starts after a 5-second countdown.
Thumbnails are cached on the settings partition (at most 4 MB).

In the **Themes** view, the arrow keys (or a click, or the mouse wheel) move through the theme
cards and apply each theme instantly.

### YouTube and YouTube Music
Two views search and play YouTube; they need an internet connection (see *Network* below).
Type with the on-screen keyboard (tap or click the search box) or a USB keyboard.

* **YouTube** (key 4): a grid of videos with thumbnails. Type a search and press Enter; the arrow
  keys move through the results, Enter plays a video fullscreen (the same player and controls as
  for your own videos; it remembers where you stopped). **A** adds just the sound to the music queue.
* **YouTube Music** (key 5): songs, like the Library. Enter plays the chosen song and queues the
  other results after it; A adds a song to the queue. Shuffle, repeat, the equalizer and Bluetooth
  speakers work as for your own music.
* **/** jumps to the search box from anywhere in these views (or click it, or ↑ from the first
  result). Esc leaves the search box.
* **On-screen keyboard:** comes up at the bottom when you tap or click the search box, or the
  Wi-Fi password field. ⇧ capitalises the next letter (tap it twice: caps lock), ?123 switches to
  digits and symbols, ⌫ deletes, ⌨ hides the keyboard, and Search (Connect for Wi-Fi) finishes.
  Typing on a real keyboard hides it.
* *Settings → YouTube: video quality* limits the picture size (automatic: 720p on the Raspberry Pi
  3B and 480p on the RK3328 TV box, 1080p on the Orange Pi 5 Plus). Pictures are H.264, which the Pi decodes in hardware.
* *Settings → YouTube Music: sound quality* picks the songs' stream: standard (AAC, 128 kbit/s,
  the default), high (Opus, about 160 kbit/s) or data saver (about 50 kbit/s, for a phone
  hotspot). It applies from the next song.
* YouTube changes its site from time to time and then needs a newer **yt-dlp** (the program that
  finds the streams). *Settings → YouTube: update support* downloads the newest one (kept on the
  card, active after a restart).
* **"YouTube bot check"**: YouTube sometimes answers *"Sign in to confirm you're not a bot"*.
  The player then tries other ways of asking automatically (and remembers the one that worked).
  If it still fails:
  1. *Settings → YouTube: update support*, then restart the player.
  2. Still blocked: give the player your YouTube cookies. On a PC, sign in to youtube.com in a
     browser (a spare Google account is safer: YouTube can restrict an account that is used like
     this), export the cookies for youtube.com in *Netscape cookies.txt* format with a browser
     extension, and save the file as **`youtube-cookies.txt`** on a USB drive or the card's MUSIC
     partition. The player copies it to the card the next time it plays a video and uses it from
     then on. Cookies expire after a while: replace the file if the message comes back. The file
     gives access to that Google account: delete it from the USB drive afterwards.

Notes: the first search after power-on takes longer on the Raspberry Pi 3B (the YouTube support
starts in the background, and the clock must be set from the internet first). Age-restricted and
private videos, and anything that needs a sign-in, cannot be played. Playing YouTube outside
YouTube's own apps is not allowed by YouTube's terms of service; that is your decision.

### Retro Games: Cab Rush, Game Boy, Game Boy Color and Dreamcast
**Retro Games** (key 5) has a built-in arcade game, **Cab Rush**, plays Game Boy (`.gb`) and
Game Boy Color (`.gbc`) games, with sound, on the built-in emulator, and on the Orange Pi 5 Plus
runs your own Dreamcast and NAOMI games in **Flycast** (new in 1.11.0). Games run offline: nothing
is streamed.

**Cab Rush** is an original top-down arcade taxi game, always there, no download needed. People wave
at the kerb; stop next to one to pick them up, then race to where they want to go (the arrow and the
map at the bottom show the way) before their patience bar runs out. Quick rides pay more and add
time to the clock (*Speedy* +5 s, *Good* +3 s); consecutive quick rides build a combo that raises
every fare. Close passes by other cars and long drifts (brake while turning at speed) pay small tips.
When the clock stops you get a rank from E to S, and the best score is kept. Controls: Up or A
accelerates, Down or B brakes and then reverses, Left / Right steer, Start begins a game, Select is
the horn; on a touch screen the same buttons appear over the picture. The city, the cars and the
sounds are BSPlayer's own.

* **The free library:** with a network connection, press **Download library** (or D) once. BSPlayer
  fetches the Homebrew Hub collection (hh.gbdev.io): new games, demos and tools made for the Game
  Boy by its homebrew community, about 1,370 entries (about 930 of them games), each with a
  screenshot. It is about 250 MB and goes to the music drive, in `Games/Homebrew Hub/`, so the
  drive needs some free space and must be writable (FAT32, exFAT, NTFS or ext4). *Update* later
  fetches only what is new. After that the library works without a network.
* **Why a download and not built in:** most entries on Homebrew Hub do not say under which licence
  they may be passed on, so BSPlayer cannot put them in its image. Downloading them for yourself
  from the site is how they are meant to be played.
* **Your own games:** put `.gb` / `.gbc` files in a folder called `Games` or `ROMs` on the drive.
  Only use games you own or that are free to play. Game Boy Advance games are not supported.
* **Finding games:** search by title, developer or tag; filters for Recent, Game Boy, Game Boy
  Color, Dreamcast, Games only, Demos and tools, and your own games (F cycles them).
* **Dreamcast and NAOMI (Orange Pi 5 Plus only):** the image has [Flycast](https://github.com/flyinghead/flycast),
  the open-source Dreamcast emulator, but no games and no BIOS: you bring your own copies.
  Put disc images (`.chd`, `.gdi` with its track files, `.cdi`, or `.cue` with `.bin`) in `Games` or
  `ROMs` on the drive; they show up with a *DREAMCAST* badge and open in Flycast. NAOMI and
  Atomiswave ROM sets (`.zip`) are listed when they sit in a folder whose name contains *naomi*,
  *arcade* or *dreamcast*, and need their BIOS set (`naomi.zip`) in the same folder. Dreamcast
  discs boot without a BIOS (Flycast has its own); put `dc_boot.bin` / `dc_flash.bin` next to the
  game or in a `bios` folder beside it if you want the real one. Flycast's settings, VMU files and
  save states live in `/data/tinymusic/games/dreamcast`. While a game runs Flycast has the whole
  screen, the keyboard, the game pads and the sound output: **Tab** opens its menu (settings,
  controller mapping, save states, *Exit*), and **holding Esc or a pad's Home button for a second**
  brings you back to BSPlayer. Its default keys: arrows = D-pad, X / C / S / D = A / B / X / Y,
  Enter = Start, F / V = triggers, I / J / K / L = analog stick; USB game pads are mapped
  automatically. Dreamcast emulation needs the Orange Pi's Mali-G610 GPU (Mesa panfrost, the
  panthor kernel driver): the Raspberry Pi 3B does not list these files. Frame rates on the board are
  not measured yet.
* **Controls:**

  | Game Boy | Keyboard | Game pad |
  |---|---|---|
  | D-pad | Arrow keys | D-pad or left stick |
  | A | X, K or Space | right button (B / ○ / A on Nintendo pads) |
  | B | Z, J or Alt | bottom button (A / ✕ / B on Nintendo pads) |
  | Start | Enter | Start / Options / + |
  | Select | Backspace, Tab or Right Shift | Select / Share / − |
  | Menu (resume, restart, quit) | Esc or F1 | Home / PS / guide button |

  USB game pads (Xbox, PlayStation, Switch Pro and most generic pads) also move through the menus.
  On a touch screen, buttons appear around the game. +/− change the volume.
* **Saving:** in-game saves (battery saves) are kept in `/data/tinymusic/games/saves`. Quitting keeps your place
  in the 12 most recent games: they continue where you stopped, also after a power cut.
* Music pauses while you play and continues after you quit.
* The emulator is **Peanut-GB** (MIT) with the **minigb_apu** sound chip (MIT). A few games that need
  rare cartridge hardware (camera, rumble, infrared, MBC6/7) may not run.

### Android Auto: maps and navigation from your phone
BSPlayer works as an Android Auto car screen. Connect an Android phone with a USB cable and the
phone's car screen appears full screen: **Google Maps** with live turn-by-turn navigation, voice
guidance, traffic and re-routing, destination search, and other Android Auto apps (Waze, music and
podcast apps, messages).

* **Location and internet come from the phone**: its GPS and its mobile data (or Wi-Fi). The
  player itself needs no internet and no GPS receiver for navigation.
* **You need:** an Android phone with Android Auto (built into Android 10 and newer; older phones:
  install the *Android Auto* app), and a USB **data** cable (charge-only cables do not work).
  Any USB port of the Raspberry Pi 3B or the Orange Pi 5 Plus.
* **First time:**
  1. Plug the phone in and unlock it. Allow Android Auto when it asks (and allow its permissions).
  2. If nothing happens: on the phone open *Settings → Connected devices → Connection preferences →
     Android Auto* (or the Android Auto app), scroll down and tap **Version** ten times to unlock
     developer settings. Then, in the ⋮ menu, open **Developer settings** and turn on
     **Unknown sources** (BSPlayer is not a certified car screen). Unplug and plug the phone in again.
* **Using it:** the screen opens by itself when the phone connects; **8** or *Android Auto* in the
  menu shows its status. Touch works like on the phone (a mouse works too: click and drag). Keyboard:
  Enter select, Backspace back, H home, Space play/pause, N / B next / previous, ↑/↓ or +/− volume.
  **Esc** or right-click goes back to BSPlayer; navigation keeps talking while you use the player
  (playing your own music or a video takes over the sound until you open Android Auto again).
  *Exit* in Android Auto's app list also returns to BSPlayer.
* The sound (music, navigation voice) plays through the output chosen in *Settings*, with the
  volume and the equalizer, including Bluetooth speakers.
* Picture size: 800×480 on screens below 720 lines, 1280×720 otherwise (scaled to fill the screen).
* **Not yet supported:** wireless Android Auto, the microphone ("Hey Google", voice search, phone
  calls), steering-wheel or rotary controllers.
* Set your destination before you drive; use voice guidance while driving.
* BSPlayer uses the open-source **aasdk** library for the Android Auto protocol and the head-unit
  certificate that project publishes. It is not certified by Google, and a future Android Auto
  update could stop it from working. Problems: make a diagnostics report (it includes the
  Android Auto log, `bsp-aa.log`).

### Network
Open **Network** in the menu.

* **Ethernet:** plug in the cable; the address comes automatically (DHCP). Raspberry Pi 3B:
  built-in port. Orange Pi 5 Plus: either 2.5G port. RK3328 TV box: its 100 Mbit port. USB
  Ethernet adapters (Realtek, ASIX) work too.
* **Wi-Fi:** the list shows the networks around; Enter (or tap) on one and type its password.
  Saved networks reconnect after a reboot; Del or *Forget* removes one. The Raspberry Pi 3B has
  Wi-Fi built in, and so do the RK3328 TV boxes whose chip has a driver (see the TV box section).
  On the Orange Pi 5 Plus, and on a TV box without a supported chip, use a USB Wi-Fi adapter
  (Realtek RTL8188/8192/8811/8821/8822, MediaTek MT7601U/MT7610U/MT7612U, Ralink RT5370 and
  similar). Orange Pi's M.2 Wi-Fi card is not supported yet.
* The time is set from the internet (needed for secure connections). Nothing on the player is
  reachable from the network: no remote login, no web page.

### Bluetooth
Open **Bluetooth** in the menu.

* **Play from your phone (Bluetooth speaker mode):** tap *Make visible to phones*, then pick
  **BSPlayer** in your phone's Bluetooth settings. It stays visible for 3 minutes. BSPlayer shows a
  6-digit pairing code: check that the phone shows the same code and confirm on both (Enter or
  *Pair* on BSPlayer). When the phone
  starts playing, BSPlayer switches to it automatically and shows the track from the phone.
  Space, ←/→ and the on-screen buttons pause and skip on the phone. Volume, equalizer and the
  chosen output (3.5 mm/HDMI) apply. Your library resumes from where it was when you press Space
  after the phone stops.
* **Play to Bluetooth speakers or headphones:** switch them to pairing mode, tap
  *Find speakers & headphones*, then select them in the list. BSPlayer pairs, connects and plays
  through them. Next time they reconnect automatically, and buttons on the headphones control
  playback. If they disconnect, sound returns to the default output.
* Enter/tap on a device: pair / connect / disconnect.
* **Forget a device** (reset its pairing): tap the red *Forget* button on its row, or select it
  and press Del. **Forget all devices** (top of the Bluetooth menu) removes every pairing at once.
  Then also remove BSPlayer from the phone's own Bluetooth list before pairing again: a phone that
  still remembers the old pairing usually fails with "authentication error".
* Pairing is only accepted while BSPlayer is visible, or for a device you started pairing from
  the menu. Pairings are stored on the settings partition and survive reboots.
* The Bluetooth menu shows whether the **pairing agent** and the **audio receiver** are ready. If
  either says "not ready", pairing or phone audio will fail: see *Troubleshooting* below.

### Troubleshooting: diagnostics report
*Settings* -> **About BSPlayer** shows which release is running: version, release date, board,
build date, system, and the headline of the release.

Plug in a USB drive (FAT32, exFAT or NTFS), then *Settings* -> **Save diagnostics report**. After
about 15 seconds the screen says where `bsplayer-report.txt` was saved: on every plugged-in USB
drive, on the SD card's MUSIC partition and on its boot partition. Shut down from *Settings*
before unplugging, then open the file on a PC. The USB drive is the easiest: Windows does not
always give the SD card's partitions a drive letter. It contains the detected input and touch
devices, the USB devices, the Bluetooth state and logs (`bluetoothd`, `bluealsa`), the network
state, the display and its video layer, the video decoders, the player log (with a line per
video: decoder, pictures shown and dropped by cause, decode and display times) and the kernel
log; on the TV box also the Wi-Fi settings files tried, the Wi-Fi chip's join steps, the
Bluetooth pin search and the serial port's counters. No serial cable needed.

### Touch screens
Touch works everywhere: tap a song or folder to play/open it, drag a list to scroll, drag the
progress, volume and equalizer sliders. The layout adapts down to 480×320.

| Screen | What to do |
|---|---|
| Official Raspberry Pi 7" touch display (DSI) | Nothing: detected automatically |
| HDMI touch monitors, Waveshare 5" / 7" / 10.1" **HDMI** LCDs | Connect the screen's **Touch** micro-USB port to a Pi USB port (touch does not go over HDMI). If the picture is wrong, add e.g. `video=HDMI-A-1:1024x600@60` to `cmdline.txt` |
| Waveshare 7" DSI LCD **(C)** 1024×600 / 10.1" DSI LCD (C) | Uncomment `dtoverlay=vc4-kms-dsi-waveshare-panel,7_0_inchC` (or `10_1_inch`) in `config.txt` |
| Waveshare 5" / 7" DSI LCD 800×480 (no "C") | Works like the official display; if not detected, uncomment `dtoverlay=vc4-kms-dsi-7inch` |
| 3.5" SPI LCDs on the GPIO header (ILI9486 + XPT2046, e.g. Waveshare 3.5" (A), PiScreen) | Uncomment `dtoverlay=piscreen,...` in `config.txt` |

`config.txt` is on the boot partition: open the SD card on any PC. All Raspberry Pi overlays are on
the card, so other screens can be enabled the same way (copy a vendor `.dtbo` into `overlays/` if
needed). *Settings* shows which touch device was found ("Touch: …"); "no touch screen detected" means
the touch cable/overlay is missing, not a calibration problem.
If touches land in the wrong place, change **Settings → Touch orientation**
(normal, rotated 90/180/270°, mirrored or swapped).

**Settings → Layout** has two more layouts besides the standard one:

* **Car**: everything is drawn 1.4 times larger, five large buttons at the left (Home, Playing,
  Music, Videos, Phone) replace the menu list, and the bar at the bottom has large previous /
  play / next and volume − / + buttons. The other menus open from Home.
* **TV box**: everything is drawn 1.25 times larger and the menu list is gone: with a remote
  control, Home is the menu (arrows move, OK opens, Back returns to Home).

**Touch does nothing (HDMI touch screens): Settings → Touch screen test.** Use a USB keyboard or
mouse to open it. It shows:

* the **USB touch controllers** (a TOUCH badge marks the ones that say they are touch screens), the
  kernel driver each one has now, and how many events it sent;
* every **input device** with a live dot and its latest event: if nothing counts up when you touch
  the screen, the touch never reaches Linux;
* a **touch area**: dots appear where BSPlayer sees your finger, with the raw coordinates.

Pick another driver for the controller and touch the screen again:

| Driver | For |
|---|---|
| Automatic | what Linux picks by itself |
| Multitouch | most HDMI touch screens (hid-multitouch) |
| Multitouch (Windows 8) / (eGalax) | controllers that need those hid-multitouch settings |
| Generic HID | single touch, like a mouse that jumps (hid-generic) |
| eGalax USB | older eGalax / Waveshare controllers (usbtouchscreen) |

A driver you try goes back by itself after 15 seconds unless you press **Keep this driver**
(or Enter), so a wrong choice cannot leave you without input. A kept driver is saved in
`/data/tinymusic/touch-drivers.txt` and set again at every start and whenever the screen is plugged in.
To start over, choose *Automatic* and keep it. The diagnostics report includes what the test did.

### Themes
16 colour themes. Each palette meets WCAG 2.1 contrast levels: body text at least 7:1, secondary
text 4.5:1, accents and icons 3:1.

![Themes](docs/themes/themes-overview.png)

Emerald Dark (default) · Midnight Blue · AMOLED Amber · Daylight (light) · Synthwave · Vinyl
Copper · Nord Frost · Dracula · Solarized Dark · Gruvbox · Ocean Teal · Crimson Night · Forest
Moss · Sakura (light) · Latte (light) · High Contrast.
The images are layout previews; CI renders real screenshots of every theme
(`*-theme-NN-<id>-library.png` and `*-now-playing.png` in the `ui-screenshots` artifact).

### Views
Home (a dashboard: what is playing, the last game, a tile with the status of every menu) ·
Now Playing (art, title, artist, album, format, duration, up next) · Library (all tracks) ·
Videos (thumbnail grid) · Retro Games · YouTube · YouTube Music · Android Auto · Folders (browse drives) · Queue · Playlists ·
Devices (connected storage) · Bluetooth · Network (Ethernet, Wi-Fi) · Equalizer
(10 bands from 31 Hz to 16 kHz, ±12 dB, presets: Flat, Bass boost, Treble, Vocal, Rock, Pop,
Jazz, Classical, Electronic, Loudness) · Themes · Settings (audio output 3.5 mm/HDMI/USB, arrow-key
mode, video options, rescan, restart, shut down, system info).

The player remembers volume, shuffle, repeat, output, the queue and the **exact position** in
the current track, plus the equalizer curve and the theme. After a power cut or reboot it resumes as soon as
the drive is detected.

---

## 2. Building

Requirements: Linux x86-64 (or Docker), about 15 GB of free disk space, and 1–2 hours for the
first build (most of it is the cross-toolchain and kernel).

```sh
./build.sh                       # Raspberry Pi 3B (default board)
./build.sh --board opi5plus      # Orange Pi 5 Plus
./build.sh --board h96maxplus    # H96 Max+ / RK3328 TV boxes
./build.sh --board ubislate7dcstar   # UbiSlate 7DC Star (makes a zip, not a card image)
./build.sh docker                # same, inside the reproducible Docker image
BOARD=opi5plus ./build.sh docker
./build.sh boards                # list the supported boards
```

Outputs in `output/<board>/deploy/` (`<IMG>` = `BSPlayer-<version>-RPi3B`, `BSPlayer-<version>-OrangePi5Plus`
or `BSPlayer-<version>-H96MaxPlus-RK3328`, the version from `VERSION`):

| File | Content |
|---|---|
| `<IMG>.img` | Bootable microSD image |
| `<IMG>.img.gz` | Compressed image (flash this) |
| `BSPlayer-<version>-Source.zip` | Complete source tree |
| `SHA256SUMS-<version>-<board>`, `*.sha256` | Checksums |
| `tinymusicos_defconfig` | Fully merged Buildroot configuration |
| `linux.config`, `busybox.config` | Final kernel / BusyBox configurations |
| `config.txt`, `cmdline.txt` / `extlinux.conf` | Boot configuration (Raspberry Pi / Orange Pi) |
| `size-report-<version>-<board>.txt` | Measured image, rootfs, kernel and module sizes |

Other commands: `./build.sh [--board B] configure | image | package | menuconfig | linux-menuconfig | clean`.
Pin a different Buildroot release with `BUILDROOT_VERSION=2024.02.x ./build.sh`.

The Orange Pi 5 Plus build uses Buildroot's 64-bit toolchain, the mainline **Linux 7.3**
kernel (`arm64` defconfig trimmed to Rockchip by `board/opi5plus/linux.fragment`, upstream
`rk3588-orangepi-5-plus` device tree). The boot loader is not built: the image carries
Armbian's prebuilt `u-boot-rockchip.bin` (U-Boot 2026.01, TF-A 2.13, Rockchip DDR init v1.20),
written at 32 KiB on the card. See `board/opi5plus/u-boot/README.md` for why and for its sources.

The RK3328 TV box build is the same 64-bit toolchain and Linux 7.3 kernel
(`board/h96maxplus/linux.fragment`) with BSPlayer's own device tree
`board/h96maxplus/rk3328-h96-max-plus.dts`, a mainline version of Armbian's `rk3318-box` tree.
The boot loader is the Multitool project's, in Rockchip's legacy layout so that Android's
loader on the box can start it from the card: `idbloader.img` (Rockchip DDR init and
miniloader, 32 KiB), `uboot.img` (U-Boot 2021.07, 8 MiB) and `trust.img` (Rockchip BL31,
12 MiB); see `board/h96maxplus/u-boot/README.md`. This board's FFmpeg (4.4, Buildroot's) is
patched for the hardware decoders: `board/h96maxplus/br-patches/ffmpeg` has LibreELEC 11's
V4L2 "request" patch and one of BSPlayer's own that finds the decoder without libudev (the
image uses mdev). `board/h96maxplus/WIFI.md` is the working log of the box's Wi-Fi and
Bluetooth: what each report showed and what was changed.

The UbiSlate 7DC Star build has no kernel: the tablet's own Linux 3.4.67 is used. Buildroot makes a
32-bit toolchain for the Cortex-A7 (hard float, NEON, VFPv4, musl) with 3.4.67 headers, and the root
filesystem as squashfs (gzip) and as ext4. `board/ubislate7dcstar/PORTING.md` lists every package
against the 3.4 kernel and the sources the hardware facts come from.

`build.sh` fetches the Mesa source for the Orange Pi image itself, from three servers in turn
with a checksum (1.14.4): the 1.14.3 Orange Pi image failed to build because the one server
Buildroot asks did not answer.

### GitHub Actions
`.github/workflows/build.yml`:

| Trigger | What runs |
|---|---|
| Push to `master`/`main`, pull request | **player** job only (about 5 min) |
| Push a `v*` tag | **player** + **android-auto** + **image** (the three boards in parallel, 1 - 1.5 hours) + **release** with all files |
| *Actions → Build BSPlayer → Run workflow* | **player** + **image** (artifacts, no release) |

1. **player**: compiles the player on Ubuntu, generates test tracks in every format, runs
   `--decode-test`, `--eq-test` and `--render-test` (every view and every theme at 1080p and
   720p). The PNG screenshots are uploaded as the `ui-screenshots` artifact.
2. **image**: one job per board, in parallel. Builds the full OS inside the Dockerfile image,
   with download and ccache caching per board. It writes the size report to the job summary,
   runs a non-blocking QEMU boot smoke test (Raspberry Pi only), and uploads the image,
   checksums, configs and source zip.
3. **release** (tags only): publishes the files of every board that built successfully.

A newer push to the same branch or tag cancels the older run that is still in progress.
To release: `git tag v1.2.0 && git push origin master v1.2.0` (one image build, for the tag).

### Repository layout
```
build.sh, Dockerfile, VERSION
CHANGELOG.md                     what changed in each version (becomes the release description)
.github/workflows/build.yml      CI: tests, images, releases
.github/workflows/release-notes.yml, release-notes.sh   release descriptions from CHANGELOG.md
br2-external/                    Buildroot external tree
  configs/tinymusicos.fragment   Buildroot config shared by all boards
  board/common/                  shared by all boards:
    busybox.fragment             BusyBox applets
    post-build.sh                rootfs trimming
    rootfs-overlay/              rcS/rcK, fstab, mdev.conf, automount, Bluetooth, launcher
  board/rpi3b/                   Raspberry Pi 3B: board.conf, buildroot.fragment,
                                 linux.fragment, config.txt, cmdline.txt, post-image.sh, inittab
  board/opi5plus/                Orange Pi 5 Plus: board.conf, buildroot.fragment,
                                 linux.fragment, extlinux.conf, post-image.sh, inittab
  board/h96maxplus/              RK3328 TV boxes: the same files plus the device tree,
                                 boxtool (backup / install / restore of the internal memory),
                                 boxwifi (picks the Wi-Fi chip's settings file), boxbt (finds
                                 the Bluetooth chip's pins), br-patches/ (FFmpeg hardware
                                 decoders), patches/linux/, WIFI.md
  board/ubislate7dcstar/         UbiSlate 7DC Star (experimental): board.conf, buildroot.fragment,
                                 initramfs/init, tools/ (mtkboot.py, mkramdisk.py), INSTALL.md,
                                 PORTING.md, its own disk.sh, mount-data and music-partition
  package/tinymusic/             Buildroot package for the player
  package/bsp-aa/                Buildroot package for the Android Auto helper (pins aasdk)
src/player/                      the player (C)
src/aa/                          bsp-aa, the Android Auto helper (C++, GPL-3.0, uses aasdk)
tests/host-test.sh, qemu-smoke.sh, youtube-live.py
tests/boxtool-test.py, boxwifi-test.py, boxbt-test.py   the TV box tools, on image files and a simulated box
tests/ubislate-test.sh, mtkboot-test.py, fake-mtkfb.c   UbiSlate 7DC Star: boot image tools, stand-in for its screen and touch panel
tests/aa-build.sh, fake-bsp-aa.py   Android Auto: helper build + smoke run, fake phone for the UI test
```

---

## 3. Design

**Boot path.** The firmware loads `zImage`; drivers needed for booting are built in. Root is a
read-only **squashfs** (zstd). BusyBox init runs a single `rcS`: mount tmpfs, start mdev, mount
`/data`, start the network script (`/usr/lib/tinymusic/network`: DHCP with BusyBox `udhcpc`,
`wpa_supplicant` for Wi-Fi, `ntpd` for the time), D-Bus and Bluetooth, the watchdog, then the player.

**YouTube.** The player starts `/usr/lib/tinymusic/ythelper.py` (Python 3.11) on first use and
keeps it running. The helper uses **yt-dlp** as a library (QuickJS solves YouTube's JavaScript
challenges) for searches, thumbnails and stream addresses. It also serves the streams to the player
over a local HTTP connection (127.0.0.1), fetching them from YouTube in 4 MB pieces, so FFmpeg only
needs plain HTTP. YouTube videos have separate picture and sound streams: the audio engine opens
both and keeps them in step. Queue entries are `ytm:<id>` (sound) and videos `yt:<id>`.

**Storage layout.**

| Partition | FS | Size | Purpose |
|---|---|---|---|
| (raw) | | 16 MiB | Orange Pi: U-Boot at 32 KiB; TV box: idbloader at 32 KiB, U-Boot at 8 MiB |
| p1 | FAT32 | 48 MiB (Pi) / 64 MiB (Orange Pi, TV box) | firmware, kernel, DTB, overlays, `config.txt` / `extlinux.conf` |
| p2 | squashfs | ~image | root file system, never written |
| p3 | ext4 | 16 MiB | settings, queue, playlists (`/data`) |
| p4 | FAT32 "MUSIC" | rest of card | created on first boot |

**Reliability.**
* The root file system is read-only and the boot partition is never mounted, so a power cut
  cannot corrupt the system.
* Settings are written atomically (temp file → `fsync` → `rename` → directory `fsync`) on ext4
  with a journal, and only when something changes (playback position at most once a minute).
  `/data` is checked at every boot, and re-created if it can't be repaired.
* The player runs under `respawn` in inittab and comes back about a second after a crash.
  A kernel panic reboots after 10 s, and the BCM2835 hardware watchdog covers hangs.
* USB drives are mounted read-only. Unplugging one stops playback cleanly, and it resumes when
  the drive is plugged back in.
* Audio runs through its own decoder thread into a 4-second PCM ring buffer, then into an
  ALSA thread (SCHED_FIFO, 200 ms hardware buffer). This absorbs USB hard-disk spin-up and
  slow SD reads.

**Player internals (`src/player`).**
`audio.c` handles the FFmpeg demuxer/decoder, swresample, the ring buffer, and ALSA with
software volume and pause. `eq.c` is the equalizer: one peaking biquad per band (RBJ
cookbook, double precision) in the output thread, with an automatic preamp against clipping.
It is skipped entirely when off or flat. `library.c` watches `/proc/self/mounts` (poll), runs a background
directory scanner and a low-priority tag prober. `gfx.c` drives DRM/KMS through raw ioctls
(dumb buffer, preferred mode capped at 1920×1080), falls back to fbdev, and draws everything
into a shadow buffer, copying only changed regions. `font.c` renders text with FreeType
(DejaVu Sans). `input.c` handles evdev with inotify hotplug and an exclusive grab.
`ui.c` lays out the screen, and `main.c` holds the logic and the event loop. When idle the
player sleeps in `poll()`. While playing it redraws only the progress bar, once per second.

**Audio outputs.** Raspberry Pi: the 3.5 mm jack uses the firmware `bcm2835 Headphones` card,
HDMI uses the `vc4-hdmi` card through alsa-lib's `hdmi:` PCM (IEC958). Orange Pi 5 Plus: the jack
is the ES8388 codec (ALSA card `Analog`; its output mixer is switched on at boot by
`audio-init`), and each HDMI port has its own card (*HDMI*, *HDMI 2*). RK3328 TV box: cards
`HDMI`, `Analog` (the RK3328's own codec on the AV jack) and `SPDIF`. USB DACs are detected
automatically. If the selected output is missing, the player falls back to the system default.

**Board differences** are kept out of the shared scripts: `disk.sh` finds the boot card from
`root=` on the kernel command line (`mmcblk0` on the Pi and the TV box, `mmcblk1` for the Orange
Pi's SD slot), so mounting, the MUSIC partition and the diagnostics report work the same on all.

---

## 4. Validation status

Nothing below was measured on a physical Raspberry Pi by the author of this repository.

| Check | Status | How |
|---|---|---|
| Player compiles | **Simulated**: CI, Ubuntu x86-64 | `player` job |
| MP3/FLAC/OGG/Opus/WAV/AAC decoding, seeking, tags, cover art | **Simulated**: CI, x86-64 | `tests/host-test.sh` (`--decode-test`) |
| Equalizer frequency response (every band, 44.1 and 48 kHz) | **Simulated**: CI, x86-64 | `--eq-test` |
| UI rendering at 1920×1080 and 1280×720 | **Simulated**: off-screen render | `--render-test` screenshots |
| Android Auto helper (aasdk) compiles and starts | **CI**, Ubuntu x86-64 | `android-auto` job, `tests/aa-build.sh` |
| Android Auto in the player: status, live H.264 picture, touch and keys to the phone, back to the player | **Simulated** with a fake phone (`tests/fake-bsp-aa.py`) | `--render-test` (`*-android-auto.png`) |
| Android Auto with a real phone (USB, Google Maps, sound) | **Not yet tested** | Android Auto section |
| Cab Rush: a game starts, the cab drives, turns, brakes, the clock runs out, sound plays | **CI**, headless | `--taxi-test`, `tests/host-test.sh` |
| Cab Rush in the player: full screen, touch controls, quit back to the list | **Simulated**: off-screen render | `--render-test` (`*-cab-rush*.png`) |
| Dreamcast: a `.chd` is listed, Flycast is started with the display, keys and sound handed over, the player comes back | **Simulated** with a stand-in for Flycast (`tests/fake-flycast.sh`) | `--render-test`, `tests/host-test.sh` |
| Dreamcast on the Orange Pi 5 Plus: GPU driver, Flycast speed, sound, back to the player | **Not yet tested on hardware** | Retro Games section |
| OS image builds for the three boards, size report | **CI**, on every release tag | `image` jobs, `size-report-<version>-<board>.txt` |
| YouTube: search, play (picture + sound), seeking, through the helper's stream proxy | **Live, on a PC** before each YouTube change (not in CI: YouTube blocks data-centre addresses) | `tests/youtube-live.py --ytdlp yt-dlp --js node` (and `--js none`) |
| Kernel boots squashfs root, init runs, player starts | **Emulated**: QEMU raspi2b, non-blocking | `tests/qemu-smoke.sh` (QEMU has no VC4/HDMI/audio/USB for this board) |
| Pi 3B boot, HDMI output, USB storage, keyboard/mouse, audio jack/HDMI, volume | **Tested by the user on a Pi 3B (v1.0)** | checklist below |
| Orange Pi 5 Plus: boot, HDMI 1/2, jack, HDMI audio, USB, Bluetooth dongle | **In use by the user; no diagnostics report yet**, so nothing here is confirmed in detail. The image is built by CI | Orange Pi 5 Plus section |
| RK3328 TV box (H96 Max+): boot from the card, HDMI picture, USB keyboard | **Confirmed** on an H96 Max+ (`RK3328_8D4_V1.1`), from its diagnostics reports | H96 Max+ section |
| RK3328 TV box: built-in Wi-Fi (BCM4334, HS2734C module) | **Confirmed on 5 GHz** (1.14.3 report: joined, address by DHCP, YouTube played). 2.4 GHz not confirmed. The choice of settings file is tested in `tests/boxwifi-test.py` | H96 Max+ section, `board/h96maxplus/WIFI.md` |
| RK3328 TV box: hardware video decoding, pictures to the video layer without a copy | **Confirmed** for H.264 at 720p and 1080p (1.14.4 report: five YouTube videos, no fallback). Pictures were still dropped; the cause is not known yet (1.14.5 counts them by cause). HEVC, VP9, VP8, MPEG-2 not yet seen on a box. The patched FFmpeg 4.4 is also built and run on a PC, where the fallback to software is tested | H96 Max+ section |
| RK3328 TV box: built-in Bluetooth (BCM4334) | **The chip answers** and BlueZ shows a powered adapter (1.14.4 report), only after about three minutes. 1.14.5 tries the likely pin setting first: not yet confirmed. Pairing and sound not confirmed. The search is tested in `tests/boxbt-test.py` | H96 Max+ section |
| RK3328 TV box: AV jack, optical output, Ethernet | **Not yet confirmed on hardware** | H96 Max+ section |
| RK3328 TV box: back up Android, install BSPlayer to the internal memory, restore | **Not yet confirmed on hardware.** `tests/boxtool-test.py` runs the tool on image files (backup round trip, install layout, the Wi-Fi settings step, refusals) | H96 Max+ section |
| UbiSlate 7DC Star: anything | **Untested on hardware.** `tests/ubislate-test.sh` makes boot images from a made-up stock image and runs the player on a stand-in for the tablet's framebuffer and touch driver. The built files were started once in QEMU up to Home, with a newer kernel than the tablet's | UbiSlate section |
| Bluetooth: phone → Pi streaming, Pi → speakers/headphones, pairing | **Works on hardware since v1.2.2** (user report; v1.2.0/v1.2.1 failed because bluetoothd blocked the start script) | Bluetooth menu, diagnostics report |
| Touch: DSI 7", HDMI/USB touch, Waveshare DSI/HDMI, 3.5" SPI | **Waveshare 7" HDMI still fails in v1.2.2** (cause not found yet: v1.2.3 shows a live tap counter in *Settings* and logs the device details); others untested | Touch screens table, diagnostics report |
| Idle RAM, CPU during playback, boot time | **Not yet measured** | checklist below |
| Power-loss recovery | **By design** (read-only root, journaled data, atomic writes); not yet tested on hardware | pull the plug 20 times during playback |

### Expected sizes (estimates until the size report is produced)
Compressed image: 25–45 MB. Uncompressed: 80–120 MB. Idle RAM: about 30–45 MB (kernel and CMA
reservations excluded). Boot to UI: about 6–9 s. The firmware stage alone takes about 2–3 s on a
Pi 3, so 5 s is ambitious.

### Hardware test checklist (for the first person with a Pi 3B)
Connect a serial console (GPIO14/15, 115200 baud, root login without a password; since v1.2 this is
the mini UART `ttyS0`, because the main UART drives Bluetooth) and run:
```sh
cat /proc/uptime                  # boot time (after the UI appears)
free -m; grep -E 'MemTotal|MemAvailable' /proc/meminfo
top -b -n 3 -d 5 | grep tinymusic # CPU while playing FLAC / MP3
cat /tmp/log/tinymusic.log        # player log (RAM only)
dmesg | grep bsplayer             # mount/unmount events
aplay -l                          # should list Headphones and vc4hdmi
```
Then plug and unplug USB drives during playback, switch outputs in Settings, and cut power
repeatedly while music plays. Each boot should resume at the saved position.

---

## 5. Customising
* Boot options: edit `config.txt` on the boot partition from any PC (for example
  `hdmi_group`/`hdmi_mode` are ignored under KMS; use `video=HDMI-A-1:1280x720@60` in
  `cmdline.txt` instead).
* I2S DAC HATs: enable the matching `CONFIG_SND_SOC_*` drivers in `linux.fragment`, add the
  overlay to `post-image.sh` and `config.txt`.
* Change the player: edit `src/player`, test on a Linux PC with
  `make -C src/player && src/player/tinymusic --media ~/Music` (run from a text console for
  DRM, or use `--render-test` anywhere), then rebuild the image.

## License
Build scripts and player: MIT. The Android Auto helper (`src/aa`, `/usr/bin/bsp-aa`) is a separate
program under GPL-3.0 (see `src/aa/COPYING`): it is built with aasdk (GPL-3.0), Boost (BSL-1.0),
Protocol Buffers (BSD-3-Clause), libusb (LGPL-2.1) and OpenSSL (Apache-2.0); its source is in this
repository and in the source zip of each release. The Game Boy emulator uses Peanut-GB (MIT,
github.com/deltabeard/Peanut-GB, cgb branch) and minigb_apu (MIT), both in `src/player`. The image contains Linux (GPL-2.0), BusyBox (GPL-2.0),
FFmpeg (LGPL-2.1, built without GPL parts), alsa-lib (LGPL-2.1), FreeType (FTL), DejaVu fonts
(Bitstream Vera license), and the Raspberry Pi firmware (Broadcom redistributable licence).
Buildroot's `make legal-info` lists all licences.
