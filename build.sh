#!/usr/bin/env bash
# BSPlayer build script.
#
#   ./build.sh               configure (if needed), build, package  (default)
#   ./build.sh configure     only (re)generate the Buildroot .config
#   ./build.sh image         build without re-configuring
#   ./build.sh package       re-create the deploy folder from an existing build
#   ./build.sh source        only create BSPlayer-<version>-Source.zip
#   ./build.sh menuconfig | linux-menuconfig | busybox-menuconfig
#   ./build.sh clean         remove output/<board>
#   ./build.sh docker [cmd]  run any of the above inside the Docker build image
#   ./build.sh boards        list the supported boards
#
# Board: --board <name> before the command, or BOARD=<name> (default rpi3b):
#   rpi3b          Raspberry Pi 3 Model B
#   opi5plus       Orange Pi 5 Plus
#   h96maxplus     H96 Max+ and other RK3328 TV boxes
#   ubislate7dcstar  Datawind UbiSlate 7DC Star tablet (experimental; a zip, not a card image)
#   e.g.  ./build.sh --board opi5plus      BOARD=opi5plus ./build.sh docker
# Output: output/<board>/build (Buildroot), output/<board>/deploy (release files)
#
# Environment: BOARD, BUILDROOT_VERSION (default below), JOBS, OUTPUT_DIR
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ "${1:-}" = "--board" ]; then
	[ -n "${2:-}" ] || { echo "--board needs a name" >&2; exit 1; }
	BOARD="$2"
	shift 2
fi
BOARD="${BOARD:-rpi3b}"
BR_VERSION="${BUILDROOT_VERSION:-2024.02.10}"
CACHE="$ROOT/.cache"
BR_DIR="${BUILDROOT_DIR:-$CACHE/buildroot-$BR_VERSION}"
OUT="${OUTPUT_DIR:-$ROOT/output/$BOARD/build}"
DEPLOY="$ROOT/output/$BOARD/deploy"
EXT="$ROOT/br2-external"
FRAGMENT="$EXT/configs/tinymusicos.fragment"
BOARD_DIR="$EXT/board/$BOARD"
VERSION="$(cat "$ROOT/VERSION" 2>/dev/null || echo dev)"

