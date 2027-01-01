#!/usr/bin/env bash
# Host (x86 Linux) tests for the player. These are SIMULATED tests: they run
# the real player code, but on a PC instead of the Raspberry Pi.
#
#  1. builds src/player natively
#  2. generates test tracks (MP3, FLAC, OGG, Opus, WAV, AAC/M4A) with tags and cover art,
#     and test videos (H.264/AAC MP4 with an .srt, MPEG-4 MKV with subtitles, two audio tracks)
#  3. --decode-test: decodes every file, checks seeking and tag/art reading
#     --video-test: decodes every video picture, converts it, checks seeking and subtitles
#     --eq-test: measures the equalizer's response at every band, and the limiter of the louder phone speaker
#     --game-test: runs generated Game Boy and Game Boy Color ROMs (tests/make-gb-rom.py)
#     --touch-driver-test: switches the driver of a fake USB touch controller (fake sysfs)
#     ubislate-test.sh: the UbiSlate 7DC Star's tools, and the player on a fake mtkfb / mtk-tpd
#  4. --render-test: renders every UI view off-screen at 1920x1080 and 1280x720,
#     including Android Auto with a fake phone (tests/fake-bsp-aa.py streams
#     H.264; the picture must show and touch/keys must reach the "phone") and
#     a Dreamcast game started in a stand-in for Flycast (tests/fake-flycast.sh)
#  5. converts the screenshots to PNG
#
# Needs: build-essential pkg-config ffmpeg libasound2-dev libavformat-dev
#        libavcodec-dev libswresample-dev libswscale-dev libfreetype-dev fonts-dejavu-core
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/output/host-test}"
MUSIC="$OUT/music"
rm -rf "$OUT"
mkdir -p "$MUSIC/Demo Artist/First Album" "$MUSIC/Demo Artist/Second Album" "$MUSIC/Various" "$OUT/data" "$OUT/screens"
OUT="$(cd "$OUT" && pwd)" # absolute: the stand-in for Flycast runs in the game's folder
MUSIC="$OUT/music"

echo "==> building player"
make -C "$ROOT/src/player" clean >/dev/null
make -C "$ROOT/src/player" -j"$(nproc)" VERSION=host-test

PLAYER="$ROOT/src/player/tinymusic"
export TM_ANDROID_FONTS="$ROOT/assets/android"

echo "==> generating test music"
ff() { ffmpeg -hide_banner -loglevel error -y "$@"; }
# cover image
ff -f lavfi -i "gradients=s=600x600:c0=0x3DDC97:c1=0x1A2B5C:x0=0:y0=0:x1=600:y1=600:d=1" -frames:v 1 \
	"$MUSIC/Demo Artist/First Album/cover.jpg" 2>/dev/null ||
	ff -f lavfi -i "color=c=0x2A9D6C:s=600x600:d=1" -frames:v 1 "$MUSIC/Demo Artist/First Album/cover.jpg"
cp "$MUSIC/Demo Artist/First Album/cover.jpg" "$OUT/cover.jpg"

tone() { # tone FREQ SECONDS
	echo "sine=frequency=$1:duration=$2:sample_rate=44100"
}
A1="$MUSIC/Demo Artist/First Album"
A2="$MUSIC/Demo Artist/Second Album"
# gen OUTFILE TITLE ARTIST ALBUM <ffmpeg input/codec args...>
gen() {
	local out="$1" t="$2" a="$3" b="$4"
	shift 4
	ff "$@" -metadata "title=$t" -metadata "artist=$a" -metadata "album=$b" "$out"
}

