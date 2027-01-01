#!/usr/bin/env python3
"""BSPlayer YouTube helper.

Started by the player (src/player/yt.c) and kept running, so yt-dlp is
imported once (Python start-up alone takes seconds on a Raspberry Pi 3).

Protocol: one request per line on stdin, replies on stdout. Fields are
separated by tabs; tabs and newlines inside values are replaced by spaces.

  -> search  REQ KIND QUERY        KIND: video | music
  <- item    REQ ID TITLE CHANNEL DURATION_S
  <- end     REQ ok | error MESSAGE
  <- thumb   ID FILE               (later: thumbnail downloaded)

  -> resolve REQ ID MODE MAXH [AQ] MODE: audio | video
                                   AQ (sound only): normal | high | low
  <- url     REQ VIDEO_URL|- AUDIO_URL|- TITLE CHANNEL DURATION_S
  <- end     REQ error MESSAGE     (only on failure)

  -> update  REQ                   download the newest yt-dlp to /data
  <- end     REQ ok VERSION | error MESSAGE

  <- ready   PORT YTDLP_VERSION    (once, at start-up)

The stream URLs handed to the player point at a small HTTP server in this
process (127.0.0.1). It fetches the real stream from YouTube in pieces (a
whole-file request gets throttled) and supports seeking (Range requests),
so FFmpeg only needs plain HTTP.
"""

import os
import select
import socket
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DATA_YTDLP = '/data/tinymusic/yt-dlp'           # updated copy (Settings)
SYSTEM_YTDLP = '/usr/lib/tinymusic/yt-dlp'      # copy in the image
THUMB_DIR = '/tmp/tinymusic-yt/thumbs'
CACHE_DIR = '/tmp/tinymusic-yt/cache'
CHUNK = 4 * 1024 * 1024                         # bytes per request to YouTube
SEARCH_N = 30
UA = ('Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 '
      '(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36')


def _version_of(path):
    """version string of a yt-dlp zipapp, '' if unreadable"""
    try:
        import zipfile
        with zipfile.ZipFile(path) as z:
            src = z.read('yt_dlp/version.py').decode('utf-8', 'replace')
        for line in src.splitlines():
            if line.startswith('__version__'):
                return line.split('=', 1)[1].strip().strip('\'"')
    except Exception:
        pass
    return ''


def _pick_ytdlp():
    """the newer of the image's yt-dlp and the updated one on /data"""
    best, best_v = None, ''
    for p in (os.environ.get('BSP_YTDLP', ''), DATA_YTDLP, SYSTEM_YTDLP):
        if p and os.path.isfile(p):
            v = _version_of(p)
            if v and v > best_v:
                best, best_v = p, v
    return best


_path = _pick_ytdlp()
if _path:
    sys.path.insert(0, _path)
try:
    import yt_dlp
    from yt_dlp.version import __version__ as YTDLP_VERSION
except Exception as e:  # no usable yt-dlp: still answer, with errors
    yt_dlp = None
    YTDLP_VERSION = 'missing (%s)' % e

# IPv4 first, IPv6 only when there is nothing else. 1.16.0 on the phone: the router's
# IPv6 was dead, and each request tried eight such addresses for 17 s before the first
# one that works; a video took 80 s to open. YouTube also binds a stream's address to
# the one that asked for it, so that the two must not be mixed.
_getaddrinfo = socket.getaddrinfo


def _v4_first(*a, **k):
    return sorted(_getaddrinfo(*a, **k), key=lambda r: r[0] != socket.AF_INET)


socket.getaddrinfo = _v4_first

_out_lock = threading.Lock()


def clean(v):
    s = '' if v is None else str(v)
    return s.replace('\t', ' ').replace('\r', ' ').replace('\n', ' ')


def send(*fields):
    line = '\t'.join(clean(f) for f in fields) + '\n'
    with _out_lock:
        sys.stdout.write(line)
        sys.stdout.flush()


def log(msg):
    sys.stderr.write('ythelper: %s\n' % msg)
    sys.stderr.flush()


def wait_for_clock():
    """HTTPS needs the right time: the Pi has no clock, wait for NTP"""
    for _ in range(40):
        if time.time() > 1735689600:   # 2025-01-01
            return
        time.sleep(0.5)
    raise RuntimeError('the clock is not set yet (no time from the internet)')


