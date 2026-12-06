#!/usr/bin/env python3
"""Stand-in for the bsp-aa Android Auto helper, for the host tests.

Speaks the helper's pipe protocol (see src/aa/bsp-aa.cpp) like a phone that
connects and projects: status frames, then H.264 access units from the file
in FAKE_AA_H264 (Annex B with access unit delimiters) at 30 per second.
Every command line the player sends is written to FAKE_AA_LOG.

Started by the player with TM_AAHELPER pointing here (any arguments).
"""
import os
import struct
import sys
import threading
import time

out = sys.stdout.buffer
lock = threading.Lock()
stdin_done = threading.Event()


def frame(kind, payload):
    with lock:
        out.write(kind + struct.pack('<I', len(payload)) + payload)
        out.flush()


def access_units(data):
    """Splits an Annex B stream at its access unit delimiters (NAL type 9)."""
    starts = []
    i = data.find(b'\x00\x00\x01')
    while i >= 0:
        if i + 3 < len(data) and data[i + 3] & 0x1F == 9:
            starts.append(i - 1 if i > 0 and data[i - 1] == 0 else i)
        i = data.find(b'\x00\x00\x01', i + 3)
    starts.append(len(data))
    return [data[a:b] for a, b in zip(starts, starts[1:]) if b > a]


def commands(log):
    with open(log, 'a', encoding='utf-8') as f:
        for line in sys.stdin:
            f.write(line)
            f.flush()
    stdin_done.set()


def main():
    log = os.environ.get('FAKE_AA_LOG', os.devnull)
    threading.Thread(target=commands, args=(log,), daemon=True).start()
    with open(os.environ['FAKE_AA_H264'], 'rb') as f:
        aus = access_units(f.read())
    sys.stderr.write('fake-bsp-aa: %d access units, args %s\n' % (len(aus), sys.argv[1:]))
    frame(b'S', b'waiting')
    time.sleep(0.2)
    frame(b'S', b'connecting Test Phone')
    time.sleep(0.2)
    frame(b'S', b'projecting 800 480')
    try:
        for au in aus:
            if stdin_done.is_set():
                break
            frame(b'V', au)
            time.sleep(1 / 30)
        stdin_done.wait()  # like the real helper: exit when the player closes stdin
    except BrokenPipeError:
        pass


if __name__ == '__main__':
    main()