gen "$A1/01 Morning Light.mp3" "Morning Light" "Demo Artist" "First Album" -f lavfi -i "$(tone 440 20)" -ac 2 -c:a libmp3lame -b:a 192k
gen "$A1/02 Quiet Harbour.flac" "Quiet Harbour" "Demo Artist" "First Album" -f lavfi -i "$(tone 523 18)" -ac 2 -c:a flac
gen "$A1/03 Northern Road.ogg" "Northern Road" "Demo Artist" "First Album" -f lavfi -i "$(tone 587 16)" -ac 2 -c:a libvorbis -q:a 4
gen "$A2/01 Paper Boats.m4a" "Paper Boats" "Demo Artist" "Second Album" -f lavfi -i "$(tone 659 15)" -ac 2 -c:a aac -b:a 160k
gen "$A2/02 Glass City.wav" "Glass City" "Demo Artist" "Second Album" -f lavfi -i "$(tone 698 14)" -ac 2 -c:a pcm_s16le
gen "$A2/03 Late Signal.opus" "Late Signal" "Demo Artist" "Second Album" -f lavfi -i "sine=frequency=784:duration=12:sample_rate=48000" -ac 2 -c:a libopus -b:a 96k
# MP3 with embedded cover art
gen "$MUSIC/Various/Embedded Cover.mp3" "Embedded Cover" "Various Artists" "Compilation" 	-f lavfi -i "$(tone 880 10)" -i "$OUT/cover.jpg" -map 0:a -map 1:v -c:a libmp3lame -b:a 128k -c:v mjpeg 	-id3v2_version 3 -metadata:s:v title="Album cover" -metadata:s:v comment="Cover (front)"
# 96 kHz / 24-bit FLAC (exercises the resampler)
gen "$MUSIC/Various/Hi-Res 96k.flac" "Hi-Res Test" "Various Artists" "Compilation" 	-f lavfi -i "sine=frequency=330:duration=8:sample_rate=96000" -ac 2 -c:a flac -sample_fmt s32
# mono 22.05 kHz MP3 without tags
ff -f lavfi -i "sine=frequency=262:duration=6:sample_rate=22050" -ac 1 -c:a libmp3lame "$MUSIC/Various/untagged_mono_22khz.mp3"
printf '#EXTM3U\n#EXTINF:20,Demo Artist - Morning Light\n../Demo Artist/First Album/01 Morning Light.mp3\nEmbedded Cover.mp3\n' \
	> "$MUSIC/Various/Mix.m3u"

echo "==> generating test videos"
V1="$MUSIC/Movies"
V2="$MUSIC/Series/Season 1"
mkdir -p "$V1" "$V2"
# H.264 + AAC MP4 with an English .srt next to it
ff -f lavfi -i "testsrc2=s=1280x720:r=30:d=12" -f lavfi -i "$(tone 440 12)" -shortest \
	-c:v libx264 -preset veryfast -pix_fmt yuv420p -c:a aac -b:a 128k -metadata title="Ocean Waves" \
	"$V1/Ocean Waves.mp4"
printf '1\n00:00:00,000 --> 00:00:06,000\nThe first subtitle line\nand a second line\n\n2\n00:00:06,500 --> 00:00:11,000\n<i>Later</i> subtitles\n' \
	> "$V1/Ocean Waves.en.srt"
# MPEG-4 Part 2 in Matroska without sound, with its own subtitle stream
printf '1\n00:00:00,000 --> 00:00:08,000\nEmbedded subtitles\n' > "$OUT/embedded.srt"
ff -f lavfi -i "testsrc=s=640x360:r=25:d=8" -i "$OUT/embedded.srt" -map 0:v -map 1:s \
	-c:v mpeg4 -q:v 5 -c:s srt -metadata:s:s:0 language=eng "$V2/Episode 01.mkv"
# 4:3 H.264 with two audio tracks (English, German): the next episode
ff -f lavfi -i "testsrc2=s=640x480:r=24:d=6" -f lavfi -i "$(tone 523 6)" -f lavfi -i "$(tone 330 6)" \
	-map 0:v -map 1:a -map 2:a -c:v libx264 -preset veryfast -pix_fmt yuv420p -c:a aac -b:a 96k \
	-metadata:s:a:0 language=eng -metadata:s:a:1 language=ger "$V2/Episode 02.mp4"

