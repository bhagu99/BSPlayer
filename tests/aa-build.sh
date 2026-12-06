#!/usr/bin/env bash
# Builds the Android Auto helper (src/aa, bsp-aa) natively against the same
# aasdk commit the OS image uses (br2-external/package/bsp-aa), then starts it
# once with no phone attached to check that it runs and speaks the protocol.
#
# Needs: build-essential cmake pkg-config libboost-system-dev libboost-log-dev
#        libusb-1.0-0-dev libssl-dev libprotobuf-dev protobuf-compiler libasound2-dev
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/output/aa-build}"
PKG="$ROOT/br2-external/package/bsp-aa"
COMMIT=$(sed -n 's/^BSP_AA_VERSION = //p' "$PKG/bsp-aa.mk")
TARBALL="bsp-aa-$COMMIT.tar.gz"
SHA=$(awk -v f="$TARBALL" '$1 == "sha256" && $3 == f { print $2 }' "$PKG/bsp-aa.hash")
VERSION=$(cat "$ROOT/VERSION")

rm -rf "$OUT"
mkdir -p "$OUT"
echo "==> aasdk $COMMIT"
curl -fsSL -o "$OUT/$TARBALL" "https://github.com/opencardev/aasdk/archive/$COMMIT/$TARBALL"
echo "$SHA  $OUT/$TARBALL" | sha256sum -c -
tar xzf "$OUT/$TARBALL" -C "$OUT"
AASDK="$OUT/aasdk-$COMMIT"

echo "==> building bsp-aa"
cmake -S "$ROOT/src/aa" -B "$OUT/build" -DAASDK_DIR="$AASDK" -DBSP_AA_VERSION="$VERSION" -DCMAKE_BUILD_TYPE=Release
cmake --build "$OUT/build" -j"$(nproc)"
ls -l "$OUT/build/bsp-aa"

echo "==> smoke run (no phone; sound to the ALSA null device)"
# stdin closes after a second: the helper must report its state and exit cleanly
set +e
(sleep 1) | timeout 20 "$OUT/build/bsp-aa" -s 1280x720 -a null > "$OUT/frames.bin" 2> "$OUT/bsp-aa.log"
rc=$?
set -e
cat "$OUT/bsp-aa.log"
od -c "$OUT/frames.bin" | head -5
if grep -aq "USB is not available" "$OUT/frames.bin"; then
	echo "(no USB on this machine: the helper reported it, as it should)"
elif [ $rc -ne 0 ]; then
	echo "bsp-aa exited with status $rc"
	exit 1
elif ! grep -aq waiting "$OUT/frames.bin"; then
	echo "bsp-aa sent no status frame"
	exit 1
fi
echo "==> bsp-aa OK"
