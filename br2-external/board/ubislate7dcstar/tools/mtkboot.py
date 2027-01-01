#!/usr/bin/env python3
"""Makes BSPlayer's boot image for the UbiSlate 7DC Star (MediaTek MT6572 family).

The tablet's own kernel is used as it is, and it is not part of BSPlayer. So the
image is put together on your PC, from the stock image you read from your tablet
and BSPlayer's RAM disk:

  python mtkboot.py info recovery.img
  python mtkboot.py pack --stock recovery.img --ramdisk ramdisk.cpio.gz -o bsplayer-recovery.img

The result is for the RECOVERY partition only. It never goes to boot, uboot or
the preloader. Python 3.8 or newer, nothing else needed (Windows, Linux, macOS).

Format: an Android boot image, version 0 (system/core/mkbootimg/bootimg.h), in
which MediaTek puts a header of 512 bytes before the kernel and before the RAM
disk: magic 0x58881688, size, a name of 32 bytes ("KERNEL", "ROOTFS" in the boot
image, "RECOVERY" in the recovery image), the rest 0xFF.
"""
import argparse
import hashlib
import lzma
import struct
import sys
import zlib

ANDROID_MAGIC = b"ANDROID!"
HEADER = struct.Struct("<8s10I16s512s32s1024s")
MTK_MAGIC = 0x58881688
MTK_HEADER = 512
ZIMAGE_MAGIC = 0x016F2818
PARTITION = 6 * 1024 * 1024  # recovery: 0x600000 bytes at 0x2380000


class Error(Exception):
    pass


def pad(data, page):
    return data + b"\0" * (-len(data) % page)


def mtk_unwrap(data, what):
    """(name, payload) of a part with MediaTek's 512-byte header."""
    if len(data) < MTK_HEADER or struct.unpack_from("<I", data)[0] != MTK_MAGIC:
        raise Error("the %s has no MediaTek header (0x58881688)" % what)
    size = struct.unpack_from("<I", data, 4)[0]
    name = data[8:40].split(b"\0")[0].decode("ascii", "replace")
    if MTK_HEADER + size > len(data):
        raise Error("the %s is cut off: %d bytes expected, %d there" % (what, size, len(data) - MTK_HEADER))
    return name, data[MTK_HEADER:MTK_HEADER + size]


def mtk_wrap(payload, name):
    head = struct.pack("<II32s", MTK_MAGIC, len(payload), name.encode("ascii"))
    return head + b"\xff" * (MTK_HEADER - len(head)) + payload


class BootImage:
    def __init__(self, raw):
        if raw[:8] != ANDROID_MAGIC:
            raise Error("not an Android boot image (it starts with %r)" % raw[:8])
        if len(raw) < HEADER.size:
            raise Error("the file is too short")
        (_, self.ksize, self.kaddr, self.rsize, self.raddr, self.ssize, self.saddr, self.tags, self.page,
         self.dt, self.osver, self.name, self.cmdline, self.id, self.extra) = HEADER.unpack_from(raw)
        if self.page not in (2048, 4096, 8192, 16384):
            raise Error("unexpected page size %d" % self.page)
        up = lambda n: (n + self.page - 1) // self.page * self.page
        at = self.page
        parts = []
        for size in (self.ksize, self.rsize, self.ssize):
            if at + size > len(raw):
                raise Error("the file is cut off (%d bytes): read the partition again" % len(raw))
            parts.append(raw[at:at + size])
            at += up(size)
        self.kernel, self.ramdisk, self.second = parts
        self.used = at
        self.rest = raw[at:]

    def digest(self):
        h = hashlib.sha1()
        for part in (self.kernel, self.ramdisk, self.second):
            h.update(part)
            h.update(struct.pack("<I", len(part)))
        return h.digest().ljust(32, b"\0")

    def build(self):
        head = HEADER.pack(ANDROID_MAGIC, len(self.kernel), self.kaddr, len(self.ramdisk), self.raddr,
                           len(self.second), self.saddr, self.tags, self.page, self.dt, self.osver,
                           self.name, self.cmdline, self.digest(), self.extra)
        return b"".join(pad(p, self.page) for p in (head, self.kernel, self.ramdisk, self.second))


# ------------------------------------------------------------- the kernel itself

