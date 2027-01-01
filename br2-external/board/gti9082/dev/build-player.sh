#!/usr/bin/env bash
# Quick cross build of the player and the files around it, after build-deps.sh:
#   W=~/gt9082 bash build-player.sh REPOSITORY   -> $W/package: the package for the phone, and what package.sh needs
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
mkdir -p "$R"/{bin,sbin,dev,proc,sys,tmp,run,data,media/phone,system,usr/bin,usr/share/fonts/dejavu,usr/share/fonts/android,usr/share/alsa,usr/lib/tinymusic/boot,etc/ssl}
ln -s /run "$R/var"
cp "$W/player/tinymusic" "$R/usr/bin/"
cp "$P/busybox" "$R/bin/busybox"
for a in $(cat "$W"/src/busybox-*/busybox.links 2>/dev/null | sed 's|.*/||' | sort -u) sh cat ls mount; do [ -e "$R/bin/$a" ] || ln -s busybox "$R/bin/$a"; done
cp "$W"/src/dejavu-fonts-ttf-*/ttf/DejaVuSans{,-Bold}.ttf "$R/usr/share/fonts/dejavu/"
cp -r "$P"/alsa/usr/share/alsa/. "$R/usr/share/alsa/"
arm-cc -O2 -static -s -o "$R/sbin/bsp-tool" "$B/src/bsp-tool.c"
arm-cc -D_GNU_SOURCE -O2 -static -s -o "$R/sbin/bsp-phone" "$B/src/bsp-phone.c"
# Android's own drivers need Android's C library: these programs run outside of BSPlayer's folder
tr -d '\r' < "$B/dev/bionic.sh" > "$W/bionic.sh"
for p in bsp-bt bsp-codec bsp-gps bsp-cam; do B="$B" bash "$W/bionic.sh" "$B/src/$p.c" "$R/sbin/$p"; done
cp "$REPO"/assets/android/*.ttf "$REPO/assets/android/OFL-text.txt" "$REPO/assets/android/LICENSE-icons.txt" "$R/usr/share/fonts/android/"
arm-cc -O2 -static -s -I"$P/include" -L"$P/lib" -o "$R/sbin/mkboot" "$B/src/mkboot.c" -lz
cp "$P/curl" "$R/usr/bin/curl"
cp "$W/src/cacert.pem" "$R/etc/ssl/cert.pem"
for f in $(cd "$B/rootfs-overlay" && find . -type f); do
	mkdir -p "$R/$(dirname "$f")"; tr -d '\r' < "$B/rootfs-overlay/$f" > "$R/$f"
done
tr -d '\r' < "$REPO/br2-external/board/common/rootfs-overlay/usr/lib/tinymusic/net-event" > "$R/usr/lib/tinymusic/net-event"
# YouTube: Python in one file with its library in another, yt-dlp and a JavaScript engine for it
mkdir -p "$R/usr/lib/python3.12/lib-dynload"
cp "$P/python3" "$P/qjs" "$R/usr/bin/"
cp "$P/python312.zip" "$R/usr/lib/"
cp "$P/yt-dlp" "$R/usr/lib/tinymusic/yt-dlp"
tr -d '\r' < "$REPO/br2-external/board/common/rootfs-overlay/usr/lib/tinymusic/ythelper.py" > "$R/usr/lib/tinymusic/ythelper.py"
chmod 755 "$R"/usr/lib/tinymusic/*
for f in init.bsplayer.rc bsp-start; do tr -d '\r' < "$B/boot/$f" > "$R/usr/lib/tinymusic/boot/$f"; done
ln -s /tmp/resolv.conf "$R/etc/resolv.conf"
VER="${VER:-$(cat "$REPO/VERSION")}"
echo "$VER" > "$R/etc/bsplayer-release"
mkdir -p "$W/package"
rm -f "$W"/package/*.tar.gz
# the same files give the same package
find "$R" -exec touch -h -d "@$(git -C "$REPO" log -1 --format=%ct 2>/dev/null || echo 1700000000)" {} +
tar -C "$W/bsplayer" --sort=name --owner=0 --group=0 --numeric-owner -cf - root | gzip -9n > "$W/package/bsplayer-gti9082-$VER.tar.gz"
ls -l "$W"/package/*.tar.gz "$R/usr/bin/tinymusic"
