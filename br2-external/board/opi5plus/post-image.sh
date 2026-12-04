#!/usr/bin/env bash
# Assembles the bootable microSD image for the Orange Pi 5 Plus.
# $1 = BINARIES_DIR
#
#  sdcard.img (MBR)
#   32 KiB   U-Boot (u-boot-rockchip.bin: DDR init + SPL + BL31 + U-Boot),
#            outside the partition table, read by the RK3588 boot ROM.
#            Armbian's prebuilt file from board/opi5plus/u-boot (see README there).
#   p1  FAT32  BSPBOOT  64 MiB at 16 MiB   kernel, device tree, extlinux.conf
#   p2  squashfs (ro)                        root filesystem
#   p3  ext4   BSPDATA  16 MiB              settings, queue, playlists
#   p4  FAT32  MUSIC     created on first boot from the remaining space
set -euo pipefail

BIN="$1"
BOARD_DIR="$(cd "$(dirname "$0")" && pwd)"
STAGE="$BIN/tmos-boot"
DTB=rk3588-orangepi-5-plus.dtb

die() { echo "post-image: ERROR: $*" >&2; exit 1; }

# the boot loader: Armbian's build, checked against its checksum
UB="$BOARD_DIR/u-boot"
gzip -dc "$UB/u-boot-rockchip.bin.gz" > "$BIN/u-boot-rockchip.bin" || die "cannot unpack $UB/u-boot-rockchip.bin.gz"
(cd "$BIN" && sha256sum -c "$UB/u-boot-rockchip.bin.sha256") || die "u-boot-rockchip.bin does not match its checksum"

for f in u-boot-rockchip.bin Image "$DTB" rootfs.squashfs; do
	[ -f "$BIN/$f" ] || die "missing $BIN/$f"
done

rm -rf "$STAGE"
mkdir -p "$STAGE/extlinux"
cp "$BIN/Image" "$BIN/$DTB" "$STAGE/"
cp "$BOARD_DIR/extlinux.conf" "$STAGE/extlinux/extlinux.conf"
cat > "$STAGE/README.txt" <<'EOF'
BSPlayer boot partition (Orange Pi 5 Plus).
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
	partition u-boot {
		in-partition-table = "false"
		image = "u-boot-rockchip.bin"
		offset = 32K
		size = 16352K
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