msg() { printf '\033[1;32m==>\033[0m %s\n' "$*"; }
die() { printf '\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }

list_boards() {
	local d
	for d in "$EXT"/board/*/board.conf; do
		( . "$d"; printf '  %-14s %s\n' "$(basename "$(dirname "$d")")" "$BOARD_NAME" )
	done
}

[ -f "$BOARD_DIR/board.conf" ] || { echo "unknown board '$BOARD'; supported:" >&2; list_boards >&2; exit 1; }
# sets BOARD_NAME IMAGE_SUFFIX BASE_DEFCONFIG KERNEL_CHECK REQUIRED_OPTIONS
#      OPTIONAL_OPTIONS DEPLOY_EXTRA, and where a board differs from the others:
#      DROP_OPTIONS (shared options it does without) RELEASE_FORMAT (img, kit)
DROP_OPTIONS=""
RELEASE_FORMAT=img
. "$BOARD_DIR/board.conf"
BOARD_FRAGMENTS="$BOARD_DIR/buildroot.fragment"
# release file names carry the version: BSPlayer-1.3.1-RPi3B.img.gz
REL="$VERSION-$IMAGE_SUFFIX"
NAME="BSPlayer-$REL"
SRCZIP="BSPlayer-$VERSION-Source.zip"

fetch_buildroot() {
	[ -f "$BR_DIR/Makefile" ] && return 0
	mkdir -p "$CACHE"
	msg "Downloading Buildroot $BR_VERSION"
	local tmp="$CACHE/buildroot-$BR_VERSION.tar.xz"
	if curl -fL --retry 3 -o "$tmp" "https://buildroot.org/downloads/buildroot-$BR_VERSION.tar.xz"; then
		tar -xJf "$tmp" -C "$CACHE"
		rm -f "$tmp"
	else
		msg "Tarball unavailable, cloning from git"
		git clone --depth 1 --branch "$BR_VERSION" https://gitlab.com/buildroot.org/buildroot.git "$BR_DIR"
	fi
	[ -f "$BR_DIR/Makefile" ] || die "Buildroot download failed"
}

brmake() { make -C "$BR_DIR" O="$OUT" "$@"; }

# Rockchip boot firmware (Orange Pi 5 Plus). Buildroot 2024.02 pins rkbin to a
# 2023 commit whose RK3588 DDR init (v1.12) does not bring up the RAM of newer
# boards (seen on a v1.2 board: no output at all, U-Boot never starts). Use a
# newer rkbin commit; the git commit id pins the content, so the tarball hash
# check is skipped for it.
RKBIN_COMMIT=3e288fe814e059dd06833495f845cab04ac20a5c
# Mesa: 24.2 is the first release whose panfrost driver knows the Mali-G610
# (Orange Pi 5 Plus, Flycast); Buildroot 2024.02 ships 24.0.9. Same package
# recipe, newer tarball (checksum from the Mesa release notes).
MESA_VERSION=24.2.8
MESA_SHA256=999d0a854f43864fc098266aaf25600ce7961318a1e2e358bff94a7f53580e30
patch_buildroot() {
	local mk="$BR_DIR/package/mesa3d/mesa3d.mk"
	if [ -f "$mk" ] && ! grep -q "^MESA3D_VERSION = $MESA_VERSION\$" "$mk"; then
		sed -i "s/^MESA3D_VERSION = .*/MESA3D_VERSION = $MESA_VERSION/" "$mk"
		grep -q "^MESA3D_VERSION = $MESA_VERSION\$" "$mk" || die "could not update Mesa in $mk"
		sed -i "s/^MESA3D_HEADERS_VERSION = .*/MESA3D_HEADERS_VERSION = $MESA_VERSION/" \
			"$BR_DIR/package/mesa3d-headers/mesa3d-headers.mk"
		printf 'sha256  %s  mesa-%s.tar.xz\n' "$MESA_SHA256" "$MESA_VERSION" > "$BR_DIR/package/mesa3d/mesa3d.hash"
		rm -f "$BR_DIR"/package/mesa3d/*.patch
		# options the 24.0 recipe passes that newer Mesa dropped or defaults
		# the same way (none of them matters for the panfrost build here)
		sed -i -z 's/MESA3D_CONF_OPTS = \\\n\t-Dgallium-omx=disabled \\\n\t-Dpower8=disabled/MESA3D_CONF_OPTS =/' "$mk"
		sed -i -z 's/\t-Dglx=disabled \\\n\t-Dgallium-xa=disabled/\t-Dglx=disabled/' "$mk"
		sed -i '/^MESA3D_CONF_OPTS += -D\(dri3\|gallium-vc4-neon\|osmesa\|glvnd\|gallium-opencl\|gallium-xa\)=/d' "$mk"
		sed -i '/^\t-Dshared-glapi=enabled \\$/d' "$mk"
		grep -q -e '-Ddri3=' -e '-Dpower8=' -e 'vc4-neon' "$mk" && die "Mesa recipe edit failed in $mk"
		# newer Mesa generates code with PyYAML as well as Mako (it must be in
		# the dependency list before the package is evaluated, not appended)
		sed -i 's/^\thost-python-mako \\$/\thost-python-mako \\\n\thost-python-pyyaml \\/' "$mk"
		grep -q 'host-python-pyyaml' "$mk" || die "could not add host-python-pyyaml in $mk"
		printf '\n# tinymusic: Mesa %s\n' "$MESA_VERSION" >> "$mk"
		msg "Mesa moved to $MESA_VERSION"
	fi
	mk="$BR_DIR/package/rockchip-rkbin/rockchip-rkbin.mk"
	if [ -f "$mk" ] && ! grep -q "$RKBIN_COMMIT" "$mk"; then
		sed -i "s/^ROCKCHIP_RKBIN_VERSION = .*/ROCKCHIP_RKBIN_VERSION = $RKBIN_COMMIT/" "$mk"
		grep -q "^ROCKCHIP_RKBIN_VERSION = $RKBIN_COMMIT\$" "$mk" || die "could not update rkbin in $mk"
		echo 'BR_NO_CHECK_HASH_FOR += $(ROCKCHIP_RKBIN_SOURCE)' >> "$mk"
		msg "rkbin pinned to $RKBIN_COMMIT"
	fi
	# U-Boot 2026.01 ships Licenses/gpl-2.0.txt as a link to COPYING: the
	# old-licence copy in uboot.mk then fails ("are the same file").
	mk="$BR_DIR/boot/uboot/uboot.mk"
	if [ -f "$mk" ] && ! grep -q 'tinymusic: licence link' "$mk"; then
		sed -i 's|if \[ -f $(@D)/COPYING \]; then|if [ -f $(@D)/COPYING ] \&\& [ ! -e $(@D)/Licenses/gpl-2.0.txt ]; then|' "$mk"
		grep -q 'Licenses/gpl-2.0.txt \]; then' "$mk" || die "could not patch the U-Boot licence copy in $mk"
		echo '# tinymusic: licence link' >> "$mk"
		msg "U-Boot licence copy patched"
	fi
}

# Mesa's own server is sometimes unreachable from a build machine, and
# Buildroot's mirror does not carry this newer release (the 1.14.3 Orange Pi
# image failed on exactly that). So the archive is put into the download
# directory beforehand: several tries, a second server, checked by checksum.
# Buildroot then finds it there and downloads nothing.
prefetch_mesa() {
	grep -qs '^BR2_PACKAGE_MESA3D=y' $BOARD_FRAGMENTS "$FRAGMENT" || return 0
	local f="$CACHE/dl/mesa3d/mesa-$MESA_VERSION.tar.xz" u n
	mesa_ok() { [ -s "$f" ] && [ "$(sha256sum "$f" | cut -d' ' -f1)" = "$MESA_SHA256" ]; }
	mesa_ok && return 0
	mkdir -p "$CACHE/dl/mesa3d"
	for n in 1 2 3; do
		for u in "https://archive.mesa3d.org/mesa-$MESA_VERSION.tar.xz" \
			"https://distfiles.alpinelinux.org/distfiles/v3.21/mesa-$MESA_VERSION.tar.xz" \
			"https://mesa.freedesktop.org/archive/mesa-$MESA_VERSION.tar.xz"; do
			msg "Fetching Mesa $MESA_VERSION from ${u%/mesa-*} (try $n)"
			rm -f "$f.part"
			if wget -q -t 1 -T 40 -O "$f.part" "$u" && mv "$f.part" "$f" && mesa_ok; then
				return 0
			fi
			rm -f "$f" "$f.part"
		done
		sleep 20
	done
	die "could not fetch Mesa $MESA_VERSION from any server"
}

configure() {
	fetch_buildroot
	patch_buildroot
	mkdir -p "$OUT" "$CACHE/dl" "$CACHE/ccache"
	prefetch_mesa
	if [ -n "$BASE_DEFCONFIG" ]; then
		msg "Configuring $BOARD_NAME: $BASE_DEFCONFIG + BSPlayer fragments"
		brmake BR2_EXTERNAL="$EXT" "$BASE_DEFCONFIG"
		cat "$FRAGMENT" $BOARD_FRAGMENTS >> "$OUT/.config"
		brmake olddefconfig 2>&1 | grep -v 'override: reassigning' || true
	else
		msg "Configuring $BOARD_NAME: BSPlayer fragments"
		cat "$FRAGMENT" $BOARD_FRAGMENTS > "$OUT/tinymusicos_combined_defconfig"
		brmake BR2_EXTERNAL="$EXT" BR2_DEFCONFIG="$OUT/tinymusicos_combined_defconfig" defconfig
	fi

	# Fail loudly if a symbol we rely on was renamed in this Buildroot release.
	local required="BR2_PACKAGE_TINYMUSIC BR2_PACKAGE_FFMPEG BR2_PACKAGE_FFMPEG_SWSCALE
		BR2_PACKAGE_ALSA_LIB BR2_PACKAGE_FREETYPE BR2_PACKAGE_DEJAVU BR2_INIT_BUSYBOX
		BR2_ROOTFS_DEVICE_CREATION_DYNAMIC_MDEV BR2_TARGET_ROOTFS_SQUASHFS
		BR2_PACKAGE_HOST_GENIMAGE BR2_PACKAGE_HOST_E2FSPROGS
		BR2_LINUX_KERNEL BR2_PACKAGE_E2FSPROGS
		BR2_PACKAGE_PYTHON3 BR2_PACKAGE_PYTHON3_SSL BR2_PACKAGE_QUICKJS BR2_PACKAGE_YT_DLP
		BR2_PACKAGE_WPA_SUPPLICANT BR2_PACKAGE_CA_CERTIFICATES BR2_PACKAGE_LINUX_FIRMWARE
		BR2_PACKAGE_LINUX_FIRMWARE_MEDIATEK_MT7601U
		BR2_TOOLCHAIN_BUILDROOT_CXX BR2_PACKAGE_BSP_AA BR2_PACKAGE_BOOST_LOG BR2_PACKAGE_PROTOBUF $REQUIRED_OPTIONS"
	local optional="BR2_TOOLCHAIN_BUILDROOT_MUSL BR2_TARGET_ROOTFS_SQUASHFS4_ZSTD
		BR2_PACKAGE_UTIL_LINUX_BINARIES BR2_PACKAGE_UTIL_LINUX_PARTX BR2_PACKAGE_DOSFSTOOLS_MKFS_FAT
		BR2_PACKAGE_DBUS BR2_PACKAGE_BLUEZ5_UTILS
		BR2_PACKAGE_BLUEZ5_UTILS_PLUGINS_AUDIO BR2_PACKAGE_BLUEZ_ALSA $OPTIONAL_OPTIONS"
	local s missing=0
	dropped() { case " $(echo $DROP_OPTIONS) " in *" $1 "*) return 0 ;; esac; return 1; }
	for s in $DROP_OPTIONS; do
		! grep -q "^$s=y" "$OUT/.config" || { echo "  $s is on, this board turns it off"; missing=1; }
	done
	for s in $required; do
		dropped "$s" && continue
		grep -q "^$s=y" "$OUT/.config" || { echo "  missing required option: $s"; missing=1; }
	done
	[ $missing -eq 0 ] || die "configuration incomplete (see above)"
	for s in $optional; do
		dropped "$s" && continue
		grep -q "^$s=y" "$OUT/.config" || echo "  warning: optional option not enabled: $s"
	done
	brmake savedefconfig BR2_DEFCONFIG="$OUT/tinymusicos_defconfig" >/dev/null
	msg "Configuration ready: $OUT/.config"
}

