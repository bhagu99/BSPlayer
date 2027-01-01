#!/usr/bin/env python3
"""Writes the boot RAM disk (cpio "newc", gzip) without needing root: used by
post-image.sh.

  mkramdisk.py TARGET_DIR INIT OUTPUT

It holds the init script, BusyBox and the C library from the finished root
filesystem, and /dev/console, which the kernel opens before init runs.
"""
import gzip
import os
import stat
import sys

# what initramfs/init calls (ash's own commands need no link)
APPLETS = ("sh mount umount mdev losetup blockdev switch_root reboot sync dmesg grep cut cat wc mkdir sleep "
           "usleep").split()


class Cpio:
    def __init__(self):
        self.data = bytearray()
        self.ino = 0

    def add(self, name, mode, body=b"", rdev=(0, 0)):
        self.ino += 1
        n = name.encode() + b"\0"
        fields = (self.ino, mode, 0, 0, 2 if stat.S_ISDIR(mode) else 1, 0, len(body), 0, 0, rdev[0], rdev[1],
                  len(n), 0)
        self.data += b"070701" + b"".join(b"%08X" % f for f in fields) + n
        self.data += b"\0" * (-len(self.data) % 4)
        self.data += body
        self.data += b"\0" * (-len(self.data) % 4)

    def finish(self):
        self.add("TRAILER!!!", 0)
        self.data += b"\0" * (-len(self.data) % 512)
        return bytes(self.data)


def main():
    target, init, out = sys.argv[1:4]

    def read(path):
        # libc.so may be an absolute link (/lib/...): follow it inside the target
        p = os.path.join(target, path)
        while os.path.islink(p):
            to = os.readlink(p)
            p = target + to if to.startswith("/") else os.path.join(os.path.dirname(p), to)
        with open(p, "rb") as f:
            return f.read()

    busybox = read("bin/busybox")
    for a in APPLETS:
        if b"\0" + a.encode() + b"\0" not in busybox:
            sys.exit("mkramdisk: this BusyBox has no %s" % a)
    with open(init, "rb") as f:
        script = f.read().replace(b"\r\n", b"\n")
    c = Cpio()
    for d in ("bin", "dev", "lib", "proc", "sys", "tmp", "volume", "newroot"):
        c.add(d, stat.S_IFDIR | 0o755)
    c.add("dev/console", stat.S_IFCHR | 0o600, rdev=(5, 1))
    c.add("dev/null", stat.S_IFCHR | 0o666, rdev=(1, 3))
    c.add("init", stat.S_IFREG | 0o755, script)
    c.add("bin/busybox", stat.S_IFREG | 0o755, busybox)
    for a in APPLETS:
        c.add("bin/" + a, stat.S_IFLNK | 0o777, b"busybox")
    c.add("lib/libc.so", stat.S_IFREG | 0o755, read("lib/libc.so"))
    c.add("lib/ld-musl-armhf.so.1", stat.S_IFLNK | 0o777, b"libc.so")
    raw = c.finish()
    with open(out, "wb") as f:
        with gzip.GzipFile(filename="", mode="wb", compresslevel=9, fileobj=f, mtime=0) as z:
            z.write(raw)
    print("mkramdisk: %s, %d bytes (%d unpacked)" % (out, os.path.getsize(out), len(raw)))


main()