def unpack_kernel(zimage):
    """The kernel inside a zImage, or None (LZO, or something unknown)."""
    for magic, how in ((b"\x1f\x8b\x08", lambda d: zlib.decompressobj(31).decompress(d)),
                       (b"\xfd7zXZ\0", lambda d: lzma.LZMADecompressor(lzma.FORMAT_XZ).decompress(d)),
                       (b"\x5d\0\0", lambda d: lzma.LZMADecompressor(lzma.FORMAT_ALONE).decompress(d))):
        at = zimage.find(magic)
        while at >= 0:
            try:
                out = how(zimage[at:])
                if len(out) > 1 << 20:
                    return out
            except (zlib.error, lzma.LZMAError, EOFError):
                pass
            at = zimage.find(magic, at + 1)
    return None


def kernel_config(image):
    """The kernel's own configuration (CONFIG_IKCONFIG), or None."""
    at = image.find(b"IKCFG_ST")
    if at < 0:
        return None
    try:
        return zlib.decompressobj(31).decompress(image[at + 8:]).decode("ascii", "replace")
    except zlib.error:
        return None


# what the RAM disk and the player need: (option, text the built-in driver leaves
# in a kernel without a stored configuration, what for)
NEEDS = (
    ("CONFIG_BLK_DEV_INITRD", b"Trying to unpack rootfs image as initramfs", "starting our RAM disk"),
    ("CONFIG_RD_GZIP", None, "unpacking our RAM disk"),
    ("CONFIG_BLK_DEV_LOOP", b"loop: module loaded", "the root filesystem is a file"),
    ("CONFIG_VFAT_FS", b"vfat", "reading the storage"),
    ("CONFIG_TMPFS", b"tmpfs", "memory file systems"),
    ("CONFIG_INPUT_EVDEV", b"evdev", "touch screen and keys"),
)


def examine(zimage):
    """({'version':, 'missing': [...], 'squashfs': True/False/None, 'ext4': ...}, config text or None)"""
    res = {"version": None, "missing": [], "unknown": [], "squashfs": None, "ext4": None}
    image = unpack_kernel(zimage)
    if image is None:
        res["unknown"] = [n[0] for n in NEEDS]
        return res, None
    at = image.find(b"Linux version ")
    if at >= 0:
        res["version"] = image[at:at + 160].split(b"\n")[0].split(b"\0")[0].decode("ascii", "replace")
    cfg = kernel_config(image)
    if cfg is not None:
        on = {ln.split("=")[0] for ln in cfg.splitlines() if ln.endswith("=y")}
        res["missing"] = ["%s (%s)" % (o, why) for o, _, why in NEEDS if o not in on]
        res["squashfs"] = "CONFIG_SQUASHFS" in on and "CONFIG_SQUASHFS_ZLIB" in on
        # before 3.12 gzip was always part of squashfs, without an option of its own
        if "CONFIG_SQUASHFS" in on and "CONFIG_SQUASHFS_ZLIB" not in cfg:
            res["squashfs"] = True
        res["ext4"] = "CONFIG_EXT4_FS" in on
    else:
        for o, text, why in NEEDS:
            if text is None or text not in image:
                res["unknown"].append(o)
        res["squashfs"] = b"squashfs: version" in image
        res["ext4"] = b"ext4_" in image or b"EXT4-fs" in image
    return res, cfg


