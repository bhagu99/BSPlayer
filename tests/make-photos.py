#!/usr/bin/env python3
"""Made-up photos for the tests:  make-photos.py FOLDER
turned-1.jpg .. turned-8.jpg  grey with a red upper left quarter, each with another EXIF orientation
large.jpg                     3264x2448 green with a small blue picture inside, as cameras make them
view-1.jpg ..                 something to look at
.huge.png                     9000x9000 in a few bytes, hidden from the gallery
The newest one comes first in this order."""
import os, struct, subprocess, sys, zlib
d = sys.argv[1]
os.makedirs(d, exist_ok=True)

def jpeg(src, size):
    a = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", src, "-frames:v", "1", "-s", size, "-pix_fmt", "yuvj420p",
         "-c:v", "mjpeg", "-q:v", "3", "-f", "image2pipe", "-"]
    return subprocess.run(a, check=True, stdout=subprocess.PIPE).stdout

def exif(j, turn, thumb=b""):
    ifd0 = struct.pack("<H", 1) + struct.pack("<HHIHH", 0x112, 3, 1, turn, 0)
    at = 8 + len(ifd0) + 4
    body = b"II*\0" + struct.pack("<I", 8) + ifd0
    if thumb:
        ifd1 = struct.pack("<H", 2)
        data = at + 2 + 24 + 4
        ifd1 += struct.pack("<HHII", 0x201, 4, 1, data) + struct.pack("<HHII", 0x202, 4, 1, len(thumb)) + b"\0" * 4
        body += struct.pack("<I", at) + ifd1 + thumb
    else:
        body += b"\0" * 4
    body = b"Exif\0\0" + body
    return j[:2] + b"\xff\xe1" + struct.pack(">H", len(body) + 2) + body + j[2:]

out = []
q = jpeg("color=c=gray:s=640x480:d=1,drawbox=x=0:y=0:w=320:h=240:color=red:t=fill", "640x480")
for v in range(1, 9):
    out.append(("turned-%d.jpg" % v, exif(q, v)))
out.append(("large.jpg", exif(jpeg("color=c=green:s=816x612:d=1", "3264x2448"), 1, jpeg("color=c=blue:s=320x240:d=1", "320x240"))))
for i, (a, b) in enumerate([("0xF6D365", "0xFDA085"), ("0x0BA360", "0x3CBA92"), ("0x30CFD0", "0x330867"), ("0xFF9A9E", "0xFECFEF"), ("0x4FACFE", "0x00F2FE"),
                            ("0xA18CD1", "0xFBC2EB"), ("0x667EEA", "0x764BA2")]):
    s = "1632x1224" if i % 3 else "1224x1632"
    w, h = s.split("x")
    out.append(("view-%d.jpg" % (i + 1), jpeg("gradients=s=%s:c0=%s:c1=%s:x0=0:y0=0:x1=%s:y1=%s:d=1,drawgrid=w=204:h=204:t=3:color=white@0.35" % (s, a, b, w, h), s)))
def part(k, b):
    return struct.pack(">I", len(b)) + k + b + struct.pack(">I", zlib.crc32(k + b))
open(os.path.join(d, ".huge.png"), "wb").write(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", 9000, 9000, 1, 0, 0, 0, 0)) +
                                               part(b"IDAT", zlib.compress(b"\0" * (9000 * 1126))) + part(b"IEND", b""))
t0 = 1700000000
for i, (n, j) in enumerate(out):
    p = os.path.join(d, n)
    open(p, "wb").write(j)
    os.utime(p, (t0 - i * 40000, t0 - i * 40000))
