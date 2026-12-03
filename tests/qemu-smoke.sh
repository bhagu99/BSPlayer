#!/usr/bin/env bash
# EMULATED boot smoke test (not real hardware).
#
# QEMU's raspi machines do not emulate the VC4 display, the audio firmware or
# the Pi 3's USB host, so this only proves that the kernel boots from the
# image, mounts the squashfs root, runs our init scripts and starts the player
# (which then runs headless). Real-hardware testing is still required.
#
# usage: tests/qemu-smoke.sh output/rpi3b/deploy/TinyMusicOS-<version>-RPi3B.img output/rpi3b/build/images
set -uo pipefail

IMG="$1"
IMAGES="$2"
WORK="$(mktemp -d)"
LOG="${3:-$WORK/serial.log}"
trap 'rm -rf "$WORK"' EXIT

cp "$IMG" "$WORK/sd.img"
qemu-img resize -f raw "$WORK/sd.img" 256M >/dev/null   # SD size must be a power of two

timeout 150 qemu-system-arm -M raspi2b -m 1G -smp 4 \
	-kernel "$IMAGES/zImage" -dtb "$IMAGES/bcm2710-rpi-3-b.dtb" \
	-drive if=sd,format=raw,file="$WORK/sd.img" \
	-append "root=/dev/mmcblk0p2 rootfstype=squashfs ro rootwait console=ttyAMA0,115200 loglevel=6" \
	-serial file:"$LOG" -display none -no-reboot >/dev/null 2>&1 &
QPID=$!

ok=0
for _ in $(seq 1 140); do
	sleep 1
	if grep -q "tinymusicos: player starting" "$LOG" 2>/dev/null; then
		sleep 5
		ok=1
		break
	fi
	kill -0 $QPID 2>/dev/null || break
done
kill $QPID 2>/dev/null
wait $QPID 2>/dev/null

echo "----- serial log (tail) -----"
tail -n 60 "$LOG" 2>/dev/null
echo "-----------------------------"
for marker in "VFS: Mounted root (squashfs" "tinymusicos: rcS complete" "tinymusicos: player starting"; do
	if grep -q "$marker" "$LOG" 2>/dev/null; then echo "PASS  $marker"; else echo "FAIL  $marker"; fi
done
if grep -q "player exited" "$LOG" 2>/dev/null; then
	echo "NOTE  player restarted at least once under emulation (expected without display/audio hardware)"
fi
[ $ok -eq 1 ]
