#!/usr/bin/env python3
"""Tests board/h96maxplus/.../boxwifi (the TV box's Wi-Fi settings taken from
its Android) with an image file in place of the internal memory.

  python3 tests/boxwifi-test.py            (Linux; needs nothing but Python 3)
"""
import os
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, 'br2-external/board/h96maxplus/rootfs-overlay/usr/lib/tinymusic/boxwifi')
MB = 1 << 20


def nvram(devid, extra, header='# settings\n'):
    return (header + 'manfid=0x2d0\nprodid=0x05c1\nvendid=0x14e4\ndevid=%s\nboardtype=0x05de\n'
            'xtalfreq=37400\nsromrev=3\n%s\n' % (devid, extra)
            + ''.join('pa%db0=0x15a3\n' % i for i in range(30))).encode()


def fdt():
    """A small device tree with a Bluetooth node that points at a GPIO bank."""
    strings = b''
    offs = {}

    def s(name):
        nonlocal strings
        if name not in offs:
            offs[name] = len(strings)
            strings += name.encode() + b'\0'
        return offs[name]

    def prop(name, val):
        return struct.pack('>3I', 3, len(val), s(name)) + val + b'\0' * (-len(val) % 4)

    def node(name, body):
        n = name.encode() + b'\0'
        return struct.pack('>I', 1) + n + b'\0' * (-len(n) % 4) + body + struct.pack('>I', 2)

    body = node('', prop('model', b'Test box\0') + prop('compatible', b'rockchip,rk3328-box\0')
                + node('gpio1@ff220000', prop('phandle', struct.pack('>I', 0x51)))
                + node('wireless-bluetooth', prop('compatible', b'bluetooth-platdata\0')
                       + prop('BT,power_gpio', struct.pack('>3I', 0x51, 21, 0))
                       + prop('status', b'okay\0'))) + struct.pack('>I', 9)
    head = 40 + 16
    total = head + len(body) + len(strings)
    total += -total % 4096
    blob = struct.pack('>10I', 0xd00dfeed, total, head, head + len(body), 40, 17, 16, 0, len(strings), len(body))
    blob += bytes(16) + body + strings
    return blob.ljust(total, b'\0')


