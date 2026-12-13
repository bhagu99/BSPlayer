#!/usr/bin/env python3
"""Live YouTube test of BSPlayer's YouTube helper, on a PC (Linux or Windows).

Runs the helper's real code (ythelper.py) against YouTube: a video search and
a music search, then for the first results the same "resolve" the player
asks for (video and audio), and reads each stream through the helper's local
HTTP proxy, as FFmpeg does on the board: the start, and a seek to the middle.

  python3 tests/youtube-live.py --ytdlp PATH/yt-dlp [--js quickjs|node|deno|none]
                                [--query TEXT] [-n 3]

--ytdlp: the yt-dlp zipapp (the version pinned in package/yt-dlp/yt-dlp.mk:
https://github.com/yt-dlp/yt-dlp/releases/download/<version>/yt-dlp).
--js: the JavaScript runtime yt-dlp may use (the board has QuickJS; "none"
tests without one). Exit status 0 only if everything worked. Needs internet,
and tests from this PC's connection: YouTube may treat other connections
(the board's) differently.
"""

import argparse
import importlib.util
import os
import sys
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
HELPER = os.path.join(HERE, '..', 'br2-external', 'board', 'common', 'rootfs-overlay',
                      'usr', 'lib', 'tinymusic', 'ythelper.py')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ytdlp', required=True)
    ap.add_argument('--js', default='quickjs')
    ap.add_argument('--query', default='lofi hip hop')
    ap.add_argument('--music-query', default='arijit singh')
    ap.add_argument('-n', type=int, default=3)
    a = ap.parse_args()
    for s in (sys.stdout, sys.stderr):
        if hasattr(s, 'reconfigure'):
            s.reconfigure(encoding='utf-8', errors='replace')

    os.environ['BSP_YTDLP'] = os.path.abspath(a.ytdlp)
    os.environ['BSP_JS_RUNTIME'] = '' if a.js == 'none' else a.js
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location('ythelper', HELPER)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    print('yt-dlp %s, JavaScript runtime: %s' % (m.YTDLP_VERSION, a.js))
    if m.yt_dlp is None:
        print('FAIL: yt-dlp could not be loaded')
        return 1

    replies = []
    m.send = lambda *f: replies.append(f)
    m.PROXY = m.Proxy()
    failures = []

    def check(name, ok, detail=''):
        print('  %-4s %s %s' % ('ok' if ok else 'FAIL', name, detail))
        if not ok:
            failures.append(name)

    def read(url, start, length):
        r = urllib.request.Request(url, headers={'Range': 'bytes=%d-%d' % (start, start + length - 1)})
        with urllib.request.urlopen(r, timeout=60) as f:
            total = f.headers.get('Content-Range', '').rsplit('/', 1)[-1]
            return f.status, len(f.read()), int(total) if total.isdigit() else 0

    def stream(name, url):
        try:
            t = time.time()
            st, n, total = read(url, 0, 256 * 1024)
            check(name + ' start', st == 206 and n == 256 * 1024,
                  'HTTP %d, %d bytes of %d, %.1f s' % (st, n, total, time.time() - t))
            if total > 2 * 1024 * 1024:
                t = time.time()
                st, n, _ = read(url, total // 2, 256 * 1024)
                check(name + ' seek', st == 206 and n == 256 * 1024,
                      'HTTP %d, %d bytes, %.1f s' % (st, n, time.time() - t))
        except Exception as e:
            check(name, False, str(e))

    for kind, query in (('video', a.query), ('music', a.music_query)):
        replies.clear()
        t = time.time()
        m.run('s', m.do_search, kind, query)
        items = [f for f in replies if f[0] == 'item']
        end = [f for f in replies if f[0] == 'end']
        check('search %s "%s"' % (kind, query), bool(items) and end and end[0][2] == 'ok',
              '%d results, %.1f s %s' % (len(items), time.time() - t, end[0][2:] if end else ''))
        for it in items[:a.n]:
            vid = it[2]
            # music: every sound quality setting (Settings → YouTube Music)
            asks = ([('video', 'normal'), ('audio', 'normal')] if kind == 'video' else
                    [('audio', q) for q in ('normal', 'high', 'low')])
            for mode, aq in asks:
                replies.clear()
                t = time.time()
                m.run('r', m.do_resolve, vid, mode, '720', aq)
                r = replies[-1] if replies else ('none',)
                what = 'resolve %s%s %s' % (mode, '' if aq == 'normal' else ' ' + aq, vid)
                if r[0] != 'url':
                    check(what, False, str(r[2:]))
                    continue
                check(what, True, '%.1f s: %s' % (time.time() - t, r[4][:50]))
                if r[2] != '-':
                    stream('  picture', r[2])
                if r[3] != '-':
                    stream('  sound', r[3])

    print()
    if failures:
        print('FAILED: %d check(s): %s' % (len(failures), ', '.join(failures)))
        return 1
    print('all checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
