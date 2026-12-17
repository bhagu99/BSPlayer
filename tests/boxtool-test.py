#!/usr/bin/env python3
"""Tests board/h96maxplus/.../boxtool (backup / install / restore of the TV
box's internal memory) with image files in place of the card and the eMMC.

  python3 tests/boxtool-test.py            (Linux; needs nothing but Python 3)
"""
import os
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, 'br2-external/board/h96maxplus/rootfs-overlay/usr/lib/tinymusic/boxtool')
S = 512
MB = 1 << 20


def entry(kind, start, count, boot=False):
    return struct.pack('<B3sB3sII', 0x80 if boot else 0, b'\0\0\0', kind, b'\0\0\0', start, count)


def make_card(path):
    """A BSPlayer card: loaders, p1 boot (FAT), p2 system, p3 settings, p4 MUSIC."""
    p1, p2, p3, p4 = (0x8000, 8 * MB // S), (0xC000, 6 * MB // S), (0xF000, 2 * MB // S), (0x10000, 4 * MB // S)
    img = bytearray(os.urandom(0x12000 * S))
    mbr = bytearray(S)
    mbr[0:4] = b'BOOT'
    mbr[440:444] = b'CARD'
    mbr[446:510] = entry(0x0c, *p1, boot=True) + entry(0x83, *p2) + entry(0x83, *p3) + entry(0x0c, *p4)
    mbr[510:512] = b'\x55\xaa'
    img[0:S] = mbr
    img[S:0x40 * S] = bytes(0x3f * S)
    img[0x40 * S:0x40 * S + 64] = b'CARD-IDBLOADER Load uboot, ReadLba'.ljust(64, b'.')
    conf = b'label bsplayer\n\tkernel /Image\n\tappend root=/dev/mmcblk0p2 rootfstype=squashfs ro rootwait\n'
    img[p1[0] * S + 4096:p1[0] * S + 4096 + len(conf)] = conf
    open(path, 'wb').write(img)
    return bytes(img), (p1, p2, p3, p4), conf


def make_emmc(path, android_loader=True):
    """Android: GPT at both ends, its own loader at 0x40, data everywhere."""
    size = 0x40000 * S     # 128 MiB
    img = bytearray(os.urandom(size))
    img[S:S + 8] = b'EFI PART'
    img[size - S:size - S + 8] = b'EFI PART'
    loader = b'ANDROID miniloader Boot1 Release Time: x, LoadTrust Addr' if android_loader else b'U-Boot SPL 2026.04'
    img[0x40 * S:0x40 * S + 4096] = loader.ljust(4096, b'#')
    img[0x2000 * S:0x2000 * S + 8] = b'PARM....'
    # some compressible stretches, like unused flash
    img[20 * MB:30 * MB] = bytes(10 * MB)
    open(path, 'wb').write(img)
    return bytes(img)


def run(cmd, env, expect=0):
    r = subprocess.run([sys.executable, TOOL, cmd], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    status = open(env['BOXTOOL_STATUS']).read().strip()
    if len(status) > 125:                  # the player shows it on one line
        sys.exit('boxtool %s: status too long (%d): %s' % (cmd, len(status), status))
    if r.returncode != expect:
        sys.exit('boxtool %s: exit %d, expected %d\n%s\nstatus: %s'
                 % (cmd, r.returncode, expect, r.stdout.decode(), status))
    return status


def check(cond, what):
    if not cond:
        sys.exit('FAILED: ' + what)
    print('ok  ' + what)


def main():
    with tempfile.TemporaryDirectory() as t:
        card_path, emmc_path = os.path.join(t, 'card.img'), os.path.join(t, 'emmc.img')
        small, big = os.path.join(t, 'media-small'), os.path.join(t, 'media-usb')
        os.mkdir(small)
        os.mkdir(big)
        card, (p1, p2, p3, p4), conf = make_card(card_path)
        android = make_emmc(emmc_path)
        env = dict(os.environ, BOXTOOL_SRC=card_path, BOXTOOL_DST=emmc_path, BOXTOOL_MEDIA=big,
                   BOXTOOL_STATUS=os.path.join(t, 'status'), BOXTOOL_LOCK=os.path.join(t, 'lock'),
                   BOXTOOL_PART_MB='12')

        # ---- nothing to restore yet, nowhere to back up to
        st = run('restore', env, 1)
        check(st.startswith('err No backup found'), 'restore without a backup is refused: ' + st)
        st = run('backup', dict(env, BOXTOOL_MEDIA=''), 1)
        check(st.startswith('err Plug in a USB drive'), 'backup without a drive is refused')
        check(open(emmc_path, 'rb').read() == android, 'the internal memory is untouched so far')

        # ---- backup
        st = run('backup', env)
        check(st.startswith('ok Backup saved'), st)
        bdir = os.path.join(big, 'BSPlayer-backup', 'emmc-001')
        parts = sorted(f for f in os.listdir(bdir) if f.startswith('emmc.img.gz.'))
        check(len(parts) >= 3, 'the backup is split into parts (%d)' % len(parts))
        check(all(os.path.getsize(os.path.join(bdir, f)) <= 12 * MB for f in parts), 'no part is over the limit')
        joined = b''.join(open(os.path.join(bdir, f), 'rb').read() for f in parts)
        out, d = b'', zlib.decompressobj(31)
        while joined:                       # what gunzip / the Multitool do with the joined file
            out += d.decompress(joined)
            joined = d.unused_data
            d = zlib.decompressobj(31)
        check(out == android, 'the joined parts are one gzip file of the whole internal memory')
        check('complete=1' in open(os.path.join(bdir, 'info.txt')).read(), 'info.txt is written')
        check(open(emmc_path, 'rb').read() == android, 'the backup did not change the internal memory')

        # ---- install
        st = run('install', env)
        check(st.startswith('ok BSPlayer is installed'), st)
        e = open(emmc_path, 'rb').read()
        check(len(e) == len(android), 'size unchanged')
        check(e[S:0x40 * S] == bytes(0x3f * S) and e[-34 * S:] == bytes(34 * S), 'both GPT copies are wiped')
        check(e[0x40 * S:0x2000 * S] == android[0x40 * S:0x2000 * S], "Android's own boot loader is kept")
        check(e[0x2000 * S:0x4000 * S] == bytes(0x2000 * S), 'the parameter area is cleared')
        check(e[0x4000 * S:0x8000 * S] == card[0x4000 * S:0x8000 * S], 'uboot.img and trust.img are the card\'s')
        a, n = p1[0] * S, p1[1] * S
        new_conf = conf.replace(b'mmcblk0p2', b'mmcblk1p2')
        check(e[a:a + n] == card[a:a + n].replace(conf, new_conf) and new_conf in e[a:a + n],
              'boot partition copied, root= now the internal memory')
        a, n = p2[0] * S, p2[1] * S
        check(e[a:a + n] == card[a:a + n], 'system partition copied')
        a = p3[0] * S
        check(e[a:a + MB] == bytes(MB), 'settings partition starts empty')
        mbr = e[:S]
        check(mbr[446:494] == card[446:494] and mbr[494:510] == bytes(16) and mbr[510:512] == b'\x55\xaa',
              'partition table: p1-p3 as on the card, no p4')
        check(mbr[440:444] != card[440:444], 'new disk id')

        # a second install over BSPlayer, and one over a foreign loader
        st = run('install', env)
        check(open(emmc_path, 'rb').read()[S:0x10000 * S] == e[S:0x10000 * S],
              'installing again gives the same result')
        make_emmc(emmc_path, android_loader=False)
        st = run('install', env)
        e2 = open(emmc_path, 'rb').read()
        check(st.startswith('ok ') and e2[0x40 * S:0x2000 * S] == card[0x40 * S:0x2000 * S],
              "a loader that is not Rockchip's miniloader is replaced by the card's")

        # ---- restore
        st = run('restore', env)
        check(st.startswith('ok The box\'s system is restored'), st)
        check(open(emmc_path, 'rb').read() == android, 'restore brings back every byte of Android')

        # a damaged backup is noticed
        part = os.path.join(bdir, parts[1])
        raw = bytearray(open(part, 'rb').read())
        raw[len(raw) // 2] ^= 0xff
        open(part, 'wb').write(raw)
        st = run('restore', env, 1)
        check(st.startswith('err Restore failed (damaged backup)'), 'a damaged backup is reported: ' + st)

        # ---- running from the internal memory: everything is refused
        for cmd in ('backup', 'install', 'restore'):
            st = run(cmd, dict(env, BOXTOOL_SRC=emmc_path), 1)
            check('Start it from a microSD card' in st, cmd + ' is refused when running from the internal memory')

        # ---- a card that is not BSPlayer's
        bad = bytearray(card)
        bad[446 + 8:446 + 12] = struct.pack('<I', 2048)
        open(card_path, 'wb').write(bad)
        before = open(emmc_path, 'rb').read()
        st = run('install', env, 1)
        check('does not look like a BSPlayer card' in st and open(emmc_path, 'rb').read() == before,
              'install from a foreign card is refused before anything is written')
        # ---- the Wi-Fi settings step before an install
        wd = os.path.join(t, 'boxwifi')
        os.mkdir(wd)
        open(card_path, 'wb').write(card)
        wenv = dict(env, BOXTOOL_WIFI_TEST='1', BOXWIFI_DIR=wd, BOXWIFI_DEV=emmc_path,
                    BOXWIFI_PROGRESS=os.path.join(t, 'scan-progress'), BOXWIFI_SCAN_MB='16')
        open(emmc_path, 'wb').write(android)
        r = subprocess.run([sys.executable, TOOL, 'install'], env=wenv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out = r.stdout.decode()
        check(r.returncode == 0 and 'saving the box\'s Wi-Fi settings first' in out and 'BSPlayer is installed' in out,
              'the internal memory is searched before the install, with the progress shown')
        check(all(len(l) <= 125 + 5 for l in out.splitlines() if l.startswith('run: ')), 'its status lines fit on one line')
        check(os.path.exists(os.path.join(wd, 'scan-done')), 'the search finished')
        os.remove(os.path.join(wd, 'scan-done'))
        open(os.path.join(wd, 'good'), 'w').write('alt:hs2734c\n')
        open(emmc_path, 'wb').write(android)
        r = subprocess.run([sys.executable, TOOL, 'install'], env=wenv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out = r.stdout.decode()
        check(r.returncode == 0 and 'is not searched' in out and 'saving the box' not in out
              and not os.path.exists(os.path.join(wd, 'scan-done')),
              'no search when Wi-Fi already joined a network with its settings file')
        check('system, 100%' in out or 'system, 9' in out, 'the system copy shows its progress')
    print('boxtool: all tests passed')


if __name__ == '__main__':
    main()