def run(env, cmd):
    r = subprocess.run([sys.executable, TOOL, cmd], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode:
        sys.exit('boxwifi %s failed:\n%s' % (cmd, r.stdout.decode()))
    return r.stdout.decode()


def check(cond, what):
    print('%s: %s' % ('ok' if cond else 'FAILED', what))
    if not cond:
        sys.exit(1)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        stock = nvram('0x4380', 'swctrlmap_2g=0x00010001')
        own = nvram('0x4380', 'swctrlmap_2g=0x00080008', '# ' + 'x' * 5000 + '\n')   # over one block
        own2 = nvram('0x4380', 'swctrlmap_2g=0x00020002')
        other = nvram('0x43e2', 'aa2g=1')
        img = bytearray(os.urandom(24 * MB))
        img[0:4 * MB] = bytes(4 * MB)
        dtb = fdt()
        img[1 * MB + 2048:1 * MB + 2048 + len(dtb)] = dtb
        for off, text in ((5 * MB, stock), (9 * MB - 4096, own), (13 * MB, other), (17 * MB + 8192, own2),
                          (21 * MB, own)):                # twice: kept once
            pad = -len(text) % 4096 or 4096
            img[off:off + len(text) + pad] = text + bytes(pad)
        img[8 * MB:8 * MB + 12] = b'manfid=0x2d0'          # at a chunk edge, not a file
        dev = os.path.join(tmp, 'emmc.img')
        open(dev, 'wb').write(img)
        os.makedirs(os.path.join(tmp, 'stock'))
        open(os.path.join(tmp, 'stock', 'brcmfmac4334-sdio.txt'), 'wb').write(stock.replace(b'\n', b'\r\n'))
        os.makedirs(os.path.join(tmp, 'log'))
        wlog = os.path.join(tmp, 'log', 'wpa_supplicant-wlan0.log')
        open(wlog, 'w').write('wlan0: CTRL-EVENT-ASSOC-REJECT bssid=00:00:00:00:00:00 status_code=16\n' * 5)
        d = os.path.join(tmp, 'state')
        fw = os.path.join(tmp, 'fw', 'brcm', 'brcmfmac4334-sdio.txt')
        env = dict(os.environ, BOXWIFI_DEV=dev, BOXWIFI_DIR=d, BOXWIFI_STOCK=os.path.join(tmp, 'stock'),
                   BOXWIFI_FWDIR=os.path.join(tmp, 'fw'), BOXWIFI_WPA_LOGS=os.path.join(tmp, 'log'),
                   BOXWIFI_CHIP='4334', BOXWIFI_POLL='0.1')

        # Wi-Fi already works with a settings file: the search stops at once
        d0 = os.path.join(tmp, 'state0')
        os.makedirs(d0)
        for name in ('good', 'current'):
            open(os.path.join(d0, name), 'w').write('alt:hs2734c\n')
        run(dict(env, BOXWIFI_DIR=d0), 'scan')
        check(not os.path.exists(os.path.join(d0, 'scan-done')) and
              'the search is stopped' in open(os.path.join(d0, 'log')).read(),
              'no search of the internal memory once Wi-Fi works with a settings file')

        print(run(env, 'scan').strip())
        names = sorted(os.listdir(d))
        check([n for n in names if n.startswith('nvram-')] ==
              ['nvram-4334-1.txt', 'nvram-4334-2.txt', 'nvram-4334-3.txt'], 'three files for the chip: %s' % names)
        check('other-1.txt' in names and 'other-2.txt' not in names, 'the other chip\'s file is kept apart')
        check(open(os.path.join(d, 'nvram-4334-2.txt'), 'rb').read() == own, 'a file longer than a block is whole')
        check(open(os.path.join(d, 'android-1.dtb'), 'rb').read() == dtb, 'the device tree is copied')
        dt = open(os.path.join(d, 'android-dt.txt')).read()
        check('model = "Test box"' in dt and 'BT,power_gpio = <&gpio1@ff220000 0x15 0>' in dt,
              'the device tree is readable:\n' + dt)

        # watch: the first file that differs from the image's own, then the next after three rejects
        w = subprocess.Popen([sys.executable, TOOL, 'watch'], env=env, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT)

        def wait_for(cond, what):
            end = time.monotonic() + 10
            while time.monotonic() < end and not cond():
                time.sleep(0.05)
            check(cond(), what)

        cur = os.path.join(d, 'current')
        wait_for(lambda: os.path.exists(fw) and open(fw, 'rb').read() == own and
                 open(cur).read().strip() == 'nvram-4334-2.txt', 'Android\'s file is used first (old rejects ignored)')
        time.sleep(0.5)
        check(open(cur).read().strip() == 'nvram-4334-2.txt', 'it stays without new rejects')
        with open(wlog, 'a') as f:
            f.write('wlan0: CTRL-EVENT-ASSOC-REJECT bssid=00:00:00:00:00:00 status_code=16\n' * 3)
        wait_for(lambda: open(cur).read().strip() == 'nvram-4334-3.txt' and open(fw, 'rb').read() == own2,
                 'three rejects: the next file')
        with open(wlog, 'a') as f:
            f.write('wlan0: Associated with 78:bb:c1:1a:f1:99\n')
        wait_for(lambda: os.path.exists(os.path.join(d, 'good')), 'a join that gets through keeps the file')
        w.wait(timeout=10)
        print(w.stdout.read().decode().strip())
        check(open(os.path.join(d, 'good')).read().strip() == 'nvram-4334-3.txt', 'the kept file is the last one')

        # the next start: the kept file is put in place before the driver's network starts
        os.remove(fw)
        run(env, 'boot')
        check(open(fw, 'rb').read() == own2, 'boot installs the kept file')
        w = subprocess.run([sys.executable, TOOL, 'watch'], env=env, stdout=subprocess.PIPE, timeout=10)
        check(w.returncode == 0, 'watch ends at once when a file is known to work')

        # the image's files for other makers' modules, without anything from Android
        b52 = nvram('0x4380', 'pa0b0=0x4094')
        b53 = nvram('0x4380', 'pa0b0=0x2AFD')
        alt = os.path.join(tmp, 'stock', 'alt')
        os.makedirs(alt)
        open(os.path.join(alt, 'brcmfmac4334-sdio.semco-b52.txt'), 'wb').write(b52)
        open(os.path.join(alt, 'brcmfmac4334-sdio.semco-b53.txt'), 'wb').write(b53)
        open(os.path.join(alt, 'brcmfmac4330-sdio.semco-b23.txt'), 'wb').write(other)
        hs = nvram('0x4380', 'pa0b0=0x2AFD\nccode=ALL')
        open(os.path.join(alt, 'brcmfmac4334-sdio.hs2734c.txt'), 'wb').write(hs)
        d2 = os.path.join(tmp, 'state2')
        os.makedirs(d2)
        open(os.path.join(d2, 'scan-done'), 'w').write('size=0\n')
        st = os.path.join(tmp, 'status')
        env2 = dict(env, BOXWIFI_DIR=d2, BOXWIFI_STATUS=st, BOXWIFI_MAC='00:90:4C:C5:12:38')
        cur = os.path.join(d2, 'current')
        os.remove(fw)
        open(wlog, 'w').close()
        run(env2, 'boot')
        check(not os.path.exists(fw) and not os.path.exists(cur), 'another maker\'s module starts with the image\'s own file')
        env2['BOXWIFI_MAC'] = '38:AA:3C:C3:55:AF'
        print(run(env2, 'boot').strip())
        check(open(fw, 'rb').read() == hs and open(cur).read().strip() == 'alt:hs2734c',
              'a Samsung Electro-Mechanics chip starts with the HS2734C module\'s file')
        w = subprocess.Popen([sys.executable, TOOL, 'watch'], env=env2, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT)
        reject = 'wlan0: CTRL-EVENT-ASSOC-REJECT bssid=00:00:00:00:00:00 status_code=16\n' * 3
        wait_for(lambda: os.path.exists(st) and 'alt:hs2734c in use, 0 of 4 tried' in open(st).read(),
                 'the status line names the file in use')
        with open(wlog, 'a') as f:
            f.write(reject)
        wait_for(lambda: open(cur).read().strip() == 'alt:semco-b52' and open(fw, 'rb').read() == b52,
                 'three rejects: Samsung\'s own file')
        with open(wlog, 'a') as f:
            f.write(reject)
        wait_for(lambda: open(cur).read().strip() == 'alt:semco-b53' and open(fw, 'rb').read() == b53,
                 'three rejects: the maker\'s other file')
        # Android's own file turns up (the scan in the background): it goes first
        open(os.path.join(d2, 'nvram-4334-1.txt'), 'wb').write(own)
        wait_for(lambda: open(cur).read().strip() == 'nvram-4334-1.txt' and open(fw, 'rb').read() == own,
                 'Android\'s file is tried as soon as it is found')
        with open(wlog, 'a') as f:
            f.write(reject)
        wait_for(lambda: open(cur).read().strip() == 'alt:semco-b53', 'then the file it interrupted')
        with open(wlog, 'a') as f:
            f.write(reject)
        wait_for(lambda: open(cur).read().strip() == 'stock' and not os.path.exists(fw), 'then the image\'s own')
        with open(wlog, 'a') as f:
            f.write(reject)
        w.wait(timeout=10)
        print(w.stdout.read().decode().strip())
        check(open(cur).read().strip() == 'nvram-4334-1.txt' and 'none of 5' in open(st).read()
              and not os.path.exists(os.path.join(d2, 'good')), 'all five failed: back to the first, and it says so')
    print('boxwifi tests passed')


if __name__ == '__main__':
    main()
