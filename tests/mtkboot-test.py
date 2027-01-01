#!/usr/bin/env python3
"""Tests the UbiSlate 7DC Star's boot image tools with a made-up stock image:
tools/mtkboot.py (info, pack, refusals) and tools/mkramdisk.py."""
import gzip
import importlib.util
import io
import os
import struct
import subprocess
import sys
import tempfile
from contextlib import redirect_stderr, redirect_stdout

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = os.path.join(ROOT, "br2-external", "board", "ubislate7dcstar", "tools")
spec = importlib.util.spec_from_file_location("mtkboot", os.path.join(TOOLS, "mtkboot.py"))
mb = importlib.util.module_from_spec(spec)
sys.dont_write_bytecode = True
spec.loader.exec_module(mb)

passed = 0


def check(what, ok):
    global passed
    if not ok:
        sys.exit("mtkboot test: FAILED: %s" % what)
    passed += 1
    print("ok: %s" % what)


def run(*args):
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        rc = mb.main(list(args))
    return rc, out.getvalue() + err.getvalue()


BASE = ("CONFIG_BLK_DEV_INITRD CONFIG_RD_GZIP CONFIG_BLK_DEV_LOOP CONFIG_VFAT_FS CONFIG_TMPFS "
        "CONFIG_INPUT_EVDEV CONFIG_EXT4_FS").split()


def zimage(options, stored=True, filler=0):
    """A stand-in for a zImage: ARM magic, a gzipped "kernel" with its configuration."""
    cfg = "".join("%s=y\n" % o for o in options) + "# CONFIG_BT is not set\n"
    kernel = b"\0" * (1 << 20) + b"Linux version 3.4.67 (test@pc) #1 SMP PREEMPT\n\0" + b"\0" * 5000
    if stored:
        kernel += b"IKCFG_ST" + gzip.compress(cfg.encode()) + b"IKCFG_ED"
    kernel += b"\0" * 5000
    head = b"\0" * 0x24 + struct.pack("<I", mb.ZIMAGE_MAGIC) + b"\0" * 24
    return head + gzip.compress(kernel) + os.urandom(filler)


def stock(z, tail=b"", ramname="RECOVERY"):
    kernel, ram = mb.mtk_wrap(z, "KERNEL"), mb.mtk_wrap(gzip.compress(b"070701 stock"), ramname)
    page = 2048
    head = mb.HEADER.pack(mb.ANDROID_MAGIC, len(kernel), 0x10008000, len(ram), 0x11000000, 0, 0x10F00000,
                          0x10000100, page, 0, 0, b"1412345678", b"", b"\1" * 32, b"")
    return b"".join(mb.pad(p, page) for p in (head, kernel, ram)) + tail