def report(img):
    kname, zimage = mtk_unwrap(img.kernel, "kernel")
    rname, ramdisk = mtk_unwrap(img.ramdisk, "RAM disk")
    print("page size %d, kernel at 0x%08x, RAM disk at 0x%08x, tags at 0x%08x" %
          (img.page, img.kaddr, img.raddr, img.tags))
    print("name '%s', command line '%s'" % (img.name.split(b"\0")[0].decode("ascii", "replace"),
                                            img.cmdline.split(b"\0")[0].decode("ascii", "replace")))
    print("kernel:   %8d bytes, header '%s'%s" % (len(zimage), kname, "" if is_zimage(zimage) else " (NOT a zImage)"))
    print("RAM disk: %8d bytes, header '%s'" % (len(ramdisk), rname))
    print("used:     %8d of %d bytes" % (img.used, PARTITION))
    if img.rest.strip(b"\0\xff"):
        print("NOTE: there is data after the image (%d bytes from offset 0x%x). It may be a signature: if so, the\n"
              "      boot loader could refuse an image without one. Report this before you flash." %
              (len(img.rest), img.used))
    res, cfg = examine(zimage)
    print("version:  %s" % (res["version"] or "unknown (the kernel could not be unpacked)"))
    print("kernel configuration stored in it: %s" % ("yes" if cfg else "no"))
    words = {True: "yes", False: "NO", None: "unknown"}
    print("squashfs: %s   ext4: %s" % (words[res["squashfs"]], words[res["ext4"]]))
    for m in res["missing"]:
        print("MISSING:  %s" % m)
    if res["unknown"]:
        print("not certain from the kernel file: %s" % ", ".join(res["unknown"]))
    if res["squashfs"]:
        print("=> copy rootfs.squashfs to the tablet")
    elif res["ext4"]:
        print("=> copy rootfs.ext4 to the tablet (this kernel has no squashfs)")
    elif res["squashfs"] is False:
        print("=> neither root filesystem can be read by this kernel")
    else:
        print("=> copy both rootfs files to the tablet: the RAM disk takes the one that works")
    return res, cfg


def is_zimage(data):
    return len(data) > 0x28 and struct.unpack_from("<I", data, 0x24)[0] == ZIMAGE_MAGIC


def read(path):
    with open(path, "rb") as f:
        return f.read()


def cmd_info(a):
    img = BootImage(read(a.image))
    _, cfg = report(img)
    if a.config:
        if not cfg:
            raise Error("this kernel does not carry its configuration")
        with open(a.config, "w", newline="\n") as f:
            f.write(cfg)
        print("kernel configuration written to %s" % a.config)


def cmd_pack(a):
    img = BootImage(read(a.stock))
    res, _ = report(img)
    _, zimage = mtk_unwrap(img.kernel, "kernel")
    if not is_zimage(zimage):
        raise Error("the kernel in %s is not an ARM zImage" % a.stock)
    if res["missing"]:
        raise Error("this kernel cannot start BSPlayer, see MISSING above")
    if res["squashfs"] is False and not res["ext4"]:
        raise Error("this kernel can read neither root filesystem")
    ramdisk = read(a.ramdisk)
    if ramdisk[:3] != b"\x1f\x8b\x08":
        raise Error("%s is not a gzip file" % a.ramdisk)
    if zlib.decompressobj(31).decompress(ramdisk, 6) not in (b"070701", b"070702"):
        raise Error("%s is not a RAM disk (cpio)" % a.ramdisk)
    stock_kernel = img.kernel
    img.ramdisk = mtk_wrap(ramdisk, "RECOVERY")
    out = img.build()
    if len(out) > PARTITION:
        raise Error("the image is %d bytes, %d more than the recovery partition holds" %
                    (len(out), len(out) - PARTITION))
    # read it back the way the boot loader does
    chk = BootImage(out)
    if chk.kernel != stock_kernel or mtk_unwrap(chk.ramdisk, "RAM disk") != ("RECOVERY", ramdisk) or \
            chk.id != chk.digest():
        raise Error("the image does not read back as it should")
    with open(a.output, "wb") as f:
        f.write(out)
    print("\n%s: %d bytes, %d free, sha256 %s" %
          (a.output, len(out), PARTITION - len(out), hashlib.sha256(out).hexdigest()))
    print("Flash it to the RECOVERY partition only, and keep your stock recovery.img.")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    i = sub.add_parser("info", help="show what is in a boot or recovery image")
    i.add_argument("image")
    i.add_argument("--config", metavar="FILE", help="save the kernel's configuration")
    i.set_defaults(run=cmd_info)
    k = sub.add_parser("pack", help="stock kernel + BSPlayer's RAM disk")
    k.add_argument("--stock", required=True, help="recovery.img (or boot.img) read from YOUR tablet")
    k.add_argument("--ramdisk", required=True, help="ramdisk.cpio.gz from the BSPlayer zip")
    k.add_argument("-o", "--output", required=True)
    k.set_defaults(run=cmd_pack)
    a = p.parse_args(argv)
    try:
        a.run(a)
    except (Error, OSError) as e:
        print("ERROR: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
