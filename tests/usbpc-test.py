#!/usr/bin/env python3
"""Tests board/h96maxplus/.../usbpc ("Connect to a computer": the TV box's
USB 2 socket as a USB device) with folders in place of /sys and configfs and
stand-ins for the programs it starts, and usbweb (the log pages) on a local
port.

  python3 tests/usbpc-test.py
"""
import os
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIR = os.path.join(ROOT, 'br2-external/board/h96maxplus/rootfs-overlay/usr/lib/tinymusic')
TOOL = os.path.join(DIR, 'usbpc')
WEB = os.path.join(DIR, 'usbweb')
CTRL = 'ff580000.usb'


def check(cond, what):
    print('%s: %s' % ('ok' if cond else 'FAILED', what))
    if not cond:
        sys.exit(1)


def text(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return None


class Box:
    """A folder tree that stands for the box."""

    def __init__(self, top, kernel_has_mode=True, controller_appears=True):
        self.top = top
        self.sys = os.path.join(top, 'sys')
        self.cfs = os.path.join(top, 'config')
        self.state = os.path.join(top, 'data')
        self.run = os.path.join(top, 'run')
        self.bin = os.path.join(top, 'bin')
        self.calls = os.path.join(top, 'calls')
        for d in (self.cfs, self.state, self.run, self.bin,
                  os.path.join(self.sys, 'bus/platform/drivers/dwc2', CTRL),
                  os.path.join(self.sys, 'module/dwc2/parameters'),
                  os.path.join(self.sys, 'class/udc')):
            os.makedirs(d, exist_ok=True)
        self.param = os.path.join(self.sys, 'module/dwc2/parameters/peripheral')
        if kernel_has_mode:
            with open(self.param, 'w') as f:
                f.write('N\n')
        if controller_appears:
            os.makedirs(os.path.join(self.sys, 'class/udc', CTRL))
            with open(os.path.join(self.sys, 'class/udc', CTRL, 'state'), 'w') as f:
                f.write('not attached\n')
        # stand-ins: they only note that they were called
        for name in ('mount', 'ifconfig', 'udhcpd', 'python3', 'getty', 'sleep', 'sync'):
            p = os.path.join(self.bin, name)
            with open(p, 'w', newline='\n') as f:
                f.write('#!/bin/sh\necho "%s $*" >> "%s"\n' % (name, self.calls))
            os.chmod(p, 0o755)

    def tool(self, *args):
        env = dict(os.environ, USBPC_SYS=self.sys, USBPC_CONFIGFS=self.cfs, USBPC_STATE=self.state,
                   USBPC_RUN=self.run, USBPC_LIB=DIR, USBPC_TEST='1',
                   USBPC_PATH=self.bin + ':/usr/sbin:/usr/bin:/sbin:/bin')
        r = subprocess.run(['sh', TOOL] + list(args), env=env, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, universal_newlines=True)
        return r.returncode, r.stdout

    def status(self):
        return text(os.path.join(self.run, 'usbpc-status'))

    def called(self):
        return text(self.calls) or ''


def test_tool():
    with tempfile.TemporaryDirectory() as top:
        b = Box(top)
        g = os.path.join(b.cfs, 'usb_gadget/bsplayer')
        rc, out = b.tool('boot')
        check(rc == 0 and b.status() == 'off' and text(b.param) == 'N', 'start-up without the setting: nothing is touched')

        rc, out = b.tool('on')
        check(rc == 0, 'switching on succeeds\n' + out)
        check(text(b.param) == '1', 'the kernel is asked for device mode')
        drv = os.path.join(b.sys, 'bus/platform/drivers/dwc2')
        check(text(os.path.join(drv, 'unbind')) == CTRL and text(os.path.join(drv, 'bind')) == CTRL,
              'the controller is unbound and bound again')
        check(text(os.path.join(g, 'UDC')) == CTRL, 'the device description is given to the controller')
        check(text(os.path.join(g, 'functions/rndis.usb0/os_desc/interface.rndis/compatible_id')) == 'RNDIS',
              'Windows is told which driver the network adapter needs')
        check(os.path.islink(os.path.join(g, 'configs/c.1/rndis.usb0')) and
              os.path.islink(os.path.join(g, 'configs/c.1/acm.usb0')), 'network adapter and serial port are in the description')
        calls = b.called()
        check('ifconfig usb0 192.168.77.1' in calls and 'udhcpd' in calls and 'usbweb 192.168.77.1 80' in calls,
              'the address, the address server and the log pages are started')
        conf = text(os.path.join(b.run, 'usbpc-udhcpd.conf')) or ''
        check('start 192.168.77.2' in conf and 'router' not in conf, 'the PC gets 192.168.77.2 and no route through the box')
        check(text(os.path.join(b.state, 'usbpc')) == 'on' and not os.path.exists(os.path.join(b.state, 'usbpc.trying')),
              'the setting is remembered and the attempt is marked as finished')
        check((b.status() or '').startswith('on:'), 'the status line says on')

        rc, out = b.tool('off')
        check(rc == 0 and text(b.param) == '0' and b.status() == 'off', 'switching off gives the socket back to sticks')
        check(not os.path.exists(g) and not os.path.exists(os.path.join(b.state, 'usbpc')),
              'the description and the setting are gone')

        # a start-up that died while switching on must not be tried again
        with open(os.path.join(b.state, 'usbpc'), 'w') as f:
            f.write('on\n')
        open(os.path.join(b.state, 'usbpc.trying'), 'w').close()
        with open(b.param, 'w') as f:
            f.write('N\n')
        rc, out = b.tool('boot')
        check(rc == 0 and text(b.param) == 'N' and not os.path.exists(os.path.join(b.state, 'usbpc')) and
              (b.status() or '').startswith('off'), 'a switch-on that ended in a restart is not repeated at start-up')

        with open(os.path.join(b.state, 'usbpc'), 'w') as f:
            f.write('on\n')
        rc, out = b.tool('boot')
        check(rc == 0 and text(b.param) == '1' and (b.status() or '').startswith('on:'), 'start-up with the setting switches on')
        rc, out = b.tool('toggle')
        check(b.status() == 'off', 'toggle switches off when it is on')

    # 1.14.7 on the box: the row was selected several times within a second
    with tempfile.TemporaryDirectory() as top:
        b = Box(top)
        env = dict(os.environ, USBPC_SYS=b.sys, USBPC_CONFIGFS=b.cfs, USBPC_STATE=b.state, USBPC_RUN=b.run,
                   USBPC_LIB=DIR, USBPC_TEST='1', USBPC_PATH=b.bin + ':/usr/sbin:/usr/bin:/sbin:/bin')
        ps = [subprocess.Popen(['sh', TOOL, c], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
              for c in ('on', 'on', 'on')]
        for p in ps:
            p.communicate(timeout=60)
        g = os.path.join(b.cfs, 'usb_gadget/bsplayer')
        check(all(p.returncode == 0 for p in ps) and text(os.path.join(g, 'UDC')) == CTRL and
              (b.status() or '').startswith('on:'), 'three "on" at once: one works, the others find it done')
        check(len([l for l in b.called().splitlines() if l.startswith('udhcpd ')]) == 1, 'the services are started once')
        check(not os.path.exists(os.path.join(b.run, 'usbpc.lock')), 'no lock is left behind')
        rc, out = b.tool('off')
        check(rc == 0 and b.status() == 'off' and not os.path.exists(g), 'and it switches off afterwards')

    with tempfile.TemporaryDirectory() as top:
        b = Box(top, kernel_has_mode=False)
        rc, out = b.tool('on')
        check(rc != 0 and (b.status() or '').startswith('failed') and not os.path.exists(os.path.join(b.state, 'usbpc')),
              'a kernel without the device mode: failure is reported, the setting is not kept')

    with tempfile.TemporaryDirectory() as top:
        b = Box(top, controller_appears=False)
        rc, out = b.tool('on')
        check(rc != 0 and (b.status() or '').startswith('failed') and text(b.param) == '0',
              'no device controller appears: failure is reported and the socket is a host again')
        check('ifconfig' not in b.called(), 'no services are started then')


def get(url):
    try:
        with urllib.request.urlopen(url, timeout=10) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()


def test_web():
    with tempfile.TemporaryDirectory() as top:
        logs = os.path.join(top, 'log')
        os.makedirs(logs)
        with open(os.path.join(logs, 'tinymusic.log'), 'w') as f:
            f.write('player line\n')
        with open(os.path.join(top, 'secret'), 'w') as f:
            f.write('not for the PC\n')
        report = os.path.join(top, 'report.txt')
        diag = os.path.join(top, 'diag')
        with open(diag, 'w', newline='\n') as f:
            f.write('#!/bin/sh\necho "fresh report" > "%s"\n' % report)
        os.chmod(diag, 0o755)
        status = os.path.join(top, 'status')
        with open(status, 'w') as f:
            f.write('on: connected to a computer\n')
        env = dict(os.environ, USBWEB_LOGDIR=logs, USBWEB_REPORT=report, USBWEB_DIAG=diag, USBWEB_STATUS=status)
        p = subprocess.Popen([sys.executable, '-B', WEB, '127.0.0.1', '0'], env=env, stderr=subprocess.PIPE,
                             universal_newlines=True)
        try:
            line = p.stderr.readline()
            check('http://127.0.0.1:' in line, 'the log pages start')
            base = line.split()[-1]
            code, body = get(base + '/')
            check(code == 200 and '/log/tinymusic.log' in body and '/report' in body, 'the list names the logs and the report')
            code, body = get(base + '/log/tinymusic.log')
            check(code == 200 and body == 'player line\n', 'a log is returned')
            code, body = get(base + '/log/..%2Fsecret')
            check(code == 404, 'a file outside the log folder is refused')
            code, body = get(base + '/log/../secret')
            check(code == 404, 'a path that climbs out of the log folder is refused')
            code, body = get(base + '/report')
            check(code == 200 and body == 'fresh report\n', 'a new report is written and returned')
            code, body = get(base + '/status')
            check(code == 200 and 'connected to a computer' in body, 'the status page shows the USB connection')
        finally:
            p.terminate()
            p.wait()


if __name__ == '__main__':
    test_tool()
    test_web()
    print('usbpc tests passed')
