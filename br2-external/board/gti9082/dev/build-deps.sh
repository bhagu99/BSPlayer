#!/usr/bin/env bash
# Quick cross build of what the player needs, for tests on the phone. Not the release build:
# that is Buildroot's. Needs Zig 0.13 (pip: ziglang) in $W/zig and get-sources.sh before.
#   W=~/gt9082 bash build-deps.sh [zlib freetype alsa busybox ffmpeg mbedtls curl openssl quickjs python ytdlp]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
W="${W:-$HOME/gt9082}"
ZIG="$W/zig/ziglang/zig"
P="$W/out"
FRAGMENT="${FRAGMENT:-$HERE/../../../configs/tinymusicos.fragment}" # the formats that the other boards read
J="${J:-$(nproc)}"
mkdir -p "$W/bin" "$P"
T="-target arm-linux-musleabihf -mcpu=cortex_a9+neon"
mk() { printf '#!/bin/sh\nexec %s %s "$@"\n' "$ZIG" "$2" > "$W/bin/$1"; chmod +x "$W/bin/$1"; }
# Zig names the processor its own way, loses the dependency file of -Wp,-MD,FILE
# and does not know some flags of the linker that only print things
cat > "$W/bin/arm-cc" <<X
#!/bin/bash
a=()
for x in "\$@"; do
	case "\$x" in
	-mcpu=*|-march=*|-mtune=*|-Wl,--warn-common|-Wl,-Map,*|-Wl,--verbose) ;;
	-Wp,-MD,*) a+=(-MD -MF "\${x#-Wp,-MD,}") ;;
	*) a+=("\$x") ;;
	esac
