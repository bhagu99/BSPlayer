#!/bin/sh
# Prints the GitHub release description for a version: its section of
# CHANGELOG.md, then the downloads and flashing steps.
#   .github/release-notes.sh 1.3.1 [release-dir]
# release-dir (optional) holds the files being published: only boards whose
# image is there are listed.
set -eu
V=${1#v}
DIR=${2:-}
REPO=${GITHUB_REPOSITORY:-bhagu99/BSPlayer}
ROOT=$(cd "$(dirname "$0")/.." && pwd)

NOTES=$(awk -v v="$V" '
	/^## / { p = ($2 == v); next }
	p' "$ROOT/CHANGELOG.md")
if [ -z "$(echo "$NOTES" | tr -d '[:space:]')" ]; then
	echo "release-notes: no section '## $V' in CHANGELOG.md" >&2
	exit 1
fi
echo "$NOTES" | sed -e :a -e '/^\n*$/{$d;N;ba' -e '}'   # drop trailing blank lines

atleast() { [ "$(printf '%s\n' "$1" "$V" | sort -V | head -n 1)" = "$1" ]; }
# file names: BSPlayer-1.4.0-RPi3B.img.gz since the OS was renamed in 1.4.0,
# TinyMusicOS-1.3.1-RPi3B.img.gz in 1.3.1, TinyMusicOS-RPi3B.img.gz before
if atleast 1.4.0; then
	P="BSPlayer-$V-" SRC="BSPlayer-$V-Source.zip" SUM="$V-"
elif atleast 1.3.1; then
	P="TinyMusicOS-$V-" SRC="TinyMusicOS-$V-Source.zip" SUM="$V-"
else
	P="TinyMusicOS-" SRC="TinyMusicOS-Source.zip" SUM=""
fi

# boards per release: from the files being published, else by version
# (the Orange Pi 5 Plus image exists since 1.3.0)
has() {
	if [ -n "$DIR" ]; then
		[ -e "$DIR/$P$1.img.gz" ]
	elif [ "$1" = OrangePi5Plus ]; then
		atleast 1.3.0
	elif [ "${1%-NewKernel}" != "$1" ]; then
		# test images with newer kernels, 1.7.2 to 1.9.1; since 1.9.2 the
		# normal images have those kernels
		atleast 1.7.2 && ! atleast 1.9.2
	fi
}

cat <<EOF

## Downloads

Each board has its own image. Download the \`.img.gz\` for your board:

| Board | Image |
|---|---|
EOF
has RPi3B && echo "| Raspberry Pi 3 Model B | \`${P}RPi3B.img.gz\` |"
has OrangePi5Plus && echo "| Orange Pi 5 Plus (RK3588) | \`${P}OrangePi5Plus.img.gz\` |"
has H96MaxPlus-RK3328 && echo "| H96 Max+ and other RK3328 TV boxes (test) | \`${P}H96MaxPlus-RK3328.img.gz\` |"
[ -n "$DIR" ] && [ -e "$DIR/${P}UbiSlate7DCStar.zip" ] &&
	echo "| Datawind UbiSlate 7DC Star tablet (experimental, see INSTALL.md in the zip) | \`${P}UbiSlate7DCStar.zip\` |"
[ -n "$DIR" ] && [ -e "$DIR/${P}GT-I9082.zip" ] &&
	echo "| Samsung Galaxy Grand Duos GT-I9082 phone (test, see README.txt in the zip) | \`${P}GT-I9082.zip\` |"
has RPi3B-NewKernel && echo "| Raspberry Pi 3 Model B, newer kernel (test) | \`${P}RPi3B-NewKernel.img.gz\` |"
has OrangePi5Plus-NewKernel && echo "| Orange Pi 5 Plus, newer kernel (test) | \`${P}OrangePi5Plus-NewKernel.img.gz\` |"
if has RPi3B-NewKernel || has OrangePi5Plus-NewKernel; then
	cat <<'NOTE'

The *newer kernel* images are the same player with a newer Linux kernel (Raspberry Pi:
Raspberry Pi's current 6.18 kernel instead of 6.1; Orange Pi: the newest mainline kernel
instead of 6.18). They are for testing: if something works worse than with the normal
image, use the normal one and please report it.
NOTE
fi
cat <<EOF

The \`.img\` files are the same images uncompressed. \`SHA256SUMS-$SUM<board>\` and the
\`.sha256\` files are checksums, and \`size-report-$SUM<board>.txt\` lists the image sizes.
\`$SRC\` is the complete source.

## Installing

1. Flash the \`.img.gz\` to a microSD card (1 GB or more) with
   [Raspberry Pi Imager](https://www.raspberrypi.com/software/) (*Use custom*) or
   [balenaEtcher](https://etcher.balena.io/). Both unpack it themselves.
2. Put the card in the board. Connect a screen and speakers, and plug in a USB drive with music.
3. Power on: the player starts by itself. On the first boot the free space on the card
   becomes a **MUSIC** partition you can fill from any PC.

RK3328 TV box: Android can stay installed; its boot loader starts BSPlayer from the card.
If the box still starts Android, see *H96 Max+* in the README.

If Windows offers to format the card's other partitions, click **Cancel**.
Full instructions are in the [README](https://github.com/$REPO/blob/v$V/README.md).
EOF
