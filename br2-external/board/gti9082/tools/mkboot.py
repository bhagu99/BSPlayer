#!/usr/bin/env python3
"""Makes BSPlayer's start image from the phone's own one.

  mkboot.py STOCK-BOOT.img OUT.img --busybox FILE --tool BSP-TOOL [--start bsp-start]

STOCK-BOOT.img is read from the phone (mmcblk0p5) and never published. Kernel
and Android's init stay as they are; what is left out is the interface:
zygote, surfaceflinger, the start animation and the programs only they use."""
import argparse, gzip, io, os, re, struct, sys, zlib

PAGE, LIMIT = 4096, 8 * 1024 * 1024
DROP = ("surfaceflinger", "bootanim", "installd", "keystore", "lmkd", "tvserver", "vclmk",
        "sdcard", "fuse_sdcard1", "racoon", "mtpd", "console", "ril-daemon", "flash_recovery", "media")
RC = """
# BSPlayer instead of Android's interface
service bsplayer /sbin/busybox sh /sbin/bsp-start
    class late_start
    user root
    group root
    seclabel u:r:init:s0

# The speaker or the headphones
service bsproute /sbin/bsp-tool route
    class late_start
    user root
    group root
    seclabel u:r:init:s0

# Calls and messages: talks to Android's modem service, and to BSPlayer over a socket
service bspphone /data/bsplayer/root/sbin/bsp-phone
    class late_start
    user root
    group root
    seclabel u:r:init:s0
    disabled

# Both volume keys for 8 seconds: restart, whatever the player does
service bsprescue /sbin/bsp-tool rescue
    class core
    user root
    group root
    seclabel u:r:init:s0

on boot
    # adb stays on for tests
    setprop sys.usb.config mass_storage,adb

# SuperSU's daemon, for "su" over adb during the tests
service bspsu /system/xbin/daemonsu --auto-daemon
    class late_start
    user root
    group root
    seclabel u:r:init:s0
    oneshot
"""


def split(d):
    if d[:8] != b"ANDROID!":
        sys.exit("not an Android boot image")
    ks, _, rs, _, ss = struct.unpack("<5I", d[8:28])
    if struct.unpack("<I", d[36:40])[0] != PAGE or ss:
        sys.exit("unexpected boot image layout")
    r = PAGE + (ks + PAGE - 1) // PAGE * PAGE
    return d[PAGE:PAGE + ks], d[r:r + rs]


def cpio_read(b):
    o, out = 0, []
    while True:
        if b[o:o + 6] != b"070701":
            sys.exit("RAM disk: not a cpio archive")
        f = [int(b[o + 6 + 8 * i:o + 14 + 8 * i], 16) for i in range(13)]
        name = b[o + 110:o + 110 + f[11] - 1].decode()
        s = (o + 110 + f[11] + 3) & ~3
        if name == "TRAILER!!!":
            return out
        out.append([name, f, b[s:s + f[6]]])
        o = (s + f[6] + 3) & ~3


def cpio_write(files):
    out = b""
    for name, f, body in files + [["TRAILER!!!", [0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0], b""]]:
        f = list(f)
        f[6], f[11] = len(body), len(name) + 1
        e = b"070701" + b"".join(b"%08x" % x for x in f) + name.encode() + b"\0"
        e += b"\0" * (-len(e) % 4) + body
        out += e + b"\0" * (-len(e) % 4)
    return out + b"\0" * (-len(out) % 256)


def drop_services(rc):
    """Takes the services in DROP out, and every command that names them."""
    out, skip = [], False
    for line in rc.split("\n"):
        if re.match(r"(service|on|import)\s", line):
            m = re.match(r"service\s+(\S+)", line)
            skip = bool(m and m.group(1) in DROP)
        if skip:
            continue
        m = re.match(r"\s+(?:onrestart\s+restart|start|stop|restart)\s+(\S+)", line)
        if m and m.group(1) in DROP + ("zygote",):
            continue
        out.append(line)
    return "\n".join(out)


def main():
    a = argparse.ArgumentParser()
    a.add_argument("stock"), a.add_argument("out"), a.add_argument("--busybox", required=True)
    a.add_argument("--tool", required=True, help="bsp-tool")
    a.add_argument("--start", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "bsp-start"))
    a = a.parse_args()
    stock = open(a.stock, "rb").read()
    kernel, rd = split(stock)
    files = cpio_read(zlib.decompress(rd, 31))
    names = [f[0] for f in files]
    for need in ("init.rc", "init.capri_ss_baffin.rc", "init.zygote32.rc", "sbin"):
        if need not in names:
            sys.exit("this is not the phone's boot image: no " + need)
    files = [f for f in files if f[0] != "init.zygote32.rc"]
    for f in files:
        if f[0].endswith(".rc"):
            t = f[2].decode().replace("\r\n", "\n")
            t = drop_services(t)
            if f[0] == "init.rc":
                t = re.sub(r"(?m)^import /init\.\$\{ro\.zygote\}\.rc\n", "", t)
                t = t.replace("import /init.usb.rc\n", "import /init.usb.rc\nimport /init.bsplayer.rc\n", 1)
            f[2] = t.encode()
    left = [f[0] for f in files if f[0].endswith(".rc") and re.search(rb"zygote|surfaceflinger", f[2])]
    if left:
        print("note: still named in", left)
    model = next(f[1] for f in files if f[0] == "init.rc")
    ino = max(f[1][0] for f in files)
    for i, (name, mode, body) in enumerate([
            ("init.bsplayer.rc", 0o100750, RC.encode()),
            ("sbin/busybox", 0o100755, open(a.busybox, "rb").read()),
            ("sbin/bsp-tool", 0o100755, open(a.tool, "rb").read()),
            ("sbin/bsp-start", 0o100755, open(a.start, "rb").read().replace(b"\r\n", b"\n"))]):
        m = list(model)
        m[0], m[1] = ino + 1 + i, mode
        files.append([name, m, body])
    b = io.BytesIO()
    with gzip.GzipFile("", "wb", 9, b, 0) as g:
        g.write(cpio_write(files))
    rd = b.getvalue()
    pad = lambda x: x + b"\0" * (-len(x) % PAGE)
    h = bytearray(stock[:PAGE])
    h[16:20] = struct.pack("<I", len(rd))
    img = bytes(h) + pad(kernel) + pad(rd)
    if len(img) > LIMIT:
        sys.exit("too big: %d bytes, the partition has %d" % (len(img), LIMIT))
    open(a.out, "wb").write(img.ljust(LIMIT, b"\0"))
    k2, r2 = split(open(a.out, "rb").read())
    assert k2 == kernel and [f[0] for f in cpio_read(zlib.decompress(r2, 31))] == [f[0] for f in files]
    print("%s: %d of %d bytes used, %d files in the RAM disk" % (a.out, len(img), LIMIT, len(files)))


main()
