#!/usr/bin/env bash
# Quick cross build of the player and the files around it, after build-deps.sh:
#   W=~/gt9082 bash build-player.sh REPOSITORY   -> $W/bsplayer.tar (unpack as /data/bsplayer)
set -euo pipefail
W="${W:-$HOME/gt9082}"; P="$W/out"; REPO="$1"; B="$REPO/br2-external/board/gti9082"
export PATH="$W/bin:$PATH"
cat > "$W/bin/gt-pkg-config" <<X
#!/bin/sh
case "\$*" in
*--exists*) exit 1 ;;
*--cflags*) echo "-I$P/include -I$P/include/freetype2 -I$P/alsa/usr/include" ;;
*--libs*) echo "-L$P/lib -L$P/alsa/usr/lib -lasound -lavformat -lavcodec -lswresample -lswscale -lavutil -lfreetype -lz" ;;
esac
X
chmod +x "$W/bin/gt-pkg-config"
mkdir -p "$W/player"
# only changed files, with their times, so that make builds only these
rsync -a --delete --exclude '*.o' --exclude tinymusic "$REPO/src/player/" "$W/player/"
make -C "$W/player" -j"$(nproc)" CC=arm-cc CFLAGS="-O2 -g0" LDFLAGS="-static" PKG_CONFIG=gt-pkg-config VERSION="$(cat "$REPO/VERSION")-gt"
R="$W/bsplayer/root"
rm -rf "$W/bsplayer"
mkdir -p "$R"/{bin,sbin,dev,proc,sys,tmp,run,data,media/phone,system,usr/bin,usr/share/fonts/dejavu,usr/share/fonts/android,usr/share/alsa,etc}
ln -s /run "$R/var"
cp "$W/player/tinymusic" "$R/usr/bin/"
cp "$P/busybox" "$R/bin/busybox"
for a in $(cat "$W"/src/busybox-*/busybox.links 2>/dev/null | sed 's|.*/||' | sort -u) sh cat ls mount; do [ -e "$R/bin/$a" ] || ln -s busybox "$R/bin/$a"; done
cp "$W"/src/dejavu-fonts-ttf-*/ttf/DejaVuSans{,-Bold}.ttf "$R/usr/share/fonts/dejavu/"
cp -r "$P"/alsa/usr/share/alsa/. "$R/usr/share/alsa/"
arm-cc -O2 -static -s -o "$R/sbin/bsp-tool" "$B/src/bsp-tool.c"
arm-cc -D_GNU_SOURCE -O2 -static -s -o "$R/sbin/bsp-phone" "$B/src/bsp-phone.c"
cp "$REPO"/assets/android/*.ttf "$REPO/assets/android/OFL-text.txt" "$REPO/assets/android/LICENSE-icons.txt" "$R/usr/share/fonts/android/"
for f in usr/lib/tinymusic/power etc/asound.conf etc/bsplayer-board; do
	mkdir -p "$R/$(dirname $f)"; tr -d '\r' < "$B/rootfs-overlay/$f" > "$R/$f"
done
chmod 755 "$R/usr/lib/tinymusic/power"
echo "$(cat "$REPO/VERSION")" > "$R/etc/bsplayer-release"
tar -C "$W" --owner=0 --group=0 -cf "$W/bsplayer.tar" bsplayer
ls -l "$W/bsplayer.tar" "$R/usr/bin/tinymusic"
