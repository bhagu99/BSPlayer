#!/usr/bin/env bash
# Puts together the files for the UbiSlate 7DC Star. $1 = BINARIES_DIR
#
#  kit/                      becomes BSPlayer-<version>-UbiSlate7DCStar.zip
#   INSTALL.md               what to do with it
#   mtkboot.py               joins ramdisk.cpio.gz and the tablet's own kernel
#   ramdisk.cpio.gz          initramfs/init + BusyBox
#   bsplayer/                the folder for the tablet's storage (or an SD card)
#     rootfs.squashfs        root filesystem
#     rootfs.ext4            the same, for a kernel without squashfs
#
# There is no finished boot image: the kernel in it is the tablet's own, which
# this project neither has nor may publish.
set -euo pipefail

BIN="$1"
BOARD_DIR="$(cd "$(dirname "$0")" && pwd)"
KIT="$BIN/kit"
: "${TARGET_DIR:?}" "${HOST_DIR:?}"

die() { echo "post-image: ERROR: $*" >&2; exit 1; }

for f in rootfs.squashfs rootfs.ext4; do
	[ -s "$BIN/$f" ] || die "missing $BIN/$f"
done

# BusyBox must need nothing but the C library, or the RAM disk would not start
READELF="$(ls "$HOST_DIR"/bin/*-linux-musleabihf-readelf "$HOST_DIR"/bin/*-readelf 2>/dev/null | head -n 1)"
[ -n "$READELF" ] || die "no readelf in the toolchain"
NEEDED="$("$READELF" -d "$TARGET_DIR/bin/busybox" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')"
for l in $NEEDED; do
	case "$l" in libc.so | libc.musl-*) ;; *) die "BusyBox needs $l, which is not in the RAM disk" ;; esac
done

rm -rf "$KIT"
mkdir -p "$KIT/bsplayer"
python3 "$BOARD_DIR/tools/mkramdisk.py" "$TARGET_DIR" "$BOARD_DIR/initramfs/init" "$KIT/ramdisk.cpio.gz"
# the recovery partition has 6 MiB, and the stock kernel takes most of it
size=$(stat -c %s "$KIT/ramdisk.cpio.gz")
[ "$size" -lt 1572864 ] || die "the RAM disk is too large ($size bytes)"
cp "$BIN/rootfs.squashfs" "$KIT/bsplayer/"
cp -L "$BIN/rootfs.ext4" "$KIT/bsplayer/"
cp "$BOARD_DIR/tools/mtkboot.py" "$BOARD_DIR/INSTALL.md" "$KIT/"
(cd "$KIT" && sha256sum ramdisk.cpio.gz bsplayer/* > SHA256SUMS)
echo "post-image: created $KIT"
ls -l "$KIT" "$KIT/bsplayer"