def ydl_params(**extra):
    p = {
        'quiet': True,
        'no_warnings': True,
        'noprogress': True,
        'skip_download': True,
        'noplaylist': True,
        'cachedir': CACHE_DIR,
        'socket_timeout': 20,
        'logger': _Quiet(),
    }
    rt = os.environ.get('BSP_JS_RUNTIME', 'quickjs')
    if rt:
        p['js_runtimes'] = {rt: {}}
    p.update(extra)
    return p


class _Quiet:
    def debug(self, msg):
        pass

    def info(self, msg):
        pass

    def warning(self, msg):
        log('yt-dlp: ' + msg)

    def error(self, msg):
        log('yt-dlp: ' + msg)


def friendly(e):
    s = str(e)
    for prefix in ('ERROR: ', '[youtube] '):
        if s.startswith(prefix):
            s = s[len(prefix):]
    low = s.lower()
    if 'name or service not known' in low or 'temporary failure in name resolution' in low \
            or 'network is unreachable' in low or 'no address associated' in low:
        return 'no internet connection'
    if 'certificate' in low:
        return 'secure connection failed (is the clock right?)'
    if is_bot_check(s):
        return 'YouTube bot check: try later, update YouTube support, or add youtube-cookies.txt'
    if 'sign in to confirm your age' in low or 'age-restricted' in low:
        return 'this video is age-restricted'
    if 'private video' in low:
        return 'this video is private'
    if 'video unavailable' in low:
        return 'this video is not available'
    return s[:200]


# ------------------------------------------------------------------ thumbnails

_thumb_pool = ThreadPoolExecutor(max_workers=4)


def fetch_thumb(vid, url):
    os.makedirs(THUMB_DIR, exist_ok=True)
    path = os.path.join(THUMB_DIR, vid + '.jpg')
    if not os.path.exists(path):
        try:
            req = urllib.request.Request(url, headers={'User-Agent': UA})
            for attempt in range(3):
                try:
                    with urllib.request.urlopen(req, timeout=20) as r:
                        data = r.read(2 * 1024 * 1024)
                    break
                except urllib.error.HTTPError:
                    raise
                except OSError:  # a lost answer on a weak Wi-Fi: once more
                    if attempt == 2:
                        raise
                    time.sleep(1 + attempt)
            tmp = path + '.tmp'
            with open(tmp, 'wb') as f:
                f.write(data)
            os.replace(tmp, path)
        except Exception as e:
            log('thumbnail %s: %s' % (vid, e))
            return
    send('thumb', vid, path)


def thumb_url(entry):
    vid = entry.get('id')
    # medium quality 320x180 (always 16:9): enough for a grid cell
    if vid:
        return 'https://i.ytimg.com/vi/%s/mqdefault.jpg' % vid
    return None


# ------------------------------------------------------------------ requests

def do_search(req, kind, query):
    if yt_dlp is None:
        raise RuntimeError('yt-dlp is not installed')
    wait_for_clock()
    if kind == 'music':
        url = 'https://music.youtube.com/search?q=%s#songs' % urllib.parse.quote_plus(query)
    else:
        url = 'ytsearch%d:%s' % (SEARCH_N, query)
    with yt_dlp.YoutubeDL(ydl_params(extract_flat='in_playlist', playlistend=SEARCH_N)) as ydl:
        info = ydl.extract_info(url, download=False)
    seen = set()
    thumbs = []
    for e in (info or {}).get('entries') or []:
        if not e:
            continue
        vid = e.get('id')
        if not vid or vid in seen or len(vid) != 11:   # videos only (no channels/playlists)
            continue
        if e.get('live_status') in ('is_live', 'is_upcoming'):
            continue    # live streams are HLS playlists, not files: not playable here
        seen.add(vid)
        channel = e.get('channel') or e.get('uploader') or ''
        artists = e.get('artists')
        if kind == 'music' and artists:
            channel = ', '.join(a for a in artists if a)
        dur = e.get('duration')
        send('item', req, vid, e.get('title') or vid, channel, int(dur) if dur else 0)
        u = thumb_url(e)
        if u:
            thumbs.append((vid, u))
    send('end', req, 'ok')
    for vid, u in thumbs:
        _thumb_pool.submit(fetch_thumb, vid, u)


