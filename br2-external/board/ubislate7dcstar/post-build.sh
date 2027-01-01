#!/usr/bin/env bash
# This board's part of board/common/post-build.sh (called at its end).
# $1 = TARGET_DIR
set -euo pipefail
TARGET="$1"
die() { echo "post-build (ubislate7dcstar): ERROR: $*" >&2; exit 1; }

# the FAT volume with the bsplayer folder; the RAM disk hands it over here
mkdir -p "$TARGET/volume"

# An SD card may have any partition table: its first partition is the music one.
sed -i 's/^mmcblk\[0-9\]+p4 /mmcblk1p1      /' "$TARGET/etc/mdev.conf"
grep -q '^mmcblk1p1 .*automount$' "$TARGET/etc/mdev.conf" || die "mdev.conf: no rule for the SD card"
grep -q '^mmcblk\[0-9\]+p4' "$TARGET/etc/mdev.conf" && die "mdev.conf still mounts p4 (Android's system)"

# The scripts of the other boards partition and format their own card by number.
# Here those numbers are Android's: make sure this board's versions are in place.
for f in disk.sh mount-data music-partition; do
	cmp -s "$TARGET/usr/lib/tinymusic/$f" "$(dirname "$0")/rootfs-overlay/usr/lib/tinymusic/$f" ||
		die "$f is not this board's version"
done
# and no program that partitions or formats is in the image at all
rm -f "$TARGET"/sbin/{mke2fs,mkfs.*,mkdosfs,sfdisk,fdisk,cfdisk,parted} \
	"$TARGET"/usr/sbin/{mke2fs,mkfs.*,mkdosfs,sfdisk,fdisk,cfdisk,parted} \
	"$TARGET"/usr/bin/{partx,sfdisk}

# An empty settings file system, unpacked on the first start by mount-data.
# Linux 3.4 cannot mount the newer ext4 features.
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
truncate -s 64M "$T/data.img"
MKE2FS="${HOST_DIR:-/usr}/sbin/mke2fs"
[ -x "$MKE2FS" ] || MKE2FS=mke2fs
"$MKE2FS" -q -F -t ext4 -L BSPDATA -m 0 \
	-O '^64bit,^metadata_csum,^metadata_csum_seed,^orphan_file' \
	-E lazy_itable_init=0,lazy_journal_init=0 "$T/data.img"
mkdir -p "$TARGET/usr/share/bsplayer"
gzip -9 -n < "$T/data.img" > "$TARGET/usr/share/bsplayer/data.img.gz"
