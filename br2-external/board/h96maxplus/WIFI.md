# Built-in Wi-Fi of RK3328 / RK3318 TV boxes

The boxes carry many different SDIO Wi-Fi modules. Supported here:

| Chip | Driver | Files |
|---|---|---|
| Broadcom BCM43342 ("SP6330") | `brcmfmac` + `patches/linux/0001-wifi-brcmfmac-add-bcm43342-chip.patch` | `rootfs-overlay/lib/firmware/brcm/brcmfmac43342-sdio.bin`, `.txt` |
| Broadcom BCM4334 (AP6334, HS2734C), BCM4330 (AP6330), BCM43362 (AP6210), BCM43430 (AP6212), BCM43455 (AP6255) | `brcmfmac` | `wifi-firmware.list` |
| Realtek RTL8703BS / RTL8723CS | `rtw88` | `wifi-firmware.list` (`rtw88/rtw8703b_fw.bin`) |
| Realtek RTL8723DS / 8821CS / 8822BS / 8822CS | `rtw88` | linux-firmware |
| Realtek RTL8723BS | `rtl8723bs` (staging) | `wifi-firmware.list` |

No driver in the mainline kernel (Armbian carries out-of-tree ones): South Silicon Valley
SSV6051P / SSV6256P (`3030:3030`), Espressif ESP8089 (`6666:1111`), Realtek RTL8189ES / FS
(`024c:8179`, `024c:f179`).

- `wifi-firmware.list`: files that `board/common/post-build.sh` fetches from
  https://github.com/armbian/firmware at a fixed commit while the image is built, each checked
  by its git blob id. The BCM4334 settings (NVRAM) file is Armbian's for these boxes
  (`brcmfmac4334-sdio.rockchip,rk3318-box.txt`). Licences: `LICENCE.broadcom_bcm43xx`,
  `LICENCE.rtlwifi_firmware.txt` (linux-firmware).
- The boxes wire the module to either SDIO controller (`&sdio`, or `&sdmmc_ext`, which on other
  boxes is the card slot). The device tree looks at both, and holds the module's enable line
  (GPIO1_C2) high with a GPIO hog: a power sequence can serve only one controller. The 32 kHz
  clock goes out on GPIO1_D4.
- *Network* shows the chip when there is no Wi-Fi interface ("Built-in Wi-Fi chip: ...").

- The kernel patch is Armbian's (`patch/kernel/archive/rockchip64-7.3/wifi-4003-add-bcm43342-chip.patch`,
  Paolo Sabatino, GPL-2.0): it adds the chip id and firmware name to brcmfmac.
- The firmware and its NVRAM file are the ones in https://github.com/armbian/firmware (`brcm/`),
  unchanged. The NVRAM file has a fixed MAC address (00:90:4c:11:22:33).
- Not yet confirmed on a box. 1.13.0 on an H96 Max+: "no SDIO device found", because the
  `mmc-pwrseq-simple` node never probed (`pwrseq_simple: reset control not ready`: it uses the
  `reset-gpio` driver, a module in the arm64 defconfig that nothing loaded), so the SDIO controller never started. Fixed in 1.13.1
  by the GPIO hog below. *Settings -> Save diagnostics report* lists the chip's SDIO vendor
  and device id under "built-in Wi-Fi / Bluetooth chip", which tells which driver a box needs.
