# Built-in Wi-Fi of RK3328 / RK3318 TV boxes

The boxes carry many different SDIO Wi-Fi modules. Supported here:

| Chip | Driver | Files |
|---|---|---|
| Broadcom BCM43342 ("SP6330") | `brcmfmac` + `patches/linux/0001-wifi-brcmfmac-add-bcm43342-chip.patch` | `rootfs-overlay/lib/firmware/brcm/brcmfmac43342-sdio.bin`, `.txt` |
| Realtek RTL8723CS / 8821CS / 8822BS / 8822CS | `rtw88` (mainline) | linux-firmware |

- The kernel patch is Armbian's (`patch/kernel/archive/rockchip64-7.3/wifi-4003-add-bcm43342-chip.patch`,
  Paolo Sabatino, GPL-2.0): it adds the chip id and firmware name to brcmfmac.
- The firmware and its NVRAM file are the ones in https://github.com/armbian/firmware (`brcm/`),
  unchanged. The NVRAM file has a fixed MAC address (00:90:4c:11:22:33).
- Not yet confirmed on a box. *Settings -> Save diagnostics report* lists the chip's SDIO vendor
  and device id under "built-in Wi-Fi / Bluetooth chip", which tells which driver a box needs.
