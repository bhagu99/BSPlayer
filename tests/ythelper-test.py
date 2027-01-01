#!/usr/bin/env python3
"""Tests the YouTube helper's check of each stream (ythelper.py,
extract_playable) without YouTube: a stand-in yt-dlp gives each group of
clients its own stream address on a local server, which refuses some of them
with 403 Forbidden.

  python3 tests/ythelper-test.py
"""
import importlib.util
import os
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HELPER = os.path.join(ROOT, 'br2-external/board/common/rootfs-overlay/usr/lib/tinymusic/ythelper.py')

REFUSED = set()     # paths the server answers with 403
RENUMBER = False    # each further answer of the same clients has its own address
ASKED = []          # paths asked for
REFUSED_LATER = set()   # paths that pass the helper's look and refuse a longer read
LIMITED = set()     # paths that give their first 300 bytes only, as some of YouTube's do after 1 MB
BODY = bytes(i % 251 for i in range(1000))


class Server(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        ASKED.append(self.path)
        if self.path in REFUSED:
            self.send_error(403)
            return
        rng = self.headers.get('Range', 'bytes=0-0')[6:].split('-')
        first, last = int(rng[0]), min(int(rng[1]), 999)
        if first > 999:
            self.send_error(416)
            return
        if self.path in REFUSED_LATER and last > first:
            self.send_error(403)        # one byte can be read, the stream cannot
            return
        if self.path in LIMITED and last >= 300:
            self.send_error(403)
            return
        self.send_response(206)
        self.send_header('Content-Range', 'bytes %d-%d/1000' % (first, last))
        self.send_header('Content-Length', str(last - first + 1))
        self.end_headers()
        self.wfile.write(BODY[first:last + 1])


def check(cond, what):
    print('%s: %s' % ('ok' if cond else 'FAILED', what))
    if not cond:
        sys.exit(1)


def main():
    srv = ThreadingHTTPServer(('127.0.0.1', 0), Server)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = 'http://127.0.0.1:%d' % srv.server_address[1]

    os.environ['BSP_YTDLP'] = ''
    spec = importlib.util.spec_from_file_location('ythelper', HELPER)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)

    import socket
    real = m._getaddrinfo
    m._getaddrinfo = lambda *a, **k: [(socket.AF_INET6, 1, 6, '', ('::1', 9)), (socket.AF_INET6, 1, 6, '', ('::2', 9)),
                                      (socket.AF_INET, 1, 6, '', ('127.0.0.1', 9)), (socket.AF_INET, 1, 6, '', ('127.0.0.2', 9))]
    got = [r[4][0] for r in socket.getaddrinfo('x', 9)]
    check(got == ['127.0.0.1', '127.0.0.2', '::1', '::2'], 'IPv4 is tried before IPv6, each in its order')
    m._getaddrinfo = real

    asked_groups = []
    global RENUMBER

    class FakeYDL:
        def __init__(self, params):
            self.clients = tuple((params.get('extractor_args') or {}).get('youtube', {}).get('player_client') or ())

        def __enter__(self):
            return self

        def __exit__(self, *a):
            return False

        def extract_info(self, url, download=False):
            name = '+'.join(self.clients) or 'default'
            asked_groups.append(name)
            n = sum(1 for g in asked_groups if g == name)
            name_url = name if n == 1 or not RENUMBER else '%s-%d' % (name, n)
            return {'title': 'T', 'duration': 10, 'requested_formats': [
                {'url': '%s/%s/video' % (base, name_url), 'vcodec': 'avc1', 'acodec': 'none', 'format_id': '137',
                 'ext': 'mp4', 'filesize': 1000},
                {'url': '%s/%s/sound' % (base, name_url), 'vcodec': 'none', 'acodec': 'mp4a', 'format_id': '140',
                 'ext': 'm4a', 'filesize': 1000}]}

    class FakeModule:
        YoutubeDL = FakeYDL

    m.yt_dlp = FakeModule
    m.cookie_file = lambda: None
    m.wait_for_clock = lambda: None
    logs = []
    m.log = logs.append
    real_sleep = time.sleep
    m.time.sleep = lambda s: real_sleep(0)     # the helper's waits are not what is tested
    replies = []
    m.send = lambda *f: replies.append(f)
    m.PROXY = m.Proxy()
    first = '+'.join(m.CLIENT_GROUPS[0])
    second = '+'.join(m.CLIENT_GROUPS[1] or ()) or 'default'
    check(first == 'ios_producer' and second == 'visionos', 'the clients without limited addresses are asked first')

    # every stream readable: one question to yt-dlp, both looked at
    m.do_resolve('r1', 'vid1', 'video', '1080')
    check(asked_groups == [first] and replies[-1][0] == 'url', 'readable streams: the first clients are used')
    check(['/%s/video' % first, '/%s/sound' % first] == ASKED, 'one byte of the picture and of the sound is read')

    # the first clients' sound is refused: the next clients are asked at once
    del asked_groups[:], ASKED[:], logs[:]
    REFUSED.add('/%s/sound' % first)
    t0 = time.time()
    m.do_resolve('r2', 'vid2', 'video', '1080')
    check(asked_groups == [first, second], 'a refused sound stream: the next clients are asked')
    check(replies[-1][0] == 'url' and time.time() - t0 < 5, 'the video still opens, without the 30 s wait')
    check(any('refuses' in l and 'format 140' in l and '403' in l for l in logs), 'the log names the refused format: ' +
          '; '.join(logs))
    check(m._good_group == 0, 'one refusal does not change the clients used first')

    # a second refusal in a row: those clients are no longer asked first
    del asked_groups[:]
    m.do_resolve('r3', 'vid3', 'video', '1080')
    check(m._good_group == 1, 'refused twice in a row: the working clients are used first from now on')
    del asked_groups[:]
    m.do_resolve('r4', 'vid4', 'video', '1080')
    check(asked_groups == [second], 'the next video asks the working clients only')

    # every client refused: the first answer is used, as before this check existed
    del asked_groups[:], logs[:]
    m._good_group = 0
    for g in m.CLIENT_GROUPS:
        REFUSED.add('/%s/video' % ('+'.join(g or ()) or 'default'))
    m.do_resolve('r5', 'vid5', 'video', '1080')
    check(len(asked_groups) == len(m.CLIENT_GROUPS) and replies[-1][0] == 'url',
          'all clients refused: every group is asked once and the first answer is passed on')

    # 1.14.8 on the box: the first byte could be read, then the stream was
    # refused. The proxy asks for the video again and the player gets every
    # byte, in one answer, without an error.
    import urllib.request
    REFUSED.clear()
    RENUMBER = True
    m._good_group = 0
    m._refused.clear()
    del asked_groups[:], logs[:]
    REFUSED_LATER.add('/%s/video' % first)      # sound only: the first format of the answer is the one played
    m.do_resolve('r6', 'vid6', 'audio', '1080')
    check(asked_groups == [first], 'a stream that is refused only later passes the check')
    t0 = time.time()
    with urllib.request.urlopen(replies[-1][3], timeout=20) as r:
        got = r.read()
    check(got == BODY, 'refused while it is read: the player still gets the whole stream (%d of %d bytes)' % (len(got), len(BODY)))
    check(asked_groups == [first, first] and time.time() - t0 < 5, 'the video was asked for again once, at once: %s in %.1f s; %s' % (asked_groups, time.time() - t0, '; '.join(logs)))
    check(any('new address' in l and 'format 137' in l for l in logs) and any('vid6' in l and '403' in l for l in logs),
          'the log names the video, the format and the new address: ' + '; '.join(logs))

    # refused again and again: it ends with an error instead of asking for ever
    del asked_groups[:], logs[:]
    for g in m.CLIENT_GROUPS:
        for i in range(1, 12):
            n = '+'.join(g or ()) or 'default'
            REFUSED_LATER.add('/%s/video' % (n if i == 1 else '%s-%d' % (n, i)))
    m.do_resolve('r7', 'vid7', 'audio', '1080')
    try:
        with urllib.request.urlopen(replies[-1][3], timeout=30) as r:
            got = r.read()
    except Exception:
        got = b''
    check(len(got) < len(BODY) and len(asked_groups) <= 1 + 2 * m.RENEWALS,
          'every address refused: it stops after %d questions to YouTube' % len(asked_groups))
    RENUMBER = False
    REFUSED_LATER.clear()

    # 1.16.0 on the phone: 1 in 7 addresses gave the first megabyte only. Reading
    # the first byte said nothing, and the player waited for up to 80 s.
    del asked_groups[:], logs[:]
    m._refused.clear()
    m._good_group = 0
    LIMITED.add('/%s/sound' % first)
    m.do_resolve('r8', 'vid8', 'video', '1080')
    check(asked_groups == [first, second] and any('at byte 999' in l for l in logs),
          'an address limited to its beginning is found before the player gets it: ' + '; '.join(logs))
    for u in replies[-1][2:4]:
        with urllib.request.urlopen(u, timeout=20) as r:
            check(r.read() == BODY, 'and all of the other one can be read')
    f = {'url': '%s/%s/sound' % (base, first)}
    m.LOOK_AT = 500
    check('403' in (m.stream_refused(f, {}) or ''), 'the same when its size is not known')
    m.LOOK_AT = 5000
    check(m.stream_refused(f, {}) is None, 'a file that is shorter than the place looked at is not refused')
    LIMITED.clear()

    # picture and sound refused at the same time: one question for both
    del asked_groups[:], logs[:]
    RENUMBER = True
    REFUSED_LATER.update(('/%s/video' % first, '/%s/sound' % first))
    m.do_resolve('r9', 'vid9', 'video', '1080')
    got = {}

    def read(u):
        with urllib.request.urlopen(u, timeout=20) as r:
            got[u] = r.read()
    ts = [threading.Thread(target=read, args=(u,)) for u in replies[-1][2:4]]
    [t.start() for t in ts], [t.join() for t in ts]
    check(len(got) == 2 and set(got.values()) == {BODY} and asked_groups == [first, first],
          'picture and sound get their new addresses from one answer: %s' % asked_groups)

    # a video that was closed is not asked for again
    del asked_groups[:]
    s = m.PROXY.get(replies[-1][2].rsplit('/', 1)[1])
    check(not m._renew(s, s['url'], lambda: True) and not asked_groups, 'nobody is asked for a video that was closed')
    a, b = socket.socketpair()
    check(not m._closed(a), 'a connection that waits is not closed')
    b.close()
    check(m._closed(a), 'a closed one is seen')
    a.close()
    REFUSED_LATER.clear()
    RENUMBER = False

    # Opus sound comes from other clients; a bad address of theirs: once more, then the others
    del asked_groups[:], logs[:]
    m.do_resolve('r10', 'vid10', 'audio', '1080', 'high')
    check(asked_groups == [second] and m._good_group == 0, 'high sound quality: the clients with Opus are asked first, and only for that')
    del asked_groups[:]
    LIMITED.add('/%s/video' % second)
    m.do_resolve('r11', 'vid11', 'audio', '1080', 'high')
    check(asked_groups == [second, second, first] and m._good_group == 0, 'refused: once more, then the next clients: %s' % asked_groups)
    LIMITED.clear()

    # a fault that is not a refusal is left to the player's own reading
    check(m.stream_refused({'url': 'http://127.0.0.1:9/none'}, {}) is None, 'an unreachable server is not counted as a refusal')
    print('ythelper tests passed')


if __name__ == '__main__':
    main()