build_image() {
	[ -f "$OUT/.config" ] || configure
	patch_buildroot
	msg "Building (this takes 45-120 minutes the first time)"
	local start=$SECONDS
	# a file added on Windows may have lost its executable bit; Buildroot runs this one directly
	[ -x "$BOARD_DIR/post-image.sh" ] || chmod +x "$BOARD_DIR/post-image.sh"
	brmake ${JOBS:+BR2_JLEVEL=$JOBS}
	msg "Build finished in $(( (SECONDS - start) / 60 )) min"
	check_kernel
}

check_kernel() {
	local kc
	kc=$(ls -d "$OUT"/build/linux-*/.config 2>/dev/null | grep -v headers | head -n1 || true)
	[ -n "$kc" ] || return 0
	local s bad=0
	for s in $KERNEL_CHECK; do
		grep -q "^$s=y" "$kc" || { echo "  kernel option not built in: $s"; bad=1; }
	done
	grep -q '^CONFIG_SQUASHFS=y' "$kc" || die "kernel lacks built-in squashfs: image would not boot"
	[ $bad -eq 0 ] && msg "Kernel configuration verified" || echo "  (see above; non-fatal)"
}

package_source() {
	mkdir -p "$DEPLOY"
	local zip="$DEPLOY/$SRCZIP"
	rm -f "$zip"
	msg "Creating $zip"
	if git -C "$ROOT" rev-parse --is-inside-work-tree >/dev/null 2>&1 &&
		[ -n "$(git -C "$ROOT" ls-files | head -n1)" ]; then
		(cd "$ROOT" && git ls-files -z --cached --others --exclude-standard |
			xargs -0 zip -q -X "$zip")
	else
		(cd "$ROOT" && zip -q -X -r "$zip" . -x 'output/*' -x '.cache/*' -x '.git/*')
	fi
}

