# Sourced by the BSPlayer scripts (this board's version of board/common's file).
#
# The other boards own the card they boot from, and find their partitions by
# number. Here the numbers belong to Android (p3 holds the tablet's protected
# data, p4 is Android itself), so none of them is named: BSPlayer lives in
# files on a FAT volume, which the RAM disk has mounted at /volume.
#   DISK, BOOTPART, ROOTPART, DATAPART   do not exist on this board
#   MUSICPART    an SD card, mounted like the other boards' MUSIC partition
#   VOLUMEDEV    the FAT partition that holds the bsplayer folder
#   REPORT_DIR   where the diagnostics report goes
#   REPORT_SKIP  the same volume as the player sees it: no second copy there

DISK=/dev/none
BOOTPART=/dev/none1
ROOTPART=/dev/none2
DATAPART=/dev/none3
MUSICPART=/dev/mmcblk1p1
VOLUMEDEV=$(awk '$2 == "/volume" { print $1; exit }' /proc/mounts 2>/dev/null)
REPORT_DIR=/volume/bsplayer
case "$VOLUMEDEV" in
/dev/mmcblk1*) VOLUMENAME=SD_Card ;;
*)             VOLUMENAME=Tablet ;;
esac
REPORT_SKIP=/media/$VOLUMENAME
