# Changelog

Each section below becomes the description of its GitHub release. The release
workflow adds the download list and flashing steps.

## 1.4.0 - 2026-12-04

**TinyMusicOS is now called BSPlayer**, like the player it runs. The project has
moved to <https://github.com/bhagu99/BSPlayer> (old links redirect).

### Changed
- **Image files are named `BSPlayer-<version>-<board>`**, e.g.
  `BSPlayer-1.4.0-RPi3B.img.gz` and `BSPlayer-1.4.0-OrangePi5Plus.img.gz`.
- **The SD card's partitions are labelled `BSPBOOT` and `BSPDATA`** (were
  `TMOSBOOT` / `TMOSDATA`). On a PC the boot partition, which holds the
  diagnostics report, now shows up as **BSPBOOT**.
- **The system calls itself BSPlayer:** the Settings info line, the console
  login banner, the release file `/etc/bsplayer-release` and the kernel log
  messages (`bsplayer: ...`). The device name is `bsplayer`.

### Known issues
- Same as 1.3.1: the Waveshare 7" HDMI touch screen is still being investigated,
  and the Orange Pi 5 Plus is not yet tested on hardware.

## 1.3.1 - 2026-12-03

Touch-screen investigation and diagnostics-report fixes. Nothing changes in
normal use.

### Changed
- **Release files carry the version**, e.g. `TinyMusicOS-1.3.1-RPi3B.img.gz` and
  `TinyMusicOS-1.3.1-OrangePi5Plus.img.gz`.
- **Diagnostics report records the touch screen.** After you press *Settings →
  Save diagnostics report*, the player asks you to tap the screen for 10
  seconds. In that time it records the raw USB data of every touch and input
  device. That shows whether the screen sends anything at all, even if the
  touch driver drops it.
- **The report contains each HID device's report descriptor** (how the
  touch controller formats its data).
- **Settings shows how many raw events each touch device has sent**, e.g. "no
  taps yet, 0 events received". The first 60 events are written to the
  player log exactly as received.
- **Settings keeps the result of the last report** on a "Report:" line.

### Fixed
- **Report on NTFS USB drives:** if Windows did not close the drive cleanly
  (no *Safely Remove*, or Windows Fast Startup), Linux will not write to it.
  The message on screen now says so, instead of just "saved on boot
  partition". Eject the drive safely in Windows and try again.
- **Report on USB drives:** making a drive writable for a moment now tries
  again with the drive's own mount options, and the reason for any failure
  goes into the report.
- **MUSIC partition:** it is now checked on every boot. Before, a leftover
  "already done" marker from an earlier install could stop it from ever being
  created, with nothing in the log. Every reason for skipping it is now logged.

### Known issues
- The Waveshare 7" HDMI touch screen (USB `0eef:0005`) is detected but sends
  no touch events on the Raspberry Pi 3B. A report from this version will
  show whether the cause is the screen or its power, or the driver. The Pi
  also logs *undervoltage* with that screen: use a 5 V / 2.5 A supply.
- Orange Pi 5 Plus: not yet tested on hardware.

## 1.3.0 - 2026-12-03

**New board: Orange Pi 5 Plus.** Each board has its own image:
`TinyMusicOS-RPi3B.img.gz` and `TinyMusicOS-OrangePi5Plus.img.gz`.

### Added
- **Orange Pi 5 Plus (RK3588, 64-bit):** mainline Linux 6.18 LTS, U-Boot
  2024.10, boots from the microSD card.
  - Both HDMI outputs work, for picture and sound (*HDMI* and *HDMI 2* in
    Settings).
  - The 3.5 mm jack works (ES8388 codec, switched on at boot).
  - USB storage, keyboards, mice and USB touch screens work.
  - Bluetooth works with a USB dongle: Realtek-based dongles (firmware
    included) or CSR8510 dongles.
- **Bluetooth also starts when the adapter appears later** (a USB dongle
  plugged in after boot).

### Changed
- **Shared scripts find the boot card automatically**, so mounting, the
  MUSIC partition and the diagnostics report behave the same on both boards.
- **For developers:** `./build.sh --board rpi3b|opi5plus`, output in
  `output/<board>/`; CI builds both boards in parallel.