# Which YouTube clients (apps) yt-dlp pretends to be. Measured on 2026-12-06
# with yt-dlp 2026.11.23 (tests/youtube-live.py):
#   visionos              2.5 s, 720p H.264 + AAC, no JavaScript, no wait
#   default (tv_samsung)  slow: solves a JavaScript challenge (QuickJS on a
#                         Pi 3 takes long) and the stream opens ~3 s later
#   android_vr/ios_prod.  2 s, 720p
#   tv/tv_simply, web_safari/mweb: 360p only
# YouTube sometimes answers "Sign in to confirm you're not a bot" for one kind
# of client and not for another: on that answer the next group is tried, and
# the group that worked is tried first next time. None: yt-dlp's own choice.
# Every name must exist in the yt-dlp in use (extractor/youtube/_base.py
# INNERTUBE_CLIENTS); unknown names are skipped by yt-dlp with a warning.
# Measured again on 2027-01-01 (phone and PC, same version): about one address in
# seven of visionos gives its first megabyte only and 403 Forbidden for the rest,
# whatever the size of the piece; of ios_producer none of 35, and it answers in
# half the time (3.5 s on the GT-I9082). It has the same pictures and AAC, but no
# Opus: for that visionos is asked first (OPUS_GROUP). android_vr: one small
# format, mostly refused.
CLIENT_GROUPS = [('ios_producer',), ('visionos',), None, ('android_vr',), ('tv', 'tv_simply'),
                 ('web_safari', 'mweb')]
OPUS_GROUP = 1
_good_group = 0

# Last resort when YouTube blocks the connection itself: cookies of a browser
# session on youtube.com, exported in Netscape format ("cookies.txt"). Put
# youtube-cookies.txt on a USB drive or the MUSIC partition: it is copied to
# /data and used from then on. yt-dlp rewrites the file it uses, so it gets a
# copy in /tmp.
COOKIES_NAME = 'youtube-cookies.txt'
DATA_COOKIES = '/data/tinymusic/' + COOKIES_NAME
TMP_COOKIES = '/tmp/tinymusic-yt/cookies.txt'


def is_bot_check(msg):
    low = str(msg).lower()
    return 'not a bot' in low


def cookie_file():
    """path of a cookies file for yt-dlp, None if there is none"""
    import glob
    import shutil
    for src in sorted(glob.glob('/media/*/' + COOKIES_NAME)):
        try:
            with open(src, 'rb') as f:
                new = f.read(1024 * 1024)
            old = b''
            if os.path.exists(DATA_COOKIES):
                with open(DATA_COOKIES, 'rb') as f:
                    old = f.read(1024 * 1024)
            if new and new != old:
                os.makedirs(os.path.dirname(DATA_COOKIES), exist_ok=True)
                tmp = DATA_COOKIES + '.tmp'
                with open(tmp, 'wb') as f:
                    f.write(new)
                    f.flush()
                    os.fsync(f.fileno())
                os.chmod(tmp, 0o600)
                os.replace(tmp, DATA_COOKIES)
                log('cookies: copied %s to %s' % (src, DATA_COOKIES))
            break
        except OSError as e:
            log('cookies: %s: %s' % (src, e))
    if not os.path.exists(DATA_COOKIES):
        return None
    try:
        os.makedirs(os.path.dirname(TMP_COOKIES), exist_ok=True)
        shutil.copyfile(DATA_COOKIES, TMP_COOKIES)
        os.chmod(TMP_COOKIES, 0o600)
        return TMP_COOKIES
    except OSError as e:
        log('cookies: %s' % e)
        return None


def extract_video(url, fmt, skip=(), prefer=None):
    """yt-dlp's info for one video, trying other clients on a bot check.
    Returns (info, the index of the client group that gave it); skip names
    groups not to ask (their streams were refused), prefer the one to ask first."""
    global _good_group
    cookies = cookie_file()
    order = [_good_group] + [i for i in range(len(CLIENT_GROUPS)) if i != _good_group]
    if prefer is not None:
        order.sort(key=lambda i: i != prefer)
    order = [i for i in order if i not in skip]
    last = RuntimeError('YouTube refuses the streams of every client')
    first = True
    for i in order:
        p = ydl_params(format=fmt)
        if CLIENT_GROUPS[i]:
            p['extractor_args'] = {'youtube': {'player_client': list(CLIENT_GROUPS[i])}}
        if cookies:
            p['cookiefile'] = cookies
        try:
            with yt_dlp.YoutubeDL(p) as ydl:
                info = ydl.extract_info(url, download=False)
        except Exception as e:
            if is_bot_check(e):
                log('bot check with clients %s%s' % (CLIENT_GROUPS[i] or 'default',
                                                     ' and cookies' if cookies else ''))
            elif 'requested format is not available' in str(e).lower():
                log('no playable format with clients %s' % (CLIENT_GROUPS[i] or 'default',))
            else:
                raise
            if first or not is_bot_check(last):
                last = e     # report the bot check if there was one
            first = False
            continue
        if i != _good_group and not skip and prefer is None:
            log('clients %s work: using them first from now on' % (CLIENT_GROUPS[i] or 'default',))
            _good_group = i
        return info, i
    raise last


