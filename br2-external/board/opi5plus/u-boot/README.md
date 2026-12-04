# Orange Pi 5 Plus boot loader

`u-boot-rockchip.bin.gz` is written to the card at 32 KiB by `post-image.sh`.
It is Armbian's prebuilt boot loader for this board, taken unchanged from
`linux-u-boot-orangepi5-plus-current_26.11.4_arm64__2026.01-S127a-Pec93-H6fa9-Va9bc-Bd800-R448a.deb`
(apt.armbian.com, file `usr/lib/linux-u-boot-current-orangepi5-plus/u-boot-rockchip.bin`).
`u-boot-rockchip.bin.sha256` is the checksum of the unpacked file; the build stops if it
does not match.

Contents:
- Rockchip DDR init `rk3588_ddr_lp4_2112MHz_lp5_2400MHz_v1.20` (armbian/rkbin)
- U-Boot SPL and U-Boot 2026.01 (mainline, `orangepi-5-plus-rk3588_defconfig`
  with `BOOTDELAY=1`, plus Armbian's patches)
- TF-A v2.13.0 BL31

Why a prebuilt file: U-Boot 2026.01 built by Buildroot (same version and
settings) never started on a board revision v1.2, while this build does
(tested 2026-12-04). Armbian's build differs in its patches (for example
"rk3588: always initialize clocks in SPL") and its compiler.

U-Boot and TF-A are free software (GPL-2.0+ and BSD-3-Clause). Their source and
Armbian's patches: https://github.com/u-boot/u-boot (v2026.01),
https://github.com/ARM-software/arm-trusted-firmware (v2.13.0),
https://github.com/armbian/build (`patch/u-boot/v2026.01`, board `orangepi5-plus`).
The DDR init is a Rockchip binary (https://github.com/armbian/rkbin).

Before writing the image, the board's SPI flash must not hold an old boot
loader: the RK3588 starts the SPI flash before the SD card (see the main README).
