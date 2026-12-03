#!/usr/bin/env bash
# Assembles the bootable microSD image. $1 = BINARIES_DIR
#
#  sdcard.img (MBR, 4 MiB aligned)
#   p1  FAT32  TMOSBOOT  48 MiB   firmware, config.txt, cmdline.txt, kernel, DTBs
#   p2  squashfs (ro)             root filesystem
#   p3  ext4   TMOSDATA  16 MiB   settings, queue, playlists
#   p4  FAT32  MUSIC              created on first boot from the remaining space
set -euo pipefail

BIN="$1"
BOARD_DIR="$(cd "$(dirname "$0")" && pwd)"
FW="$BIN/rpi-firmware"
STAGE="$BIN/tmos-boot"

die() { echo "post-image: ERROR: $*" >&2; exit 1; }

rm -rf "$STAGE"
mkdir -p "$STAGE/overlays"

for f in bootcode.bin start.elf fixup.dat; do
	[ -f "$FW/$f" ] || die "missing firmware file $FW/$f"
	cp "$FW/$f" "$STAGE/"
done
[ -f "$BIN/zImage" ] || die "missing kernel $BIN/zImage"
cp "$BIN/zImage" "$STAGE/"

dtb_found=0
for d in bcm2710-rpi-3-b.dtb bcm2710-rpi-3-b-plus.dtb; do
	if [ -f "$BIN/$d" ]; then cp "$BIN/$d" "$STAGE/"; dtb_found=1; fi
done
[ -f "$STAGE/bcm2710-rpi-3-b.dtb" ] || die "missing bcm2710-rpi-3-b.dtb"

# All device-tree overlays go on the card (a few MB): touch screens, DSI/SPI
# displays and HATs are then enabled with one dtoverlay= line in config.txt.
OVL=""
for dir in "$FW/overlays" "$BIN/overlays"; do
	[ -f "$dir/vc4-kms-v3d.dtbo" ] && { OVL=$dir; break; }
done
[ -n "$OVL" ] || die "missing overlay vc4-kms-v3d.dtbo (needed for the KMS display driver)"
cp "$OVL"/*.dtbo "$STAGE/overlays/"
[ -f "$OVL/overlay_map.dtb" ] && cp "$OVL/overlay_map.dtb" "$STAGE/overlays/"
[ -f "$OVL/README" ] && cp "$OVL/README" "$STAGE/overlays/"
for o in vc4-kms-dsi-7inch vc4-kms-dsi-waveshare-panel piscreen ads7846; do
	[ -f "$STAGE/overlays/$o.dtbo" ] || echo "post-image: note: overlay $o.dtbo not in this firmware release"
done
echo "post-image: $(ls "$STAGE/overlays" | wc -l) overlays, $(du -sh "$STAGE/overlays" | cut -f1)"

cp "$BOARD_DIR/config.txt" "$STAGE/config.txt"
cp "$BOARD_DIR/cmdline.txt" "$STAGE/cmdline.txt"
cat > "$STAGE/README.txt" <<'EOF'
TinyMusicOS boot partition.
config.txt  - firmware settings (display, audio, UART)
cmdline.txt - kernel command line
Music goes on a USB drive or on the "MUSIC" partition, not here.
EOF

# rootfs partition = squashfs size rounded up to 4 MiB, plus 4 MiB headroom
ROOTFS="$BIN/rootfs.squashfs"
[ -f "$ROOTFS" ] || die "missing $ROOTFS"
rootfs_bytes=$(stat -c %s "$ROOTFS")
rootfs_mb=$(( (rootfs_bytes + 4194303) / 4194304 * 4 + 4 ))

files=""
for f in "$STAGE"/*; do
	files="$files\t\t\t\"tmos-boot/$(basename "$f")\",\n"
done

CFG="$BIN/genimage-tinymusicos.cfg"
{
	echo "image boot.vfat {"
	echo "	vfat {"
	echo "		label = \"TMOSBOOT\""
	echo "		files = {"
	printf "%b" "$files" | sed '$ s/,$//'
	echo "		}"
	echo "	}"
	echo "	size = 48M"
	echo "}"
	echo
	echo "image data.ext4 {"
	echo "	ext4 {"
	echo "		label = \"TMOSDATA\""
	echo "		use-mke2fs = true"
	echo "	}"
	echo "	size = 16M"
	echo "}"
	echo
	echo "image sdcard.img {"
	echo "	hdimage {"
	echo "		partition-table-type = \"mbr\""
	echo "		align = 4M"
	echo "	}"
	echo "	partition boot {"
	echo "		partition-type = 0xC"
	echo "		bootable = \"true\""
	echo "		image = \"boot.vfat\""
	echo "		size = 48M"
	echo "	}"
	echo "	partition rootfs {"
	echo "		partition-type = 0x83"
	echo "		image = \"rootfs.squashfs\""
	echo "		size = ${rootfs_mb}M"
	echo "	}"
	echo "	partition data {"
	echo "		partition-type = 0x83"
	echo "		image = \"data.ext4\""
	echo "		size = 16M"
	echo "	}"
	echo "}"
} > "$CFG"

echo "post-image: genimage config:"
cat "$CFG"

# Buildroot helper: runs genimage with an empty root path in BINARIES_DIR.
support/scripts/genimage.sh -c "$CFG"

echo "post-image: created $BIN/sdcard.img ($(du -h "$BIN/sdcard.img" | cut -f1))"