done
exec $ZIG cc $T -fno-sanitize=all "\${a[@]}"
X
chmod +x "$W/bin/arm-cc"
mk arm-ar ar
mk arm-ranlib ranlib
mk arm-strip "objcopy"
export PATH="$W/bin:$PATH" CC=arm-cc AR=arm-ar RANLIB=arm-ranlib CFLAGS="-O2 -w"
for t in ${*:-zlib freetype alsa busybox ffmpeg mbedtls curl openssl quickjs python ytdlp}; do
	echo "== $t"
	case $t in
	zlib) cd "$W"/src/zlib-*; CHOST=arm-linux ./configure --static --prefix="$P"; make -j"$J" libz.a; make install ;;
	freetype)
		cd "$W"/src/freetype-*
		./configure --host=arm-linux-musleabihf --prefix="$P" --disable-shared --enable-static --with-zlib=no --with-bzip2=no \
			--with-png=no --with-harfbuzz=no --with-brotli=no
		make -j"$J"; make install ;;
	alsa)
		cd "$W"/src/alsa-lib-*
		# the files of alsa-lib are found in the phone's BSPlayer folder, not in a build path
		./configure --host=arm-linux-musleabihf --prefix=/usr --disable-shared --enable-static --disable-python --disable-topology \
			--disable-rawmidi --disable-hwdep --disable-seq --disable-ucm --disable-alisp --disable-old-symbols --without-debug \
			--with-configdir=/usr/share/alsa --with-plugindir=/usr/lib/alsa-lib --without-versioned --with-libdl=no
		make -j"$J"; make install DESTDIR="$P/alsa" ;;
	busybox)
		cd "$W"/src/busybox-*
		make defconfig >/dev/null
		sed -i -e 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/' -e 's/^CONFIG_TC=y/# CONFIG_TC is not set/' \
			-e 's/^CONFIG_CROSS_COMPILER_PREFIX=.*/CONFIG_CROSS_COMPILER_PREFIX=""/' .config
		yes '' 2>/dev/null | make oldconfig >/dev/null || true
		make -j"$J" CC=arm-cc AR=arm-ar HOSTCC=gcc STRIP=true SKIP_STRIP=y busybox_unstripped
		make CC=arm-cc AR=arm-ar HOSTCC=gcc busybox.links
		cp busybox_unstripped "$P/busybox" ;;
	ffmpeg)
		cd "$W"/src/ffmpeg-*
		EXT="$(sed -n 's/^BR2_PACKAGE_FFMPEG_DECODERS="\(.*\)"/\1/p' "$FRAGMENT" | sed 's/h264_v4l2m2m//')"
		DEMUX="$(sed -n 's/^BR2_PACKAGE_FFMPEG_DEMUXERS="\(.*\)"/\1/p' "$FRAGMENT")"
		PARS="$(sed -n 's/^BR2_PACKAGE_FFMPEG_PARSERS="\(.*\)"/\1/p' "$FRAGMENT")"
		BSFS="$(sed -n 's/^BR2_PACKAGE_FFMPEG_BSFS="\(.*\)"/\1/p' "$FRAGMENT")"
		o=()
		for x in $EXT; do o+=(--enable-decoder=$x); done
		for x in $DEMUX; do o+=(--enable-demuxer=$x); done
		for x in $PARS; do o+=(--enable-parser=$x); done
		for x in $BSFS; do o+=(--enable-bsf=$x); done
		./configure --prefix="$P" --enable-cross-compile --target-os=linux --arch=arm --cpu=cortex-a9 --cc=arm-cc --ar=arm-ar \
			--ranlib=arm-ranlib --nm=nm --host-cc=gcc --disable-stripping --enable-static --disable-shared --disable-everything \
			--disable-programs --disable-doc --disable-debug --disable-avdevice --disable-avfilter --disable-postproc --disable-autodetect \
			--enable-zlib --extra-cflags="-I$P/include" --extra-ldflags="-L$P/lib" \
			--enable-swresample --enable-swscale --enable-neon --disable-thumb --enable-encoder=mjpeg --enable-protocol=file,http,tcp \
			"${o[@]}"
		grep -q 'CONFIG_PNG_DECODER 1\|CONFIG_PNG_DECODER=yes' config_components.h ffbuild/config.mak # needs zlib: pictures and the map
		make -j"$J"; make install ;;
	mbedtls) # HTTPS for updates over the air
		cd "$W"/src/mbedtls-*
		make -C library -j"$J" CC=arm-cc AR=arm-ar RANLIB=arm-ranlib CFLAGS="-O2 -w" static
		cp library/libmbed*.a "$P/lib/"
		cp -r include/mbedtls include/psa "$P/include/" ;;
	curl)
		cd "$W"/src/curl-*
		./configure --host=arm-linux-musleabihf --prefix=/usr --disable-shared --enable-static --with-mbedtls="$P" --with-zlib="$P" \
			--without-libpsl --without-brotli --without-zstd --without-nghttp2 --without-libidn2 --without-ca-bundle --without-ca-path \
			--disable-ldap --disable-ftp --disable-file --disable-rtsp --disable-dict --disable-telnet --disable-tftp --disable-pop3 \
			--disable-imap --disable-smtp --disable-gopher --disable-mqtt --disable-smb --disable-ipfs --disable-websockets --disable-manual \
			--disable-docs --disable-libcurl-option --disable-unix-sockets --disable-ntlm --disable-alt-svc --disable-hsts \
			CPPFLAGS="-I$P/include" LDFLAGS="-L$P/lib"
		make -j"$J" LDFLAGS="-L$P/lib -all-static"
		"$ZIG" objcopy --strip-all src/curl "$P/curl" ;;
	openssl) # for Python
		cd "$W"/src/openssl-*
		./Configure linux-armv4 --prefix="$P/ssl" --openssldir=/etc/ssl --libdir=lib no-shared no-tests no-apps no-docs no-dso \
			no-engine no-async no-legacy no-comp no-quic no-ui-console
		make -j"$J" build_libs; make install_dev ;;
	quickjs) # solves YouTube's JavaScript questions
		cd "$W"/src/quickjs-*
		f="-O2 -w -fwrapv -D_GNU_SOURCE"; v="-DCONFIG_VERSION=\"$(cat VERSION)\""
		l="quickjs.c dtoa.c libregexp.c libunicode.c cutils.c quickjs-libc.c"
		gcc $f "$v" '-DCONFIG_CC="gcc"' '-DCONFIG_PREFIX="/usr"' -o qjsc.host qjsc.c $l -lm -ldl -lpthread
		./qjsc.host -s -c -o repl.c -m repl.js
		arm-cc $f "$v" -static -s -o "$P/qjs" qjs.c repl.c $l -lm -lpthread ;;
	python) # everything inside one program, and the library as one file
		cd "$W"/src/Python-*
		# the computer's own Python of the same series runs the steps of the build
		ac_cv_file__dev_ptmx=yes ac_cv_file__dev_ptc=no ac_cv_buggy_getaddrinfo=no PKG_CONFIG=false MODULE_BUILDTYPE=static \
			ZLIB_CFLAGS="-I$P/include" ZLIB_LIBS="-L$P/lib -lz" CONFIG_SITE=/dev/null \
			./configure --host=arm-linux-musleabihf --build="$(uname -m)-linux-gnu" --with-build-python="$(command -v python3.12)" \
			--prefix=/usr --disable-shared --without-ensurepip --disable-test-modules --with-openssl="$P/ssl" --with-pymalloc \
			--without-static-libpython READELF=readelf LDFLAGS="-static" LINKFORSHARED=" "
		make -j"$J" python pybuilddir.txt
		"$ZIG" objcopy --strip-all python "$P/python3"
		python3.12 "$HERE/pyzip.py" lib Lib "$(cat pybuilddir.txt)" "$P/python312.zip" ;;
	ytdlp) python3.12 "$HERE/pyzip.py" ytdlp "$W/src/yt-dlp" "$P/yt-dlp" ;;
	esac
done