# Android Auto: the phone's screen as raw H.264 (Annex B, access unit delimiters)
ff -f lavfi -i "testsrc2=s=800x480:r=30:d=3" -c:v libx264 -profile:v baseline -preset veryfast -tune zerolatency \
	-x264-params "aud=1:sliced-threads=0:keyint=30" -pix_fmt yuv420p -f h264 "$OUT/android-auto.h264"

echo "==> generating test games"
# a small Homebrew Hub library as gamesync.py leaves it, and one game of the user's own
HUB="$MUSIC/Games/Homebrew Hub"
mkdir -p "$HUB/stripes" "$HUB/colour-stripes" "$MUSIC/ROMs"
python3 "$ROOT/tests/make-gb-rom.py" "$HUB/stripes/game.gb" --title STRIPES
python3 "$ROOT/tests/make-gb-rom.py" "$HUB/colour-stripes/game.gbc" --color --title COLOURS
python3 "$ROOT/tests/make-gb-rom.py" "$MUSIC/ROMs/My Own Game.gb" --title MYGAME
ff -f lavfi -i "testsrc=s=160x144:d=1" -frames:v 1 "$HUB/stripes/shot.png"
ff -f lavfi -i "testsrc2=s=160x144:d=1" -frames:v 1 "$HUB/colour-stripes/shot.png"
printf '#bsplayer-games 1\nstripes\tGB\tGame\tStripes\tTest Developer\t2024-01-02\tstripes/game.gb\tstripes/shot.png\tPuzzle\ncolour-stripes\tGBC\tDemo\tColour Stripes\tTest Developer\t2025-03-04\tcolour-stripes/game.gbc\tcolour-stripes/shot.png\tDemo, Music\n' \
	> "$HUB/catalog.tsv"

echo "==> game test"
for rom in "$HUB/stripes/game.gb" "$HUB/colour-stripes/game.gbc"; do
	"$PLAYER" --game-test "$rom" 600 "$OUT/$(basename "$(dirname "$rom")").ppm" | tee -a "$OUT/game-test.txt"
done
grep -q 'Game Boy Color, 600 frames' "$OUT/game-test.txt" || { echo "game test: the colour ROM did not run in colour"; exit 1; }
if grep -q -e 'sound silent' -e 'with 1 colours' -e 'stopped' "$OUT/game-test.txt"; then
	echo "game test: no picture or no sound"
	exit 1
fi

echo "==> Cab Rush test (the built-in arcade game)"
"$PLAYER" --taxi-test "$OUT/cab-rush.ppm" | tee "$OUT/taxi-test.txt"
grep -q 'clock ran out' "$OUT/taxi-test.txt" || { echo "cab rush: the game did not end"; exit 1; }

echo "==> install test (Galaxy Grand Duos: install, update, fallback, over the air, removal on made-up partitions)"
python3 "$ROOT/tests/gti9082-install-test.py" "$OUT/gti9082-install"

echo "==> library test (files that are copied, moved and deleted show up by themselves)"
mkdir -p "$OUT/library"
"$PLAYER" --library-test "$OUT/library"

echo "==> phone test (Galaxy Grand Duos: the service for calls and messages on a made-up modem, the stores, the Android layout)"
mkdir -p "$OUT/phone/stores" "$OUT/phone/data" "$OUT/screens/phone"
${CC:-cc} -D_GNU_SOURCE -Wall -Wextra -O1 -g -fsanitize=address,undefined -o "$OUT/phone/bsp-phone" \
	"$ROOT/br2-external/board/gti9082/src/bsp-phone.c"
"$OUT/phone/bsp-phone" --selftest
python3 "$ROOT/tests/bsp-phone-test.py" "$OUT/phone/bsp-phone" | tee "$OUT/phone/service.txt"
${CC:-cc} -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -O1 -g -fsanitize=address,undefined -o "$OUT/phone/bt-phone-test" \
	"$ROOT/tests/bt-phone-test.c" "$ROOT/src/player/util.c" -lm -lpthread
