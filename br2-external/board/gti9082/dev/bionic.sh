#!/usr/bin/env bash
# Builds a helper program for Android's own C library (the phone's drivers only load there):
#   W=~/gt9082 bash bionic.sh SOURCE.c PROGRAM [compiler options]
# It is linked with empty stand-ins for libc.so and libdl.so, made here from the names
# the program uses. The real ones are on the phone.
set -euo pipefail
W="${W:-$HOME/gt9082}"; export PATH="$W/bin:$PATH"
src=$1 out=$2; shift 2
Z="$W/zig/ziglang/zig"
T="-target arm-linux-musleabi -mcpu=cortex_a9 -mfloat-abi=softfp"
d="$(mktemp -d)"; trap 'rm -rf "$d"' EXIT
"$Z" cc $T -std=gnu11 -Os -Wall -Wextra -Wno-incompatible-library-redeclaration -Wno-builtin-requires-header -fPIE -ffreestanding \
	-fno-stack-protector -fno-sanitize=all -fno-unwind-tables -fno-asynchronous-unwind-tables "$@" -c "$src" -o "$d/o.o"
undef() { python3 - "$d/o.o" <<'P'
import struct, sys
b = open(sys.argv[1], "rb").read()
sh, = struct.unpack_from("<I", b, 32); n, = struct.unpack_from("<H", b, 48)
s = [struct.unpack_from("<10I", b, sh + 40 * i) for i in range(n)]
for t in s:
    if t[1] == 2:
        st = s[t[6]]
        for p in range(t[4], t[4] + t[5], 16):
            nm, v, z, i, o, x = struct.unpack_from("<IIIBBH", b, p)
            if x == 0 and nm:
                q = st[4] + nm
                print(b[q:b.index(b"\0", q)].decode())
P
}
names="$(undef | grep -v '^__aeabi_' || true)"
for l in libc libdl; do
	: > "$d/$l.c"
	for f in $names; do
		case "$f" in dlopen | dlsym | dlerror) k=libdl ;; *) k=libc ;; esac
		[ "$k" = "$l" ] && echo "void $f(void) {}" >> "$d/$l.c"
	done
	"$Z" cc $T -w -ffreestanding -fno-builtin -shared -nostdlib -Wl,-soname,$l.so "$d/$l.c" -o "$d/$l.so"
done
# division and the like: from the compiler's own library, inside the program
"$Z" cc $T -Os -ffreestanding -fno-builtin -fPIE -w -c "${B:-$(dirname "$0")/..}/src/aeabi.c" -o "$d/aeabi.o"
"$Z" ld.lld -pie -m armelf_linux_eabi --hash-style=sysv --dynamic-linker=/system/bin/linker -z notext --strip-all --gc-sections \
	-o "$out" "$d/o.o" "$d/aeabi.o" -L"$d" -lc -ldl
