#!/usr/bin/env bash
# Runs after all packages are installed into the target directory and before
# the root filesystem image is created. Shared by all boards.
# $1 = TARGET_DIR, $2 = board (rpi3b, opi5plus, h96maxplus, ubislate7dcstar: BR2_ROOTFS_POST_SCRIPT_ARGS)
set -euo pipefail

TARGET="$1"
BOARD="${2:-rpi3b}"
VERSION="$(cat "${BR2_EXTERNAL_TINYMUSICOS_PATH}/../VERSION" 2>/dev/null || echo dev)"

# Scripts written on Windows may lose their executable bit: set it explicitly.
chmod 0755 "$TARGET/etc/init.d/rcS" "$TARGET/etc/init.d/rcK" \
	"$TARGET/usr/bin/tinymusic-launch" \
	"$TARGET"/usr/lib/tinymusic/*

# Our rcS replaces Buildroot's S?? scripts (syslogd, klogd, mdev, ...).
rm -f "$TARGET"/etc/init.d/S[0-9][0-9]*

# Mount points that must exist on the read-only root.
mkdir -p "$TARGET/data" "$TARGET/media"

# Keep only the fonts the UI uses.
if [ -d "$TARGET/usr/share/fonts" ]; then
	find "$TARGET/usr/share/fonts" -type f \
		! -name DejaVuSans.ttf ! -name DejaVuSans-Bold.ttf \
		! -path '*/fonts/android/*' -delete
	find "$TARGET/usr/share/fonts" -type d -empty -delete
fi
rm -rf "$TARGET/etc/fonts" "$TARGET/usr/share/fontconfig"

# Remove leftovers nobody on an appliance needs.
rm -rf "$TARGET/usr/share/man" "$TARGET/usr/share/doc" "$TARGET/usr/share/info" \
	"$TARGET/usr/share/locale" "$TARGET/usr/share/bash-completion" \
	"$TARGET/usr/include" "$TARGET/usr/lib/pkgconfig" "$TARGET/usr/share/pkgconfig" \
	"$TARGET/usr/share/ffmpeg" "$TARGET/usr/lib/cmake"
find "$TARGET" \( -name '*.a' -o -name '*.la' \) -type f -delete

# Bluetooth state must survive reboots on a read-only root:
#   pairing keys -> /data/bluetooth (persistent), D-Bus machine id -> /tmp
rm -rf "$TARGET/var/lib/bluetooth" "$TARGET/var/lib/dbus" "$TARGET/var/lib/bluealsa"
mkdir -p "$TARGET/var/lib"
ln -sfn /data/bluetooth "$TARGET/var/lib/bluetooth"
ln -sfn /tmp/dbus "$TARGET/var/lib/dbus"
ln -sfn /tmp/bluealsa "$TARGET/var/lib/bluealsa"
ln -sfn /tmp/dbus/machine-id "$TARGET/etc/machine-id"
if [ "$BOARD" = rpi3b ] && [ -e "$TARGET/usr/bin/dbus-daemon" ] &&
	! ls "$TARGET"/lib/firmware/brcm/BCM43430A1*.hcd >/dev/null 2>&1; then
	echo "post-build: WARNING: Bluetooth firmware brcm/BCM43430A1.hcd is missing" >&2
fi

# Release information.
case "$BOARD" in
opi5plus) BOARD_NAME="Orange Pi 5 Plus" ;;
h96maxplus) BOARD_NAME="H96 Max+ (RK3328 TV box)" ;;
ubislate7dcstar) BOARD_NAME="Datawind UbiSlate 7DC Star" ;;
*)        BOARD_NAME="Raspberry Pi 3 Model B" ;;
esac
echo "$BOARD" > "$TARGET/etc/bsplayer-board"
cat > "$TARGET/etc/os-release" <<EOF
NAME="BSPlayer"
ID=bsplayer
VERSION_ID="$VERSION"
PRETTY_NAME="BSPlayer $VERSION ($BOARD_NAME)"
HOME_URL="https://github.com/bhagu99/BSPlayer"
EOF
# what the About page shows: release date and headline, board, build date
bash "${BR2_EXTERNAL_TINYMUSICOS_PATH}/board/common/release-info.sh" "$VERSION" "$BOARD_NAME" \
	"${BR2_EXTERNAL_TINYMUSICOS_PATH}/../CHANGELOG.md" >> "$TARGET/etc/os-release"
echo "BSPlayer $VERSION ($BOARD_NAME)" > "$TARGET/etc/bsplayer-release"

# Firmware for a board's built-in Wi-Fi chips that linux-firmware does not
# carry: board/<board>/wifi-firmware.list (fetched once, checked by git blob id).
FWLIST="${BR2_EXTERNAL_TINYMUSICOS_PATH}/board/$BOARD/wifi-firmware.list"
if [ -f "$FWLIST" ]; then
	FWCACHE="${BSPLAYER_FW_CACHE:-${BR2_DL_DIR:-${BUILD_DIR:-/tmp}}/bsplayer-wifi-firmware}"
	FWBASE="${BSPLAYER_FW_BASE:-https://raw.githubusercontent.com/armbian/firmware}"
	FWCOMMIT=""
	blob_id() { { printf 'blob %s\0' "$(wc -c < "$1" | tr -d ' ')"; cat "$1"; } | sha1sum | cut -d' ' -f1; }
	mkdir -p "$FWCACHE"
	while read -r id src dst; do
		case "$id" in '' | '#'*) continue ;; esac
		if [ "$id" = commit ]; then
			FWCOMMIT="$src"
			continue
		fi
		if [ "$id" = base ]; then	# another repository for the lines that follow
			FWBASE="$src"
			FWCOMMIT=""
			continue
		fi
		[ -n "$FWCOMMIT" ] && [ -n "$dst" ] || { echo "post-build: bad line in $FWLIST: $id $src $dst" >&2; exit 1; }
		f="$FWCACHE/$id"
		if [ ! -s "$f" ] || [ "$(blob_id "$f")" != "$id" ]; then
			echo "post-build: fetching Wi-Fi firmware $src"
			rm -f "$f"
			wget -q -t 3 -T 60 -O "$f.part" "$FWBASE/$FWCOMMIT/$src" && mv "$f.part" "$f" ||
				{ echo "post-build: cannot fetch $FWBASE/$FWCOMMIT/$src" >&2; exit 1; }
		fi
		if [ "$(blob_id "$f")" != "$id" ]; then
			echo "post-build: $src is not the expected file (git blob id $(blob_id "$f"), wanted $id)" >&2
			rm -f "$f"
			exit 1
		fi
		install -D -m 0644 "$f" "$TARGET/lib/firmware/$dst"
	done < "$FWLIST"
fi

# What only one board needs: board/<board>/post-build.sh
BOARDPOST="${BR2_EXTERNAL_TINYMUSICOS_PATH}/board/$BOARD/post-build.sh"
if [ -f "$BOARDPOST" ]; then
	bash "$BOARDPOST" "$TARGET"
fi
