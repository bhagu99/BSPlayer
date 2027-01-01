# UbiSlate 7DC Star: port notes

For people who work on this board. How to install it: [INSTALL.md](INSTALL.md).
**Nothing here has run on the tablet yet.** Facts below are marked by where they come from:

- **device**: read from the tablet itself
- **tree**: read in a published MT6572 3.4 kernel, which is not the vendor's own source for this tablet.
  Paths are from `github.com/drsami/mt6572_kernel` at commit `c4b775c432941996c2a328cea9845fbe41a1633d`
- **unknown**: only the tablet can tell

## How it boots

The preloader and LK stay as they are. Our image goes into the **recovery** partition only: the tablet's
own Linux 3.4.67 kernel, unmodified, plus a small RAM disk (`initramfs/init`). The RAM disk looks for
`bsplayer/rootfs.squashfs`, then `bsplayer/rootfs.ext4`, on the SD card and then on the internal storage
(mmcblk0p7), loop-mounts it read-only and switches to it. Android keeps booting from its own partition.

Three common scripts would treat Android's partitions as ours on this tablet (`disk.sh`, `mount-data`,
`music-partition`: p3 and p4 are system partitions here). The board overlay replaces all three, and the RAM
disk sets Android's partitions read-only before anything else starts. Do not remove those overrides.

## Hardware facts used

| Fact | From |
|---|---|
| 800x480 `mtkfb`, 32 bpp, virtual height 1440, stride 3200, no DRM | device |
| `mtk-tpd` multi-touch 0..800 x 0..480, direct; keys on `mtk-kpd`; no ALSA; no kernel Bluetooth | device |
| Bootimg/recovery 6 MB each, at 0x1d80000 / 0x2380000; PMT, not GPT | device |
| The framebuffer driver starts at 16 bpp and changes to 32 bpp only in recovery mode, with `yoffset` = 480. The player asks for 32 bpp and yoffset 0 itself | tree, `mediatek/kernel/drivers/video/mtkfb.c` |
| Colour order at 32 bpp: blue in the lowest byte, then green, red, alpha. The layer is blended, so alpha must be 255 | tree, same file |
| Changes are followed by `FBIOPAN_DISPLAY`. The panel is refreshed from memory all the time, so this mainly sets the address; the player sends it after every change to be safe | tree, same file |
| Touch drivers announce ABS_X/ABS_Y but send only multi-touch protocol A (`SYN_MT_REPORT`) | tree, `mediatek/custom/common/kernel/touchpanel/src/mtk_tpd.c` and the ft5206, GT9XX and msg2133 drivers |
| Power key arrives through `mtk-kpd` | tree, `mediatek/platform/mt6572/kernel/drivers/keypad/kpd.c` |
| Backlight is the LED `lcd-backlight` | tree, `leds.c` |
| RAM disks: gzip only. Loop, vfat, ext4 built in; **squashfs and devtmpfs off** | tree, `mediatek/config/mt6572/autoconfig/kconfig/platform` |
| The same options in this tablet's kernel | **unknown**: `mtkboot.py info` reads them out of the kernel if it holds its configuration |
| Whether LK checks the signature of the recovery image | **unknown** |
| Whether Android writes its own recovery back at start-up | **unknown**: depends on `/system/recovery-from-boot.p` and `install-recovery.sh` |

## Linux 3.4 and the programs of BSPlayer

Every package in `br2-external/configs/tinymusicos.fragment`. "Expected to work" means that it builds
against 3.4.67 headers or has a documented fallback; it has not run on this kernel.

| Package | On this board | Why |
|---|---|---|
| musl, BusyBox | expected to work | musl falls back when a newer system call is missing |
| FreeType, DejaVu, zlib | expected to work | no kernel interface |
| FFmpeg | on, software decoding only | `h264_v4l2m2m` is **off**: the 3.4 headers do not define what it needs and the kernel has no such driver |
| BSPlayer | on, with two compatibility headers | see below |
| alsa-lib | on, finds no card | the kernel has no ALSA. Sound needs the `/dev/eac` backend (phase 2) |
| e2fsprogs, libblkid | on | for ext4 cards of the user. ext4 made for this kernel must not have metadata checksums or 64bit |
| Python 3, OpenSSL, yt-dlp, QuickJS, CA certificates | expected to work | `getrandom` (3.17) is missing; they fall back to `/dev/urandom`. No use without a network (phase 3) |
| wpa_supplicant, libnl | on, no use yet | the driver is the tablet's own `wlan_.ko` (phase 3). WPA3 depends on that driver |
| squashfs image | gzip instead of zstd | zstd in squashfs came with 4.14. If the kernel has no squashfs at all, use the ext4 image |
| **BlueZ, bluez-alsa, SBC, D-Bus** | **cannot work: off** | the kernel has no Bluetooth sockets. Phase 4 decides what replaces them |
| **linux-firmware** (USB Wi-Fi sticks) | **cannot work: off** | the kernel has no drivers for these sticks |
| **wireless-regdb** | **no effect: off** | read by kernels since 4.15 |
| **bsp-aa, Boost, protobuf, libusb, C++** | off | Android Auto is out of scope here |
| dosfstools, sfdisk, partx | off on purpose | nothing here may partition or format: the memory is Android's |
| genimage, mtools, kernel build | off | no card image and no kernel are made |

Flycast (Dreamcast) is not in the shared list; it is an Orange Pi 5 Plus package and is not built here.

What the player needed for 3.4:

- `drmcompat.h`, `oldkernel.h`: definitions that the 3.4 headers lack. DRM is never used at run time here.
- `raw_event_t`: musl uses 64-bit times and the 3.4 headers do not know that, so `struct input_event` gets the
  wrong size on 32-bit ARM. Input is read with a structure that matches the kernel.

## Tests without the tablet

- `tests/mtkboot-test.py`: packs and unpacks boot images made for the test
- `tests/ubislate-test.sh`: runs the player at 800x480 against a simulated `mtkfb` and `mtk-tpd`
  (starts at 16 and at 32 bpp, checks yoffset, alpha and a tap on the Settings tile)

Both run from `tests/host-test.sh`. The simulation follows the tree above, so it cannot show where this
tablet differs from that tree.

The finished kit was also started in QEMU (2026-12-24, by hand, not part of the test suite): emulated
Cortex-A7, Linux 7.3.7 without devtmpfs, an 800x480 framebuffer and a disk with seven partitions, FAT on
the seventh. It reached Home, took key presses, wrote its report and kept its settings file for the second
start. ext4 was used when squashfs was switched off, and failures 2, 3 and 4 were reported as intended. The
first 48 MB of the other partitions were unchanged. This says nothing about Linux 3.4.67, LK or `mtkfb`.

## Phases

1. Boot and screen: written, untested on hardware
2. Sound through `/dev/eac`
3. Wi-Fi with the tablet's own driver and tools, copied from its `/system` at install time and never committed
4. Bluetooth: a proposal first
5. YouTube and video: measure, then set the limit
