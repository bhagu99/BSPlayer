# Sourced by the BSPlayer scripts: finds the card the system booted from,
# from root= on the kernel command line (Raspberry Pi: /dev/mmcblk0p2,
# Orange Pi 5 Plus SD slot: /dev/mmcblk1p2; RK3328 TV box: card
# /dev/mmcblk0p2, or /dev/mmcblk1p2 once installed in the internal memory).
#   DISK       whole device             /dev/mmcblk0
#   BOOTPART   p1  FAT boot partition
#   ROOTPART   p2  squashfs root filesystem
#   DATAPART   p3  ext4 settings partition
#   MUSICPART  p4  FAT32 MUSIC partition (created on first boot)

ROOTPART=$(sed -n 's/.*root=\([^ ]*\).*/\1/p' /proc/cmdline 2>/dev/null)
case "$ROOTPART" in
/dev/mmcblk*p[0-9]* | /dev/nvme*p[0-9]*)
	DISK=${ROOTPART%p[0-9]*}
	PFX=${DISK}p
	;;
/dev/sd[a-z][0-9]*)
	DISK=${ROOTPART%%[0-9]*}
	PFX=$DISK
	;;
*)
	DISK=/dev/mmcblk0
	PFX=/dev/mmcblk0p
	ROOTPART=${PFX}2
	;;
esac
BOOTPART=${PFX}1
DATAPART=${PFX}3
MUSICPART=${PFX}4