"$OUT/phone/bt-phone-test" | tee "$OUT/phone/bluetooth.txt"
"$PLAYER" --phone-test "$OUT/phone/stores"
python3 "$ROOT/tests/make-photos.py" "$MUSIC/DCIM/Camera"
"$PLAYER" --photo-test "$MUSIC/DCIM/Camera" | tee "$OUT/phone/photos.txt"
TINYMUSIC_BOARD=gti9082 TM_ANDROID_SHOTS=1 "$PLAYER" --data "$OUT/phone/data" --media "$MUSIC" \
	--render-test "$OUT/screens/phone/p" --size 480x800 2> "$OUT/phone/layout.log" | tee "$OUT/phone/layout.txt" | grep "android layout"

echo "==> touch driver test"
# a fake sysfs: an eGalax USB touch controller on hid-generic, and a keyboard
FS="$OUT/sysfs"
U="$FS/sys/bus/usb"
mkdir -p "$U/drivers/usbhid" "$U/drivers/usbtouchscreen" "$FS/sys/bus/hid/drivers/hid-generic" \
	"$FS/sys/bus/hid/drivers/hid-multitouch" "$FS/sys/module/hid/parameters"
fake_usb() { # fake_usb PORT VID PID MANUFACTURER PRODUCT HIDNAME DESCRIPTOR-BYTES EVENT
	local dev="$U/devices/$1" ifc="$U/devices/$1:1.0" hid="$U/devices/$1:1.0/$6"
	mkdir -p "$dev" "$hid/input/input${8#event}/$8"
	printf '%s\n' "$2" > "$dev/idVendor"
	printf '%s\n' "$3" > "$dev/idProduct"
	printf '%s\n' "$4" > "$dev/manufacturer"
	printf '%s\n' "$5" > "$dev/product"
	printf '03\n' > "$ifc/bInterfaceClass"
	ln -s ../../../../bus/usb/drivers/usbhid "$ifc/driver"
	ln -s ../../../../../bus/hid/drivers/hid-generic "$hid/driver"
	printf "$7" > "$hid/report_descriptor"
}
fake_usb 1-1.3 0eef 0005 "eGalax Inc." "eGalaxTouch EXC3000" 0003:0EEF:0005.0001 '\x05\x0d\x09\x04\xa1\x01' event3
fake_usb 1-1.2 046d c31c "Logitech" "USB Keyboard" 0003:046D:C31C.0002 '\x05\x01\x09\x06\xa1\x01' event2
mkdir -p "$OUT/touchdata"
TM_SYSFS="$FS" "$PLAYER" --touch-driver-test "$OUT/touchdata" | tee "$OUT/touch-driver-test.txt"
for want in "eGalax Inc. eGalaxTouch EXC3000\" driver hid-generic, touch controller" \
	"write /sys/bus/hid/drivers/hid-generic/unbind 0003:0EEF:0005.0001" \
	"write /sys/bus/hid/drivers_probe 0003:0EEF:0005.0001" \
	"write /sys/bus/hid/drivers/hid-multitouch/new_id 3 eef 5 1" \
	"write /sys/module/hid/parameters/ignore_special_drivers 1" \
	"write /sys/bus/hid/drivers/hid-generic/bind 0003:0EEF:0005.0001" \
	"write /sys/bus/usb/drivers/usbhid/unbind 1-1.3:1.0" \
	"write /sys/bus/usb/drivers/usbtouchscreen/new_id 0eef 0005" \
	"0eef:0005 4"; do
	grep -qF "$want" "$OUT/touch-driver-test.txt" || { echo "touch driver test: missing \"$want\""; exit 1; }
done
if grep -q "FAILED" "$OUT/touch-driver-test.txt"; then
	echo "touch driver test: a step failed"
	exit 1