### Known issues
- Orange Pi 5 Plus: not yet tested on hardware. Boot settings are in
  `extlinux/extlinux.conf`, the serial console runs at 1,500,000 baud.
- Waveshare 7" HDMI touch screen still not responding (see 1.3.1).

## 1.2.3 - 2026-12-03

### Added
- **Live touch check in Settings:** the info panel shows a tap counter and
  the position of the last tap for each touch device. If no touch screen
  is found, it lists every input device the system sees.
- **The player log records each input device**: USB id, axes and ranges,
  the first taps, and the devices it ignores.
- **The diagnostics report is also copied to plugged-in USB drives** and
  the MUSIC partition, and the result is shown on screen.

### Known issues
- Touch on the Waveshare 7" HDMI screen still does not work.
- Copying the report to USB drives fails silently on some drives (fixed in
  1.3.1).

## 1.2.2 - 2026-12-03

### Fixed
- **Bluetooth audio works.** The Bluetooth service blocked during start-up,
  so the audio part (A2DP) never started: phones could pair but not play,
  and speakers could not be used. Confirmed working on a Raspberry Pi 3B.
- **Taps hit the right place:** taps used the previous finger position,
  because touch drivers send the touch before its coordinates.
- **Touch screens plugged in after start-up are detected** (the player
  checks again every 3 s).
- **Bluetooth stops cleanly on shutdown**, before the settings partition is
  released.

### Added
- **Settings → Save diagnostics report:** writes `bsplayer-report.txt` (input
  devices, USB devices, Bluetooth state and logs, player and kernel log) to
  the SD card's boot partition, readable on any PC.

## 1.2.1 - 2026-12-03

### Fixed
- **Bluetooth pairing:** pairing could fail with "authentication error" when
  the player started before the Bluetooth service. Pairing now shows the
  6-digit code to confirm on screen, asks before accepting a device, and
  shows the PIN for older devices.
- **Touch drivers load automatically.** Automatic loading of kernel drivers
  never worked. USB multitouch, Goodix and FT5x06 touch controllers and DSI
  panel drivers are now built into the kernel.
- **Waveshare DSI screen options in `config.txt`** corrected.

### Added
- **Forget a Bluetooth device**, or forget all of them.
- **Settings shows the detected touch device.**

## 1.2.0 - 2026-12-03

### Added
- **Bluetooth audio (no network or PulseAudio needed):**
  - **Phone → player:** BSPlayer is a Bluetooth speaker. Music from the phone
    plays through the equalizer, volume and selected output. The track title
    is shown, and play/pause/next are sent back to the phone.
  - **Player → speakers or headphones:** connected Bluetooth speakers become
    an output, are selected on connect, and reconnect after a restart.
  - **Bluetooth menu:** power, "visible to phones", scan, pair, connect,
    disconnect and forget. Pairing is only accepted while the player is
    visible or when it started the pairing itself.
- **Touch screens:**
  - Supported: USB touch screens, the official 7" DSI display, Waveshare
    DSI panels and 3.5" SPI screens. `config.txt` has one line to enable
    each screen type.
  - Tap to play or open, drag to scroll lists, and set the touch
    orientation in Settings.
  - The layout adapts down to 480×320.

### Changed
- The serial console moves to `ttyS0` (Bluetooth uses the main UART).

## 1.1.0 - 2026-12-03

### Added
- **10-band equalizer** (31 Hz to 16 kHz, ±12 dB) with 10 presets and
  automatic protection against clipping. It uses no CPU when it is off or
  flat.
- **16 colour themes** (13 dark, 3 light, high contrast), applied instantly
  and saved. Press **T** to cycle through them.

### Changed
- The player is now called **BSPlayer**. Existing settings and data are
  kept.

## 1.0.0 - 2026-12-02

First release: **TinyMusicOS for the Raspberry Pi 3 Model B.**

- Boots straight into a fullscreen music player. There is no desktop, no login
  and no network.
- Plays MP3, FLAC, OGG, Opus, WAV and AAC from USB drives (FAT32, exFAT,
  NTFS, ext4) and from a MUSIC partition the SD card creates on first boot.
- Sound through the 3.5 mm jack, HDMI or a USB DAC.
- Uses a keyboard and mouse. The system is read-only, so pulling the power
  is safe.