LOOK_AT = 2 * 1024 * 1024       # beyond what a limited address gives (1 MB)


def stream_refused(f, headers):
    """None when a stream can be read, else the error text.
    1.14.7 report: YouTube sometimes answers 403 Forbidden for an address it
    has just given, for as long as it is asked. The player then waited about
    30 s before it asked for the video again. Up to 1.15.0 this read the first
    byte: an address that is limited to its first megabyte passed, and the
    player waited after all. One byte further on tells both."""
    h = dict(headers)
    h.setdefault('User-Agent', UA)
    size = f.get('filesize') or 0
    at = min(size - 1, LOOK_AT) if size > 0 else LOOK_AT
    err = None
    for attempt in range(3):
        if err:
            time.sleep(1)
        h['Range'] = 'bytes=%d-%d' % (at, at)
        try:
            with urllib.request.urlopen(urllib.request.Request(f.get('url'), headers=h), timeout=10) as r:
                r.read(1)
            return None
        except urllib.error.HTTPError as e:
            if e.code == 416 and at:
                at = 0          # shorter than that
                continue
            if e.code != 403:
                return None     # not this fault: the player's own reading deals with it
            if err:
                return err
            err = 'HTTP %d %s at byte %d' % (e.code, e.reason, at)
        except Exception:
            return None         # a slow or broken connection is not a refusal
    return err


def _wait_available(vid, info, fmts):
    # Some YouTube clients (the TV ones, used when a JavaScript runtime is
    # available) only allow the stream a few seconds later, like an ad that
    # can be skipped after 5 s; before that it answers 403 Forbidden. yt-dlp
    # marks this with available_at; wait for it here (the player shows that
    # it is loading) so the first read of the stream works.
    wait = max([f.get('available_at') or 0 for f in fmts] + [info.get('available_at') or 0]) - time.time()
    if wait > 0:
        log('%s: YouTube allows the stream in %.1f s, waiting' % (vid, wait))
        time.sleep(min(wait, 30) + 0.5)


_refused = {}      # client group -> times in a row its streams were refused


def extract_playable(vid, fmt, prefer=None):
    """extract_video, then a look at each stream: when YouTube refuses one,
    the next group of clients is asked at once. The preferred clients are asked
    twice: only some of their addresses are bad, and no others have that sound."""
    skip = []
    kept = None
    asked_twice = False
    while True:
        try:
            info, group = extract_video('https://www.youtube.com/watch?v=' + vid, fmt, skip, prefer)
        except Exception:
            if kept is None:
                raise
            log('%s: no other client gives streams, using the first answer' % vid)
            return kept
        fmts = info.get('requested_formats') or [info]
        _wait_available(vid, info, fmts)
        bad = None
        for f in fmts:
            if not f.get('url'):
                continue
            err = stream_refused(f, f.get('http_headers') or info.get('http_headers') or {})
            if err:
                bad = 'format %s (%s, %s): %s' % (f.get('format_id'), f.get('ext'),
                                                  f.get('format_note') or f.get('resolution') or '', err)
                break
        if not bad:
            global _good_group
            if skip and prefer is None:
                log('%s: streams of clients %s can be read' % (vid, CLIENT_GROUPS[group] or 'default'))
                if _refused.get(_good_group, 0) >= 2:
                    log('clients %s were refused twice in a row: using %s first from now on'
                        % (CLIENT_GROUPS[_good_group] or 'default', CLIENT_GROUPS[group] or 'default'))
                    _good_group = group
            _refused[group] = 0
            info['bsp_group'] = group
            return info
        if prefer is None:
            _refused[group] = _refused.get(group, 0) + 1
        again = group == prefer and not asked_twice
        log('%s: YouTube refuses the stream it gave to clients %s, %s; asking %s'
            % (vid, CLIENT_GROUPS[group] or 'default', bad, 'them again' if again else 'other clients'))
        if kept is None:
            info['bsp_group'] = group
            kept = info
        if again:
            asked_twice = True
        else:
            skip.append(group)