- 1.14.0 on an H96 Max+ with a BCM4334 (firmware 6.10.191): the chip was found and scanned, but
  every join ended with `CTRL-EVENT-ASSOC-REJECT bssid=00:00:00:00:00:00 status_code=16`
  (brcmfmac's "the firmware gave up"). Changes in 1.14.1, not yet confirmed which one matters:
  - `clk_rtc32k` (the module's 32.768 kHz clock on GPIO1_D4) has no user in the device tree, so
    the kernel gated it at late init. `sdio-pwrseq` (no reset line) now claims it as
    `ext_clock`, from GPLL at exactly 32768 Hz.
  - `brcmfmac feature_disable=0x82000` (no firmware supplicant, no firmware SAE), in
    `/etc/modprobe.d/brcmfmac.conf` and on the kernel command line.
  - `CONFIG_CFG80211_DEFAULT_PS=n`.
  The diagnostics report shows the clock's rate and users and brcmfmac's parameters.
- 1.14.1 on the same box: the clock was on (32768 Hz, 3 users) and `feature_disable` applied,
  and the joins failed as before: `SET_SSID` event with status 1 about 140 ms after the join
  was sent, the network in range at -55 dBm. The chip's MAC address has Samsung
  Electro-Mechanics' prefix (38:aa:3c), so the module is not the AmPak one that Armbian's NVRAM
  file describes: with the wrong radio front-end settings the chip receives (scans work) but
  what it sends does not reach the router. An Armbian forum report of an H96 Max V12 with a
  BCM4334 has the same symptom and was fixed by the NVRAM file of the box's own Android.
  Since 1.14.2 `usr/lib/tinymusic/boxwifi` does that on the box:
  - `boxwifi watch` (rcS, background) reads the first 8 GB of the eMMC once, without mounting
    anything: every block that looks like a Broadcom NVRAM file (`manfid=0x2d0`, `boardtype=`)
    is copied to `/data/tinymusic/boxwifi/`, those for the chip found on SDIO as
    `nvram-4334-N.txt` (told by `devid=0x4380` or a comment naming the module). Device trees
    in the first 512 MB are copied too; their Wi-Fi / Bluetooth nodes go to `android-dt.txt`.
  - the candidate in use is copied to `/run/firmware/brcm/brcmfmac4334-sdio.txt`, with
    `/run/firmware` set as `firmware_class.path`, and brcmfmac is loaded again.
  - which of Android's files it used is not known, so after three `status_code=16` in
    wpa_supplicant's log the next candidate is tried (the image's own file last). The first one
    that gets a join as far as "Associated" is written to `good` and used at every start
    (`boxwifi boot`, before the network starts).
  - `boxtool install` runs the scan before it overwrites Android.
  Not yet confirmed on a box. Not found when Android keeps the files in a compressed file system.
- Bluetooth, 1.14.1 on the same box: `hci_uart_bcm` bound to UART0, but the chip answered
  nothing (`command 0xfc18 tx timeout`, `BCM: Reset failed (-110)`). The enable and wake lines
  are Armbian's for AP6334 boxes and may differ on this board; the report of 1.14.2 has
  Android's device tree nodes and `/sys/kernel/debug/gpio` to settle it.
- 1.14.2 on the same box: the report was saved 3 min 21 s after the start, with the eMMC scan
  still running (it started at 7 s), so only the image's own file had been in use. The eMMC
  showed four partitions in every report (BSPlayer's layout), so Android's boot area is
  overwritten; its vendor partition further in may still hold the NVRAM file.
  What the files themselves show: Armbian's `brcmfmac4334-sdio.rockchip,rk3318-box.txt` has
  the 2.4 GHz power amplifier values of Samsung's `nvram_net.txt_murata` (`pa0b0=0x15a3`,
  `pa0b1=0xfd30`, `pa0b2=0xff17`, `tssifloor2g=24`), while Samsung's files for its own
  Electro-Mechanics modules have others (SWB-B52: `pa0b0=0x4094`, SWB-B53: `pa0b0=0x2AFD`,
  `tssifloor2g=12`). Since 1.14.3:
  - both Samsung files are in the image (`/lib/firmware/brcm/alt/brcmfmac4334-sdio.semco-b52.txt`
    and `.semco-b53.txt`, fetched by `wifi-firmware.list`); `boxwifi` lists them as
    `alt:semco-b52` / `alt:semco-b53`, before `stock` when the chip's MAC starts with
    38:aa:3c, and `boxwifi boot` picks the first of the list when nothing was chosen yet.
  - the scan is a background process; Android's file, once found, is tried next.
  - kernel patch `0002`: the firmware's JOIN, AUTH, ASSOC, TXFAIL and PRUNE events are logged
    as `brcmfmac: join step: event N status S ...` (status 2 timeout, 5 no acknowledgement).
  Whether a Samsung file lets the box join is not confirmed.
- Bluetooth, 1.14.2: same silence, with both control lines (GPIO1_C5, GPIO1_C7) high.
  1.14.3 takes `dmas` off UART0 and adds `/proc/tty/driver/serial` (tx/rx byte counts, CTS),
  the UART interrupts and the claimed pins to the report. Android's device tree is the missing
  piece for the pins; the scan copies it if a copy survived on the eMMC.
- The user's board (photos, 2026-12-16): marked `RK3328_8D4_V1.1 20180703`, Wi-Fi module
  `HS2734C`, eMMC Toshiba THGBM5G8A4JBAIR, 4 x Micron D9PQL RAM, a 4-pad header next to the card
  slot. Volumio's `platform-rkbox` keeps `alt-nvram/sp2734c.txt` ("original nvram found in
  Android sources for HS2734C"): it equals Samsung's `nvram_net.txt_semcosh` except `ccode=ALL`
  and `regrev=1`. 1.14.3 installs it as `alt/brcmfmac4334-sdio.hs2734c.txt`, tried first
  (`alt:hs2734c`). Volumio's device tree for the H96 Max has no Bluetooth node, so the
  Bluetooth pins are still unknown; photos of the top side do not show the traces.
- 1.14.3 report (2026-12-16): joined "Mahadev" on 5765 MHz with `alt:hs2734c`. Join steps in
  the kernel log: with `stock` on 2437 MHz three times `event 20 (TXFAIL) status 2` and
  `event 3 (AUTH) status 5 (no acknowledgement)`; with `alt:hs2734c` on 5 GHz AUTH, ASSOC and
  JOIN status 0. 2.4 GHz with the HS2734C file: not seen in that start. `good` was not written
  (the join came inside the 6 s pause after the switch; fixed in 1.14.4, which also takes an
  interface whose `operstate` is `up` as joined). The eMMC scan ran at 3.7 MB/s while a video
  played and found no device tree in the first 512 MB.
- Bluetooth, 1.14.3: no DMA, same time-outs, `ttyS0` had 1 interrupt in 7 minutes: the bytes
  sit in the FIFO because CTS is never asserted (serdev opens the port with CRTSCTS). 1.14.4:
  the `bluetooth` node has no `shutdown-gpios` / `device-wakeup-gpios`; `boxbt` (rcS,
  background, stays running to hold the lines) requests GPIO1_C5 / C7 / D2 through the GPIO
  character device, tries `C5=1 C7=1`, `C5=1 C7=0`, `C5=0 C7=1`, `C5=0 C7=0`, `C5=0 C7=0 D2=1`,
  rebinds `hci_uart_bcm` after each and looks for `BCM: chip id` in the kernel log. State in
  `/data/tinymusic/boxbt` (`pins`, `log`). Note GPIO1_C5..D2 are also the I2S2 pins, where a
  module's Bluetooth audio (PCM) lines usually go. If no setting works and CTS stays low, the
  next test is the port without flow control.
- Bluetooth, 1.14.4 report (board RK3328_8D4_V1.1, HS2734C), same on two starts: all five
  settings "no answer" (tx +4 each, rx 0, no CTS); then at the fallback step `C5=1 C7=1`, which
  followed `C5=0 C7=0 D2=1`, CTS came up within 0.5 s, 7 bytes came in (the answer to the reset
  that had been waiting in the FIFO), `BCM: chip id 68`, `BCM4334B0`, patch `BCM4334B0.hcd`
  loaded, adapter 43:34:B0:00:1F:AC (the chip's default address) powered in BlueZ. The tool
  logged "none of 5" because it ignored the fallback's result. D2's line fd had been closed, and
  a released line keeps its direction and level, so the working state was most likely C5, C7 and
  D2 all high; not proven (D2 was not in /sys/kernel/debug/gpio, which lists requested lines
  only). 1.14.5: `C5=1 C7=1 D2=1` first, old list unchanged behind it, an answer without D2 in
  the setting after D2 was driven is used but not kept. Each failed attempt costs about 34 s
  (unbind/bind of `hci_uart_bcm` plus the reset time-out).
- Bluetooth, 1.14.5 report: `C5=1 C7=1 D2=1` answered at the first step (8 s), kept. An iPhone
  paired and streamed (A2DP SBC, 44100 Hz), but bluealsa logged "Missing RTP packets" 1315
  times, about 3 of 4 packets. `ttyS0`: rx 1037908 bytes in about 100 s of music = 10 kB/s,
  no `oe:`/`fe:` counters. Cause: `hci_bcm` prints "No reset resource, using default baud rate"
  and sets `oper_speed = init_speed` (115200) when the node has no `shutdown-gpios`. 1.14.6:
  kernel patch 0003 keeps `max-speed` (1500000) and sets it in setup() after the patch file is
  loaded (`no_early_set_baudrate`), safe here because `boxbt` holds the pins low for 1 s before
  every bind. The firmware loaded is "BCM4334B1 37.4 MHz ExtLNA Murata VM" (build 1852).