# A board that is not started from a card image (RELEASE_FORMAT=kit): its
# post-image.sh made the folder images/kit, which is released as one zip.
package_kit() {
	local kit="$OUT/images/kit" t
	[ -d "$kit" ] || die "no files at $kit - run ./build.sh first"
	mkdir -p "$DEPLOY"
	msg "Packaging release files in $DEPLOY"
	rm -f "$DEPLOY"/BSPlayer-*.zip "$DEPLOY"/BSPlayer-*.sha256 "$DEPLOY"/SHA256SUMS-* "$DEPLOY"/size-report-*
	t="$(mktemp -d)"
	cp -r "$kit" "$t/$NAME"
	(cd "$t" && zip -q -9 -X -r "$DEPLOY/$NAME.zip" "$NAME")
	rm -rf "$t"
	cp "$OUT/tinymusicos_defconfig" "$DEPLOY/tinymusicos_defconfig"
	local bc
	bc=$(ls -d "$OUT"/build/busybox-*/.config 2>/dev/null | head -n1 || true)
	[ -z "$bc" ] || cp "$bc" "$DEPLOY/busybox.config"
	package_source
	(cd "$DEPLOY" && sha256sum "$NAME.zip" "$SRCZIP" > "SHA256SUMS-$REL" &&
		sha256sum "$NAME.zip" > "$NAME.zip.sha256")
	local mb='{ printf "%.1f MiB", $1 / 1048576 }'
	{
		echo "BSPlayer $VERSION ($BOARD_NAME) - size report"
		echo "  zip                  : $(stat -c %s "$DEPLOY/$NAME.zip" | awk "$mb")"
		echo "  root filesystem      : $(stat -c %s "$kit/bsplayer/rootfs.squashfs" | awk "$mb") (squashfs, gzip)"
		echo "  RAM disk             : $(stat -c %s "$kit/ramdisk.cpio.gz" | awk "$mb")"
		echo "  target dir (unpacked): $(du -sb "$OUT/target" | awk "$mb")"
		echo "  player binary        : $(stat -c %s "$OUT/target/usr/bin/tinymusic" | awk '{ printf "%.0f KiB", $1 / 1024 }')"
	} | tee "$DEPLOY/size-report-$REL.txt"
}