with tempfile.TemporaryDirectory() as d:
    def put(name, data):
        p = os.path.join(d, name)
        with open(p, "wb") as f:
            f.write(data)
        return p

    ram = put("ramdisk.cpio.gz", gzip.compress(b"070701" + b"\0" * 600))
    out = os.path.join(d, "out.img")

    z = zimage(BASE + ["CONFIG_SQUASHFS"], filler=3 << 20)
    img = put("recovery.img", stock(z, tail=b"\0" * 4096))
    rc, text = run("pack", "--stock", img, "--ramdisk", ram, "-o", out)
    check("packs a stock image with squashfs", rc == 0 and "copy rootfs.squashfs" in text and "3.4.67" in text)
    raw = open(out, "rb").read()
    # read by offsets, not with the tool's own class
    ksize, kaddr, rsize, raddr = struct.unpack_from("<4I", raw, 8)
    check("load addresses are the stock ones", (kaddr, raddr) == (0x10008000, 0x11000000))
    check("the kernel is byte for byte the stock one, with its header",
          raw[2048:2048 + ksize] == mb.mtk_wrap(z, "KERNEL"))
    at = 2048 + (ksize + 2047) // 2048 * 2048
    part = raw[at:at + rsize]
    check("RAM disk header: magic, size, name, filling",
          struct.unpack_from("<II", part) == (0x58881688, rsize - 512) and part[8:17] == b"RECOVERY\0"
          and part[40:512] == b"\xff" * 472)
    check("RAM disk contents", part[512:] == open(ram, "rb").read())
    check("ends on a page, fits the partition", len(raw) % 2048 == 0 and len(raw) <= 0x600000)

    rc, text = run("pack", "--stock", put("a", stock(zimage(BASE))), "--ramdisk", ram, "-o", out)
    check("no squashfs in the kernel: says to use ext4", rc == 0 and "copy rootfs.ext4" in text)
    rc, text = run("info", img, "--config", os.path.join(d, "cfg"))
    check("the stored configuration can be saved", rc == 0 and "CONFIG_SQUASHFS=y" in open(os.path.join(d, "cfg")).read())
    rc, text = run("info", put("b", stock(zimage(BASE), tail=b"SIGNATURE" * 10)))
    check("data after the image is reported", "may be a signature" in text)
    rc, text = run("info", put("c", stock(zimage(BASE, stored=False))))
    check("a kernel without a stored configuration: says what is not certain", rc == 0 and "not certain" in text)

    os.remove(out)
    for what, data, want in (
            ("no loop device", stock(zimage([o for o in BASE if "LOOP" not in o])), "cannot start"),
            ("neither squashfs nor ext4", stock(zimage([o for o in BASE if "EXT4" not in o])), "neither"),
            ("not a boot image", b"\0" * 9000, "not an Android boot image"),
            ("cut off", stock(z)[:1 << 20], "cut off"),
            ("too large", stock(zimage(BASE, filler=6 << 20)), "more than the recovery partition holds")):
        rc, text = run("pack", "--stock", put("bad", data), "--ramdisk", ram, "-o", out)
        check("refused: %s" % what, rc == 1 and want in text and not os.path.exists(out))
    rc, text = run("pack", "--stock", img, "--ramdisk", put("r", b"hello"), "-o", out)
    check("refused: a RAM disk that is none", rc == 1 and not os.path.exists(out))

    # the RAM disk writer, on a made-up root filesystem
    t = os.path.join(d, "target")
    os.makedirs(os.path.join(t, "bin"))
    os.makedirs(os.path.join(t, "lib"))
    names = "sh mount umount mdev losetup blockdev switch_root reboot sync dmesg grep cut cat wc mkdir sleep usleep"
    put("target/bin/busybox", b"\0" + b"\0".join(n.encode() for n in names.split()) + b"\0")
    put("target/lib/libc.so", b"the C library")
    init = os.path.join(os.path.dirname(TOOLS), "initramfs", "init")
    rd = os.path.join(d, "rd.gz")
    mk = [sys.executable, os.path.join(TOOLS, "mkramdisk.py"), t, init, rd]
    check("mkramdisk runs", subprocess.run(mk, stdout=subprocess.DEVNULL).returncode == 0)
    raw, at, files = gzip.decompress(open(rd, "rb").read()), 0, {}
    while True:
        f = [int(raw[at + 6 + 8 * i:at + 14 + 8 * i], 16) for i in range(13)]
        name = raw[at + 110:at + 110 + f[11] - 1].decode()
        body = (at + 110 + f[11] + 3) // 4 * 4
        if name == "TRAILER!!!":
            break
        files[name] = (f[1], raw[body:body + f[6]], f[9:11])
        at = (body + f[6] + 3) // 4 * 4
    check("init is there and executable", files["init"][0] == 0o100755 and files["init"][1].startswith(b"#!/bin/sh\n"))
    check("/dev/console is a device 5:1", files["dev/console"][0] == 0o020600 and files["dev/console"][2] == [5, 1])
    check("links to BusyBox and the loader", files["bin/switch_root"][1] == b"busybox"
          and files["lib/ld-musl-armhf.so.1"][1] == b"libc.so")
    put("target/bin/busybox", b"\0sh\0mount\0")
    check("a BusyBox without a needed command is refused",
          subprocess.run(mk, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0)

print("mtkboot test: %d checks passed" % passed)