fi

echo "==> TV box internal memory tool test"
python3 "$ROOT/tests/boxtool-test.py" | tee "$OUT/boxtool-test.txt"

echo "==> TV box Wi-Fi settings test"
python3 "$ROOT/tests/boxwifi-test.py" | tee "$OUT/boxwifi-test.txt"
python3 "$ROOT/tests/boxbt-test.py" | tee "$OUT/boxbt-test.txt"
python3 "$ROOT/tests/usbpc-test.py" | tee "$OUT/usbpc-test.txt"

echo "==> UbiSlate 7DC Star test (boot image tools, stand-in for its screen and touch panel)"
bash "$ROOT/tests/ubislate-test.sh" "$OUT/ubislate" "$PLAYER" "$MUSIC"
for f in "$OUT"/ubislate/*.ppm; do ff -i "$f" "${f%.ppm}.png" && rm -f "$f"; done

echo "==> YouTube helper test (no network)"
python3 "$ROOT/tests/ythelper-test.py" | tee "$OUT/ythelper-test.txt"

echo "==> decode test"
mapfile -d '' FILES < <(find "$MUSIC" -type f \( -name '*.mp3' -o -name '*.flac' -o -name '*.ogg' -o -name '*.m4a' -o -name '*.wav' -o -name '*.opus' \) -print0 | sort -z)
"$PLAYER" --decode-test "${FILES[@]}" | tee "$OUT/decode-test.txt"

echo "==> video test"
# not for the library: no display times and pictures out of order (AVI), no whole blocks of 16, pixels with holes
mkdir -p "$OUT/clips"
ff -f lavfi -i "testsrc2=s=640x360:r=25:d=4" -c:v libx264 -preset veryfast -bf 2 -pix_fmt yuv420p "$OUT/clips/reordered.avi"
ff -f lavfi -i "testsrc2=s=854x480:r=25:d=3" -c:v libx264 -preset veryfast -pix_fmt yuvj420p -color_range pc "$OUT/clips/full-range.mp4"
ff -f lavfi -i "color=red@0.3:s=320x240:r=5:d=3,format=rgba" -c:v png "$OUT/clips/holes.mkv"
mapfile -d '' VIDEOS < <(find "$MUSIC" "$OUT/clips" -type f \( -name '*.mp4' -o -name '*.mkv' -o -name '*.avi' \) -print0 | sort -z)
"$PLAYER" --video-test "${VIDEOS[@]}" | tee "$OUT/video-test.txt"

echo "==> skips in a video: the sound waits for the picture"
ff -f lavfi -i "testsrc2=s=1280x720:r=25:d=20" -f lavfi -i "sine=440:d=20" -c:v libx264 -preset veryfast -g 125 -sc_threshold 0 -pix_fmt yuv420p -c:a aac "$OUT/skips.mp4"
"$PLAYER" --skip-test "$OUT/skips.mp4" | tee "$OUT/skip-test.txt"

echo "==> video test with the decoder of a phone's chip (a stand-in for bsp-codec): every picture comes, as with FFmpeg's"
${CC:-cc} -Wall -Wextra -O1 -g -o "$OUT/codec-stand-in" "$ROOT/tests/codec-stand-in.c" $(${PKG_CONFIG:-pkg-config} --cflags --libs libavcodec libavutil)
"$OUT/codec-stand-in" > "$OUT/codec-stand-in.txt" 2>&1 & standin=$!
for i in 1 2 3 4 5 6 7 8 9 10; do grep -q ready "$OUT/codec-stand-in.txt" && break; sleep 0.2; done
BSP_CODEC=1 "$PLAYER" --video-test "${VIDEOS[@]}" | tee "$OUT/video-test-phone.txt" || { kill $standin; exit 1; }
BSP_CODEC=1 "$PLAYER" --skip-test "$OUT/skips.mp4" | tee "$OUT/skip-test-phone.txt" || { kill $standin; exit 1; }
kill $standin
grep -q "h264 (phone)" "$OUT/video-test-phone.txt" || { echo "the phone's decoder was not used"; exit 1; }
[ "$(grep -o 'frames=[0-9]*' "$OUT/video-test.txt")" = "$(grep -o 'frames=[0-9]*' "$OUT/video-test-phone.txt")" ] || { echo "pictures are missing"; exit 1; }

echo "==> equalizer test"
"$PLAYER" --eq-test | tee "$OUT/eq-test.txt"

echo "==> render test"
chmod +x "$ROOT/tests/fake-bsp-aa.py" "$ROOT/tests/fake-flycast.sh"
# a Dreamcast game of the user's own: listed and started in (a stand-in for) Flycast
mkdir -p "$MUSIC/Games/Dreamcast"
head -c 4096 /dev/zero > "$MUSIC/Games/Dreamcast/Test Drive.chd"
# the About page reads the release details the image build writes to /etc/os-release
bash "$ROOT/br2-external/board/common/release-info.sh" "$(cat "$ROOT/VERSION")" "Host test" \
	"$ROOT/CHANGELOG.md" > "$OUT/os-release"
grep -q '^BSPLAYER_RELEASE_DATE="20' "$OUT/os-release" && grep -q '^BSPLAYER_SUMMARY="..' "$OUT/os-release" ||
	{ echo "release-info.sh: no date or headline for $(cat "$ROOT/VERSION") in CHANGELOG.md"; exit 1; }
export TM_OS_RELEASE="$OUT/os-release"
for size in 1920x1080 1280x720; do
	rm -f "$OUT/aa-commands-$size.txt" "$OUT/flycast-$size.txt"
	TM_AAHELPER="$ROOT/tests/fake-bsp-aa.py" FAKE_AA_H264="$OUT/android-auto.h264" TM_SYSFS="$FS" \
		FAKE_AA_LOG="$OUT/aa-commands-$size.txt" \
		TM_FLYCAST="$ROOT/tests/fake-flycast.sh" FAKE_FLYCAST_LOG="$OUT/flycast-$size.txt" \
		"$PLAYER" --data "$OUT/data" --media "$MUSIC" --render-test "$OUT/screens/$size" --size "$size" \
		2> "$OUT/render-$size.log"
	echo "--- how Flycast was started ($size):"
	cat "$OUT/flycast-$size.txt"
	grep -q 'Test Drive.chd$' "$OUT/flycast-$size.txt" || { echo "dreamcast: the game file was not passed ($size)"; exit 1; }
	grep -q '^audio:backend=alsa,alsa:device=' "$OUT/flycast-$size.txt" || { echo "dreamcast: no -config ($size)"; exit 1; }
	grep -q '^XDG_CONFIG_HOME=.*/games/dreamcast/config$' "$OUT/flycast-$size.txt" || { echo "dreamcast: no config dir ($size)"; exit 1; }
	echo "--- commands the fake phone received ($size):"
	cat "$OUT/aa-commands-$size.txt"
	# the middle of the screen is the middle of the 800x480 picture
	for want in "focus projected" "touch 0 400 240" "touch 1 400 240" "key 23 1" "key 23 0" "focus native"; do
		grep -qx "$want" "$OUT/aa-commands-$size.txt" || { echo "Android Auto: missing \"$want\" ($size)"; exit 1; }
	done
	for shot in cab-rush cab-rush-touch game game-touch game-menu car-home car-now-playing car-library tv-home tv-library; do
		[ -f "$OUT/screens/$size-$shot.ppm" ] || { echo "render test: no $shot screenshot ($size)"; exit 1; }
	done
done
for f in "$OUT"/screens/*.ppm "$OUT"/*.ppm; do
	ff -i "$f" "${f%.ppm}.png" && rm -f "$f"
done
ls -l "$OUT/screens"
echo "==> host tests passed"