package() {
	[ "$RELEASE_FORMAT" = img ] || { package_kit; return; }
	local img="$OUT/images/sdcard.img"
	[ -f "$img" ] || die "no image at $img - run ./build.sh first"
	mkdir -p "$DEPLOY"
	msg "Packaging release files in $DEPLOY"
	# files of earlier versions would end up in the release too
	rm -f "$DEPLOY"/TinyMusicOS-* "$DEPLOY"/BSPlayer-*.img "$DEPLOY"/BSPlayer-*.img.gz "$DEPLOY"/BSPlayer-*.sha256 "$DEPLOY"/BSPlayer-*Source.zip "$DEPLOY"/SHA256SUMS-* "$DEPLOY"/size-report-*
	cp "$img" "$DEPLOY/$NAME.img"
	gzip -9 -n -f -k "$DEPLOY/$NAME.img"
	cp "$OUT/tinymusicos_defconfig" "$DEPLOY/tinymusicos_defconfig" 2>/dev/null ||
		brmake savedefconfig BR2_DEFCONFIG="$DEPLOY/tinymusicos_defconfig" >/dev/null
	local kc
	kc=$(ls -d "$OUT"/build/linux-*/.config 2>/dev/null | grep -v headers | head -n1 || true)
	[ -n "$kc" ] && cp "$kc" "$DEPLOY/linux.config"
	local bc
	bc=$(ls -d "$OUT"/build/busybox-*/.config 2>/dev/null | head -n1 || true)
	[ -n "$bc" ] && cp "$bc" "$DEPLOY/busybox.config"
	local f
	for f in $DEPLOY_EXTRA; do
		cp "$BOARD_DIR/$f" "$DEPLOY/"
	done
	package_source
	(cd "$DEPLOY" && sha256sum "$NAME.img" "$NAME.img.gz" "$SRCZIP" > "SHA256SUMS-$REL" &&
		sha256sum "$NAME.img" > "$NAME.img.sha256" &&
		sha256sum "$NAME.img.gz" > "$NAME.img.gz.sha256")
	size_report | tee "$DEPLOY/size-report-$REL.txt"
}

