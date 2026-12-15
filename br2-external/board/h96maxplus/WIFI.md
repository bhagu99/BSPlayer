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
