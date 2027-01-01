#!/usr/bin/env bash
# Makes what is published for the GT-I9082, after build-player.sh, in $W/package:
#   bsplayer-gti9082-VERSION.tar.gz   the system (also fetched by updates over the air)
#   GT-I9082-update.txt               the newest version and its checksum
#   BSPlayer-VERSION-GT-I9082.zip     for Windows: the .cmd file and everything it needs
# Nothing of Android or Samsung is in them: the phone makes the start image from its own.
#   W=~/gt9082 bash package.sh REPOSITORY
set -euo pipefail
W="${W:-$HOME/gt9082}"; B="$1/br2-external/board/gti9082"; O="$W/package"
VER="$(cat "$W/bsplayer/root/etc/bsplayer-release")"
F="bsplayer-gti9082-$VER.tar.gz"
cd "$O"
printf 'version=%s\nfile=%s\nsize=%s\nsha256=%s\n' "$VER" "$F" "$(stat -c %s "$F")" "$(sha256sum "$F" | cut -c1-64)" > GT-I9082-update.txt
N="BSPlayer-$VER-GT-I9082"
rm -rf "$N" ./*.zip
mkdir -p "$N/files"
cp "$F" GT-I9082-update.txt "$N/files/"
cp "$W/bsplayer/root/bin/busybox" "$W/bsplayer/root/usr/lib/tinymusic/sysinstall" "$N/files/"
for f in BSPlayer-GT-I9082.cmd README.txt; do sed 's/\r$//; s/$/\r/' "$B/windows/$f" > "$N/$f"; done
python3 - "$N" <<'P'
import os, sys, zipfile
n = sys.argv[1]
with zipfile.ZipFile(n + ".zip", "w", zipfile.ZIP_DEFLATED) as z:
    for d, _, f in sorted(os.walk(n)):
        for x in sorted(f):
            z.write(os.path.join(d, x))
P
ls -l "$F" GT-I9082-update.txt "$N.zip"
cat GT-I9082-update.txt
