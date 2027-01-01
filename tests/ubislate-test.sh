#!/usr/bin/env bash
# The UbiSlate 7DC Star's parts on a PC (simulated; not the tablet):
#   tests/ubislate-test.sh OUTPUT-DIR PLAYER [MEDIA-DIR]
#  1. the boot image tools (mtkboot-test.py), the scripts' syntax, and that none
#     of the board's scripts can partition or format
#  2. the player's own display and input code on a stand-in for MediaTek's
#     framebuffer and touch driver (fake-mtkfb.c): a tap on a tile of Home
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$1"
PLAYER="$2"
MEDIA="${3:-}"
B="$ROOT/br2-external/board/ubislate7dcstar"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
fail() { echo "ubislate test: $*"; exit 1; }

python3 "$ROOT/tests/mtkboot-test.py" > "$OUT/mtkboot-test.txt" || { cat "$OUT/mtkboot-test.txt"; exit 1; }
tail -n 1 "$OUT/mtkboot-test.txt"

L="$B/rootfs-overlay/usr/lib/tinymusic"
for f in "$B/initramfs/init" "$L"/*; do
	sh -n "$f" || fail "syntax: $f"
done
for f in "$B/post-build.sh" "$B/post-image.sh"; do bash -n "$f" || fail "syntax: $f"; done
# Android's partitions are only ever named to make them read-only
if grep -v '^[[:space:]]*#' "$B/initramfs/init" "$L"/* | grep -E 'mke2fs|mkfs|mkdosfs|sfdisk|fdisk|parted|of=/dev|> */dev/(mmc|block)'; then
	fail "a script of this board writes to a partition"
fi
# the shared scripts must find this board's paths, not p1 to p4 of the eMMC
( . "$L/disk.sh"
  for p in "$DISK" "$BOOTPART" "$ROOTPART" "$DATAPART" "$MUSICPART"; do
	case "$p" in *mmcblk0*) echo "disk.sh names $p"; exit 1 ;; esac
  done ) || fail "disk.sh points into Android's memory"
echo "ok: scripts"

${CC:-cc} -shared -fPIC -O1 -Wall -o "$OUT/fake-mtkfb.so" "$ROOT/tests/fake-mtkfb.c" -ldl -lpthread
mkdir -p "$OUT/input"
: > "$OUT/input/event0"

run() { # run NAME SECONDS [ENV...]: the player on the stand-in, then its picture as NAME.ppm
	local name=$1 secs=$2
	shift 2
	rm -rf "$OUT/data-$name"
	mkdir -p "$OUT/data-$name"
	env "$@" LD_PRELOAD="$OUT/fake-mtkfb.so" FAKE_MTKFB_OUT="$OUT/$name.raw" FAKE_MTKFB_INPUTDIR="$OUT/input" \
		TINYMUSIC_BOARD=ubislate7dcstar timeout -s TERM -k 5 "$secs" \
		"$PLAYER" --data "$OUT/data-$name" ${MEDIA:+--media "$MEDIA"} > "$OUT/$name.log" 2>&1 || true
	python3 - "$OUT/$name.raw" "$OUT/$name.ppm" <<'PY'
import sys
head, px = open(sys.argv[1], "rb").read().split(b"\n", 1)
print(head.decode())
assert b"yoffset=0 bpp=32" in head, "wrong mode"
assert len(px) == 800 * 480 * 4, "short picture"
assert px[3::4] == b"\xff" * (800 * 480), "alpha is not 255 everywhere"
assert len(set(px[i:i + 4] for i in range(0, len(px), 404))) > 10, "the picture is empty"
rgb = bytearray(800 * 480 * 3)
rgb[0::3], rgb[1::3], rgb[2::3] = px[2::4], px[1::4], px[0::4]
open(sys.argv[2], "wb").write(b"P6 800 480 255\n" + rgb)
PY
}
# two starts at once: as after a recovery boot; and after a normal boot, with a tap on
# the last tile (Settings in the car layout)
run mtkfb-home 7 & a=$!
run mtkfb-tap 7 FAKE_MTKFB_16=1 FAKE_MTKFB_TAPS="4500:527,320" & b=$!
wait $a || fail "display (32 bpp start): see $OUT/mtkfb-home.log"
wait $b || fail "display (16 bpp start): see $OUT/mtkfb-tap.log"
grep -q "'mtk-tpd'.*(touch screen)" "$OUT/mtkfb-tap.log" || fail "the touch panel was not recognised"
# 527 of 800 and 320 of 480, in 65535ths
grep -q "event0 tap 1 at 43171,43690 " "$OUT/mtkfb-tap.log" || fail "no tap, or at the wrong place"
cmp -s "$OUT/mtkfb-home.ppm" "$OUT/mtkfb-tap.ppm" && fail "the tap changed nothing on the screen"
rm -f "$OUT"/mtkfb-*.raw
echo "ubislate test: passed"
