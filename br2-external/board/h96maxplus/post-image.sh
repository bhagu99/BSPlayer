#!/usr/bin/env bash
# Assembles the bootable microSD image for RK3328 TV boxes (H96 Max+).
# $1 = BINARIES_DIR
#
#  sdcard.img (MBR)
#   32 KiB   idbloader.img  Rockchip DDR init + miniloader
#   8 MiB    uboot.img      U-Boot in Rockchip's "LOADER" format, 4 copies
#   12 MiB   trust.img      Rockchip BL31 ("trust"), 4 MiB
#            all outside the partition table: the Multitool project's files
#            from board/h96maxplus/u-boot (see README there). This is the
#            layout Android's own boot loader on the box understands: it
#            checks the SD card first and starts uboot.img/trust.img from
#            it, so the card boots without erasing the eMMC.
#   p1  FAT32  BSPBOOT  64 MiB at 16 MiB   kernel, device tree, extlinux.conf
#   p2  squashfs (ro)                        root filesystem
#   p3  ext4   BSPDATA  16 MiB              settings, queue, playlists
#   p4  FAT32  MUSIC     created on first boot from the remaining space
set -euo pipefail

BIN="$1"
BOARD_DIR="$(cd "$(dirname "$0")" && pwd)"
STAGE="$BIN/tmos-boot"
DTB=rk3328-h96-max-plus.dtb

die() { echo "post-image: ERROR: $*" >&2; exit 1; }

# the boot loader: the Multitool project's files, checked against their checksums
UB="$BOARD_DIR/u-boot"
for f in idbloader.img uboot.img trust.img; do
	gzip -dc "$UB/$f.gz" > "$BIN/$f" || die "cannot unpack $UB/$f.gz"
done
(cd "$BIN" && sha256sum -c "$UB/u-boot.sha256") || die "the boot loader does not match its checksums"
# Rockchip's loaderimage writes four identical 1 MiB copies; so do we
for i in 1 2 3 4; do cat "$BIN/uboot.img"; done > "$BIN/uboot-x4.img"

for f in idbloader.img uboot-x4.img trust.img Image "$DTB" rootfs.squashfs; do
	[ -f "$BIN/$f" ] || die "missing $BIN/$f"
done

rm -rf "$STAGE"
mkdir -p "$STAGE/extlinux"
cp "$BIN/Image" "$BIN/$DTB" "$STAGE/"
cp "$BOARD_DIR/extlinux.conf" "$STAGE/extlinux/extlinux.conf"
cat > "$STAGE/README.txt" <<'EOF'
BSPlayer boot partition (H96 Max+ / RK3328 TV box).
extlinux/extlinux.conf - kernel command line (display mode, console)
Music goes on a USB drive or on the "MUSIC" partition, not here.
EOF

boot_mb=64
img_mb=$(( ($(stat -c %s "$BIN/Image") + $(stat -c %s "$BIN/$DTB")) / 1048576 + 4 ))
[ "$img_mb" -lt "$boot_mb" ] || die "kernel + device tree (${img_mb} MiB) do not fit the ${boot_mb} MiB boot partition"

# rootfs partition = squashfs size rounded up to 4 MiB, plus 4 MiB headroom
rootfs_bytes=$(stat -c %s "$BIN/rootfs.squashfs")
rootfs_mb=$(( (rootfs_bytes + 4194303) / 4194304 * 4 + 4 ))

CFG="$BIN/genimage-tinymusicos.cfg"
cat > "$CFG" <<EOF
image boot.vfat {
	vfat {
		label = "BSPBOOT"
		files = {
			"tmos-boot/Image",
			"tmos-boot/$DTB",
			"tmos-boot/extlinux",
			"tmos-boot/README.txt"
		}
	}
	size = ${boot_mb}M
}

image data.ext4 {
	ext4 {
		label = "BSPDATA"
		use-mke2fs = true
	}
	size = 16M
}

image sdcard.img {
	hdimage {
		partition-table-type = "mbr"
		align = 4M
	}
	partition idbloader {
		in-partition-table = "false"
		image = "idbloader.img"
		offset = 32K
	}
	partition uboot {
		in-partition-table = "false"
		image = "uboot-x4.img"
		offset = 8M
	}
	partition trust {
		in-partition-table = "false"
		image = "trust.img"
		offset = 12M
	}
	partition boot {
		partition-type = 0xC
		bootable = "true"
		image = "boot.vfat"
		offset = 16M
		size = ${boot_mb}M
	}
	partition rootfs {
		partition-type = 0x83
		image = "rootfs.squashfs"
		size = ${rootfs_mb}M
	}
	partition data {
		partition-type = 0x83
		image = "data.ext4"
		size = 16M
	}
}
EOF

echo "post-image: genimage config:"
cat "$CFG"

support/scripts/genimage.sh -c "$CFG"

echo "post-image: created $BIN/sdcard.img ($(du -h "$BIN/sdcard.img" | cut -f1))"
