# RK3328 TV box (H96 Max+) boot loader

`post-image.sh` writes three files to the card, outside the partition table,
in Rockchip's legacy ("miniloader") layout:

| File | Card offset | Contents |
|---|---|---|
| `idbloader.img.gz` | 32 KiB (sector 0x40) | Rockchip DDR init + miniloader |
| `uboot.img.gz` | 8 MiB (sector 0x4000) | U-Boot 2021.07 in Rockchip's `LOADER` format; written 4 times (1 MiB each), as Rockchip's `loaderimage` does |
| `trust.img.gz` | 12 MiB (sector 0x6000) | Rockchip BL31 ("trust", v1.3) |

`u-boot.sha256` holds the checksums of the unpacked files; the build stops if
they do not match.

## Why this layout

The RK3328 boot ROM starts the eMMC before the SD card. With Android installed,
the box runs Android's own Rockchip miniloader from the eMMC. That loader checks
the SD card first and, if it finds a `LOADER` image at sector 0x4000 and a trust
image at 0x6000, starts them from the card. A mainline layout (U-Boot SPL +
`u-boot.itb` FIT image, used up to 1.12.0) is not understood by it, so the box
started Android instead.

With an erased eMMC the boot ROM reads `idbloader.img` from the card, which is
the same miniloader, so the card starts both ways.

## Source

The files are the Multitool project's (Paolo Sabatino, GPL-2.0,
https://github.com/paolosabatino/multitool, folder `sources/rk3318`), identical
byte for byte to the boot area of its published `multitool-rk3318` image, which
was seen to start from the card on an H96 Max+ RK3328 with Android installed:
- `idbloader.img` = `sources/rk3318/idbloader.img`
- `uboot.img` = `sources/rk3318/u-boot.bin` packed by Rockchip's
  `loaderimage --pack --uboot ... 0x200000` (one 1 MiB copy)
- `trust.img` = `sources/rk3318/trustos.bin`

U-Boot 2021.07-armbian (`rk3318-box` defconfig, config in the Multitool
repository as `u-boot.config`) uses the standard distro boot: it finds
`extlinux/extlinux.conf` on the card's bootable FAT partition. Its environment
is not stored. U-Boot is free software (GPL-2.0+); source:
https://github.com/u-boot/u-boot (v2021.07) and Armbian's patches,
https://github.com/armbian/build. The DDR init, miniloader and BL31 are
Rockchip binaries (https://github.com/rockchip-linux/rkbin).