size_report() {
	local i="$OUT/images"
	local mb='{ printf "%.1f MiB", $1 / 1048576 }'
	echo "BSPlayer $VERSION ($BOARD_NAME) - size report"
	echo "  image (uncompressed) : $(stat -c %s "$DEPLOY/$NAME.img" | awk "$mb")"
	echo "  image (gzip -9)      : $(stat -c %s "$DEPLOY/$NAME.img.gz" | awk "$mb")"
	echo "  root filesystem      : $(stat -c %s "$i/rootfs.squashfs" | awk "$mb") (squashfs)"
	local k
	for k in zImage Image; do
		[ -f "$i/$k" ] && printf '  %-21s: %s\n' "kernel $k" "$(stat -c %s "$i/$k" | awk "$mb")"
	done
	echo "  boot partition files : $(du -sb "$i/tmos-boot" | awk "$mb")"
	if [ -d "$OUT/target" ]; then
		echo "  target dir (unpacked): $(du -sb "$OUT/target" | awk "$mb")"
		echo "  kernel modules       : $(du -sb "$OUT/target/lib/modules" 2>/dev/null | awk "$mb")"
		echo "  player binary        : $(stat -c %s "$OUT/target/usr/bin/tinymusic" | awk '{ printf "%.0f KiB", $1 / 1024 }')"
	fi
}

run_docker() {
	command -v docker >/dev/null || die "docker not found"
	docker build -t bsplayer-builder "$ROOT"
	docker run --rm -t -u "$(id -u):$(id -g)" -e HOME=/tmp -e JOBS -e BUILDROOT_VERSION -e BOARD="$BOARD" \
		-v "$ROOT:/work" -w /work bsplayer-builder ./build.sh "$@"
}

case "${1:-all}" in
all) configure; build_image; package ;;
configure) configure ;;
image) build_image ;;
package) package ;;
source) package_source ;;
menuconfig | linux-menuconfig | busybox-menuconfig | savedefconfig) fetch_buildroot; brmake "$1" ;;
clean) rm -rf "$ROOT/output/$BOARD" ;;
boards) list_boards ;;
docker) shift; run_docker "${@:-all}" ;;
-h | --help | help) sed -n '2,23p' "$0" ;;
*) die "unknown command: $1 (try --help)" ;;
esac