# Sound-only formats (YouTube Music) per quality setting. YouTube offers
# AAC at 128 kbit/s (m4a, format 140), Opus at about 160, 70 and 50 kbit/s
# (251, 250, 249) and for some videos a very low 30 kbit/s (599, 600).
AUDIO_FORMATS = {
    'normal': 'bestaudio[ext=m4a]/bestaudio[acodec=opus]/bestaudio/best',
    'high': 'bestaudio[acodec=opus]/bestaudio/best',
    'low': 'worstaudio[abr>=40]/worstaudio/bestaudio/best',
}


def do_resolve(req, vid, mode, maxh, aq='normal'):
    if yt_dlp is None:
        raise RuntimeError('yt-dlp is not installed')
    wait_for_clock()
    try:
        h = max(144, int(maxh))
    except ValueError:
        h = 720
    if mode == 'audio':
        fmt = AUDIO_FORMATS.get(aq, AUDIO_FORMATS['normal'])
    else:
        # H.264 (the Raspberry Pi decodes it in hardware) + AAC sound
        fmt = ('bestvideo[vcodec^=avc1][height<=%d][fps<=30]+bestaudio[ext=m4a]/'
               'bestvideo[vcodec^=avc1][height<=%d]+bestaudio[ext=m4a]/'
               'bestvideo[height<=%d]+bestaudio/best[height<=%d]/best' % (h, h, h, h))
    opus = mode == 'audio' and aq == 'high'
    info = extract_playable(vid, fmt, OPUS_GROUP if opus else None)
    if info.get('is_live') or info.get('live_status') in ('is_live', 'is_upcoming'):
        raise RuntimeError('live streams cannot be played')
    fmts = info.get('requested_formats') or [info]
    vurl = aurl = '-'
    family = {'lock': threading.Lock(), 'streams': []}     # picture and sound of one answer
    for f in fmts:
        has_v = f.get('vcodec') not in (None, 'none')
        has_a = f.get('acodec') not in (None, 'none')
        u = PROXY.register(f.get('url'), f.get('http_headers') or info.get('http_headers') or {},
                           f.get('filesize'),
                           {'vid': vid, 'fmt': fmt, 'format_id': f.get('format_id'), 'group': info.get('bsp_group')}, family)
        if mode == 'audio':
            aurl = u
            break
        if has_v and vurl == '-':
            vurl = u
        elif has_a and aurl == '-':
            aurl = u
    if mode == 'video' and vurl == '-':
        raise RuntimeError('no playable picture format')
    if mode == 'audio' and aurl == '-':
        raise RuntimeError('no playable sound format')
    dur = info.get('duration')
    channel = info.get('artist') or info.get('channel') or info.get('uploader') or ''
    send('url', req, vurl, aurl, info.get('track') or info.get('title') or vid, channel,
         int(dur) if dur else 0)


def do_update(req):
    wait_for_clock()
    api = 'https://api.github.com/repos/yt-dlp/yt-dlp/releases/latest'
    import json
    r = urllib.request.Request(api, headers={'User-Agent': 'bsplayer', 'Accept': 'application/vnd.github+json'})
    with urllib.request.urlopen(r, timeout=30) as f:
        rel = json.load(f)
    tag = rel.get('tag_name', '')
    url = None
    sums = None
    for a in rel.get('assets', []):
        if a.get('name') == 'yt-dlp':
            url = a.get('browser_download_url')
        elif a.get('name') == 'SHA2-256SUMS':
            sums = a.get('browser_download_url')
    if not url or not sums:
        raise RuntimeError('release %s has no yt-dlp file' % tag)
    if tag <= YTDLP_VERSION:
        send('end', req, 'ok', '%s (already the newest)' % YTDLP_VERSION)
        return
    with urllib.request.urlopen(urllib.request.Request(sums, headers={'User-Agent': 'bsplayer'}), timeout=30) as f:
        want = None
        for line in f.read().decode('utf-8', 'replace').splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[1].lstrip('*') == 'yt-dlp':
                want = parts[0].lower()
    if not want:
        raise RuntimeError('no checksum for yt-dlp')
    with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': 'bsplayer'}), timeout=120) as f:
        data = f.read(64 * 1024 * 1024)
    import hashlib
    if hashlib.sha256(data).hexdigest() != want:
        raise RuntimeError('download damaged (checksum mismatch)')
    os.makedirs(os.path.dirname(DATA_YTDLP), exist_ok=True)
    tmp = DATA_YTDLP + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, DATA_YTDLP)
    send('end', req, 'ok', '%s (active after a restart)' % tag)


