#!/usr/bin/env bash
# Fetches what build-deps.sh builds, checks it and unpacks it into $W/src.
#   W=~/gt9082 bash get-sources.sh
set -euo pipefail
W="${W:-$HOME/gt9082}"
mkdir -p "$W/src" "$W/dl"
get() { # FILE SHA256 URL
	local f="$W/dl/$1" d
	d="$W/src/$(echo "$1" | sed -E 's/\.(tar\..*|pem)$//')"
	[ -f "$f" ] && echo "$2  $f" | sha256sum -c --status || {
		curl -fsSL --retry 3 -o "$f.part" "$3"
		echo "$2  $f.part" | sha256sum -c --quiet || { echo "$1: wrong checksum" >&2; exit 1; }
		mv "$f.part" "$f"
	}
	case "$1" in
	*.pem | yt-dlp) cp "$f" "$W/src/$1" ;;
	*) [ -d "$d" ] || tar -C "$W/src" -xf "$f" ;;
	esac
	echo "$1"
}
get zlib-1.3.1.tar.gz 9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23 https://zlib.net/fossils/zlib-1.3.1.tar.gz
get freetype-2.13.2.tar.xz 12991c4e55c506dd7f9b765933e62fd2be2e06d421505d7950a132e4f1bb484d https://download.savannah.gnu.org/releases/freetype/freetype-2.13.2.tar.xz
get alsa-lib-1.2.11.tar.bz2 9f3f2f69b995f9ad37359072fbc69a3a88bfba081fc83e9be30e14662795bb4d https://www.alsa-project.org/files/pub/lib/alsa-lib-1.2.11.tar.bz2
get busybox-1.36.1.tar.bz2 b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314 https://busybox.net/downloads/busybox-1.36.1.tar.bz2
get ffmpeg-6.1.2.tar.xz 3b624649725ecdc565c903ca6643d41f33bd49239922e45c9b1442c63dca4e38 https://ffmpeg.org/releases/ffmpeg-6.1.2.tar.xz
get dejavu-fonts-ttf-2.37.tar.bz2 fa9ca4d13871dd122f61258a80d01751d603b4d3ee14095d65453b4e846e17d7 https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-2.37.tar.bz2
get mbedtls-3.6.8.tar.bz2 bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
get curl-8.24.0.tar.xz fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174 https://curl.se/download/curl-8.24.0.tar.xz
get openssl-3.5.10.tar.gz 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03 https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz
get quickjs-2026-06-04.tar.xz b376e839b322978313d929fd20663b11ba58b75df5a46c126dd19ea2fa70ad2a https://bellard.org/quickjs/quickjs-2026-06-04.tar.xz
get Python-3.12.16.tar.xz b5796915dc45ff745cfb4e990a7e7c93d6f546328a102ce31448d69ebc37575c https://www.python.org/ftp/python/3.12.16/Python-3.12.16.tar.xz
# the version the other boards have (package/yt-dlp)
get yt-dlp e8665ed64d6b9172773e812f891fb707a0cb1ee8d9ef4fc1acb00cabee4c5256 https://github.com/yt-dlp/yt-dlp/releases/download/2026.11.23/yt-dlp
# the certificates of the internet's authorities, from Mozilla
get cacert.pem e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12 https://curl.se/ca/cacert-2026-12-03.pem
