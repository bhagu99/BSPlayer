# RK3328 TV box (H96 Max+) boot loader

`post-image.sh` writes two files to the card, outside the partition table:

| File | Card offset | Contents |
|---|---|---|
| `idbloader.img.gz` | 32 KiB | Rockchip DDR init + U-Boot SPL |
| `u-boot.itb.gz` | 8 MiB | TF-A BL31 + U-Boot (FIT image) |

Both are Armbian's prebuilt boot loader for its community board "RK3318 Box",
which also covers RK3328 boxes. They are taken unchanged from
`linux-u-boot-rk3318-box-current_26.11.6_arm64__2026.04-S88dc-Pa59d-H2165-V16c9-Bd800-R448a.deb`
(apt.armbian.com, folder `usr/lib/linux-u-boot-current-rk3318-box/`).
`u-boot.sha256` holds the checksums of the unpacked files; the build stops if
they do not match.

Contents:
- Rockchip DDR init `rk33/rk3318_ddr_333Mhz_v1.16.bin` (armbian/rkbin). It
  runs the RAM at 333 MHz, which works with the DDR3/DDR4/LPDDR3 chips of
  these boxes.
- U-Boot SPL and U-Boot 2026.04 (mainline, `rk3318-box_defconfig` from
  Armbian's patches, `BOOTDELAY=1`). It boots with `bootflow scan`, which
  finds `extlinux/extlinux.conf` on the card's first partition. Its
  environment, if ever saved, is at 0x3F8000 on the card (inside the gap
  before the first partition).
- TF-A v2.13.0 BL31.

Why prebuilt files: as with the Orange Pi 5 Plus, Armbian's builds are the
ones known to start on these boards (see `board/opi5plus/u-boot/README.md`).

U-Boot and TF-A are free software (GPL-2.0+ and BSD-3-Clause). Their source and
Armbian's patches: https://github.com/u-boot/u-boot (v2026.04),
https://github.com/ARM-software/arm-trusted-firmware (v2.13.0),
https://github.com/armbian/build (`patch/u-boot/v2026.04/board_rk3318-box`,
`config/boards/rk3318-box.tvb`). The DDR init is a Rockchip binary
(https://github.com/armbian/rkbin).

The box's internal eMMC is started before the SD card. While it holds
Android's boot loader, many boxes never look at the card: see "H96 Max+" in
the main README.