_pool = ThreadPoolExecutor(max_workers=4)


def run(req, fn, *args):
    try:
        fn(req, *args)
    except Exception as e:
        log('%s failed: %s' % (fn.__name__, e))
        send('end', req, 'error', friendly(e))


# ------------------------------------------------------------------ stream proxy

class Proxy:
    def __init__(self):
        self.lock = threading.Lock()
        self.streams = {}
        self.n = 0
        self.server = ThreadingHTTPServer(('127.0.0.1', 0), _Handler)
        self.server.daemon_threads = True
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def register(self, url, headers, size, again=None, family=None):
        """again: what to ask YouTube for when it refuses this address later;
        family: the streams that get their new addresses together"""
        if not url:
            return '-'
        with self.lock:
            self.n += 1
            tok = 's%d' % self.n
            h = dict(headers)
            h.setdefault('User-Agent', UA)
            family = family or {'lock': threading.Lock(), 'streams': []}
            s = {'url': url, 'headers': h, 'size': size or 0, 'again': again,
                 'given': time.time(), 'renewals': 0, 'family': family}
            family['streams'].append(s)
            self.streams[tok] = s
            if len(self.streams) > 64:      # forget the oldest
                for k in sorted(self.streams, key=lambda k: int(k[1:]))[:len(self.streams) - 64]:
                    del self.streams[k]
        return 'http://127.0.0.1:%d/%s' % (self.port, tok)

    def get(self, tok):
        with self.lock:
            return self.streams.get(tok)


def _upstream(s, start, end):
    h = dict(s['headers'])
    h['Range'] = 'bytes=%d-%d' % (start, end)
    return urllib.request.urlopen(urllib.request.Request(s['url'], headers=h), timeout=30)


RENEWALS = 4        # new addresses asked for one stream, at most


def _closed(sock):
    """the player has gone: it stopped the video or moved to another place"""
    try:
        return bool(select.select([sock], [], [], 0)[0]) and not sock.recv(1, socket.MSG_PEEK)
    except OSError:
        return True


def _renew(s, refused_url, gone=lambda: False):
    """YouTube refuses the address of this stream (403 Forbidden): ask for the
    video again and go on with the new address of the same format, which has
    the same bytes. 1.14.8 on the box: an address that passed the look at its
    first byte was refused when the player read it; the player then waited
    50 s, or gave up after 150 s. Picture and sound get theirs from the same
    answer, and nobody is asked for a video that was closed meanwhile (three
    of those at once kept the phone busy for a minute). True when there is a
    new address to try."""
    a = s.get('again')
    if not a or yt_dlp is None:
        return False
    with s['family']['lock']:
        if s['url'] != refused_url:
            return True                 # another reader of this video already did it
        if gone() or s['renewals'] >= RENEWALS:
            return False
        s['renewals'] += 1
        # first the clients that gave it (most refusals are one bad address),
        # then every other group
        order = [None] if s['renewals'] == 1 else []
        order += [[a['group']]] if a.get('group') is not None else [[]]
        for skip in order:
            if gone():
                return False
            try:
                info, group = extract_video('https://www.youtube.com/watch?v=' + a['vid'], a['fmt'],
                                            skip if skip is not None else ())
            except Exception as e:
                log('%s: no new address: %s' % (a['vid'], str(e)[:200]))
                continue
            new = {f.get('format_id'): f for f in info.get('requested_formats') or [info] if f.get('url')}
            f = new.get(a['format_id'])
            if f and f['url'] != refused_url:
                _wait_available(a['vid'], info, [f])
                err = stream_refused(f, f.get('http_headers') or info.get('http_headers') or {})
                if err:
                    log('%s: the new address of clients %s is refused, too: %s' % (a['vid'], CLIENT_GROUPS[group] or 'default', err))
                    continue
                for m in s['family']['streams']:
                    g = new.get((m.get('again') or {}).get('format_id'))
                    if g:
                        h = dict(g.get('http_headers') or info.get('http_headers') or {})
                        h.setdefault('User-Agent', UA)
                        m['headers'] = h
                        m['url'] = g['url']
                        m['given'] = time.time()
                log('%s: new address for format %s from clients %s (number %d for this stream)'
                    % (a['vid'], a['format_id'], CLIENT_GROUPS[group] or 'default', s['renewals']))
                return True
            log('%s: clients %s no longer give format %s' % (a['vid'], CLIENT_GROUPS[group] or 'default', a['format_id']))
        return False


