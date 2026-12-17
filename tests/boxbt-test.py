#!/usr/bin/env python3
"""Tests board/h96maxplus/.../boxbt (the TV box's Bluetooth pin search) with
a simulated box in place of the GPIO lines, the driver and the kernel log.

  python3 tests/boxbt-test.py
"""
import importlib.machinery
import importlib.util
import os
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, 'br2-external/board/h96maxplus/rootfs-overlay/usr/lib/tinymusic/boxbt')


def load(state):
    os.environ['BOXBT_DIR'] = state
    loader = importlib.machinery.SourceFileLoader('boxbt', TOOL)
    spec = importlib.util.spec_from_loader('boxbt', loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


def check(cond, what):
    print('%s: %s' % ('ok' if cond else 'FAILED', what))
    if not cond:
        sys.exit(1)


def fake_box(mod, works):
    class Fake(mod.Box):
        def __init__(self):
            super().__init__()
            self.level = {}
            self.tried = []
            self.pending = []
            self.d2_was_high = False

        def drive(self, name, value):
            if name == 'D2' and value == 1:
                self.d2_was_high = True
            if value is None:
                self.level.pop(name, None)
                self.fds.pop(name, None)
            else:
                self.level[name] = value
                self.fds[name] = -1

        def uart(self):
            return 'uart:16550A tx:8 rx:%d RTS%s' % (7 if self.now() == works else 0,
                                                     '|CTS' if self.now() == works else '')

        def now(self):
            if works == 'sequence':     # answers to C5=1 C7=1 only after D2 was driven high
                return 'sequence' if (self.level.get('C5') == 1 and self.level.get('C7') == 1
                                      and self.d2_was_high and 'D2' not in self.level) else 'other'
            return ' '.join('%s=%d' % (n, self.level[n]) for n in ('C5', 'C7', 'D2') if n in self.level)

        def mark(self):
            self.pending = []

        def rebind(self):
            self.tried.append(self.now())
            if self.now() == works:
                self.pending = ['Bluetooth: hci0: BCM: chip id 63', 'Bluetooth: hci0: BCM4334B0 (002.001.013) build 0000']
            else:
                self.pending = ['usb 1-1: something else', 'Bluetooth: hci0: command 0xfc18 tx timeout',
                                'Bluetooth: hci0: BCM: Reset failed (-110)']

        def kernel_lines(self):
            out, self.pending = self.pending, []
            return out

        def sleep(self, seconds):
            pass
    return Fake()


def main():
    with tempfile.TemporaryDirectory() as tmp:
        mod = load(tmp)
        check(mod.parse('C5=0 C7=1 D2=1') == {'C5': 0, 'C7': 1, 'D2': 1}, 'a setting is read')
        check(all(mod.parse(s) for s in mod.SETTINGS), 'every setting in the list is valid')

        box = fake_box(mod, 'C5=1 C7=1 D2=1')
        check(mod.search(box) == 'C5=1 C7=1 D2=1', 'the setting the chip answers with is found')
        check(box.tried == ['C5=1 C7=1 D2=1'], 'all three pins high is tried first: %s' % box.tried)
        check(open(os.path.join(tmp, 'pins')).read().strip() == 'C5=1 C7=1 D2=1', 'it is kept')
        check(box.level == {'C5': 1, 'C7': 1, 'D2': 1}, 'and the pins stay that way')

        box = fake_box(mod, 'C5=0 C7=0 D2=1')
        check(mod.search(box) == 'C5=0 C7=0 D2=1' and box.level == {'C5': 0, 'C7': 0, 'D2': 1},
              'a kept setting that stopped working: the rest is tried, a later one is found')
        check(box.tried[:3] == ['C5=1 C7=1 D2=1', 'C5=1 C7=1', 'C5=1 C7=0'], 'in the listed order: %s' % box.tried)
        check(open(os.path.join(tmp, 'pins')).read().strip() == 'C5=0 C7=0 D2=1', 'and kept in its place')

        box = fake_box(mod, 'C5=0 C7=0 D2=1')
        mod.search(box)
        check(box.tried == ['C5=0 C7=0 D2=1'], 'the next start uses the kept setting at once')

        # a setting without D2 that answers after D2 was driven: D2 keeps its level
        # when let go, so the answer may need it; it is used but not kept
        os.remove(os.path.join(tmp, 'pins'))
        box = fake_box(mod, 'C5=0 C7=1')
        check(mod.search(box) == 'C5=0 C7=1' and box.level == {'C5': 0, 'C7': 1}, 'a setting without the third pin is used')
        check(not os.path.exists(os.path.join(tmp, 'pins')), 'but not kept once the third pin was driven before it')
        open(os.path.join(tmp, 'pins'), 'w').write('x\n')

        os.remove(os.path.join(tmp, 'pins'))
        box = fake_box(mod, 'nothing')
        check(mod.search(box) is None and len(box.tried) == len(mod.SETTINGS) + 1, 'no answer: every setting once')
        check(box.tried[0] == 'C5=1 C7=1 D2=1', 'all three pins high is the first setting')
        check(box.level == {'C5': 1, 'C7': 1} and not os.path.exists(os.path.join(tmp, 'pins')),
              'then back to the first setting, nothing kept, the third pin let go')
        log = open(os.path.join(tmp, 'log')).read()
        check('C5=1 C7=0: no answer' in log and 'the chip ANSWERED' in log and 'Reset failed' in log
              and 'answered with none of 6' in log, 'the log has each attempt with the port\'s counters')

        # the 1.14.4 box: no listed setting, but the last step after D2 was driven
        box = fake_box(mod, 'sequence')
        check(mod.search(box) == 'C5=1 C7=1', 'an answer that needs an earlier step counts as an answer')
        check(not os.path.exists(os.path.join(tmp, 'pins')), 'and is not kept as a setting')
        log = open(os.path.join(tmp, 'log')).read()
        check('after D2 had been driven high' in log and log.count('answered with none') == 1,
              'the log says so, and not "none"')
    print('boxbt tests passed')


if __name__ == '__main__':
    main()