def _size_of(s):
    if s['size']:
        return s['size']
    with _upstream(s, 0, 0) as r:
        cr = r.headers.get('Content-Range', '')
    if '/' in cr and cr.rsplit('/', 1)[1].isdigit():
        s['size'] = int(cr.rsplit('/', 1)[1])
    return s['size']


class _Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, fmt, *args):
        pass

    def _head(self, send_body):
        s = PROXY.get(self.path.lstrip('/'))
        if not s:
            self.send_error(404)
            return
        try:
            size = _size_of(s)
        except Exception as e:
            log('stream size: %s' % e)
            self.send_error(502)
            return
        if not size:
            self.send_error(502)
            return
        start, end = 0, size - 1
        rng = self.headers.get('Range', '')
        partial = rng.startswith('bytes=')
        if partial:
            a, _, b = rng[6:].split(',')[0].partition('-')
            try:
                if a:
                    start = int(a)
                    if b:
                        end = min(int(b), size - 1)
                elif b:
                    start = max(0, size - int(b))
            except ValueError:
                partial = False
        if start >= size:
            self.send_response(416)
            self.send_header('Content-Range', 'bytes */%d' % size)
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        self.send_response(206 if partial else 200)
        self.send_header('Content-Type', 'application/octet-stream')
        self.send_header('Accept-Ranges', 'bytes')
        self.send_header('Content-Length', str(end - start + 1))
        if partial:
            self.send_header('Content-Range', 'bytes %d-%d/%d' % (start, end, size))
        self.end_headers()
        if not send_body:
            return
        pos = start
        try:
            while pos <= end:
                last = min(end, pos + CHUNK - 1)
                for attempt in range(3):
                    asked = s['url']
                    try:
                        with _upstream(s, pos, last) as r:
                            while pos <= last:
                                buf = r.read(min(65536, last - pos + 1))
                                if not buf:
                                    break
                                self.wfile.write(buf)
                                pos += len(buf)
                        if pos > last:
                            break
                    except (BrokenPipeError, ConnectionResetError):
                        raise
                    except Exception as e:
                        a = s.get('again') or {}
                        log('stream read at %d: %s (%s format %s, address given %.0f s ago by clients %s)'
                            % (pos, e, a.get('vid', '?'), a.get('format_id', '?'), time.time() - s['given'],
                               CLIENT_GROUPS[a['group']] or 'default' if a.get('group') is not None else '?'))
                        if isinstance(e, urllib.error.HTTPError) and e.code == 403:
                            if not _renew(s, asked, lambda: _closed(self.connection)):
                                raise
                            continue        # the same place, at the new address
                        if attempt == 2:
                            raise
                        time.sleep(1)
        except (BrokenPipeError, ConnectionResetError):
            pass   # the player seeked or stopped
        except Exception:
            self.close_connection = True

    def do_GET(self):
        self._head(True)

    def do_HEAD(self):
        self._head(False)


PROXY = None


def main():
    global PROXY
    os.makedirs(THUMB_DIR, exist_ok=True)
    os.makedirs(CACHE_DIR, exist_ok=True)
    PROXY = Proxy()
    send('ready', PROXY.port, YTDLP_VERSION)
    log('yt-dlp %s from %s, proxy on port %d' % (YTDLP_VERSION, _path, PROXY.port))
    for line in sys.stdin:
        f = line.rstrip('\n').split('\t')
        cmd, req = f[0], (f[1] if len(f) > 1 else '0')
        if cmd == 'search' and len(f) >= 4:
            _pool.submit(run, req, do_search, f[2], f[3])
        elif cmd == 'resolve' and len(f) >= 5:
            _pool.submit(run, req, do_resolve, f[2], f[3], f[4], *f[5:6])
        elif cmd == 'update':
            _pool.submit(run, req, do_update)
        elif cmd == 'quit':
            break
        else:
            send('end', req, 'error', 'unknown request')


if __name__ == '__main__':
    main()
